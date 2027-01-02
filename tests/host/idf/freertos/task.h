#pragma once
#include "FreeRTOS.h"
#include <cstdint>
void vTaskDelay(TickType_t);
using TaskHandle_t = void *;
using BaseType_t = int;
inline constexpr int pdFALSE = 0, pdTRUE = 1, eSetBits = 1;
TaskHandle_t xTaskGetCurrentTaskHandle();
BaseType_t xTaskNotifyFromISR(TaskHandle_t, uint32_t, int, BaseType_t *);
#define portYIELD_FROM_ISR() ((void)0)
#ifdef FLINT_USB_TEST_CLOCK
inline constexpr TickType_t portTICK_PERIOD_MS = 10, portMAX_DELAY = UINT32_MAX;
BaseType_t xTaskNotifyWait(uint32_t, uint32_t, uint32_t *, TickType_t);
#endif
