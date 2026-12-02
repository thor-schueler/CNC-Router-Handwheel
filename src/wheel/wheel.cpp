// Copyright (c) Thor Schueler. All rights reserved.
// SPDX-License-Identifier: MIT
/*
This is the core GUI library for the TFT display, providing a common
set of graphics primitives (points, lines, circles, etc.).  It needs to be
paired with a hardware-specific library for each display device we carry
(to handle the lower-level functions).

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
*/

#include <Arduino.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include "wheel.h"
#include "../logging/SerialLogger.h"
#include "../status/stack_watch.h"

/**
 * @brief Stack sizes in bytes of the wheel tasks. One definition feeds both xTaskCreatePinnedToCore and 
 * StackWatch::add, so the reported percentages can never drift from the real sizes. Raise a value when the 
 * widget shows that task under "Stack warnings" (it reports tasks at 90% or more).
 */
#define PCF8575_SETTLE_MS 30    // time the PCF8575 inputs get to settle before they are read

#define STACK_GPIO_WATCHER 2048
#define STACK_DISPLAY_RUNNER 1980
#define STACK_WHEEL_RUNNER 2560
#define STACK_EMS_RUNNER 1560

/**
 * @brief Timing of the jog cancel sent on a direction or axis change (see wheel_runner). 
 * PRE: wait so that the jog lines already written are parsed by Grbl before the cancel reaches it. 
 * POST: wait for Grbl to finish decelerating and flush, so the new jog is not written into a full receive buffer.
 * WINDOW: a change after longer than this since the last jog needs no cancel, the old motion is long over.
 */
#define JOG_CANCEL_PRE_MS 40
#define JOG_CANCEL_POST_MS 60
#define JOG_CANCEL_WINDOW_MS 1000

volatile bool Wheel::cancel_jog_on_change = false;
volatile bool Wheel::accept_status = true;

#define STATUS_FRESH_MS 1500    // the bridge sends at least every 400 ms; the position is the host's while one arrived this recently

bool Wheel::_key_changed = false;
static Wheel *_instance = nullptr;
QueueHandle_t _steps;

/**
 * @brief One detent of the wheel, handed from the encoder interrupt to the wheel runner task. 
 */
struct Step
{
    char axis;      // the axis the detent belongs to: 'X', 'Y' or 'Z' (the value of the selected Axis)
    int8_t dir;     // +1 for clockwise, -1 for counter clockwise
};


/**
 * @brief Map containing the available commands for the CNC router 
 */
std::unordered_map<uint8_t, Command_t>Wheel::Commands = {
    {0, {"Zero Z", "G92 Z0 ; Zero Z Axis", "", "", false, false, true}},
    {1, {"Zero XY", "G92.1" + String((char)0x0A) + "G10 L20 P1 X0Y0" + String((char)0x0A) + "G92 X0Y0 G54" + String((char)0x0A) + "    ; Zero XY and set WCS 54 origin " + String((char)0x0A) + "    ; Switch to WCS 54", "", "", true, true, false}},
    {2, {"Probe Z", "G4P3 G21G91G38.2Z-30F80" + String((char)0x0A) + "G0Z1" + String((char)0x0A) + "G38.2Z-2F10" + String((char)0x0A) + "G92 Z0" + String((char)0x0A) + "G0Z5M30" + String((char)0x0A) + "    ; Probe Z", "", "", false, false, true}},  
    {3, {"Homing", "$H ; Homing cycle", "", "", false, false, false}},
    {4, {"Restore Origin", "G54 G90 G0X0Y0" + String((char)0x0A) + "    ; Restore and go to 54 WCS origin", "", "", true, true, false}},
    {5, {"Start Spindle", "M3 S6000 ; Start the spindle", "Stop Spindle", "M5; Stop the spindle", false, false, false}},
    {6, {"Reset", String((char)0x18) + "; Reset the machine", "", "", false, false, false}},
    {7, {"Unlock", "$X; Unlock the machine", "", "", false, false, false}},
    {8, {"NA", "; Command 9 not defined", "", "", false, false, false}},
    {9, {"NA", "; Command 10 not defined", "", "", false, false, false}},
    {10, {"NA", "; Command 11 not defined", "", "", false, false, false}},
    {11, {"NA", "; Command 12 not defined", "", "", false, false, false}}    
};

/**
 * @brief Escapes the control characters in the _command_[on|off] strings
 * and replaces them with a [CTRL]+? representation where ? is equal to 
 * the control character plus 64. 
 * @param s - the string to process.
 */
