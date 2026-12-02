// Copyright (c) Thor Schueler. All rights reserved.
// SPDX-License-Identifier: MIT

#ifndef _WHEEL_H_
#define _WHEEL_H_

#include "Arduino.h"
#include <unordered_map>
#include <BluetoothSerial.h>

#include "PCF8575.h"
#include "../battery_gauge/battery_status.h"
#include "../display/display_wheel.h"
#include "../host_link/host_link.h"
#include "../host_link/host_status.h"

#define PCF8575_ADDRESS 0x20
#define PCF8575_INT_PIN 4

#define AXIS_X 18
#define AXIS_Y 17
#define AXIS_Z 35
    // originally we used GPIO16 for AXIS_Z, but this is an issue on 
    // EPS32 units that have PSRAM as GPIO16 serves as CS line for 
    // the PSRAM. Any transition from High to Low activates the chip
    // and hnags up the ESP32....

#define EMS 19
#define WHEEL_A 23
#define WHEEL_B 27

#define TOUCH_CS 33

/**
 * @brief This structure contains information for a particular command. 
 */
typedef struct Command
{
    String _name_on; 
    String _command_on;
    String _name_off;
    String _command_off;
    bool _zero_x;
    bool _zero_y;
    bool _zero_z;

    /**
     * @brief Escapes the control characters in the _command_[on|off] strings
     * and replaces them with a [CTRL]+? representation where ? is equal to 
     * the control character plus 64. 
     * @param s - the string to process.
     */
    static String escape_ctrl_characters(const String& s);

    /**
     * @brief Unescapes the [CTRL]+? sequence with the  control characters 
     * by converting the ? character to upper case and then substracting 64.  
     * @param s - the string to process. 
    */
    static String unescape_ctrl_characters(const String& s);

    /**
     * @brief Merges two Command objects 
     * @param dest - pointer to the destination that will contain the merged commands
     * @param merge - pointer to the command to merge into dest. 
     * @param force - true to force copying all fields of merge into dest, essentially overwriting dest.
     * @remarks The merge will look at the Command objects field by field. If dest does
     * have a empty string for a field, the value of the merge field will be copied into
     * it. If the field has a value already, it remains unchangd. 
    */
    static void merge(Command *dest, Command *merge, bool force=false);

    /**
     * @brief Merges two Command maps 
     * @param dest - pointer to the destination that will contain the merged commands
     * @param merge - pointer to the command to merge into dest. 
     * @param force - true to force copying all fields of merge into dest, essentially overwriting dest.
     * @remarks The merge will look at the Command objects field by field. If dest does
     * have a empty string for a field, the value of the merge field will be copied into
     * it. If the field has a value already, it remains unchangd. The dimension of the two 
     * maps must be the same...
    */
    static void merge(std::unordered_map<uint8_t, Command> *dest, std::unordered_map<uint8_t, Command> *merge, bool force=false);

} Command_t;

/**
 * @brief Implements the basic wheel functionality
 */
class Wheel
{
    public:
        /**
         * @brief Creates a new instance of Wheel
         */
        Wheel();

        /**
         * @brief Map containing the available commands for the CNC router 
         */
        static std::unordered_map<uint8_t, Command_t> Commands;

        /**
         * @brief When true, the wheel sends a Grbl jog cancel (0x85) before the first jog after a change of 
         * direction or axis, so jogs still queued in the controller for the old direction do not run on. 
         * Set from the configuration (Config::cancel_jog_on_change). Leave it off when the bridge sits in the 
         * path: it merges opposite jogs and bounds what is in flight by itself.
         */
        static volatile bool cancel_jog_on_change;

        /**
         * @brief When true, the position shown for X, Y and Z comes from the bridge's status lines as long as they
         * keep arriving (see upstream_active()); the detents counted locally are then not added. When false, or when
         * no status arrives, the wheel counts the detents itself. Set from the configuration (Config::accept_status).
         */
        static volatile bool accept_status;

        /**
         * @brief Tells whether the displayed position currently comes from the host: accept_status is on and a status
         * line with a work position arrived within the last STATUS_FRESH_MS. While true, jogs and zero commands
         * leave the displayed position alone; the next status line shows what the machine really did.
         * @return true if the host controls the displayed position.
         */
        bool upstream_active() const;

        /**
         * @brief Gets how long ago the last usable status line (with a work position) arrived.
         * @return the age in ms, or UINT32_MAX if none arrived yet or the bridge reported it cannot tell the position.
         */
        uint32_t upstream_age_ms() const;

        /**
         * @brief Receives lines from the host (registered with HostLink::set_line_handler). Status lines update the 
         * position when accept_status is on; everything else (PONG, ERR, anything unknown) is ignored.
         * @param line - the line without line ending.
         * @param from - the transport it arrived on.
         * @param ctx - the Wheel instance.
         */
        static void on_host_line(const char* line, HostLink::Transport from, void* ctx);

        /**
         * @brief Finds the buttons that toggle the spindle: the commands whose on command contains M3 or M4 and whose off
         * command contains M5.
         * @return a bit per button (bit i = button i).
         */
        uint16_t spindle_toggle_mask() const;

        /**
         * @brief Sets the toggle state of the spindle buttons to the machine's spindle (the fallback for a status without
         * a spindle state: the buttons then toggle as the others do).
         * @param on - whether the machine's spindle is running.
         */
        void sync_spindle_toggle(bool on);

