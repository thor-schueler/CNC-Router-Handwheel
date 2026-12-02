// Copyright (c) Avanade. All rights reserved.
// SPDX-License-Identifier: MIT

#ifndef CONFIG_PAGE_H_
#define CONFIG_PAGE_H_

#include <WiFi.h>
#include <WiFiAP.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <EEPROM.h>
#include "html.h"
#include "../wheel/wheel.h"

// Utility macros and time defines
#define NTP_SERVERS "pool.ntp.org", "time.nist.gov"
#define UNIX_TIME_NOV_13_2017 1510592825

#define GST_TIME_ZONE -6
#define GST_TIME_ZONE_DAYLIGHT_SAVINGS_DIFF   1
#define GMT_OFFSET_SECS (GST_TIME_ZONE * 3600)
#define GMT_OFFSET_SECS_DST (GST_TIME_ZONE_DAYLIGHT_SAVINGS_DIFF * 3600)

// enables EEPROM usage
#define EEPROM_SIZE 8192

//Access point configuration
#define ACCESS_POINT_NAME "cnc_hand_wheel"
#define ACCESS_POINT_PWD "Infusi0n"

#ifndef LED_BUILTIN
#define LED_BUILTIN 2
#endif


/**
 * @brief This class manages settings serializing and deserialization from EEPROM, the configuration web server, 
 * Connection to Wifi and time management. 
 * 
 */
class Config
{
  public:

    /**
     * @brief Construct a new Config object
     * 
     */
    Config();
    
    /**
     * @brief Connects the board to the configured WIFI access point. 
     * 
     * @return true if connection succeeded
     * @return false 
     */
    bool Connect_Wifi();

    /**
    * @brief Initialize config structures from EEPROM
    * @param print - true to printout the config values
    */
    void Initialize(bool print=true);

    /**
     * @brief Initialize system time from time server.
     * @param timeout_ms - how long to wait for the time server before giving up
     * @return true if the time was set, false if the time server did not answer in time
     */
    bool InitializeTime(uint32_t timeout_ms = 30000);

    /**
     * @brief Prints the current configuration
     * 
     */    
    void Print();

    /**
     * @brief Brings up the configuration mode. With WiFi credentials stored it joins that WiFi as a station and serves the 
     * configuration page there; if that fails, or there are no credentials, it starts the access point only. 
     * Station and access point are never on together.
     * @return true if the page is served through the configured WiFi, false if through the access point
     */
    bool StartConfigMode();

    /**
     * @brief Starts the access point at the ESP (access point only, no station) and the configuration web server on it.
     * Hosts a website at root (/) to configure the local WiFi. Restart the wheel after saving new WiFi information.
     */
    void StartAP();

    /**
     * @brief Registers the routes of the configuration page and starts the web server (once). Works in station and 
     * access point mode.
     */
    void StartServer();
    
    /**
     * @brief Stops the access point at the ESP. 
     */
    void StopAP();

    /**
     * @brief The Bluetooth Device Name
     * 
     */
    String bt_device_name = F("CNC Handwheel");

    /**
     * @brief Whether to enable WIFI
     * 
     */
    bool enable_wifi = true;

    /**
     * @brief Whether to enable Bluetooth
     * 
     */
    bool enable_bt = true; 

    /**
     * @brief Whether the WiFi station may sleep between packets (modem sleep). On by default: it saves power and lets
     * Bluetooth share the radio better. Without it requests to the configuration page are answered a little faster. 
     * Applied when the station connects and when the configuration is saved, see ApplyWifiSleep().
     */
    bool wifi_sleep = true;

    /**
     * @brief Whether the WiFi station is taken down while a Bluetooth client is connected. On by default. This gives the 
     * memory of WiFi back (about 24 KB) and keeps WiFi and Bluetooth from competing for the radio, but the configuration 
     * page cannot be reached while a Bluetooth client is connected. See connect_WiFi() in main.cpp.
     */
    bool pause_wifi_with_bt = true;

