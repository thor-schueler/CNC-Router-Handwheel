// Copyright (c) Microsoft Corporation. All rights reserved.
// Copyright (c) Thor Schueler. All rights reserved.
// SPDX-License-Identifier: MIT

#include <Arduino.h>
#include <WiFi.h>
#include <HardwareSerial.h>
#include "connection_monitor.h"
#include "../logging/SerialLogger.h"
#include "../status/stack_watch.h"

#define MONITOR_STACK 1024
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
    while(true)
    {
        _this->has_wifi = WiFi.status() == WL_CONNECTED;
        // The firmware never parses what the host sends, so everything that arrives is drained: leaving bytes in 
        // the RX buffer would keep has_usb true for ever and, once the buffer is full, drop the newest bytes. 
        // A host counts as present for USB_HOLD_MS after the last byte it sent (handshake or anything else).
        if(Serial.available() > 0)
        {
            while(Serial.available() > 0) Serial.read();
            _this->last_usb_rx = millis();
            _this->seen_usb = true;
        }
        _this->has_usb = _this->seen_usb && (millis() - _this->last_usb_rx) < USB_HOLD_MS;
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
        }
        vTaskDelay(pdMS_TO_TICKS(MONITORING_PERIOD));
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