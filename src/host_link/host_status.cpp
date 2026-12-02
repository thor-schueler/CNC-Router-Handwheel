// Copyright (c) Thor Schueler. All rights reserved.
// SPDX-License-Identifier: MIT

#include <string.h>
#include <stdlib.h>
#include "host_status.h"

/**
 * @brief Parses "a,b,c" into three floats. All three must be there and numeric.
 * @param s - the text after the "MPos:" or "WPos:" key.
 * @param end - one past the last character of the field (the next '|' or '>').
 * @param v - receives the three values.
 * @return true if three numbers were read.
 */
static bool parse_triple(const char* s, const char* end, float* v)
{
    for(int i = 0; i < 3; i++)
    {
        char* e = nullptr;
        float f = strtof(s, &e);
        if(e == s || e > end) return false;         // no number, or it ran past the field
        v[i] = f;
        s = e;
        if(i < 2)
        {
            if(s >= end || *s != ',') return false;
            s++;
        }
    }
    return true;
}

/**
 * @brief Parses one status line. See the declaration.
 */
bool parse_host_status(const char* line, HostStatus& out)
{
    if(line == nullptr || line[0] != '<') return false;
    const char* close = strchr(line, '>');
    if(close == nullptr) return false;

    HostStatus st;
    const char* p = line + 1;

    // first field is the state
    const char* f_end = p;
    while(f_end < close && *f_end != '|') f_end++;
    size_t n = (size_t)(f_end - p);
    if(n == 0) return false;
    if(n >= sizeof st.state) n = sizeof st.state - 1;
    memcpy(st.state, p, n);
    st.state[n] = 0;
    st.disconnected = strcmp(st.state, "Disconnected") == 0;

    // remaining "key:value" fields
    p = f_end;
    while(p < close)
    {
        p++;                                        // skip '|'
        f_end = p;
        while(f_end < close && *f_end != '|') f_end++;
        if(f_end - p > 5 && strncmp(p, "WPos:", 5) == 0)      st.has_wpos = parse_triple(p + 5, f_end, st.wpos);
        else if(f_end - p > 5 && strncmp(p, "MPos:", 5) == 0) st.has_mpos = parse_triple(p + 5, f_end, st.mpos);
        else if(f_end - p > 3 && strncmp(p, "FS:", 3) == 0)
        {
            char* e = nullptr;
            st.feed = strtof(p + 3, &e);
            if(e != p + 3 && e < f_end && *e == ',') { st.spindle = strtof(e + 1, nullptr); st.has_feed = true; }
        }
        else if(f_end - p >= 2 && strncmp(p, "A:", 2) == 0)
        {
            st.has_accessory = true;                // "A:" with nothing after it means nothing is on
            for(const char* c = p + 2; c < f_end; c++) if(*c == 'S' || *c == 'C') st.spindle_on = true;
        }
        p = f_end;
    }
    out = st;
    return true;
}

/**
 * @brief Tells whether a gcode line contains an M word with one of two numbers. See the declaration.
 */
bool gcode_has_m(const char* g, int a, int b)
{
    if(g == nullptr) return false;
    int depth = 0;
    for(; *g; g++)
    {
        if(*g == ';' && depth == 0) break;
        if(*g == '(') { depth++; continue; }
        if(*g == ')') { if(depth > 0) depth--; continue; }
        if(depth > 0 || (*g != 'M' && *g != 'm')) continue;
        const char* d = g + 1;
        if(*d < '0' || *d > '9') continue;
        int n = 0;
        while(*d >= '0' && *d <= '9' && n < 1000) { n = n * 10 + (*d - '0'); d++; }
        if(n == a || n == b) return true;
        g = d - 1;
    }
    return false;
}
