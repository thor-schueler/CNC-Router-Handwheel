// Copyright (c) Thor Schueler. All rights reserved.
// SPDX-License-Identifier: MIT

#include "stack_watch.h"

namespace
{
    /**
     * @brief One registered task.
     */
    struct Entry 
    { 
        const char* name;       // the name to report
        TaskHandle_t handle;    // the task, NULL for the calling (loop) task
        uint32_t size;          // the configured stack size in bytes
    };

    const int kMax = 12;        // the most tasks that can be registered
    Entry entries[kMax];        // the registered tasks
    int count = 0;              // the number of registered tasks
}

/**
 * @brief Registers a task.
 * @param name - the name to report for the task. Must stay valid (use a literal).
 * @param handle - the task handle. NULL stands for the task that later calls scan(), i.e. the loop task.
 * @param stack_bytes - the stack size the task was created with, in bytes. 
 * @return true if the task was registered, false if the registry (12 entries) is full or the size is 0.
 */
bool StackWatch::add(const char* name, TaskHandle_t handle, uint32_t stack_bytes)
{
    if(count >= kMax || stack_bytes == 0) return false;
    entries[count++] = { name, handle, stack_bytes };
    return true;
}

/**
 * @brief Counts the tasks whose minimum free stack so far is at or below a percentage of their stack size.
 * @param pct - the threshold in percent of the configured stack size. Default 10 (used 90% or more).
 * @param first_name - receives the name of the first task over the threshold, or nullptr if there is none. Can be nullptr.
 * @return int - the number of tasks over the threshold.
 */
int StackWatch::scan(uint8_t pct, const char** first_name)
{
    int low = 0;
    if(first_name) *first_name = nullptr;
    for(int i = 0; i < count; i++)
    {
        uint32_t free_bytes = (uint32_t)uxTaskGetStackHighWaterMark(entries[i].handle);
        if(free_bytes * 100u <= entries[i].size * (uint32_t)pct)
        {
            if(low == 0 && first_name) *first_name = entries[i].name;
            low++;
        }
    }
    return low;
}
