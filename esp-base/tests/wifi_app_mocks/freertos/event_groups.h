#pragma once
#include "../test_sdk.h"

typedef uint32_t EventBits_t;
typedef EventBits_t *EventGroupHandle_t;
#define pdFALSE 0
#define pdTRUE 1
#define portMAX_DELAY UINT32_MAX
EventGroupHandle_t xEventGroupCreate(void);
EventBits_t xEventGroupClearBits(EventGroupHandle_t group, EventBits_t bits);
EventBits_t xEventGroupSetBits(EventGroupHandle_t group, EventBits_t bits);
EventBits_t xEventGroupWaitBits(EventGroupHandle_t group, EventBits_t bits,
    int clear_on_exit, int wait_for_all, uint32_t timeout);
