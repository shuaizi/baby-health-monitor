#pragma once
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#define pdPASS 1
int xTaskCreate(void (*task)(void *), const char *name, uint32_t stack_size, void *argument, unsigned priority, void *handle);
void vTaskDelay(TickType_t ticks);
void vTaskDelete(void *handle);
