// Copyright (c) theRealThor. All rights reserved.
// SPDX-License-Identifier: MIT

/*
 * This is the firmware for a handwheel compatible with Candle 2.0. To use this, you need to run Candle 2.0 on 
 * your desktop, connect the ESP32 to your dektop via USB and configure Candle 2.0 to use the appropriate 
 * handwheel port to communicate with the ESP. 
 *   
 */

#define HIGH_WATER_MARK_LOOP_SKIP 120

#include "Arduino.h"
#include "ESP.h"
#include <WiFi.h>
#include <SPI.h>
#include <esp_heap_caps.h>
#include <BluetoothSerial.h>

// C99 libraries
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <new>

// local libraries
#include "src/config/config_page.h"
#include "src/logging/SerialLogger.h"
#include "src/display/display_wheel.h"
#include "src/connection_monitor/connection_monitor.h"
#include "src/battery_gauge/battery_gauge.h"
#include "src/wheel/wheel.h"
#include "src/status/stack_watch.h"
#include "src/status/status_format.h"

#define AP_ENABLE_PIN 5
#define WIFI_TASK_STACK 2560
#define LOW_HEAP_BYTES (12 * 1024)  // free internal heap below this makes the status "warn". Not a percentage: Bluetooth and
                                    // Wi-Fi permanently take most of the heap, so 18 KB free is normal with both on.

/**
+ * @brief Note on the UART clock. On the original ESP32 (and the ESP32-S2) the Arduino core runs the UART from the 
+ * 1 MHz REF_TICK clock for baud rates up to 250000, so the rate does not change with the CPU frequency. The 
+ * communication with Candle2 and the bridge needs 230400 baud, and with REF_TICK there we saw corrupted and 
+ * garbled characters that go away when the UART runs from the 80 MHz APB clock instead. Since core 3.3.0 the 
+ * clock can be selected: HostLink calls Serial.setClockSource(UART_CLK_SRC_APB) before every Serial.begin(), so 
+ * the core does not need to be patched any more. The firmware therefore requires core 3.3.0 or newer.
+ * @remarks The APB clock is 80 MHz as long as the CPU runs at 80 MHz or faster. If you ever lower the CPU 
+ * frequency below that, the baud rate follows it.
+ */

static Config config;
Wheel *wheel = NULL;
TaskHandle_t wifi_task = NULL;
BluetoothSerial bt;
static bool has_wifi = true;
static bool config_mode = false;
static bool ap_only = false;       // configuration mode fell back to the access point: no WiFi station, so no connector task

/**
 * @brief Task runner keeping the Wifi connection up. Every 5 seconds it checks the connection and, if it is 
 * down, tries to (re)connect, up to 6 attempts per round. It runs for the lifetime of the firmware and never returns.
 * @param args - Task arguments 
 */
void connect_WiFi(void* args)
{
  bool connected = false;       // true once a connection was established; used to word the first message
  bool time_set = false;        // true once the time was set from the time server

  while(true)
  {  
    if(WiFi.status() != WL_CONNECTED)
    {
      if(wheel != NULL)
      {
        wl_status_t status = WiFi.status();
        if(status == WL_CONNECTION_LOST) wheel->write_status_message(F("Connection to Wifi %s lost, attempting to reconnect"), config.ssid.c_str());
        else if(status == WL_CONNECT_FAILED) wheel->write_status_message(F("Connection to Wifi %s failed, retrying..."), config.ssid.c_str());
        else if(!connected) wheel->write_status_message(F("Attempting to connect to Wifi %s"), config.ssid.c_str());
      }

      // a fresh set of attempts per round. (The counter used to live outside the loop and was never reset, 
      // so after the first 6 failures in the lifetime of the device every round got a single attempt.)
      int attempts = 0;
      connected = false;
      while (!connected && attempts++ < 6) connected = config.Connect_Wifi();

      if(connected) 
      {
        if(wheel != NULL) wheel->write_status_message(F("Wifi connected to %s: %s"), config.ssid.c_str(), WiFi.localIP().toString().c_str());
        config.InitializeTime();
        time_set = true;
      }
      else
      {
        if(wheel != NULL) wheel->write_status_message(F("Wifi failed to connect to %s"), config.ssid.c_str());
      }
      Logger.Info_f(F("Free heap: %d"), ESP.getFreeHeap()); 
    }
    else if(!time_set)
    {
      // Configuration mode joins the WiFi before this task exists, so the connection is up from the start and the 
      // block above never runs. Set the time here instead.
      connected = true;
      if(wheel != NULL) wheel->write_status_message(F("Wifi connected to %s: %s"), config.ssid.c_str(), WiFi.localIP().toString().c_str());
      config.InitializeTime();
      time_set = true;
    }
    vTaskDelay(pdMS_TO_TICKS(5000));
  }

  vTaskDelete(NULL);
  wifi_task=NULL;
}

