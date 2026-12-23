#pragma once
#include <atomic>
#include "policy.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>

namespace runtime {
enum Task { Main, Controller, Network, Http, Mqtt, Publisher, Sensor, Buzzer, Log, Release, Events, Count };
inline std::atomic<uint32_t> margins[Count]{}, cpu[Count]{};
inline std::atomic<uint32_t> maxPollGap{}, droppedLogs{}, busResets{};

// Only permanent workers register a handle. SDK-owned and temporary tasks
// sample themselves so no saved handle can outlive a worker.
inline std::atomic<TaskHandle_t> workers[Count]{};
inline policy::CpuSample sampled[Count]{};

// Only the publisher calls this, while the SDK worker is stopped.
inline void resetMqttSample() {
    sampled[Mqtt] = {};
    cpu[Mqtt] = 0;
}

inline void measureTask(Task task, TaskHandle_t handle, int64_t now) {
    TaskStatus_t status{};
    vTaskGetInfo(handle, &status, pdFALSE, eRunning);
    cpu[task] = sampled[task].measure(status.ulRunTimeCounter, now);
    const auto bytes = uxTaskGetStackHighWaterMark(handle);
    if (!margins[task] || bytes < margins[task]) margins[task] = bytes;
}

inline void sample(Task task, TaskHandle_t handle = nullptr) {
    if (task == Release || task == Mqtt) {
        const auto now = esp_timer_get_time();
        if (!sampled[task].at || now - sampled[task].at >= 1000000)
            measureTask(task, nullptr, now);
    } else if (!workers[task]) {
        workers[task] = handle ? handle : xTaskGetCurrentTaskHandle();
    }
}

inline void measure(int64_t now) {
    for (int i = 0; i < Count; ++i) {
        if (auto handle = workers[i].load()) measureTask(Task(i), handle, now);
    }
}

inline void describe(JsonObject out) {
    const auto free = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    const auto largest = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
    out["freeBytes"] = free;
    out["minimumFreeBytes"] = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
    out["largestBlockBytes"] = largest;
    // Includes separate heap regions. Track the trend across comparable loads.
    if (free >= largest && free) out["fragmentationPct"] = 100 - 100 * largest / free;
    out["uptimeSeconds"] = esp_timer_get_time() / 1000000;
    out["maxPollGapUs"] = maxPollGap.load();
    out["controllerCpuPermille"] = cpu[Controller].load();
    out["droppedLogs"] = droppedLogs.load();
    out["busResets"] = busResets.load();
    constexpr const char *names[Count] = {"main","controller","network","http","mqtt","publisher",
                                          "sensor","buzzer","log","release","events"};
    for (int i = 0; i < Count; ++i) {
        if (auto margin = margins[i].load()) {
            out["stackFreeMinBytes"][names[i]] = margin;
            if (i != Release) out["cpuPermille"][names[i]] = cpu[i].load();
        }
    }
}
} // namespace runtime
