// Copyright (c) Thor Schueler. All rights reserved.
// SPDX-License-Identifier: MIT

#include <Arduino.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <esp_heap_caps.h>
#include "host_link.h"

#define UNIX_EPOCH_START_YEAR 1900

/**
 * @brief Starts the serial port on the APB clock and creates the mutex. Private: use instance().
 */
HostLink::HostLink()
{
    Serial.setClockSource(UART_CLK_SRC_APB);    // must come before begin(), see SetSpeed()
    Serial.begin(SERIAL_LOGGER_BAUD_RATE);
    _mutex = xSemaphoreCreateMutex();
    _ring = (LogSlot*)heap_caps_malloc(sizeof(LogSlot) * kLogSlots, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if(_ring == nullptr) _ring = (LogSlot*)heap_caps_malloc(sizeof(LogSlot) * kLogSlots, MALLOC_CAP_8BIT);
        // PSRAM first, internal memory if there is none. Without either, log lines go to Bluetooth directly 
        // (no history) like status lines do.
}

/**
 * @brief Gets the one and only instance. Creating it starts the serial port at 
 * SERIAL_LOGGER_BAUD_RATE and creates the mutex, so it is safe to log from the very first line of setup().
 * @return HostLink& - the instance.
 */
HostLink& HostLink::instance()
{
    static HostLink link;
    return link;
}

#pragma region Logging methods (same signatures as the former SerialLogger)
/**
 * @brief Logs an information message to the host. 
 * @param message - the message to log
 */
void HostLink::Info(const char* message)
{
    send_log(Level::Info, "%s", message != nullptr ? message : "");
}

/**
 * @brief Logs an information message to the host. 
 * @param message - the message to log (a F("...") string)
 */
void HostLink::Info(const __FlashStringHelper* message)
{
    Info(reinterpret_cast<const char*>(message));
}

/**
 * @brief Logs an information message to the host. 
 * @param message - the message to log
 */
void HostLink::Info(const String& message)
{
    Info(message.c_str());
}

/**
 * @brief Logs a formatted information message to the host. Follows printf conventions.
 * @param format - the format string
 * @param ... - argument list for the token replacement in the format string. Pass a String
 * as str.c_str(), not as the String itself.
 * @return size_t - the length of the message (without the time and level prefix). 0 if nothing was logged. 
 */
size_t HostLink::Info_f(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    size_t len = send_log_v(Level::Info, format, args);
    va_end(args);
    return len;
}

/**
 * @brief Logs a formatted information message to the host. Follows printf conventions.
 * @param format - the format string (a F("...") string)
 * @param ... - argument list for the token replacement in the format string. Pass a String
 * as str.c_str(), not as the String itself.
 * @return size_t - the length of the message (without the time and level prefix). 0 if nothing was logged. 
 */
size_t HostLink::Info_f(const __FlashStringHelper* format, ...)
{
    va_list args;
    va_start(args, format);
    size_t len = send_log_v(Level::Info, reinterpret_cast<const char*>(format), args);
    va_end(args);
    return len;
}

/**
 * @brief Logs an error message to the host. 
 * @param message - the message to log
 */
void HostLink::Error(const char* message)
{
    send_log(Level::Error, "%s", message != nullptr ? message : "");
}

/**
 * @brief Logs an error message to the host. 
 * @param message - the message to log (a F("...") string)
 */
void HostLink::Error(const __FlashStringHelper* message)
{
    Error(reinterpret_cast<const char*>(message));
}

/**
 * @brief Logs an error message to the host. 
 * @param message - the message to log
 */
void HostLink::Error(const String& message)
{
    Error(message.c_str());
}

/**
 * @brief Logs a formatted error to the host. Follows printf conventions.
 * @param format - the format string
 * @param ... - argument list for the token replacement in the format string. Pass a String
 * as str.c_str(), not as the String itself.
 * @return size_t - the length of the message (without the time and level prefix). 0 if nothing was logged. 
 */
size_t HostLink::Error_f(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    size_t len = send_log_v(Level::Error, format, args);
    va_end(args);
    return len;
}

/**
 * @brief Logs a formatted error to the host. Follows printf conventions.
 * @param format - the format string (a F("...") string)
 * @param ... - argument list for the token replacement in the format string. Pass a String
 * as str.c_str(), not as the String itself.
 * @return size_t - the length of the message (without the time and level prefix). 0 if nothing was logged. 
 */
size_t HostLink::Error_f(const __FlashStringHelper* format, ...)
{
    va_list args;
    va_start(args, format);
    size_t len = send_log_v(Level::Error, reinterpret_cast<const char*>(format), args);
    va_end(args);
    return len;
}

/**
 * @brief Sets the transmission speed of the serial port. Waits for the link, drains it and restarts
 * the UART on the APB clock (see the note about the UART clock in the README).
 * @param speed - the transmission speed. 
 */
void HostLink::SetSpeed(uint32_t speed)
{
    bool locked = lock(kCommandWaitMs);
    if(Serial)
    {
        Serial.flush();
        Serial.end();
    }
    Serial.setClockSource(UART_CLK_SRC_APB);    // the core picks REF_TICK for rates up to 250000, which garbles 230400
    Serial.begin(speed);
    if(locked) unlock();
}
#pragma endregion

#pragma region Writing methods
/**
 * @brief Writes one complete line to the host. The '\n' is added here.
 * @param line - the line, without line ending.
 * @param kind - the kind of line, which decides whether it can be dropped. Default Command.
 * @return true if the line was handed over (or suppressed on purpose), false if it had to be dropped.
 */
bool HostLink::write_line(const char* line, Kind kind)
{
    if(line == nullptr) return false;
    if(kind == Kind::Log && _suppress_logs) return true;
    if(kind == Kind::Status && _suppress_status) return true;

    bool locked = lock(kind == Kind::Command ? kCommandWaitMs : kLogWaitMs);
    if(!locked && _mutex != nullptr)
    {
        if(kind == Kind::Command) _dropped_commands++; else _dropped_logs++;
        return false;
    }
    size_t len = strlen(line);
    if(kind == Kind::Log) store_log(line, len);
    bool sent = emit(line, len, true, kind);
    if(kind == Kind::Log) flush_bt_logs(kFlushPerWrite);
    if(locked) unlock();
    if(!sent && kind == Kind::Command) _dropped_commands++;
    return sent;
}

/**
 * @brief Formats and writes one complete line to the host. Formats into a 192 byte stack buffer
 * (no heap), longer output is truncated.
 * @param kind - the kind of line, which decides whether it can be dropped.
 * @param fmt - the printf format string.
 * @param ... - the arguments for the format string.
 * @return true if the line was handed over (or suppressed on purpose), false if it had to be dropped.
 */
bool HostLink::write_linef(Kind kind, const char* fmt, ...)
{
    if(kind == Kind::Log && _suppress_logs) return true;
    if(kind == Kind::Status && _suppress_status) return true;

    char buf[kLineMax];
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    if(n < 0) return false;
    return write_line(buf, kind);
}

/**
 * @brief Writes raw bytes with priority, for the e-stop ("!\x18\n"). Waits only a few ms for the 
 * link and then writes anyway: a single write call is atomic, and stopping the machine must never 
 * queue behind a log line.
 * @param bytes - the bytes to write, including any line ending. 
 * @param len - the number of bytes.
 * @return true if anything was written.
 */
bool HostLink::write_realtime(const char* bytes, size_t len)
{
    if(bytes == nullptr || len == 0) return false;
    bool locked = lock(kRealtimeWaitMs);
    emit(bytes, len, false, Kind::Command, true);
    if(locked) unlock();
    return true;
}

/**
 * @brief Delivers log history to a Bluetooth client: everything logged since the last line that client
 * got (or since boot for a new one), in order. Cheap when there is nothing to do. Call it about once 
 * a second, from loop().
 */
void HostLink::service()
{
    for(int i = 0; i < 8; i++)      // up to 64 lines per call, the lock is released between chunks so jogs get through
    {
        if(!lock(kLogWaitMs)) return;
        size_t sent = flush_bt_logs(kFlushPerService);
        unlock();
        if(sent == 0) return;
    }
}

/**
 * @brief Gets the number of log lines waiting for a Bluetooth client (at most the size of the ring).
 * @return uint32_t - the count.
 */
uint32_t HostLink::bt_pending_logs() const
{
    uint32_t pending = _head_seq - _bt_sent;
    return pending > kLogSlots ? kLogSlots : pending;
}
#pragma endregion

#pragma region private methods
/**
 * @brief Takes the mutex.
 * @param wait_ms - the time to wait in milliseconds.
 * @return true if the caller now holds the mutex. 
 */
bool HostLink::lock(uint32_t wait_ms)
{
    if(_mutex == nullptr) return false;
    return xSemaphoreTake(_mutex, pdMS_TO_TICKS(wait_ms)) == pdTRUE;
}

/**
 * @brief Gives the mutex back. Only call after lock() returned true.
 */
void HostLink::unlock()
{
    xSemaphoreGive(_mutex);
}

/**
 * @brief Sends bytes to USB serial and/or Bluetooth. The caller holds the lock (or is a realtime write).
 * @param body - the bytes.
 * @param len - the number of bytes.
 * @param newline - true to add '\n'.
 * @param kind - the kind of line. Only Command is sent to a congested Bluetooth client.
 * @param realtime - true for the e-stop and jog cancel, which are written whatever the state of the client.
 * @return false if the line was not written because the Bluetooth client is congested.
 */
bool HostLink::emit(const char* body, size_t len, bool newline, Kind kind, bool realtime)
{
    bool bt_up = _bt != nullptr && _bt->hasClient();
    if(!bt_up || _mirror_serial)
    {
        Serial.write((const uint8_t*)body, len);
        if(newline) Serial.write((uint8_t)'\n');
    }
    if(!bt_up) { _bt_backoff = false; return true; }
    if(kind == Kind::Log && _ring != nullptr) return true;  // log lines reach Bluetooth from the history ring, see flush_bt_logs()

    uint32_t now = millis();
    if(_bt_backoff && (int32_t)(now - _bt_backoff_until) >= 0) _bt_backoff = false;
    if(_bt_backoff && !realtime)
    {
        // The Bluetooth client is congested (it does not read, or the link is bad): a write would block this task for as
        // long as the stack waits for the client, and the wheel would stop reacting. Logs and status lines are skipped,
        // and so are commands: a jog that arrives seconds late is worse than one that does not arrive. One write per
        // back-off period still goes out to find out whether the client is back. The e-stop is never held back.
        if(kind != Kind::Command) _dropped_bt_logs++;
        return kind != Kind::Command;
    }

    _bt->write((const uint8_t*)body, len);
    if(newline) _bt->write((uint8_t)'\n');
    uint32_t took = millis() - now;
    if(took > kBtSlowMs)
    {
        _bt_backoff = true;
        _bt_backoff_until = millis() + kBtBackoffMs;
    }
    return true;
}

/**
 * @brief Copies a log line into the history ring. The caller holds the lock. Lines longer than 
 * a slot are cut for the ring only.
 * @param line - the line, without line ending.
 * @param len - its length.
 */
void HostLink::store_log(const char* line, size_t len)
{
    if(_ring == nullptr) return;
    LogSlot* slot = &_ring[_head_seq % kLogSlots];
    if(len > kLogSlotBytes - 1) len = kLogSlotBytes - 1;
    memcpy(slot->text, line, len);
    slot->text[len] = 0;
    slot->len = (uint16_t)len;
    _head_seq++;
}

/**
 * @brief Sends history lines Bluetooth has not got yet, in order, up to max_lines. Stops early when 
 * there is no client, while the client is in back-off, or when a write turns out to be slow. The caller holds the lock.
 * @param max_lines - the most lines to send in this call (keeps the lock hold time short).
 * @return size_t - the number of lines sent.
 */
size_t HostLink::flush_bt_logs(size_t max_lines)
{
    if(_ring == nullptr || _bt == nullptr || _suppress_logs) return 0;
    if(!_bt->hasClient()) { _bt_backoff = false; return 0; }

    // Lines the ring has already overwritten are gone for good: count them and carry on with the oldest one left.
    if(_head_seq - _bt_sent > kLogSlots)
    {
        uint32_t lost = _head_seq - _bt_sent - kLogSlots;
        _dropped_bt_logs += lost;
        _bt_sent += lost;
    }

    size_t sent = 0;
    while(sent < max_lines && _bt_sent < _head_seq)
    {
        uint32_t now = millis();
        if(_bt_backoff && (int32_t)(now - _bt_backoff_until) >= 0) _bt_backoff = false;
        if(_bt_backoff) break;      // the client is congested: the lines stay in the ring for later

        const LogSlot* slot = &_ring[_bt_sent % kLogSlots];
        _bt->write((const uint8_t*)slot->text, slot->len);
        _bt->write((uint8_t)'\n');
        _bt_sent++;
        sent++;
        if(millis() - now > kBtSlowMs)
        {
            _bt_backoff = true;
            _bt_backoff_until = millis() + kBtBackoffMs;
        }
    }
    return sent;
}

/**
 * @brief Formats "; yyyy/m/d hh:mm:ss [LEVEL] " into the buffer. 
 * @param level - the level of the line.
 * @param buf - the buffer.
 * @param cap - the size of the buffer.
 * @return size_t - the number of characters written, always less than cap.
 */
size_t HostLink::write_prefix(Level level, char* buf, size_t cap)
{
    struct tm tm_now;
    time_t now = time(NULL);
    localtime_r(&now, &tm_now);     // not localtime(): that one is not thread safe
    int n = snprintf(buf, cap, "; %d/%d/%d %02d:%02d:%02d [%s] ", 
        tm_now.tm_year + UNIX_EPOCH_START_YEAR, tm_now.tm_mon + 1, tm_now.tm_mday, 
        tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec,
        level == Level::Error ? "ERROR" : "INFO");
    if(n < 0) return 0;
    return (size_t)n < cap ? (size_t)n : cap - 1;
}

/**
 * @brief Formats and sends a log line: prefix, message, one write.
 * @param level - the level of the line.
 * @param format - the printf format string.
 * @param args - the arguments. Consumed once, the caller still does va_end.
 * @return size_t - the length of the message without prefix. 0 if nothing was logged.
 */
size_t HostLink::send_log_v(Level level, const char* format, va_list args)
{
    if(_suppress_logs || format == nullptr) return 0;

    va_list copy;
    va_copy(copy, args);
    int msg_len = vsnprintf(nullptr, 0, format, copy);      // measure first
    va_end(copy);
    if(msg_len < 0) return 0;                               // most likely an error in the format string

    char stack_buf[kLogStackBytes];
    char* buf = stack_buf;
    size_t cap = sizeof(stack_buf);
    size_t prefix_len = write_prefix(level, stack_buf, sizeof(stack_buf));
    size_t total = prefix_len + (size_t)msg_len + 1;
    if(total > cap)
    {
        // Longer than the stack buffer. Any 8 bit capable memory will do (PSRAM or internal), so this 
        // also works on boards without PSRAM. If there is none left the message is cut to what fits.
        char* big = (char*)heap_caps_malloc(total, MALLOC_CAP_8BIT);
        if(big != nullptr)
        {
            memcpy(big, stack_buf, prefix_len);
            buf = big;
            cap = total;
        }
    }
    vsnprintf(buf + prefix_len, cap - prefix_len, format, args);
    write_line(buf, Kind::Log);
    if(buf != stack_buf) free(buf);
    return (size_t)msg_len;
}

/**
 * @brief Formats and sends a log line. 
 * @param level - the level of the line.
 * @param format - the printf format string.
 * @param ... - the arguments.
 * @return size_t - the length of the message without prefix. 0 if nothing was logged.
 */
size_t HostLink::send_log(Level level, const char* format, ...)
{
    va_list args;
    va_start(args, format);
    size_t len = send_log_v(level, format, args);
    va_end(args);
    return len;
}
#pragma endregion


#pragma region Reading from the host
/**
 * @brief Reads everything that has arrived and hands the complete lines to the handler. See the declaration.
 */
void HostLink::poll_rx()
{
    for(int t = 0; t < 2; t++)
    {
        Stream* s = nullptr;
        if(t == (int)Transport::Usb) s = &Serial;
        else if(_bt != nullptr && _bt->hasClient()) s = _bt;
        if(s == nullptr) continue;

        size_t budget = kRxPerPoll;
        while(budget > 0 && s->available() > 0)
        {
            int ch = s->read();
            if(ch < 0) break;
            budget--;
            _rx_last[t] = millis();
            if(ch == '\n' || ch == '\r')
            {
                if(_rx_len[t] > 0 && !_rx_skip[t])
                {
                    _rx_buf[t][_rx_len[t]] = 0;
                    if(_handler != nullptr) _handler(_rx_buf[t], (Transport)t, _handler_ctx);
                }
                _rx_len[t] = 0;
                _rx_skip[t] = false;
                continue;
            }
            if(_rx_skip[t] || ch < 0x20 || ch > 0x7e) continue;      // rest of an overlong line, or a control/non-ASCII byte
            if(_rx_len[t] >= kRxLineMax - 1)
            {
                _rx_overflows++;
                _rx_skip[t] = true;
                _rx_len[t] = 0;
                continue;
            }
            _rx_buf[t][_rx_len[t]++] = (char)ch;
        }
    }
}
#pragma endregion