/**
 * @brief Sends the status report if it is due: when forced, when st or the charging state changed, 
 * and at least every 20 seconds. Builds the report from the cached battery status, the heap and the 
 * stack watch, and logs the reason when st is not ok.
 * @param force - true to send now regardless (a Bluetooth client just connected).
 */
static void report_status(bool force)
{
    static const char* last_st = "";
    static uint32_t last_ms = 0; static int last_chg = -2;
    const uint32_t kIntervalMs = 20000;

    HwStatus s;
    if (BatteryGauge::get_instance() != nullptr && BatteryGauge::get_instance()->has_battery_status)
    {
        BatteryStatus_t bs = BatteryGauge::get_instance()->last_battery_status;
        s.bat = (int)bs.state_of_charge;
        s.chg = bs.charging ? 1 : 0;
        s.eta_s = bs.charging ? bs.time_to_full : bs.time_to_empty;
    }
    uint32_t total = ESP.getHeapSize(), freeh = ESP.getFreeHeap();
    s.have_heap = true; s.heap = freeh;
    const char* low_task = nullptr;
    s.stk = StackWatch::scan(10, &low_task);
    s.st = (freeh < LOW_HEAP_BYTES || s.stk > 0) ? "warn" : "ok";   // "err" if you have a real fault source

    uint32_t now = millis();
    bool changed = strcmp(last_st, s.st) != 0 || last_chg != s.chg;
    if (!force && !changed && now - last_ms < kIntervalMs) return;

    char line[128];
    if (format_hw_status(line, sizeof line, s)) HostLink::instance().write_line(line, HostLink::Kind::Status);
    if (changed && strcmp(s.st, "ok") != 0) 
    {
        HostLink::instance().write_linef(
            HostLink::Kind::Log, 
            "; [WARN] status %s: heap %u/%u, %d task(s) low on stack%s%s",
            s.st, 
            (unsigned)freeh, 
            (unsigned)total, 
            s.stk, 
            low_task ? ", first: " : "", low_task ? low_task : "");
    }
    last_st = s.st; // safe: s.st always points at a string literal
    last_chg = s.chg; 
    last_ms = now;
}

#ifdef SET_LOOP_TASK_STACK_SIZE
SET_LOOP_TASK_STACK_SIZE(4096);
  //
  // This will only work with ESP-Arduino 2.0.7 or higher. 
  //
#endif

/**
 * @brief Performs system setup activities, including connecting to WIFI, setting time, obtaining the IoTHub info 
 * from DPS if necessary and connecting the IoTHub. Use this method to also register various delegates and command
 * handlers.
 * 
 */