String Command_t::escape_ctrl_characters(const String& s)
{
    String result = ""; 
    int length = s.length(); 
    for (int i = 0; i < length; ++i) 
    { 
        if (s[i] >= 1 && s[i] <= 26) 
        { 
            char cc = s[i] + 64; 
            result += "[CTRL]+" + String(cc); 
        }
        else 
        { 
            result += s[i]; 
        } 
    } 
    return result;
}
    
/**
 * @brief Unescapes the [CTRL]+? sequence with the  control characters 
 * by converting the ? character to upper case and then substracting 64.  
 * @param s - the string to process. 
 */
String Command_t::unescape_ctrl_characters(const String& s)
{
    String result = ""; 
    int length = s.length(); 
    for (int i = 0; i < length; ++i) 
    { 
        if (s[i] == '[' && s.substring(i, i + 7) == "[CTRL]+") 
        { 
            char ctrlChar = toupper(s[i + 7]) - 64; 
            result += ctrlChar; 
            i += 7;                 // Skip over "[CTRL]+" sequence 
        } 
        else 
        { 
            result += s[i]; 
        } 
    } 
    return result; 
}

/**
 * @brief Merges two Command objects 
 * @param dest - pointer to the destination that will contain the merged commands
 * @param merge - pointer to the command to merge into dest. 
 * @param force - true to force copying all fields of merge into dest, essentially overwriting dest.
 * @remarks The merge will look at the Command objects field by field. If dest does
 * have a empty string for a field, the value of the merge field will be copied into
 * it. If the field has a value already, it remains unchangd. 
 */
void Command::merge(Command *dest, Command *merge, bool force)
{
    if(force)
    {
        dest->_name_on = String(merge->_name_on);
        dest->_name_off = String(merge->_name_off);
        dest->_command_on = String(merge->_command_on);
        dest->_command_off = String(merge->_command_off);
        dest->_zero_x = merge->_zero_x;
        dest->_zero_y = merge->_zero_y; 
        dest->_zero_z = merge->_zero_z;
    }  
    else
    {
        if(dest->_name_on == "" && merge->_name_on !="") dest->_name_on = String(merge->_name_on);
        if(dest->_name_off == "" && merge->_name_off !="") dest->_name_off = String(merge->_name_off);
        if(dest->_command_on == "" && merge->_command_on !="") dest->_command_on = String(merge->_command_on);
        if(dest->_command_off == "" && merge->_command_off !="") dest->_command_off = String(merge->_command_off);
        dest->_zero_x |= merge->_zero_x;
        dest->_zero_y |= merge->_zero_y;
        dest->_zero_z |= merge->_zero_z;  
    }
}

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
void Command::merge(std::unordered_map<uint8_t, Command_t> *dest, std::unordered_map<uint8_t, Command_t> *merge, bool force)
{
    if(dest->size() == merge->size())
    {
        for(int idx=0; idx<dest->size(); idx++)
        {
            Command_t::merge(&(dest->at(idx)), &(merge->at(idx)), force);
        }
    }
    Logger.Info("Merged command configuration");
}

/**
 * @brief Creates a new instance of Wheel
 */
