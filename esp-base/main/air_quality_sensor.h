#pragma once

#include <stdint.h>

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_err.h"

typedef struct {
    uart_port_t uart_port;
    gpio_num_t rx_pin;
    gpio_num_t tx_pin;
    int baud_rate;
} air_quality_sensor_config_t;

typedef struct {
    uint16_t voc_ug_m3;
    uint16_t hcho_ug_m3;
    uint16_t eco2_ppm;
    float temperature_c;
    float humidity_percent;
} air_quality_sensor_reading_t;

/* Single-instance, passive 12-byte five-in-one UART sensor. The caller must
 * serialize init/read calls; the driver is not thread-safe. No commands are
 * transmitted, even if tx_pin is configured. UART_PIN_NO_CHANGE is allowed
 * for tx_pin. A successful instance cannot be initialized a second time.
 */
esp_err_t air_quality_sensor_init(const air_quality_sensor_config_t *config);

/* Return one checksum-valid report, preserving partial frames across timeouts.
 * The output is unchanged on failure. Zero timeout returns ESP_ERR_TIMEOUT
 * without consuming data; positive timeouts round up to an RTOS tick and are
 * capped below one full tick-counter period. A UART error discards a partial
 * frame and returns ESP_FAIL, but does not flush the UART receive queue.
 */
esp_err_t air_quality_sensor_read(air_quality_sensor_reading_t *reading,
                                uint32_t timeout_ms);
