#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"

typedef int uart_port_t;
#define UART_NUM_0 0
#define UART_NUM_1 1
#define UART_NUM_MAX 3
#define UART_PIN_NO_CHANGE -1
#define UART_DATA_8_BITS 8
#define UART_PARITY_DISABLE 0
#define UART_STOP_BITS_1 1
#define UART_HW_FLOWCTRL_DISABLE 0
#define UART_SCLK_DEFAULT 1
#define SOC_UART_SUPPORT_XTAL_CLK 1
#define UART_SCLK_XTAL 2

typedef struct {
    int baud_rate;
    int data_bits;
    int parity;
    int stop_bits;
    int flow_ctrl;
    int source_clk;
} uart_config_t;

esp_err_t uart_driver_install(uart_port_t port, int rx_buffer_size,
                             int tx_buffer_size, int queue_size,
                             void *queue, int flags);
esp_err_t uart_driver_delete(uart_port_t port);
esp_err_t uart_param_config(uart_port_t port, const uart_config_t *config);
esp_err_t uart_set_pin(uart_port_t port, int tx_pin, int rx_pin,
                       int rts_pin, int cts_pin);
int uart_read_bytes(uart_port_t port, void *buffer, uint32_t length,
                    TickType_t ticks_to_wait);
int uart_write_bytes(uart_port_t port, const void *buffer, size_t length);
esp_err_t uart_flush_input(uart_port_t port);