Wheel::Wheel()
{
    Logger.Info(F("Startup"));
    Logger.Info(F("....Initialize Display"));
    _display = new DISPLAY_Wheel();
    _display->set_rotation(3);
    _display->init();
    _instance = this;

    Logger.Info(F("....Inititialize GPIO pins"));
    pinMode(AXIS_Z, INPUT_PULLUP);
    pinMode(AXIS_X, INPUT_PULLUP);
    pinMode(AXIS_Y, INPUT_PULLUP);
    pinMode(EMS, INPUT_PULLUP);
    pinMode(WHEEL_A, INPUT_PULLUP);
    pinMode(WHEEL_B, INPUT_PULLUP);
    pinMode(TOUCH_CS, OUTPUT);
    digitalWrite(TOUCH_CS, HIGH);

    Logger.Info(F("....Generating Mutexes and queues"));
    _display_mutex = xSemaphoreCreateMutex();   // created given; a mutex (not a binary semaphore) so the holder gets priority inheritance
    _steps = xQueueCreate(100, sizeof(Step));
        // These must exist before the first interrupt can fire, hence they are created before attachInterruptArg below.

    Logger.Info(F("....Attach event receivers for GPIO"));
    attachInterruptArg(digitalPinToInterrupt(AXIS_X), isr_axis_change, this, FALLING);
    attachInterruptArg(digitalPinToInterrupt(AXIS_Y), isr_axis_change, this, FALLING);
    attachInterruptArg(digitalPinToInterrupt(AXIS_Z), isr_axis_change, this, FALLING);
    attachInterruptArg(digitalPinToInterrupt(EMS), isr_ems_change, this, CHANGE);
    attachInterruptArg(digitalPinToInterrupt(WHEEL_A), isr_encoder_change, this, CHANGE); 
    attachInterruptArg(digitalPinToInterrupt(WHEEL_B), isr_encoder_change, this, CHANGE);

    Logger.Info(F("....Initialize GPIO Multiplexer"));
    _pcf8575 = new PCF8575(PCF8575_ADDRESS, PCF8575_INT_PIN, Wheel::on_PCF8575_input_changed);
    for(int i=0; i<16; i++) _pcf8575->pinMode(i, INPUT);
    _pcf8575->begin();
    PCF8575::DigitalInput di = _pcf8575->digitalReadAll();
    if(!di.p12) _selected_feed = Feed::FULL;
    else if(!di.p13) _selected_feed = Feed::MILLI;
    else if(!di.p14) _selected_feed = Feed::MICRO;
    else _selected_feed = Feed::NANO;

    Logger.Info("....Initializing Axis and Feed Values");  
    if(!digitalRead(AXIS_X)) _selected_axis = Axis::X;
    else if(!digitalRead(AXIS_Y)) _selected_axis = Axis::Y;
    else if(!digitalRead(AXIS_Z)) _selected_axis = Axis::Z;  
    _has_emergency = digitalRead(EMS);

    Logger.Info("....Create various tasks");
    // The tasks that turn inputs into jogs, button presses and the emergency stop run on core 1, away from the WiFi and
    // Bluetooth stacks on core 0, so radio traffic cannot delay them. The GPIO interrupts above are attached from this
    // (core 1) context and so run there too: waking one of these tasks does not cross cores. They all block until an
    // event, so they do not take time from the monitor (priority 1) on the same core. Only drawing stays on core 0.
    xTaskCreatePinnedToCore(extended_GPIO_watcher, "extendedGPIOWatcher", STACK_GPIO_WATCHER, this, 1, &_extendedGPIOWatcher, 1);
    xTaskCreatePinnedToCore(display_runner, "displayRunner", STACK_DISPLAY_RUNNER, this, 1, &_displayRunner, 0);
    xTaskCreatePinnedToCore(wheel_runner, "wheelRunner", STACK_WHEEL_RUNNER, this, 3, &_wheelRunner, 1);
    xTaskCreatePinnedToCore(ems_change_runner, "emsRunner", STACK_EMS_RUNNER, this, 1, &_emsChangeRunner, 1);
    StackWatch::add("extendedGPIOWatcher", _extendedGPIOWatcher, STACK_GPIO_WATCHER);
    StackWatch::add("displayRunner", _displayRunner, STACK_DISPLAY_RUNNER);
    StackWatch::add("wheelRunner", _wheelRunner, STACK_WHEEL_RUNNER);
    StackWatch::add("emsRunner", _emsChangeRunner, STACK_EMS_RUNNER);

    HostLink::instance().set_line_handler(on_host_line, this);       // lines from the bridge, read by the connection monitor task

    Logger.Info("Startup done");
}

/**
 * @brief Tells whether the displayed position currently comes from the host. See the declaration.
 */
bool Wheel::upstream_active() const
{
    uint32_t at = _upstream_at;
    if(!accept_status || at == 0) return false;
    // `at` is millis() | 1, which can be 1 ms ahead of millis() when read in the same millisecond it was written.
    // Unsigned, that difference wraps to about 4 billion and reads as "stale" for that one call; compare signed.
    return (int32_t)(millis() - at) < (int32_t)STATUS_FRESH_MS;
}

/**
 * @brief Gets the age of the last usable status line. See the declaration.
 */
uint32_t Wheel::upstream_age_ms() const
{
    uint32_t at = _upstream_at;
    if(at == 0) return UINT32_MAX;
    int32_t age = (int32_t)(millis() - at);         // see upstream_active(): can be -1
    return age < 0 ? 0 : (uint32_t)age;
}

/**
 * @brief Receives lines from the host. See the declaration.
 */
