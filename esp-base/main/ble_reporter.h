#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "air_quality_sensor.h"
#include "tvoc301.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize NVS, NimBLE peripheral stack, GATT measurement service,
 *        and start connectable advertising.
 *
 * @return ESP_OK on success, or an ESP-IDF error code if BLE cannot start.
 */
esp_err_t ble_reporter_start(void);

/**
 * @brief Update the five-in-one sensor reading exposed over BLE Read/Notify.
 *
 * Thread-safe. Updates the GATT Read snapshot immediately and sends a GATT
 * Notification when a central is subscribed and the configured notify interval
 * (or online/offline state transition) triggers.
 */
void ble_reporter_update_air_quality(const air_quality_sensor_reading_t *reading,
                                     bool is_online);

/**
 * @brief Update the legacy TVOC301 reading exposed over BLE Read/Notify.
 */
void ble_reporter_update_tvoc301(const tvoc301_reading_t *reading, bool is_online);

#ifdef __cplusplus
}
#endif