        /**
         * @brief Get the display object attached to the wheel controller.
         * 
         * @return DISPLAY_Wheel* instance.  
         */
        DISPLAY_Wheel* get_display() { return _display; }

        /**
         * @brief Sets the Bluetooth serial instance
         * @param bt - pointer to the Bluetooth serial instance
         */
        void set_bluetooth_instance(BluetoothSerial* bt) { _bt = bt; }

        /**
         * @brief Gets the Bluetooth serial instance
         * @return pointer to the Bluetooth serial instance
         */
        BluetoothSerial* get_bluetooth_instance() { return _bt; }

        /**
         * @brief Writes the battery status to the display
         * @param status - The battery status containing information such as state of charge, time to empty, etc.
         */
        void write_battery_status(BatteryStatus_t status);

        /**
         * @brief Writes the connection status to the display
         * @param has_usb - Whether the device had USB connectivity
         * @param has_wifi - Whether the device has WiFi connectivity
         * @param has_bt - Whether the device has Bluetooth connectivity
         */
        void write_connection_status(bool has_usb, bool has_wifi, bool has_bt); 

        /**
         * @brief Writes a status message to the display
         * @param format - the format string
         * @param ... - variable argument list  
         * @remarks The message is formatted into a fixed 96 byte stack buffer before the display lock is taken 
         * (longer messages are truncated; the status line only fits about 50 characters anyway). The arguments 
         * must be plain C types: pass a String as s.c_str(), never as s.
         */
        void write_status_message(const String &format, ...);    

    protected:

        /**
         * @brief Event handler handling input change events on the PCF8575 
         */
        static void on_PCF8575_input_changed();

        /**
         * @brief Task function to process changes to the inputs on the PCF8575
         * GPIO extender. This funtions runs an endless blocking loop, waiting for notification 
         * from on_PCF8575_input_changed upon which it evaluates the inputs and performs
         * the appropriate actions. 
         * @param args - pointer to task arguments
         */
        static void extended_GPIO_watcher(void* args);

        /**
         * @brief Task function managing the display
         * @param args - pointer to task arguments
         */
        static void display_runner(void* args);

        /**
         * @brief Task function managing wheel movements. This task runs an endless blocking loop,
         * waiting for notification from handle_encoder_change upon which it will process
         * and execute the appropriate action.
         * @param args - pointer to task arguments 
         */
        static void wheel_runner(void* args); 

        /**
         * @brief Task function managing changes from the EMS button. This task runs an endless 
         * blocking loop, waiting for notification from handle_ems_change for perform the appropriate
         * action
         * @param args - pointer to task arguments 
         */
        static void ems_change_runner(void* args);

        /**
         * @brief Interrupt trampoline for the axis selector GPIOs. Registered with attachInterruptArg, so no 
         * std::function / std::bind object is involved in the interrupt path.
         * @param arg - pointer to the Wheel instance.
         */
        static void IRAM_ATTR isr_axis_change(void* arg);

        /**
         * @brief Interrupt trampoline for the emergency shutdown GPIO.
         * @param arg - pointer to the Wheel instance.
         */
        static void IRAM_ATTR isr_ems_change(void* arg);

        /**
         * @brief Interrupt trampoline for the quadrature encoder GPIOs.
         * @param arg - pointer to the Wheel instance.
         */
        static void IRAM_ATTR isr_encoder_change(void* arg);

        /**
         * @brief Event handler monitoring the Axus GPIOs 
         */
        void IRAM_ATTR handle_axis_change(); 

        /**
         * @brief Event handler monitoring the Emergency Shutdown Button 
         */
        void IRAM_ATTR handle_ems_change(); 

        /**
         * @brief Event handler watching the Quadradure encoder GPIOs.
         */
        void IRAM_ATTR handle_encoder_change();

    private: 

        /**
         * @brief Formats a string, essentially a wrapper for vnsprintf
         * @param format - format string
         * @param ... - variable argument list 
         */
        String format_string(const char* format, ...);

        static bool _key_changed;      
        DISPLAY_Wheel *_display = nullptr;
        PCF8575 *_pcf8575 = nullptr;
        BluetoothSerial *_bt = nullptr;


        TaskHandle_t _extendedGPIOWatcher;
        TaskHandle_t _displayRunner;
        TaskHandle_t _wheelRunner;
        TaskHandle_t _emsChangeRunner;

        SemaphoreHandle_t _display_mutex;
        
        uint32_t _status_rx_at = 0;             // millis() of the last status line received, whatever it held (to log late ones)
        volatile uint32_t _upstream_at = 0;     // millis() of the last status that set the position, 0 = none or invalidated
        portMUX_TYPE _pos_mux = portMUX_INITIALIZER_UNLOCKED;       // guards _x/_y/_z against the host line handler and the wheel task
        float _x = 0.0;
        float _y = 0.0;
        float _z = 0.0;
        float _mpos[3] = {0.0, 0.0, 0.0};       // machine position from the last host status, guarded by _pos_mux
        bool _has_mpos = false;                 // _mpos is valid; cleared when the host status goes away
        float _selected_feed = Feed::NANO;
        bool _has_emergency = false;
        uint16_t _button_state = 0xff;
        uint16_t _command_state = 0x00;         // bit per button: the next press sends the off command; guarded by _pos_mux
        volatile int8_t _host_spindle = -1;              // spindle state in the last host status: 1 on, 0 off, -1 not known

        int8_t _direction = 0;
        int16_t _wheel_encoded = 0x0;
        int16_t _wheel_position = 0x0;
        Axis _selected_axis = Axis::X;
};

#endif
