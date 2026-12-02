// Copyright (c) Thor Schueler. All rights reserved.
// SPDX-License-Identifier: MIT

#ifndef _HOST_STATUS_H_
#define _HOST_STATUS_H_

#include <stddef.h>
#include <stdint.h>

/**
 * @brief What the bridge tells the handwheel about the machine, parsed from one line of the Grbl style status
 * (status.format "grbl"): "<Idle|MPos:x,y,z|WPos:x,y,z|FS:feed,spindle|A:SCFM>" or "<Disconnected>".
 * No Arduino dependency, so it can be tested on a PC.
 */
struct HostStatus
{
    char state[16] = {0};           // "Idle", "Run", "Hold:0", "Alarm", "Disconnected", ...; truncated if longer
    bool disconnected = false;      // true for "<Disconnected>": the bridge is up but CNCjs or the CNC port is not
    bool has_wpos = false;          // wpos holds valid values
    bool has_mpos = false;          // mpos holds valid values
    float wpos[3] = {0, 0, 0};      // work position x, y, z in mm
    float mpos[3] = {0, 0, 0};      // machine position x, y, z in mm
    bool has_feed = false;          // feed and spindle hold valid values
    float feed = 0;                 // the machine's actual feed rate (FS), not the step size of the wheel
    float spindle = 0;
    bool has_accessory = false;     // the machine's accessory state is known: spindle_on holds a valid value
    bool spindle_on = false;        // "A:" contains S (clockwise) or C (counter clockwise)
};

/**
 * @brief Parses one status line. Tolerates a trailing '\r', unknown fields and missing fields.
 * @param line - the line without line ending.
 * @param out - receives the values. Only valid when the function returns true.
 * @return true if the line is a status line ('<' ... '>' with a state), false for anything else (PONG, ERR:..., logs, garbage).
 */
bool parse_host_status(const char* line, HostStatus& out);

/**
 * @brief Tells whether a gcode line contains an M word with one of two numbers (M3 and M4, say). Comments (after ';' or in
 * parentheses) are skipped, "M30" is not "M3", leading zeros are fine ("M03"), case does not matter.
 * @param gcode - the line.
 * @param a - the first M number to look for.
 * @param b - the second, or -1 for none.
 */
bool gcode_has_m(const char* gcode, int a, int b = -1);

#endif