void Wheel::on_host_line(const char* line, HostLink::Transport from, void* ctx)
{
    (void)from;
    Wheel* _this = static_cast<Wheel*>(ctx);
    HostStatus st;
    if(!parse_host_status(line, st)) return;            // PONG, ERR:..., anything else
    if(!accept_status) return;

    // A status line that comes long after the previous one is logged with the gap. A late line followed at once by
    // others means the host link delivered them in a burst; a stall of this task is logged by the connection monitor.
    uint32_t now = millis();
    if(_this->_status_rx_at != 0 && now - _this->_status_rx_at > 1000)
    {
        Logger.Info_f(F("Status line arrived %u ms after the previous one"), (unsigned)(now - _this->_status_rx_at));
    }
    _this->_status_rx_at = now;

    portENTER_CRITICAL(&_this->_pos_mux);
    if(st.disconnected || !st.has_wpos)
    {
        // the bridge cannot tell where the machine is: count locally again, continuing from the last known position
        _this->_upstream_at = 0;
        _this->_has_mpos = false;
    }
    else
    {
        _this->_has_mpos = st.has_mpos;
        if(st.has_mpos) memcpy(_this->_mpos, st.mpos, sizeof _this->_mpos);
        _this->_x = st.wpos[0];
        _this->_y = st.wpos[1];
        _this->_z = st.wpos[2];
        _this->_upstream_at = millis() | 1;             // never 0: 0 means "none"
    }
    portEXIT_CRITICAL(&_this->_pos_mux);

    // The state of the machine's spindle, as the bridge reports it (it overrides Grbl's own accessory report, which is
    // seconds behind, with what it has just done itself). The spindle buttons choose M3 or M5 from it; the toggle state
    // is kept in step for when no state is reported.
    if(st.disconnected || !st.has_accessory) _this->_host_spindle = -1;
    else
    {
        _this->_host_spindle = st.spindle_on ? 1 : 0;
        _this->sync_spindle_toggle(st.spindle_on);
    }
}

/**
 * @brief Finds the buttons that toggle the spindle. See the declaration.
 */
uint16_t Wheel::spindle_toggle_mask() const
{
    uint16_t mask = 0;
    for(uint8_t i = 0; i < 12; i++)
    {
        auto it = Commands.find(i);
        if(it == Commands.end()) continue;
        if(gcode_has_m(it->second._command_on.c_str(), 3, 4) && gcode_has_m(it->second._command_off.c_str(), 5)) mask |= (1 << i);
    }
    return mask;
}

/**
 * @brief Sets the toggle state of the spindle buttons to the machine's spindle. See the declaration.
 */
void Wheel::sync_spindle_toggle(bool on)
{
    uint16_t mask = spindle_toggle_mask();
    if(mask == 0) return;
    portENTER_CRITICAL(&_pos_mux);
    uint16_t before = _command_state;
    _command_state = on ? (_command_state | mask) : (_command_state & ~mask);
    portEXIT_CRITICAL(&_pos_mux);
    if(before != _command_state) Logger.Info_f(F("Spindle toggle follows the machine: spindle %s"), on ? "on" : "off");
}

/**
 * @brief Event handler handling input change events on the PCF8575 
 */
void Wheel::on_PCF8575_input_changed()
{
    // No debouncing here. The interrupt only wakes the watcher task, which waits for the inputs to settle and 
    // then reads them once (see extended_GPIO_watcher). Dropping edges in the ISR, as an earlier version tried to,
    // could swallow the last edge of a burst and leave a stale feed or button state.
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    vTaskNotifyGiveFromISR(_instance->_extendedGPIOWatcher, &xHigherPriorityTaskWoken); 
    portYIELD_FROM_ISR(xHigherPriorityTaskWoken);
}

/**
 * @brief Task function to process changes to the inputs on the PCF8575
 * GPIO extender. This funtions runs an endless blocking loop, waiting for notification 
 * from on_PCF8575_input_changed upon which it evaluates the inputs and performs
 * the appropriate actions. 
 * @param args - pointer to task arguments
 */
