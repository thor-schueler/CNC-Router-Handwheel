// Copyright (c) Thor Schueler. All rights reserved.
// SPDX-License-Identifier: MIT

#ifndef _HOST_LINK_H_
#define _HOST_LINK_H_

#include <Arduino.h>
#include <stdarg.h>
#include <BluetoothSerial.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#ifndef SERIAL_LOGGER_BAUD_RATE
#define SERIAL_LOGGER_BAUD_RATE 115200
#endif

/**
 * @brief The single place where bytes leave the handwheel towards the host (USB serial and/or Bluetooth).
 * Everything that talks to the host - jogs, button commands, the e-stop, log lines and the status
 * report - goes through this class, so one mutex serialises complete lines and nothing can interleave.
 * The logging methods (Info, Info_f, Error, Error_f, SetSpeed) have the same signatures the SerialLogger
 * had, so existing code keeps working through the Logger alias in SerialLogger.h.
 * @remarks Command lines are never dropped (the caller waits up to 250 ms for the link). Log and status
 * lines are best effort: they are dropped when the link is busy for more than 20 ms. Log lines are also kept 
 * in a history ring (64 lines, in PSRAM when there is some) and reach Bluetooth from there, in order: lines 
 * logged before a client connects (boot!) are delivered when it does, and a slow client only delays its own 
 * logs (nothing is sent over Bluetooth for a second after a write took longer than 50 ms), never a jog. Call 
 * service() regularly (loop()) so a client that connects while nothing is being logged still gets its history.
 * Lines end with '\n'; the bridge trims '\r' anyway and Grbl accepts both. Not callable from an interrupt service routine.
 *
 * The other direction (host to handwheel: the bridge's status lines, PONG, ERR) is read by poll_rx(). One task
 * must call it every few tens of milliseconds (the ConnectionMonitor does), so the UART buffer never overflows and a
 * line reaches the handler within one poll period. poll_rx() is the only reader of the serial port and of the Bluetooth
 * client; nothing else may read them.
 */
class HostLink
{
    public:
        /**
         * @brief The transport a line arrived on.
         */
        enum class Transport : uint8_t { Usb = 0, Bluetooth = 1 };

        /**
         * @brief Receives one complete line from the host. Called from the task that calls poll_rx(), without any
         * HostLink lock held, so it may write to the host. Keep it short: it delays the next poll.
         * @param line - the line, NUL terminated, without line ending, printable ASCII only.
         * @param from - the transport the line arrived on.
         * @param ctx - the pointer given to set_line_handler().
         */
        typedef void (*LineHandler)(const char* line, Transport from, void* ctx);

        /**
         * @brief The kind of line, which decides how hard the link tries to deliver it.
         */
        enum class Kind : uint8_t 
        { 
            Command,    // gcode, jogs and the like: never dropped
            Log,        // "; time [LEVEL] message": dropped when busy, subject to suppress_logs
            Status      // the (MSG, [HW:...]) report: dropped when busy, subject to suppress_status
        };

        /**
         * @brief Gets the one and only instance. Creating it starts the serial port (on the APB clock) at 
         * SERIAL_LOGGER_BAUD_RATE and creates the mutex, so it is safe to log from the very first line of setup().
         * @return HostLink& - the instance.
         */
        static HostLink& instance();

        #pragma region Logging methods (same signatures as the former SerialLogger)
        /**
         * @brief Logs an information message to the host. 
         * @param message - the message to log
         */
        void Info(const char* message);

        /**
         * @brief Logs an information message to the host. 
         * @param message - the message to log (a F("...") string)
         */
        void Info(const __FlashStringHelper* message);

        /**
         * @brief Logs an information message to the host. 
         * @param message - the message to log
         */
        void Info(const String& message);

        /**
         * @brief Logs a formatted information message to the host. Follows printf conventions.
         * @param format - the format string
         * @param ... - argument list for the token replacement in the format string. Pass a String
         * as str.c_str(), not as the String itself.
         * @return size_t - the length of the message (without the time and level prefix). 0 if nothing was logged. 
         */
        size_t Info_f(const char* format, ...) __attribute__((format(printf, 2, 3)));

