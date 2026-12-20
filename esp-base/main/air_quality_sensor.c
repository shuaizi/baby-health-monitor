#include "air_quality_sensor.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define AIR_QUALITY_FRAME_LENGTH 12
#define AIR_QUALITY_FRAME_HEADER 0x2c
#define AIR_QUALITY_UART_RX_BUFFER_SIZE 1024

static uart_port_t sensor_uart_port;
static bool driver_owned;
static bool initialized;
static uint8_t pending_frame[AIR_QUALITY_FRAME_LENGTH];
static size_t pending_length;

static uint16_t read_u16_be(const uint8_t *bytes)
{
    return ((uint16_t)bytes[0] << 8) | bytes[1];
}

static bool consume_byte(uint8_t byte, air_quality_sensor_reading_t *reading)
{
    if (pending_length == 0 && byte != AIR_QUALITY_FRAME_HEADER) {
        return false;
    }

    pending_frame[pending_length++] = byte;
    if (pending_length < AIR_QUALITY_FRAME_LENGTH) {
        return false;
    }

    uint8_t sum = 0;
    for (size_t i = 0; i < AIR_QUALITY_FRAME_LENGTH; ++i) {
        sum = (uint8_t)(sum + pending_frame[i]);
    }
    if (sum == 0) {
        const uint16_t temperature_raw = read_u16_be(&pending_frame[7]);
        reading->voc_ug_m3 = read_u16_be(&pending_frame[1]);
        reading->hcho_ug_m3 = read_u16_be(&pending_frame[3]);
        reading->eco2_ppm = read_u16_be(&pending_frame[5]);
        /* The supplied protocol uses one's complement, NOT signed int16.
         * For example 0xfff5 means -1.0 C, and 0xffff is negative zero.
         */
        reading->temperature_c = (temperature_raw & 0x8000)
            ? -((float)(0xffff - temperature_raw) / 10.0f)
            : (float)temperature_raw / 10.0f;
        reading->humidity_percent = (float)read_u16_be(&pending_frame[9]) / 10.0f;
        pending_length = 0;
        return true;
    }

    /* Reject only this header candidate: the start of a valid frame may be
     * inside the failed candidate. Skip non-header bytes, keeping the suffix
     * from the next 0x2c. Storage remains bounded to exactly one frame.
     */
    size_t next_header = 1;
    while (next_header < AIR_QUALITY_FRAME_LENGTH &&
           pending_frame[next_header] != AIR_QUALITY_FRAME_HEADER) {
        ++next_header;
    }
    pending_length = AIR_QUALITY_FRAME_LENGTH - next_header;
    memmove(pending_frame, pending_frame + next_header, pending_length);
    return false;
}

static esp_err_t failed_init(esp_err_t error)
{
    pending_length = 0;
    if (uart_driver_delete(sensor_uart_port) == ESP_OK) {
        driver_owned = false;
    }
    /* If deletion failed, retain ownership so a subsequent init can retry
     * cleanup. Never delete an unrelated driver's UART after install fails.
     */
    return error;
}

esp_err_t air_quality_sensor_init(const air_quality_sensor_config_t *config)
{
    if (config == NULL || (int)config->uart_port < 0 ||
        config->uart_port >= UART_NUM_MAX || config->baud_rate <= 0 ||
        !GPIO_IS_VALID_GPIO(config->rx_pin) ||
        (config->tx_pin != UART_PIN_NO_CHANGE &&
         !GPIO_IS_VALID_OUTPUT_GPIO(config->tx_pin)) ||
        config->rx_pin == config->tx_pin) {
        return ESP_ERR_INVALID_ARG;
    }
    if (initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (driver_owned) {
        esp_err_t cleanup_result = uart_driver_delete(sensor_uart_port);
        if (cleanup_result != ESP_OK) {
            return cleanup_result;
        }
        driver_owned = false;
    }

    const uart_config_t uart_config = {
        .baud_rate = config->baud_rate,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        /* A passive RX stream must keep its baud rate across CPU/APB changes. */
#if SOC_UART_SUPPORT_XTAL_CLK
        .source_clk = UART_SCLK_XTAL,
#elif SOC_UART_SUPPORT_REF_TICK
        .source_clk = UART_SCLK_REF_TICK,
#else
        .source_clk = UART_SCLK_DEFAULT,
#endif
    };
    esp_err_t result = uart_driver_install(config->uart_port,
                                         AIR_QUALITY_UART_RX_BUFFER_SIZE,
                                         0, 0, NULL, 0);
    if (result != ESP_OK) {
        return result;
    }
    sensor_uart_port = config->uart_port;
    driver_owned = true;
    pending_length = 0;

    result = uart_param_config(sensor_uart_port, &uart_config);
    if (result != ESP_OK) {
        return failed_init(result);
    }
    result = uart_set_pin(sensor_uart_port, config->tx_pin, config->rx_pin,
                          UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (result != ESP_OK) {
        return failed_init(result);
    }
    initialized = true;
    return ESP_OK;
}

esp_err_t air_quality_sensor_read(air_quality_sensor_reading_t *reading,
                                uint32_t timeout_ms)
{
    if (reading == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (timeout_ms == 0) {
        return ESP_ERR_TIMEOUT;
    }

    /* Convert with wide arithmetic and round up: sub-tick requests must not
     * silently become a zero wait. Unsigned elapsed subtraction handles the
     * tick counter wrapping during the read. Avoid portMAX_DELAY (infinite).
     */
    uint64_t ticks = ((uint64_t)timeout_ms * configTICK_RATE_HZ + 999) / 1000;
    if (ticks >= portMAX_DELAY) {
        ticks = portMAX_DELAY - 1;
    }
    const TickType_t timeout_ticks = (TickType_t)ticks;
    const TickType_t started = xTaskGetTickCount();

    for (;;) {
        const TickType_t elapsed = (TickType_t)(xTaskGetTickCount() - started);
        if (elapsed >= timeout_ticks) {
            return ESP_ERR_TIMEOUT;
        }

        uint8_t byte;
        const int count = uart_read_bytes(sensor_uart_port, &byte, 1,
                                         timeout_ticks - elapsed);
        if (count < 0 || count > 1) {
            pending_length = 0;
            return ESP_FAIL;
        }
        if (count == 0) {
            return ESP_ERR_TIMEOUT;
        }
        if (consume_byte(byte, reading)) {
            return ESP_OK;
        }
    }
}