void Wheel::extended_GPIO_watcher(void* args)
{
    Wheel *_this = reinterpret_cast<Wheel *>(args);
    for (;;) 
    { 
        // Wait for the notification to come from the event handler
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        vTaskDelay(pdMS_TO_TICKS(PCF8575_SETTLE_MS));   // let a noisy edge burst settle ...
        ulTaskNotifyTake(pdTRUE, 0);                    // ... and swallow the notifications it produced
        PCF8575::DigitalInput di = _this->_pcf8575->digitalReadAll();
        if(!di.p12) _this->_selected_feed = Feed::FULL;
        else if(!di.p13) _this->_selected_feed = Feed::MILLI;
        else if(!di.p14) _this->_selected_feed = Feed::MICRO;
        else _this->_selected_feed = Feed::NANO;

        if(!(di.p0 & di.p1 & di.p2 & di.p3 & di.p4 & di.p5 & di.p6 & di.p7 & di.p8 & di.p9 & di.p10 & di.p11))
        {
            uint16_t button_state = 0xf000;
            button_state |= (di.p0 & 0x01) << 0; 
            button_state |= (di.p1 & 0x01) << 1; 
            button_state |= (di.p2 & 0x01) << 2; 
            button_state |= (di.p3 & 0x01) << 3; 
            button_state |= (di.p4 & 0x01) << 4; 
            button_state |= (di.p5 & 0x01) << 5; 
            button_state |= (di.p6 & 0x01) << 6; 
            button_state |= (di.p7 & 0x01) << 7; 
            button_state |= (di.p8 & 0x01) << 8; 
            button_state |= (di.p9 & 0x01) << 9; 
            button_state |= (di.p10 & 0x01) << 10; 
            button_state |= (di.p11 & 0x01) << 11; 
            if(button_state != _this->_button_state)
            {
                _this->_button_state = button_state;
                for(int i=0; i<12; i++)
                {
                    if(!(button_state & (1<<i)))
                    {
                        String n, c;
                        // A spindle button sends M5 while the machine's spindle runs and M3 while it does not, whatever
                        // came before: a press that did not take effect (a job is running, the bridge ignored it) must not
                        // turn the next one around. Without a spindle state from the bridge it toggles as the others do.
                        bool from_machine = false;
                        bool send_off = (_this->_command_state & (1<<i)) != 0;
                        if(_this->upstream_active() && _this->_host_spindle >= 0 && (_this->spindle_toggle_mask() & (1 << i)))
                        {
                            send_off = _this->_host_spindle == 1;
                            from_machine = true;
                        }
                        if(send_off)
                        {
                            n = Commands[i]._name_off == "" ? Commands[i]._name_on : Commands[i]._name_off;
                            c = Commands[i]._command_off == "" ? Commands[i]._command_on : Commands[i]._command_off;
                        }
                        else
                        {
                            n = Commands[i]._name_on;
                            c = Commands[i]._command_on;
                        }
                        _this->_button_state |= (1 << i); 

                        if(!_this->_has_emergency)
                        {
                            // write command to the controller
                            HostLink::instance().write_line(c.c_str(), HostLink::Kind::Command);
                                    // (multi-line commands containing 0x0A are fine,
                                    //they go out as one locked write sequence; no flush)
                            
                            if(!from_machine)
                            {
                                portENTER_CRITICAL(&_this->_pos_mux);
                                _this->_command_state ^= (1 << i);
                                portEXIT_CRITICAL(&_this->_pos_mux);
                            }

                            // with status from the host the next status line shows the new zero; only count locally without it
                            portENTER_CRITICAL(&_this->_pos_mux);
                            if(!_this->upstream_active())
                            {
                                if(Commands[i]._zero_x) _this->_x = 0;
                                if(Commands[i]._zero_y) _this->_y = 0;
                                if(Commands[i]._zero_z) _this->_z = 0;
                            }
                            portEXIT_CRITICAL(&_this->_pos_mux);

                            // update display
                            if (xSemaphoreTake(_this->_display_mutex, portMAX_DELAY) == pdTRUE) 
                            {
                                _this->_display->w_area_print(c, LCARS_VALUE_TEXT, true); 
                                _this->_display->write_command(n); 
                                xSemaphoreGive(_this->_display_mutex);
                            }
                        }
                        else
                        {
                            // update display
                            if (xSemaphoreTake(_this->_display_mutex, portMAX_DELAY) == pdTRUE) 
                            {
                                _this->_display->w_area_print("Handwheel in Emergency Shutdown. Release \n     EMS button to continue operations.", 0xf800 ,true); 
                                _this->_display->write_command("Emergency Shutdown Engaged"); 
                                xSemaphoreGive(_this->_display_mutex);
                            }
                        }
                    }
                } 
            }
        }
    }
}

/**
 * @brief Task function managing changes from the EMS button. This task runs an endless 
 * blocking loop, waiting for notification from handle_ems_change for perform the appropriate
 * action
 * @param args - pointer to task arguments 
 */
