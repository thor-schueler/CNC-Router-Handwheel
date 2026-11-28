// Copyright (c) Thor Schueler. All rights reserved.
// SPDX-License-Identifier: MIT

#ifndef _STATUS_FORMAT_H_
#define _STATUS_FORMAT_H_

#include <stdio.h>
#include <stddef.h>
#include <stdint.h>
#include <math.h>
#include <string.h>

/**
 * @brief The values of one status report for the bridge and widget. Every field can be "unknown", which
 * leaves its key out of the report: the bridge ignores missing and invalid keys and keeps showing the 
 * previous value for the ones it did get. No Arduino dependencies, so this can be unit tested on a PC.
 */
struct HwStatus
{
    int      bat   = -1;        // battery charge 0..100 %, below 0 = unknown
    int      chg   = -1;        // 1 while charging, 0 if not, below 0 = unknown
    float    eta_s = NAN;       // seconds until empty (until full while charging). NAN, inf or negative = unknown
    bool     have_heap = false; // true if heap holds a value
    uint32_t heap  = 0;         // free heap memory in bytes
    int      stk   = -1;        // number of tasks that used 90% or more of their stack, below 0 = unknown
    const char* st = "ok";      // overall state: "ok", "warn" or "err"; anything else is reported as "ok"
};

/**
 * @brief Formats a status report like (MSG, [HW:bat=74,chg=0,eta=13200,st=ok,heap=123456,stk=0]) 
 * into a buffer. The (MSG, ...) wrapper makes it a gcode message comment, which a controller reached 
 * directly (Candle2 without the bridge) ignores. All values are whole numbers; a key is left out when its value is unknown 
 * or not finite, st is always present.
 * @param out - the buffer to write the NUL terminated report to.
 * @param n - the size of the buffer. 128 bytes holds the longest possible report.
 * @param s - the values to report.
 * @return size_t - the length written, without the terminating NUL. 0 if the buffer was too small.
 */
inline size_t format_hw_status(char* out, size_t n, const HwStatus& s)
{
    size_t pos = 0;
    bool first = true;
    bool ok = true;
    auto put = [&](const char* fmt, long v) {
        if(!ok) return;
        int w = snprintf(out + pos, n - pos, fmt, first ? "" : ",", v);
        if(w < 0 || (size_t)w >= n - pos) { ok = false; return; }
        pos += (size_t)w; first = false;
    };
    int w = snprintf(out, n, "(MSG, [HW:");
    if(w < 0 || (size_t)w >= n) return 0;
    pos = (size_t)w;

    if(s.bat >= 0)  put("%sbat=%ld", s.bat > 100 ? 100 : s.bat);
    if(s.chg >= 0)  put("%schg=%ld", s.chg ? 1 : 0);
    if(isfinite(s.eta_s) && s.eta_s >= 0.0f && s.eta_s < 2.0e9f) put("%seta=%ld", (long)s.eta_s);
    if(ok)
    {
        const char* st = (s.st && (!strcmp(s.st, "ok") || !strcmp(s.st, "warn") || !strcmp(s.st, "err"))) ? s.st : "ok";
        int ww = snprintf(out + pos, n - pos, "%sst=%s", first ? "" : ",", st);
        if(ww < 0 || (size_t)ww >= n - pos) ok = false; else { pos += (size_t)ww; first = false; }
    }
    if(s.have_heap) put("%sheap=%ld", (long)s.heap);
    if(s.stk >= 0)  put("%sstk=%ld", s.stk);
    if(!ok) return 0;
    int e = snprintf(out + pos, n - pos, "])");
    if(e < 0 || (size_t)e >= n - pos) return 0;
    return pos + (size_t)e;
}

#endif
