#pragma once
#include "../../idf/freertos/task.h"

inline constexpr int pdPASS = 1;
inline constexpr TickType_t portTICK_PERIOD_MS = 1, portMAX_DELAY = UINT32_MAX;
BaseType_t xTaskCreate(void (*)(void *), const char *, unsigned, void *, unsigned, TaskHandle_t *);
BaseType_t xTaskNotify(TaskHandle_t, uint32_t, int);
BaseType_t xTaskNotifyWait(uint32_t, uint32_t, uint32_t *, TickType_t);
unsigned uxTaskGetStackHighWaterMark(TaskHandle_t);