        /**
         * @brief Logs a formatted information message to the host. Follows printf conventions.
         * @param format - the format string (a F("...") string)
         * @param ... - argument list for the token replacement in the format string. Pass a String
         * as str.c_str(), not as the String itself.
         * @return size_t - the length of the message (without the time and level prefix). 0 if nothing was logged. 
         */
        size_t Info_f(const __FlashStringHelper* format, ...);

        /**
         * @brief Logs an error message to the host. 
         * @param message - the message to log
         */
        void Error(const char* message);

        /**
         * @brief Logs an error message to the host. 
         * @param message - the message to log (a F("...") string)
         */
        void Error(const __FlashStringHelper* message);

        /**
         * @brief Logs an error message to the host. 
         * @param message - the message to log
         */
        void Error(const String& message);

        /**
         * @brief Logs a formatted error to the host. Follows printf conventions.
         * @param format - the format string
         * @param ... - argument list for the token replacement in the format string. Pass a String
         * as str.c_str(), not as the String itself.
         * @return size_t - the length of the message (without the time and level prefix). 0 if nothing was logged. 
         */
        size_t Error_f(const char* format, ...) __attribute__((format(printf, 2, 3)));

        /**
         * @brief Logs a formatted error to the host. Follows printf conventions.
         * @param format - the format string (a F("...") string)
         * @param ... - argument list for the token replacement in the format string. Pass a String
         * as str.c_str(), not as the String itself.
         * @return size_t - the length of the message (without the time and level prefix). 0 if nothing was logged. 
         */
        size_t Error_f(const __FlashStringHelper* format, ...);

        /**
         * @brief Sets the transmission speed of the serial port. Waits for the link, drains it and restarts
         * the UART on the APB clock (see the note about the UART clock in the README).
         * @param speed - the transmission speed. 
         */
        void SetSpeed(uint32_t speed);
        #pragma endregion

        #pragma region Writing methods
        /**
         * @brief Writes one complete line to the host. The '\n' is added here.
         * @param line - the line, without line ending.
         * @param kind - the kind of line, which decides whether it can be dropped. Default Command.
         * @return true if the line was handed over (or suppressed on purpose), false if it had to be dropped.
         */
        bool write_line(const char* line, Kind kind = Kind::Command);

        /**
         * @brief Formats and writes one complete line to the host. Formats into a 192 byte stack buffer
         * (no heap), longer output is truncated.
         * @param kind - the kind of line, which decides whether it can be dropped.
         * @param fmt - the printf format string.
         * @param ... - the arguments for the format string.
         * @return true if the line was handed over (or suppressed on purpose), false if it had to be dropped.
         */
        bool write_linef(Kind kind, const char* fmt, ...) __attribute__((format(printf, 3, 4)));

        /**
         * @brief Writes raw bytes with priority, for the e-stop ("!\x18\n"). Waits only a few ms for the 
         * link and then writes anyway: a single write call is atomic, and stopping the machine must never 
         * queue behind a log line.
         * @param bytes - the bytes to write, including any line ending. 
         * @param len - the number of bytes.
         * @return true if anything was written.
         */
        bool write_realtime(const char* bytes, size_t len);
        #pragma endregion

        #pragma region Reading from the host
        /**
         * @brief Sets the function that receives complete lines from the host.
         * @param handler - the function, nullptr to discard incoming lines (they are still read, so the buffers drain).
         * @param ctx - passed to the handler as is.
         */
        void set_line_handler(LineHandler handler, void* ctx) { _handler_ctx = ctx; _handler = handler; }

        /**
         * @brief Reads everything that has arrived on the USB serial port and from a connected Bluetooth client, splits it
         * into lines and hands each complete line to the handler. Control characters are dropped; a line longer than
         * kRxLineMax is discarded as a whole (counted in rx_overflows()). Reads at most kRxPerPoll bytes per transport 
         * per call, so a flood cannot hold the calling task. Call from one task only.
         */
        void poll_rx();

        /**
         * @brief Gets the time of the last byte received on a transport.
         * @param t - the transport.
         * @return uint32_t - millis() of the last byte, 0 if none has arrived since boot.
         */
        uint32_t last_rx_ms(Transport t) const { return _rx_last[(int)t]; }