    /**
     * @brief Seconds a Bluetooth client must have been connected before WiFi is paused (1 - 3600). Default 10.
     */
    uint16_t wifi_pause_after_s = 10;

    /**
     * @brief Seconds without a Bluetooth client before WiFi is resumed (1 - 3600). Default 30. 
     * Keeps a Bluetooth link that comes and goes from taking WiFi down and up all the time.
     */
    uint16_t wifi_resume_after_s = 30;

    /**
     * @brief Seconds after the boot until which WiFi is not paused while the time has not been set from the time server 
     * (0 - 600). Default 60. The host usually connects over Bluetooth within seconds of the boot, long before the time 
     * server has answered, and pausing WiFi before that would leave the log lines without a date.
     */
    uint16_t wifi_time_wait_s = 60;

    /**
     * @brief Applies wifi_sleep to the WiFi station. Call it after the station was started.
     */
    void ApplyWifiSleep();

    /**
     * @brief The hostname
     * 
     */
    String hostname = F("cnc-handwheel");

    /**
     * @brief The WIFI SSID
     * 
     */
    String ssid = "";


    /**
     * @brief Whether the wheel sends a jog cancel (0x85) when the direction or axis changes. Off by default. 
     * Mirrored into Wheel::cancel_jog_on_change.
     */
    bool cancel_jog_on_change = false;

    /**
     * @brief Whether the position on the display follows the status lines the bridge sends. On by default. With it off 
     * (or when no status arrives) the wheel counts the detents itself. Mirrored into Wheel::accept_status.
     */
    bool accept_status = true;

    /**
     * @brief Whether log lines are kept off the host link (USB and Bluetooth). Off by default. Apply with 
     * HostLink::instance().set_suppress_logs(suppress_logging); the config page does so on save.
     */
    bool suppress_logging = false;

    /**
     * @brief Whether the periodic (MSG, [HW:...]) status report is kept off the host link. Off by default. Apply with 
     * HostLink::instance().set_suppress_status(suppress_status); the config page does so on save.
     */
    bool suppress_status = false;

    uint32_t baud_rate = 115200;
    std::unordered_map<uint8_t, Command_t> Commands;

  protected:
    /**
     * @brief Reads the configuration from EEPROM
     * @param print - true to print the value, false otherwise
     */
    void get_config(bool print=true);
    
    /**
     * @brief The WIFI password
     * 
     */
    String password = "";

  private:
    /**
     * @brief Implements the 404 Handler for the web server
     * 
     * @param request - The request
     */
    static void not_found(AsyncWebServerRequest *request);
    
    /**
     * @brief Returns the actual values corresponding to various tokens in the page. 
     * 
     * @param var - the token to replace
     * @return String - the value for the token.
     */    
    String processor(const String &var);
    
    /**
     * @brief Reads string from EEPROM
     * 
     * @param addrOffset - offset at which to read. 
     * @param pos - pointer to interger holding the position of the next value after read.
     * @return String
     */
    static String read_string_from_eeprom(int addrOffset, int *pos);
    
    /**
     * @brief Reads configuration values from EEPROM
     * 
     * @param print -determines if to print messages. Set to false to supress messaging.
     */
    void read_values_from_eeprom(bool print=true);
    
    /**
     * @brief Writes a string to EEPROM
     * 
     * @param addrOffset - offset at which to write
     * @param str_to_write - string to write
     * @return int the position in the Flash where the next object can be written
     */    
    static int write_string_to_eeprom(int addrOffset, const String &str_to_write);
    
    /**
     * @brief Write configuration values to EEPROM
     * 
     */    
    void write_values_to_eeprom();

    bool has_config = false;
    bool values_saved = false;
    bool wifi_connected = false;
    bool wifi_ap_on = false;
    bool server_started = false;
    static AsyncWebServer server;
};

#endif /* CONFIG_PAGE_H_ */