void Wheel::ems_change_runner(void* args)
{
    Wheel *_this = reinterpret_cast<Wheel *>(args);
    for (;;)
    { 
        // Wait for the notification to come from the event handler
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        vTaskDelay(pdMS_TO_TICKS(100));
        ulTaskNotifyTake(pdTRUE, 0);    // swallow the notifications the bounce produced
        if(digitalRead(EMS) == _this->_has_emergency) continue;
                // I have found the debouncing of the emergency switch
                // to be not fully reliable, so this will ensure we do 
                // not have a bounce....
        
        _this->_has_emergency = !_this->_has_emergency;
        if(_this->_has_emergency)
        {
            HostLink::instance().write_realtime("!\x18\n", 3);
            if (xSemaphoreTake(_this->_display_mutex, portMAX_DELAY) == pdTRUE) 
            {
                _this->_display->w_area_print("Emergency Shutdown has been engaged.", 0xf800 ,true); 
                xSemaphoreGive(_this->_display_mutex);
            }
        }
        else
        {
            if (xSemaphoreTake(_this->_display_mutex, portMAX_DELAY) == pdTRUE) 
            {
                _this->_display->w_area_print("Emergency shutdown has been released.", LCARS_VALUE_TEXT ,true);
                xSemaphoreGive(_this->_display_mutex); 
            }       
        }
    }
}

/**
 * @brief Task function managing the display
 * @param args - pointer to task arguments
 */
void Wheel::display_runner(void* args)
{
    Wheel *_this = reinterpret_cast<Wheel *>(args);
    int8_t old_direction = 255;
    Axis old_axis = Axis::NA;
    float old_feed = -1;
    float old_x = -1, old_y = -1, old_z = -1;
    float old_mpos[3] = {0, 0, 0};
    bool old_show_mpos = false;
    bool old_emergency = false;
    for (;;) 
    { 
        if (xSemaphoreTake(_this->_display_mutex, portMAX_DELAY) == pdTRUE) 
        {
            int16_t cf = _this->_display->RGB_to_565(0x00, 0xff, 0x00);
            int16_t cb = _this->_display->RGB_to_565(0xff, 0x00, 0x00);
            int16_t cn = LCARS_ARROW_IDLE;          // arrow of an axis that is not selected
            int16_t cback = LCARS_CELL_BG;          // the dark value cell behind the arrows
            
            if(_this->_selected_axis != old_axis) { _this->_display->write_axis(_this->_selected_axis); old_axis = _this->_selected_axis; }
            if(_this->_selected_feed != old_feed) { _this->_display->write_feed(_this->_selected_feed); old_feed = _this->_selected_feed; }
            if(_this->_has_emergency != old_emergency) { _this->_display->write_emergency(_this->_has_emergency); old_emergency = _this->_has_emergency; }
            if(_this->_x != old_x) { _this->_display->write_x(_this->_x); old_x = _this->_x; }
            if(_this->_y != old_y) { _this->_display->write_y(_this->_y); old_y = _this->_y; }
            if(_this->_z != old_z) { _this->_display->write_z(_this->_z); old_z = _this->_z; }

            // Machine position: only while the host status is fresh and carries it; cleared otherwise.
            float mpos[3];
            bool show_mpos;
            portENTER_CRITICAL(&_this->_pos_mux);
            show_mpos = _this->_has_mpos;
            memcpy(mpos, _this->_mpos, sizeof mpos);
            portEXIT_CRITICAL(&_this->_pos_mux);
            show_mpos = show_mpos && _this->upstream_active();
            if(show_mpos != old_show_mpos || (show_mpos && memcmp(mpos, old_mpos, sizeof mpos) != 0))
            {
                _this->_display->write_machine_position(show_mpos ? mpos : nullptr);
                old_show_mpos = show_mpos;
                if(show_mpos) memcpy(old_mpos, mpos, sizeof old_mpos);
            }

            if(_this->_direction != old_direction)
            {  
                if(_this->_direction == 1)
                {
                    _this->_display->draw_arrow(190, 14, Direction::RIGHT, 3, _this->_selected_axis == Axis::X ? cf : cn, cback);
                    _this->_display->draw_arrow(310, 14, Direction::DOWN, 3, _this->_selected_axis == Axis::Y ? cb : cn, cback);
                    _this->_display->draw_arrow(420, 14, Direction::UP, 3, _this->_selected_axis == Axis::Z ? cf : cn, cback);
                }
                else if(_this->_direction == -1)
                {
                    _this->_display->draw_arrow(190, 14, Direction::LEFT, 3, _this->_selected_axis == Axis::X ? cb : cn, cback);
                    _this->_display->draw_arrow(310, 14, Direction::UP, 3, _this->_selected_axis == Axis::Y ? cf : cn, cback);
                    _this->_display->draw_arrow(420, 14, Direction::DOWN, 3, _this->_selected_axis == Axis::Z ? cb : cn, cback);
                }
                else
                {
                    _this->_display->draw_arrow(190, 14, Direction::LEFT, 3, cn, cback);
                    _this->_display->draw_arrow(310, 14, Direction::UP, 3, cn, cback);
                    _this->_display->draw_arrow(420, 14, Direction::UP, 3, cn, cback);
                }
                old_direction = _this->_direction;
            }
            xSemaphoreGive(_this->_display_mutex);
        }
        vTaskDelay(50);
    }
}