        /**
         * @brief Gets the number of incoming lines discarded because they were longer than kRxLineMax.
         * @return uint32_t - the count.
         */
        uint32_t rx_overflows() const { return _rx_overflows; }
        #pragma endregion

        /**
         * @brief Delivers log history to a Bluetooth client: everything logged since the last line that client
         * got (or since boot for a new one), in order. Cheap when there is nothing to do. Call it about once 
         * a second, from loop().
         */
        void service();

        #pragma region Settings and counters
        /**
         * @brief Sets the Bluetooth serial instance. While it has a client, everything goes to Bluetooth as well.
         * @param bt - the Bluetooth serial instance, nullptr for none. 
         */
        void set_bluetooth_instance(BluetoothSerial* bt) { _bt = bt; }

        /**
         * @brief Selects whether everything sent over Bluetooth is also written to the USB serial port. 
         * @param on - true to mirror (default, helps debugging), false to send over Bluetooth only while a client is connected.
         */
        void set_mirror_to_serial(bool on) { _mirror_serial = on; }

        /**
         * @brief Suppresses log lines on all transports (setting for direct connections without the bridge).
         * @param on - true to suppress log lines.
         */
        void set_suppress_logs(bool on) { _suppress_logs = on; }

        /**
         * @brief Suppresses status report lines on all transports (setting for direct connections without the bridge).
         * @param on - true to suppress status lines.
         */
        void set_suppress_status(bool on) { _suppress_status = on; }

        /**
         * @brief Gets the number of log or status lines dropped because the link was busy.
         * @return uint32_t - the count.
         */
        uint32_t dropped_logs() const { return _dropped_logs; }

        /**
         * @brief Gets the number of command lines dropped because the link stayed busy for 250 ms. Should stay 0.
         * @return uint32_t - the count.
         */
        uint32_t dropped_commands() const { return _dropped_commands; }

        /**
         * @brief Gets the number of log lines Bluetooth never got because the history ring wrapped
         * around before they could be delivered (no client for a long time, or one that stayed slow), 
         * plus status lines skipped for a congested client.
         * @return uint32_t - the count.
         */
        uint32_t dropped_bt_logs() const { return _dropped_bt_logs; }

        /**
         * @brief Gets the number of log lines waiting for a Bluetooth client (at most the size of the ring).
         * @return uint32_t - the count.
         */
        uint32_t bt_pending_logs() const;
        #pragma endregion

    private:
        /**
         * @brief The level of a log line.
         */
        enum class Level : uint8_t { Info, Error };

        /**
         * @brief Starts the serial port on the APB clock and creates the mutex. Private: use instance().
         */
        HostLink();

        /**
         * @brief Takes the mutex.
         * @param wait_ms - the time to wait in milliseconds.
         * @return true if the caller now holds the mutex. 
         */
        bool lock(uint32_t wait_ms);

        /**
         * @brief Gives the mutex back. Only call after lock() returned true.
         */
        void unlock();

        /**
         * @brief Sends bytes to USB serial and/or Bluetooth. The caller holds the lock (or is a realtime write).
         * @param body - the bytes.
         * @param len - the number of bytes.
         * @param newline - true to add '\n'.
         * @param kind - the kind of line. Only Command is sent to a congested Bluetooth client.
         */
        bool emit(const char* body, size_t len, bool newline, Kind kind, bool realtime = false);

        /**
         * @brief Copies a log line into the history ring. The caller holds the lock. Lines longer than 
         * a slot are cut for the ring only.
         * @param line - the line, without line ending.
         * @param len - its length.
         */
        void store_log(const char* line, size_t len);

        /**
         * @brief Sends history lines Bluetooth has not got yet, in order, up to max_lines. Stops early when 
         * there is no client, while the client is in back-off, or when a write turns out to be slow. The caller holds the lock.
         * @param max_lines - the most lines to send in this call (keeps the lock hold time short).
         * @return size_t - the number of lines sent.
         */
        size_t flush_bt_logs(size_t max_lines);

