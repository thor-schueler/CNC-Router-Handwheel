// Copyright (c) Thor Schueler. All rights reserved.
// SPDX-License-Identifier: MIT

#ifndef _CONNECTION_MONITOR_H_
#define _CONNECTION_MONITOR_H_

#include <Arduino.h>
#include <BluetoothSerial.h>
#include "../wheel/wheel.h"


#define MONITORING_PERIOD 1000   // connection state and display refresh
#define UPSTREAM_LOG_CONFIRM 3   // a change of where the position comes from is logged once it has lasted this many monitoring passes
#define MONITOR_STALL_MS 500     // a gap this long between two passes of the monitor task is logged
#define RX_POLL_PERIOD 50        // how often the host link is read; the bridge sends about 3 status lines a second and the UART buffer holds 256 bytes

/**
 * @brief Implements monitoring functionality for wifi, bluetooth and usb connections, and reads what the host sends.
 * @details The monitor task is the only reader of the host link (HostLink::poll_rx): it polls every RX_POLL_PERIOD, 
 * which hands complete lines to the Wheel, and once a second it works out and displays the connection state. A host
 * counts as connected over USB for USB_HOLD_MS after the last byte it sent, whatever the byte was.
 * @details This is a singleton pattern implementation. Obtain the instance using ConnectionMonitor::get_instance()
 */
class ConnectionMonitor
{
    public:

        /**
         * @brief Gets the instance of Connection Monitor Singleton.
         * @returns Instance of the Connection Monitor Singleton
         */
        static ConnectionMonitor* get_instance();

        /**
         * @brief Sets the instance of the BluetoothSerial class to use to monitor Bluetooth connectivity.
         * @param bt - Pointer to a BluetoothSerial instance. 
         */
        static void set_bluetooth_instance(BluetoothSerial* bt);

        /**
         * @brief Sets the instance of the wheel manager to use to update
         * the display.
         * @param wheel - Pointer to a Wheel instance. 
         */
        static void set_wheel_instance(Wheel* wheel);

    protected:

        /**
         * @brief Task runner for the monitoring task.
         * @param args - Task arguments 
         */
        static void runner(void* args);

    private:

        /**
		 * @brief Generates a new instance of the ConnectionMonitor class.  
		 */
        ConnectionMonitor();

        bool has_usb = false;
        bool has_wifi = false;
        bool has_bt = false;
        bool upstream = false;          // last logged state of Wheel::upstream_active()
        uint8_t upstream_changes = 0;   // passes in a row in which Wheel::upstream_active() differed from `upstream`
        
        TaskHandle_t monitor = NULL;
        
        static ConnectionMonitor* instance;
        Wheel* _wheel = nullptr;
        BluetoothSerial* bt = nullptr;

};


#endif
