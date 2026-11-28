// Copyright (c) Thor Schueler. All rights reserved.
// SPDX-License-Identifier: MIT

#ifndef _STACK_WATCH_H_
#define _STACK_WATCH_H_

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

/**
 * @brief Registry of the firmware's tasks and their configured stack sizes, used to count the tasks that 
 * have come close to overflowing their stack (the stk value of the status report). Register each task 
 * right after xTaskCreate...():
 * 
 *     StackWatch::add("wheelRunner", _wheelRunner, 2560);
 *     StackWatch::add("loop", NULL, getArduinoLoopTaskStackSize());   // NULL = the task calling scan()
 * 
 * @remarks scan() must be called from the loop task, because that is the "NULL" entry. On ESP-IDF the 
 * stack high water mark is reported in bytes. Registration is not thread safe: do it from setup().
 */
class StackWatch
{
    public:
        /**
         * @brief Registers a task.
         * @param name - the name to report for the task. Must stay valid (use a literal).
         * @param handle - the task handle. NULL stands for the task that later calls scan(), i.e. the loop task.
         * @param stack_bytes - the stack size the task was created with, in bytes. 
         * @return true if the task was registered, false if the registry (12 entries) is full or the size is 0.
         */
        static bool add(const char* name, TaskHandle_t handle, uint32_t stack_bytes);

        /**
         * @brief Counts the tasks whose minimum free stack so far is at or below a percentage of their stack size.
         * @param pct - the threshold in percent of the configured stack size. Default 10 (used 90% or more).
         * @param first_name - receives the name of the first task over the threshold, or nullptr if there is none. Can be nullptr.
         * @return int - the number of tasks over the threshold.
         */
        static int scan(uint8_t pct = 10, const char** first_name = nullptr);
};

#endif