        /**
         * @brief Formats "; yyyy/m/d hh:mm:ss [LEVEL] " into the buffer. 
         * @param level - the level of the line.
         * @param buf - the buffer.
         * @param cap - the size of the buffer.
         * @return size_t - the number of characters written, always less than cap.
         */
        static size_t write_prefix(Level level, char* buf, size_t cap);

        /**
         * @brief Formats and sends a log line: prefix, message, one write.
         * @param level - the level of the line.
         * @param format - the printf format string.
         * @param args - the arguments. Consumed once, the caller still does va_end.
         * @return size_t - the length of the message without prefix. 0 if nothing was logged.
         */
        size_t send_log_v(Level level, const char* format, va_list args);

        /**
         * @brief Formats and sends a log line. 
         * @param level - the level of the line.
         * @param format - the printf format string.
         * @param ... - the arguments.
         * @return size_t - the length of the message without prefix. 0 if nothing was logged.
         */
        size_t send_log(Level level, const char* format, ...) __attribute__((format(printf, 3, 4)));

        static const uint32_t kCommandWaitMs = 250;     // a command waits this long for the link before it is dropped
        static const uint32_t kLogWaitMs = 20;          // a log or status line waits this long
        static const uint32_t kRealtimeWaitMs = 5;      // the e-stop waits this long, then writes anyway
        static const uint32_t kBtSlowMs = 50;           // a Bluetooth write slower than this marks the client as congested
        static const uint32_t kBtBackoffMs = 1000;      // ... and logs, status and commands are not sent over Bluetooth for this long (see emit())
        static const size_t   kLineMax = 192;           // buffer of write_linef
        static const size_t   kLogStackBytes = 128;     // log lines up to this size need no heap
        static const size_t   kLogSlots = 64;           // lines in the log history ring
        static const size_t   kLogSlotBytes = 256;      // bytes per line in the ring, including the terminating NUL
        static const size_t   kFlushPerWrite = 4;       // history lines sent to Bluetooth after each log write
        static const size_t   kRxLineMax = 160;         // longest line accepted from the host, including the NUL
        static const size_t   kRxPerPoll = 512;         // most bytes read per transport in one poll_rx()
        static const size_t   kFlushPerService = 8;     // history lines sent to Bluetooth per lock hold in service()

        /**
         * @brief One line of the log history ring.
         */
        struct LogSlot
        {
            uint16_t len;                               // length of text
            char text[kLogSlotBytes];                   // the line, NUL terminated, without line ending
        };

        SemaphoreHandle_t _mutex = nullptr;             // serialises complete lines
        BluetoothSerial* _bt = nullptr;                 // Bluetooth serial, nullptr for none
        volatile bool _mirror_serial = true;            // also write Bluetooth traffic to USB serial
        volatile bool _suppress_logs = false;           // no log lines at all
        volatile bool _suppress_status = false;         // no status lines at all
        bool _bt_backoff = false;                       // true while the Bluetooth client is considered congested
        uint32_t _bt_backoff_until = 0;                 // millis() at which the back-off ends
        volatile uint32_t _dropped_logs = 0;            // log/status lines dropped, link busy
        volatile uint32_t _dropped_commands = 0;        // command lines dropped, link busy
        volatile uint32_t _dropped_bt_logs = 0;         // log lines lost to ring wrap-around, status lines skipped for a slow client
        LogSlot* _ring = nullptr;                       // the log history ring, nullptr if there was no memory for it
        uint32_t _head_seq = 0;                         // number of log lines ever stored; line n sits in slot (n-1) % kLogSlots
        LineHandler _handler = nullptr;                 // receives the lines read by poll_rx()
        void* _handler_ctx = nullptr;
        char _rx_buf[2][kRxLineMax];                    // the line being assembled, per transport
        size_t _rx_len[2] = {0, 0};
        bool _rx_skip[2] = {false, false};              // true while the rest of an overlong line is discarded
        volatile uint32_t _rx_last[2] = {0, 0};         // millis() of the last byte per transport
        volatile uint32_t _rx_overflows = 0;
        uint32_t _bt_sent = 0;                          // number of the last log line delivered to Bluetooth
};

#endif
