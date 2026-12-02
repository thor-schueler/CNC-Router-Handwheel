// Copyright (c) Microsoft Corporation. All rights reserved.
// Copyright (c) Thor Schueler. All rights reserved.
// SPDX-License-Identifier: MIT

#include <Arduino.h>
#include <WiFi.h>
#include <HardwareSerial.h>
#include "connection_monitor.h"
#include "../logging/SerialLogger.h"
#include "../host_link/host_link.h"
#include "../status/stack_watch.h"

#define MONITOR_STACK 3072 // the line handler runs on this task (parsing, a log line on a state change)
#define USB_HOLD_MS 5000 // how long the host counts as connected after its last byte

ConnectionMonitor* ConnectionMonitor::instance = nullptr;

/**
 * @brief Gets the instance of Connection Monitor Singleton.
 * @returns Instance of the Connection Monitor Singleton
 */
ConnectionMonitor* ConnectionMonitor::get_instance()
{
    if (instance == nullptr)
    {
        instance = new ConnectionMonitor();
    }
    return instance;
}

/**
 * @brief Generates a new instance of the ConnectionMonitor class.  
 */
ConnectionMonitor::ConnectionMonitor()
{
    Logger.Info(F("Initializing Connection Monitor"));
    Logger.Info(F("....Starting Connection Monitor Task"));
    xTaskCreatePinnedToCore(runner, "connection_monitor", MONITOR_STACK, this, 1, &monitor, 1);
    StackWatch::add("connection_monitor", monitor, MONITOR_STACK);
    Logger.Info(F("Done."));
}

/**
 * @brief Task runner for the monitoring task.
 * @param args - Task arguments 
 */
void ConnectionMonitor::runner(void* args)
{
    ConnectionMonitor* _this = (ConnectionMonitor*)args;
    vTaskDelay(pdMS_TO_TICKS(100));
    uint32_t last_check = 0;
    uint32_t last_pass = millis();
    uint32_t last_stall_log = 0;
    while(true)
    {
        // A pass normally comes every RX_POLL_PERIOD. A much longer gap means this task was held up (a blocked write,
        // the display, another task), which delays the status lines it hands to the Wheel. Logged at most every 5 s.
        uint32_t now = millis();
        if(now - last_pass > MONITOR_STALL_MS && now - last_stall_log > 5000)
        {
            last_stall_log = now;
            Logger.Info_f(F("Connection monitor was held up for %u ms"), (unsigned)(now - last_pass));
        }
        last_pass = now;

        // Read the host every pass. This drains the UART and Bluetooth buffers (so a stalled reader can neither 
        // keep has_usb true for ever nor make the buffer drop the newest bytes) and hands the status lines to the Wheel.
        HostLink::instance().poll_rx();

        if(millis() - last_check < MONITORING_PERIOD)
        {
            vTaskDelay(pdMS_TO_TICKS(RX_POLL_PERIOD));
            continue;
        }
        last_check = millis();

        _this->has_wifi = WiFi.status() == WL_CONNECTED;
        // A host counts as present for USB_HOLD_MS after the last byte it sent (status, PONG, handshake or anything else).
        uint32_t usb_rx = HostLink::instance().last_rx_ms(HostLink::Transport::Usb);
        _this->has_usb = usb_rx != 0 && (millis() - usb_rx) < USB_HOLD_MS;
        if(_this->bt != nullptr && _this->bt->hasClient())
        {
            _this->has_bt = true;
        }
        else
        {
            _this->has_bt = false;
        }

        if(_this->_wheel != nullptr)
        {
            _this->_wheel->write_connection_status(_this->has_usb, _this->has_wifi, _this->has_bt);

            bool up = _this->_wheel->upstream_active();
            // Log a change only once it has lasted UPSTREAM_LOG_CONFIRM passes: a status line that is late by a second
            // flips upstream_active() for a moment and would otherwise log a pair of lines every few seconds.
            if(up == _this->upstream) _this->upstream_changes = 0;
            else if(++_this->upstream_changes >= UPSTREAM_LOG_CONFIRM)
            {
                _this->upstream = up;
                _this->upstream_changes = 0;
                if(up) Logger.Info(F("Position now follows the status from the host"));
                else
                {
                    uint32_t age = _this->_wheel->upstream_age_ms();
                    if(age == UINT32_MAX) Logger.Info(F("No status from the host: counting detents locally"));
                    else Logger.Info_f(F("No status from the host for %u ms: counting detents locally"), (unsigned)age);
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(RX_POLL_PERIOD));
    }
    vTaskDelete(NULL);
    _this->monitor=nullptr;
}


/**
 * @brief Sets the instance of the BluetoothSerial class to use to monitor Bluetooth connectivity.
 * @param bt - Pointer to a BluetoothSerial instance. 
 */
void ConnectionMonitor::set_bluetooth_instance(BluetoothSerial* bt)
{
    if(bt == nullptr) Logger.Info(F("ConnectionMonitor: Attempted to set bluetooth instance to null pointer"));
    get_instance()->bt = bt;
}

/**
 * @brief Sets the instance of the wheel manager to use to update
 * the display.
 * @param wheel - Pointer to a Wheel instance. 
 */
void ConnectionMonitor::set_wheel_instance(Wheel* wheel)
{
    if(wheel == nullptr) Logger.Info(F("ConnectionMonitor: Attempted to set wheel instance to null pointer"));
    get_instance()->_wheel = wheel;
}