/**
 * @brief Writes the battery status to the display
 * @param status - The battery status containing information such as state of charge, time to empty, etc.
 */
void Wheel::write_battery_status(BatteryStatus_t status)
{
    if (xSemaphoreTake(this->_display_mutex, portMAX_DELAY) == pdTRUE) 
    {
        _display->write_battery_status(status);
        xSemaphoreGive(this->_display_mutex);
    }
}

/**
 * @brief Writes the connection status to the display
 * @param has_usb - Whether the device had USB connectivity
 * @param has_wifi - Whether the device has WiFi connectivity
 * @param has_bt - Whether the device has Bluetooth connectivity
 */
void Wheel::write_connection_status(bool has_usb, bool has_wifi, bool has_bt)
{
    if (xSemaphoreTake(this->_display_mutex, portMAX_DELAY) == pdTRUE) 
    {
        _display->write_connection_status(has_usb, has_wifi, has_bt);
        xSemaphoreGive(this->_display_mutex);
    }
}

/**
 * @brief Writes a status message to the display
 * @param format - the format string
 * @param ... - variable argument list  
 */
void Wheel::write_status_message(const String &format, ...)
{
    if(_display == nullptr) return;

    // Format first, into a stack buffer, while no lock is held: nothing below can then leave 
    // the display mutex taken, and a slow or failing format never blocks the display tasks. 
    char buf[96];
    va_list args;
    va_start(args, format);
    int len = vsnprintf(buf, sizeof buf, format.c_str(), args);     // truncates, always terminates
    va_end(args);
    if(len < 0) return;     // error in the format string

    if (xSemaphoreTake(_display_mutex, portMAX_DELAY) == pdTRUE) 
    {
        _display->write_status("%s", buf);
        xSemaphoreGive(_display_mutex);
    }
}

/**
 * @brief Formats a string, essentially a wrapper for vnsprintf
 * @param format - format string
 * @param ... - variable argument list 
 */
String Wheel::format_string(const char* format, ...) 
{
    va_list args; 
    va_start(args, format); 
    
    // Determine the size of the formatted string 
    size_t size = vsnprintf(nullptr, 0, format, args) + 1; // Add space for null terminator 
    va_end(args); 
    
    // Create a buffer of the appropriate size
    std::vector<char> buffer(size); 
    
    // Format the string 
    va_start(args, format); 
    vsnprintf(buffer.data(), size, format, args); 
    va_end(args); 
    return String(buffer.data());
}

/**
 * @brief Task function sending one jog per detent. Waits on the step queue, updates the displayed 
 * position and writes a $J= line through HostLink, so it can never interleave with a log line.
 * @param args - Pointer to the Wheel instance.
 */
