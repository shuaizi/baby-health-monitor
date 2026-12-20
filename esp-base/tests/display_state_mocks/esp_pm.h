#pragma once

#include <stdbool.h>
#include "esp_err.h"

typedef struct {
    int max_freq_mhz;
    int min_freq_mhz;
    bool light_sleep_enable;
} esp_pm_config_t;

typedef struct esp_pm_lock *esp_pm_lock_handle_t;
#define ESP_PM_NO_LIGHT_SLEEP 2
#define ESP_ERROR_CHECK(call) assert((call) == ESP_OK)

esp_err_t esp_pm_configure(const void *config);
esp_err_t esp_pm_lock_create(int type, int arg, const char *name, esp_pm_lock_handle_t *handle);
esp_err_t esp_pm_lock_acquire(esp_pm_lock_handle_t handle);
esp_err_t esp_pm_lock_release(esp_pm_lock_handle_t handle);
esp_err_t esp_pm_lock_delete(esp_pm_lock_handle_t handle);
