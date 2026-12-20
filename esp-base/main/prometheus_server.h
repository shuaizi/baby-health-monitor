#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "air_quality_sensor.h"
#include "tvoc301.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize and start the HTTP server serving Prometheus metrics on /metrics.
 *
 * @return esp_err_t ESP_OK on success
 */
esp_err_t prometheus_server_start(void);

/* Initialize the sensor store independently of the HTTP listener, at startup. */
esp_err_t prometheus_metrics_init(void);

typedef struct {
    const char *name;
    const char *help;
    const char *target;
    bool is_counter;
    bool fixed_milli;
    double value;
    uint64_t counter; /* Preserve uint64 precision in the text exporter. */
} prometheus_sample_t;

typedef esp_err_t (*prometheus_sample_visitor_t)(const prometheus_sample_t *, void *);

/* Shared pull/push snapshot. Wi-Fi and probe metrics are only collected when
 * the network monitor is enabled. Callbacks run after locks are released. Sample
 * pointers are valid only during each callback. No sensor lock is held during
 * HTTP chunk output or binary encoding. */
esp_err_t prometheus_metrics_visit(prometheus_sample_visitor_t visitor, void *context);

/**
 * @brief Update the internal sensor reading state (thread-safe).
 *
 * @param reading Pointer to latest tvoc301_reading_t
 * @param is_online True if sensor read was successful, false if read error/timeout
 */
void prometheus_server_update_reading(const tvoc301_reading_t *reading, bool is_online);

/* Select the five-in-one sensor snapshot. A fresh non-NULL reading and online
 * status are both required; otherwise its measurements are exported as NaN.
 * The default mode before any update is the five-in-one sensor. */
void prometheus_server_update_air_quality_reading(const air_quality_sensor_reading_t *reading,
                                                bool is_online);

#ifdef __cplusplus
}
#endif