void Wheel::wheel_runner(void* args)
{
    Wheel *_this = reinterpret_cast<Wheel *>(args);
    Step st;
    char last_axis = 0;         // axis and direction of the previous jog; 0 = none yet
    int8_t last_dir = 0;
    uint32_t last_jog_ms = 0;
    for (;;) 
    { 
        if (xQueueReceive(_steps, &st, portMAX_DELAY) != pdTRUE) continue;

        // A direction or axis change while earlier jogs may still be queued in Grbl: cancel them first. 
        // Grbl runs everything it has been given before it follows the new direction, which at a 1 mm step 
        // can be tens of millimetres. Steps are processed in order, so every step of the old direction
        // has been written when this one is reached.
        if (cancel_jog_on_change && !_this->_has_emergency && last_dir != 0
            && (st.axis != last_axis || st.dir != last_dir)
            && (millis() - last_jog_ms) < JOG_CANCEL_WINDOW_MS)
        {
            vTaskDelay(pdMS_TO_TICKS(JOG_CANCEL_PRE_MS));
            HostLink::instance().write_realtime("\x85", 1);
            vTaskDelay(pdMS_TO_TICKS(JOG_CANCEL_POST_MS));
        }

        // this section is executed for every wheel position change.
        // To tranlsate into the CNC command, we need to use feed and axis
        // The displayed position is only ours to count when the host is not reporting it.
        portENTER_CRITICAL(&_this->_pos_mux);
        if(!_this->upstream_active())
        {
            switch(_this->_selected_axis)
            {
                case Axis::X: _this->_x += _this->_selected_feed * st.dir; break;
                case Axis::Y: _this->_y += _this->_selected_feed * st.dir; break;
                case Axis::Z: _this->_z += _this->_selected_feed * st.dir; break;
            }
        }
        portEXIT_CRITICAL(&_this->_pos_mux);
        
        if(!_this->_has_emergency)
        {
            HostLink::instance().write_linef(
                HostLink::Kind::Command, 
                "$J=G21G91%c%c%.3fF2000",
                st.axis, 
                st.dir < 0 ? '-' : '+', 
                (double)_this->_selected_feed);
            last_axis = st.axis;
            last_dir = st.dir;
            last_jog_ms = millis();
        }
    }
}

/**
 * @brief Event handler monitoring the Emergency Shutdown Button 
 */
void IRAM_ATTR Wheel::handle_ems_change()
{
    // No debouncing here: ems_change_runner waits 100 ms after the first edge and then reads the pin once, 
    // which is the debounce. The ISR just wakes it.
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    vTaskNotifyGiveFromISR(_emsChangeRunner, &xHigherPriorityTaskWoken); 
    portYIELD_FROM_ISR(xHigherPriorityTaskWoken);
}

/**
 * @brief Interrupt trampoline for the axis selector GPIOs. 
 * @param arg - pointer to the Wheel instance.
 */
void IRAM_ATTR Wheel::isr_axis_change(void* arg)
{
    static_cast<Wheel*>(arg)->handle_axis_change();
}

/**
 * @brief Interrupt trampoline for the emergency shutdown GPIO.
 * @param arg - pointer to the Wheel instance.
 */
void IRAM_ATTR Wheel::isr_ems_change(void* arg)
{
    static_cast<Wheel*>(arg)->handle_ems_change();
}

/**
 * @brief Interrupt trampoline for the quadrature encoder GPIOs.
 * @param arg - pointer to the Wheel instance.
 */
void IRAM_ATTR Wheel::isr_encoder_change(void* arg)
{
    static_cast<Wheel*>(arg)->handle_encoder_change();
}

/**
 * @brief Event handler monitoring the Axus GPIOs 
 */
void IRAM_ATTR Wheel::handle_axis_change()
{    
    if(!digitalRead(AXIS_X)) _selected_axis = Axis::X;
    else if(!digitalRead(AXIS_Y)) _selected_axis = Axis::Y;
    else if(!digitalRead(AXIS_Z)) _selected_axis = Axis::Z;
}

/**
 * @brief Event handler watching the Quadradure encoder GPIOs.
 */
void IRAM_ATTR Wheel::handle_encoder_change()
{
    static int8_t c = 0;
    if(_has_emergency) return;

    static const int8_t enconder_state_table[16] = {0, -1, 1, 0, 1, 0, 0, -1, -1, 0, 0, 1, 0, 1, -1, 0};
    int MSB = digitalRead(WHEEL_A); // Most significant bit 
    int LSB = digitalRead(WHEEL_B); // Least significant bit 
    int encoded = (MSB << 1) | LSB; // Combine the two signals 
    if(encoded != _wheel_encoded)
    {
        int sum = (_wheel_encoded << 2) | encoded;  // Add the two previous bits 
        c += enconder_state_table[sum];
        if(c == 4 || c == -4)
        {
            _wheel_position += c == 4 ? 1 : -1;
            _direction = c > 0 ? 1 : -1;
            c = 0x0;
            _wheel_encoded = encoded;   // Update the last encoded value

            // Signal our job to run the axis....
            BaseType_t token = pdFALSE;
            Step st = { (char)_selected_axis, (int8_t)_direction };
            xQueueSendFromISR(_steps, &st, &token); // full queue = drop, fine
            portYIELD_FROM_ISR(token);
        }
        else
        {
            _wheel_encoded = encoded;   // Update the last encoded value  
        }
    }
}