void setup()
{
  // Enable PSRAM if available. This will allow us to use the PSRAM for dynamic memory allocation, 
  // which is crucial for the display and other memory intensive operations.
  esp_log_level_set("*", ESP_LOG_NONE);
  if (psramFound()) {
    heap_caps_malloc_extmem_enable(256);   // allow malloc/new to use PSRAM, threshold in bytes
  }

  //
  // Initialize configuration data from EEPROM
  //
  config.Initialize(false);
  Command_t::merge(&config.Commands, &Wheel::Commands);
  Logger.SetSpeed(config.baud_rate);
  HostLink::instance().set_suppress_logs(config.suppress_logging);
  HostLink::instance().set_suppress_status(config.suppress_status);

  //
  // Startup
  //
  Logger.Info_f(F("Copyright 2024, Thor Schueler, Firmware Version: %s"), "0.00.00");
  Logger.Info_f(F("Loop task stack size: %i"), getArduinoLoopTaskStackSize());
  Logger.Info_f(F("Loop task stack high water mark: %i"), uxTaskGetStackHighWaterMark(NULL));
  Logger.Info_f(F("Total heap: %d"), ESP.getHeapSize()); 
  Logger.Info_f(F("Free heap: %d"), ESP.getFreeHeap()); 
  Logger.Info_f(F("Total PSRAM: %d"), ESP.getPsramSize()); 
  Logger.Info_f(F("Free PSRAM: %d"), ESP.getFreePsram());
  Logger.Info(F("... Startup"));
  config.Print();

  // 
  // Configuration Mode
  //
  if(AP_ENABLE_PIN == 0)
  {
    ap_only = !config.StartConfigMode();
  }
  else
  {
    Logger.Info_f(F("Checking Configuration Mode Enable on pin GPIO%i."), AP_ENABLE_PIN);
    pinMode(AP_ENABLE_PIN, INPUT_PULLUP); 
    if(digitalRead(AP_ENABLE_PIN) == LOW)
    {
      Logger.Info_f(F("Config mode enabled. Pull GPIO%i high to disable the Config mode."), AP_ENABLE_PIN);
      config_mode = true;
      ap_only = !config.StartConfigMode();
    }
    else
    {
      config_mode = false;
      Logger.Info_f(F("Config mode disabled. Pull GPIO%i low to enable the Config mode."), AP_ENABLE_PIN);  
    }
  }

  wheel = new Wheel();
  // The connector keeps the WiFi up (and sets the time), also after configuration mode joined the WiFi. It stays off 
  // only while the access point is serving the page: connecting would bring the station up next to it again.
  if(config.enable_wifi && !ap_only)
  {
    xTaskCreatePinnedToCore(connect_WiFi, "wificonnector", WIFI_TASK_STACK, NULL, 1, &wifi_task, 1);
    StackWatch::add("wificonnector", wifi_task, WIFI_TASK_STACK);
    vTaskDelay(pdMS_TO_TICKS(3000));
      // this delay is critical to give the BT stack enough time to initialize before we start initializing WiFi.
      // these two cannot initialize in parallel, at least not without significant refactoring of the code and 
      // careful management of the BT stack initialization. 
      // Without this, the BT stack will crash with a Guru Meditation error
  }
  if(config.enable_bt)
  {
    Logger.Info_f(F("Free heap: %d"), ESP.getFreeHeap()); 
    Logger.Info(F("Starting Bluetooth"));

    bt.disableSSP();
    bt.begin(config.bt_device_name, false, true);
    ConnectionMonitor::get_instance()->set_bluetooth_instance(&bt);
    HostLink::instance().set_bluetooth_instance(&bt);
    Logger.Info_f(F("Free heap: %d"), ESP.getFreeHeap()); 
  }
  
  ConnectionMonitor::get_instance()->set_wheel_instance(wheel);
  BatteryGauge::set_wheel_instance(wheel);
  StackWatch::add("loop", NULL, getArduinoLoopTaskStackSize());
  Logger.Info(F("... Init done"));
  Logger.Info_f(F("Free heap: %d"), ESP.getFreeHeap()); 
  Logger.Info_f(F("Free PSRAM: %d"), ESP.getFreePsram());
}

/**
 * @brief Main loop. Runs once a second: delivers log history to a Bluetooth client and sends the 
 * status report when it is due.
 */
void loop()
{
  static bool had_client = false;
  vTaskDelay(pdMS_TO_TICKS(1000));
  HostLink::instance().service();            // delivers log history to a Bluetooth client
  bool client = bt.hasClient();
  report_status(client && !had_client);      // force one right when a BT client connects
  had_client = client;
}
