#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "air_quality_sensor.h"

static const air_quality_sensor_config_t default_config = {
    .uart_port = UART_NUM_1,
    .rx_pin = 18,
    .tx_pin = 17,
    .baud_rate = 9600,
};
static const uint8_t real_frame[] = {
    0x2c, 0x00, 0x06, 0x00, 0x00, 0x01, 0x6a, 0x01, 0x32, 0x01, 0x0f, 0x20,
};

static uint8_t input[65536];
static size_t input_length;
static size_t input_position;
static size_t fail_read_at = SIZE_MAX;
static TickType_t now;
static TickType_t per_byte_ticks;
static TickType_t last_wait;
static int install_calls;
static int delete_calls;
static int param_calls;
static int pin_calls;
static int read_calls;
static uart_port_t installed_port;
static uart_port_t deleted_port;
static uart_config_t saved_uart_config;
static int saved_tx;
static int saved_rx;
static esp_err_t install_result = ESP_OK;
static esp_err_t delete_result = ESP_OK;
static esp_err_t param_result = ESP_OK;
static esp_err_t pin_result = ESP_OK;

TickType_t xTaskGetTickCount(void)
{
    return now;
}

esp_err_t uart_driver_install(uart_port_t port, int rx_buffer_size,
                             int tx_buffer_size, int queue_size,
                             void *queue, int flags)
{
    ++install_calls;
    installed_port = port;
    assert(rx_buffer_size == 1024);
    assert(tx_buffer_size == 0);
    assert(queue_size == 0 && queue == NULL && flags == 0);
    return install_result;
}

esp_err_t uart_driver_delete(uart_port_t port)
{
    ++delete_calls;
    deleted_port = port;
    return delete_result;
}

esp_err_t uart_param_config(uart_port_t port, const uart_config_t *config)
{
    ++param_calls;
    assert(port == installed_port);
    saved_uart_config = *config;
    return param_result;
}

esp_err_t uart_set_pin(uart_port_t port, int tx_pin, int rx_pin,
                       int rts_pin, int cts_pin)
{
    ++pin_calls;
    assert(port == installed_port);
    assert(rts_pin == UART_PIN_NO_CHANGE && cts_pin == UART_PIN_NO_CHANGE);
    saved_tx = tx_pin;
    saved_rx = rx_pin;
    return pin_result;
}

int uart_read_bytes(uart_port_t port, void *buffer, uint32_t length,
                    TickType_t ticks_to_wait)
{
    ++read_calls;
    assert(port == installed_port && length == 1);
    assert(ticks_to_wait > 0 && ticks_to_wait < portMAX_DELAY);
    last_wait = ticks_to_wait;
    if (input_position == fail_read_at) {
        fail_read_at = SIZE_MAX;
        return -1;
    }
    if (input_position >= input_length || per_byte_ticks > ticks_to_wait) {
        now += ticks_to_wait;
        return 0;
    }
    now += per_byte_ticks;
    *(uint8_t *)buffer = input[input_position++];
    return 1;
}

int uart_write_bytes(uart_port_t port, const void *buffer, size_t length)
{
    (void)port;
    (void)buffer;
    (void)length;
    assert(!"The five-in-one driver must never send commands");
    return -1;
}

esp_err_t uart_flush_input(uart_port_t port)
{
    (void)port;
    assert(!"The five-in-one driver must not flush received data");
    return ESP_FAIL;
}

static void feed(const uint8_t *data, size_t length)
{
    assert(input_length + length <= sizeof(input));
    memcpy(input + input_length, data, length);
    input_length += length;
}

static void init(void)
{
    assert(air_quality_sensor_init(&default_config) == ESP_OK);
}

static void make_frame(uint8_t *frame, uint16_t voc, uint16_t hcho,
                       uint16_t eco2, uint16_t temperature, uint16_t humidity)
{
    const uint16_t values[] = {voc, hcho, eco2, temperature, humidity};
    frame[0] = 0x2c;
    uint8_t sum = frame[0];
    for (size_t i = 0; i < 5; ++i) {
        frame[1 + i * 2] = (uint8_t)(values[i] >> 8);
        frame[2 + i * 2] = (uint8_t)values[i];
        sum = (uint8_t)(sum + frame[1 + i * 2] + frame[2 + i * 2]);
    }
    frame[11] = (uint8_t)(0 - sum);
}

static void assert_near(float actual, float expected)
{
    assert(fabsf(actual - expected) < 0.001f);
}

static void assert_real_reading(const air_quality_sensor_reading_t *reading)
{
    assert(reading->voc_ug_m3 == 6);
    assert(reading->hcho_ug_m3 == 0);
    assert(reading->eco2_ppm == 362);
    assert_near(reading->temperature_c, 30.6f);
    assert_near(reading->humidity_percent, 27.1f);
}

static void invalid_arguments(void)
{
    assert(air_quality_sensor_init(NULL) == ESP_ERR_INVALID_ARG);
    air_quality_sensor_config_t config = default_config;
    const int invalid_ports[] = {-1, UART_NUM_MAX};
    for (size_t i = 0; i < 2; ++i) {
        config.uart_port = invalid_ports[i];
        assert(air_quality_sensor_init(&config) == ESP_ERR_INVALID_ARG);
    }
    config = default_config;
    config.baud_rate = 0;
    assert(air_quality_sensor_init(&config) == ESP_ERR_INVALID_ARG);
    config.baud_rate = -1;
    assert(air_quality_sensor_init(&config) == ESP_ERR_INVALID_ARG);
    config = default_config;
    config.rx_pin = -1;
    assert(air_quality_sensor_init(&config) == ESP_ERR_INVALID_ARG);
    config.rx_pin = 49;
    assert(air_quality_sensor_init(&config) == ESP_ERR_INVALID_ARG);
    config = default_config;
    config.tx_pin = 49;
    assert(air_quality_sensor_init(&config) == ESP_ERR_INVALID_ARG);
    config.tx_pin = 46;
    assert(air_quality_sensor_init(&config) == ESP_ERR_INVALID_ARG);
    config.tx_pin = -2;
    assert(air_quality_sensor_init(&config) == ESP_ERR_INVALID_ARG);
    config.tx_pin = config.rx_pin;
    assert(air_quality_sensor_init(&config) == ESP_ERR_INVALID_ARG);
    assert(install_calls == 0 && delete_calls == 0);
    /* Input-only GPIO is valid for RX. */
    config = default_config;
    config.rx_pin = 46;
    config.tx_pin = UART_PIN_NO_CHANGE;
    assert(air_quality_sensor_init(&config) == ESP_OK);
}

static void uninitialized_read(void)
{
    air_quality_sensor_reading_t reading;
    assert(air_quality_sensor_read(NULL, 100) == ESP_ERR_INVALID_ARG);
    assert(air_quality_sensor_read(&reading, 100) == ESP_ERR_INVALID_STATE);
    assert(read_calls == 0);
}

static void passive_init(void)
{
    init();
    assert(install_calls == 1 && param_calls == 1 && pin_calls == 1);
    assert(delete_calls == 0);
    assert(saved_uart_config.baud_rate == 9600);
    assert(saved_uart_config.data_bits == UART_DATA_8_BITS);
    assert(saved_uart_config.parity == UART_PARITY_DISABLE);
    assert(saved_uart_config.stop_bits == UART_STOP_BITS_1);
    assert(saved_uart_config.flow_ctrl == UART_HW_FLOWCTRL_DISABLE);
    assert(saved_uart_config.source_clk == UART_SCLK_DEFAULT);
    assert(saved_tx == 17 && saved_rx == 18);
    assert(air_quality_sensor_read(NULL, 100) == ESP_ERR_INVALID_ARG);
    assert(read_calls == 0);
}

static void rx_only(void)
{
    air_quality_sensor_config_t config = default_config;
    config.tx_pin = UART_PIN_NO_CHANGE;
    assert(air_quality_sensor_init(&config) == ESP_OK);
    assert(saved_tx == UART_PIN_NO_CHANGE);
}

static void already_initialized(void)
{
    init();
    assert(air_quality_sensor_init(&default_config) == ESP_ERR_INVALID_STATE);
    assert(install_calls == 1 && delete_calls == 0);
}

static void install_failure(void)
{
    install_result = ESP_ERR_INVALID_STATE;
    assert(air_quality_sensor_init(&default_config) == ESP_ERR_INVALID_STATE);
    assert(delete_calls == 0 && param_calls == 0 && pin_calls == 0);
    install_result = ESP_OK;
    init();
    assert(install_calls == 2 && delete_calls == 0);
}

static void param_failure(void)
{
    param_result = ESP_ERR_INVALID_ARG;
    assert(air_quality_sensor_init(&default_config) == ESP_ERR_INVALID_ARG);
    assert(delete_calls == 1 && pin_calls == 0);
    air_quality_sensor_reading_t reading;
    assert(air_quality_sensor_read(&reading, 100) == ESP_ERR_INVALID_STATE);
    param_result = ESP_OK;
    init();
    assert(install_calls == 2 && delete_calls == 1);
}

static void pin_failure(void)
{
    pin_result = ESP_FAIL;
    assert(air_quality_sensor_init(&default_config) == ESP_FAIL);
    assert(delete_calls == 1 && deleted_port == default_config.uart_port);
    air_quality_sensor_reading_t reading;
    assert(air_quality_sensor_read(&reading, 100) == ESP_ERR_INVALID_STATE);
    pin_result = ESP_OK;
    init();
    assert(install_calls == 2 && delete_calls == 1);
}

static void cleanup_retry(void)
{
    param_result = ESP_ERR_INVALID_ARG;
    delete_result = ESP_FAIL;
    assert(air_quality_sensor_init(&default_config) == ESP_ERR_INVALID_ARG);
    assert(delete_calls == 1);
    param_result = ESP_OK;
    air_quality_sensor_config_t config = default_config;
    config.uart_port = UART_NUM_0;
    assert(air_quality_sensor_init(&config) == ESP_FAIL);
    assert(install_calls == 1 && delete_calls == 2);
    assert(deleted_port == UART_NUM_1);
    delete_result = ESP_OK;
    assert(air_quality_sensor_init(&config) == ESP_OK);
    assert(install_calls == 2 && delete_calls == 3);
    assert(deleted_port == UART_NUM_1 && installed_port == UART_NUM_0);
}

static void actual_frame(void)
{
    init();
    feed(real_frame, sizeof(real_frame));
    air_quality_sensor_reading_t reading;
    assert(air_quality_sensor_read(&reading, 100) == ESP_OK);
    assert_real_reading(&reading);
    assert(input_position == 12);
}

static void big_endian_and_scaling(void)
{
    init();
    uint8_t frame[12];
    make_frame(frame, 0x1234, 0x4567, 0x89ab, 0x013d, 0x028f);
    feed(frame, sizeof(frame));
    air_quality_sensor_reading_t reading;
    assert(air_quality_sensor_read(&reading, 100) == ESP_OK);
    assert(reading.voc_ug_m3 == 0x1234 && reading.hcho_ug_m3 == 0x4567);
    assert(reading.eco2_ppm == 0x89ab);
    assert_near(reading.temperature_c, 31.7f);
    assert_near(reading.humidity_percent, 65.5f);
}

static void negative_temperature(void)
{
    init();
    uint8_t frame[12];
    const uint16_t temperatures[] = {0xfff5, 0xffff, 0x8000, 0x7fff, 0x0000};
    const float expected[] = {-1.0f, -0.0f, -3276.7f, 3276.7f, 0.0f};
    air_quality_sensor_reading_t reading;
    for (size_t i = 0; i < 5; ++i) {
        make_frame(frame, 0, 0, 0, temperatures[i], 0);
        feed(frame, sizeof(frame));
        assert(air_quality_sensor_read(&reading, 100) == ESP_OK);
        assert_near(reading.temperature_c, expected[i]);
        assert(!!signbit(reading.temperature_c) == !!signbit(expected[i]));
    }
}

static void all_temperature_words(void)
{
    init();
    uint8_t frame[12];
    air_quality_sensor_reading_t reading;
    for (uint32_t raw = 0; raw <= UINT16_MAX; ++raw) {
        input_length = 0;
        input_position = 0;
        make_frame(frame, 0, 0, 0, (uint16_t)raw, 0);
        feed(frame, sizeof(frame));
        assert(air_quality_sensor_read(&reading, 100) == ESP_OK);
        const float expected = raw & 0x8000
            ? -(float)(UINT16_MAX - raw) / 10.0f : (float)raw / 10.0f;
        assert_near(reading.temperature_c, expected);
        assert(!!signbit(reading.temperature_c) == !!signbit(expected));
    }
}

static void checksum_and_noise(void)
{
    init();
    const uint8_t noise[] = {0x00, 0xff, 0x11, 0xe4};
    uint8_t bad[12];
    memcpy(bad, real_frame, sizeof(bad));
    bad[11] ^= 1;
    feed(noise, sizeof(noise));
    feed(bad, sizeof(bad));
    feed(real_frame, sizeof(real_frame));
    air_quality_sensor_reading_t reading;
    assert(air_quality_sensor_read(&reading, 100) == ESP_OK);
    assert_real_reading(&reading);
}

static void overlapping_header_resync(void)
{
    init();
    /* This invalid candidate contains the next real frame's header. */
    const uint8_t prefix[] = {0x2c, 0x99, 0x2c, 0x55};
    feed(prefix, sizeof(prefix));
    feed(real_frame, sizeof(real_frame));
    air_quality_sensor_reading_t reading;
    assert(air_quality_sensor_read(&reading, 100) == ESP_OK);
    assert_real_reading(&reading);
    assert(input_position == sizeof(prefix) + sizeof(real_frame));
}

static void split_across_timeouts(void)
{
    init();
    /* Every split point must survive a timeout before the remaining bytes. */
    for (size_t split = 1; split < sizeof(real_frame); ++split) {
        air_quality_sensor_reading_t reading;
        memset(&reading, 0x55, sizeof(reading));
        air_quality_sensor_reading_t untouched = reading;
        feed(real_frame, split);
        assert(air_quality_sensor_read(&reading, 100) == ESP_ERR_TIMEOUT);
        assert(memcmp(&reading, &untouched, sizeof(reading)) == 0);
        feed(real_frame + split, sizeof(real_frame) - split);
        assert(air_quality_sensor_read(&reading, 100) == ESP_OK);
        assert_real_reading(&reading);
    }
}

static void bytewise_fragmentation(void)
{
    init();
    air_quality_sensor_reading_t reading;
    for (size_t i = 0; i < sizeof(real_frame); ++i) {
        feed(real_frame + i, 1);
        assert(air_quality_sensor_read(&reading, 100) ==
               (i == sizeof(real_frame) - 1 ? ESP_OK : ESP_ERR_TIMEOUT));
    }
    assert_real_reading(&reading);
}

static void consecutive_frames(void)
{
    init();
    uint8_t frame[12];
    feed(real_frame, sizeof(real_frame));
    make_frame(frame, 65535, 300, 1000, 270, 500);
    feed(frame, sizeof(frame));
    air_quality_sensor_reading_t reading;
    assert(air_quality_sensor_read(&reading, 100) == ESP_OK);
    assert_real_reading(&reading);
    assert(input_position == 12);
    assert(air_quality_sensor_read(&reading, 100) == ESP_OK);
    assert(reading.voc_ug_m3 == 65535 && reading.hcho_ug_m3 == 300);
    assert(reading.eco2_ppm == 1000);
    assert_near(reading.temperature_c, 27.0f);
    assert_near(reading.humidity_percent, 50.0f);
    assert(input_position == 24);
}

static void zero_and_subtick_timeout(void)
{
    init();
    feed(real_frame, sizeof(real_frame));
    air_quality_sensor_reading_t reading;
    assert(air_quality_sensor_read(&reading, 0) == ESP_ERR_TIMEOUT);
    assert(read_calls == 0 && input_position == 0);
    assert(air_quality_sensor_read(&reading, 1) == ESP_OK);
    assert(last_wait == (configTICK_RATE_HZ + 999) / 1000);
    assert_real_reading(&reading);
}

static void bounded_timeout(void)
{
    init();
    per_byte_ticks = 1;
    feed(real_frame, sizeof(real_frame));
    air_quality_sensor_reading_t reading;
    const TickType_t before = now;
    assert(air_quality_sensor_read(&reading, 50) == ESP_ERR_TIMEOUT);
    const TickType_t expected = (50 * configTICK_RATE_HZ + 999) / 1000;
    assert(now - before == expected);
    assert(input_position == expected);
    assert(air_quality_sensor_read(&reading, 1000) == ESP_OK);
    assert_real_reading(&reading);
}

static void tick_wraparound(void)
{
    init();
    now = UINT32_MAX - 2;
    per_byte_ticks = 1;
    feed(real_frame, sizeof(real_frame));
    air_quality_sensor_reading_t reading;
    assert(air_quality_sensor_read(&reading, 1000) == ESP_OK);
    assert_real_reading(&reading);
    assert(now == 9);
    now = UINT32_MAX - 2;
    assert(air_quality_sensor_read(&reading, 100) == ESP_ERR_TIMEOUT);
    assert(now == (TickType_t)(UINT32_MAX - 2 + configTICK_RATE_HZ / 10));
}

static void maximum_timeout(void)
{
    init();
    air_quality_sensor_reading_t reading;
    assert(air_quality_sensor_read(&reading, UINT32_MAX) == ESP_ERR_TIMEOUT);
    uint64_t expected = ((uint64_t)UINT32_MAX * configTICK_RATE_HZ + 999) / 1000;
    if (expected >= UINT32_MAX) {
        expected = UINT32_MAX - 1;
    }
    assert(last_wait == expected && now == expected);
}

static void uart_error_clears_partial(void)
{
    init();
    feed(real_frame, 5);
    fail_read_at = 5;
    air_quality_sensor_reading_t reading;
    memset(&reading, 0x55, sizeof(reading));
    air_quality_sensor_reading_t untouched = reading;
    assert(air_quality_sensor_read(&reading, 100) == ESP_FAIL);
    assert(memcmp(&reading, &untouched, sizeof(reading)) == 0);
    feed(real_frame, sizeof(real_frame));
    assert(air_quality_sensor_read(&reading, 100) == ESP_OK);
    assert_real_reading(&reading);
}

static void long_noise_stream(void)
{
    init();
    uint8_t noise[32768];
    memset(noise, 0x2c, sizeof(noise));
    feed(noise, sizeof(noise));
    feed(real_frame, sizeof(real_frame));
    air_quality_sensor_reading_t reading;
    assert(air_quality_sensor_read(&reading, 100) == ESP_OK);
    assert_real_reading(&reading);
    assert(input_position == sizeof(noise) + sizeof(real_frame));
}

static void payload_header_byte(void)
{
    init();
    uint8_t frame[12];
    make_frame(frame, 0x2c2c, 0x2c2c, 0x2c2c, 0x012c, 0x022c);
    feed(frame, sizeof(frame));
    air_quality_sensor_reading_t reading;
    assert(air_quality_sensor_read(&reading, 100) == ESP_OK);
    assert(reading.voc_ug_m3 == 0x2c2c && reading.hcho_ug_m3 == 0x2c2c);
    assert(reading.eco2_ppm == 0x2c2c);
    assert_near(reading.temperature_c, 30.0f);
    assert_near(reading.humidity_percent, 55.6f);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    const struct { const char *name; void (*run)(void); } cases[] = {
        {"invalid_arguments", invalid_arguments},
        {"uninitialized_read", uninitialized_read},
        {"passive_init", passive_init},
        {"rx_only", rx_only},
        {"already_initialized", already_initialized},
        {"install_failure", install_failure},
        {"param_failure", param_failure},
        {"pin_failure", pin_failure},
        {"cleanup_retry", cleanup_retry},
        {"actual_frame", actual_frame},
        {"big_endian_and_scaling", big_endian_and_scaling},
        {"negative_temperature", negative_temperature},
        {"all_temperature_words", all_temperature_words},
        {"checksum_and_noise", checksum_and_noise},
        {"overlapping_header_resync", overlapping_header_resync},
        {"split_across_timeouts", split_across_timeouts},
        {"bytewise_fragmentation", bytewise_fragmentation},
        {"consecutive_frames", consecutive_frames},
        {"zero_and_subtick_timeout", zero_and_subtick_timeout},
        {"bounded_timeout", bounded_timeout},
        {"tick_wraparound", tick_wraparound},
        {"maximum_timeout", maximum_timeout},
        {"uart_error_clears_partial", uart_error_clears_partial},
        {"long_noise_stream", long_noise_stream},
        {"payload_header_byte", payload_header_byte},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        if (strcmp(argv[1], cases[i].name) == 0) {
            cases[i].run();
            printf("PASS %s\n", argv[1]);
            return 0;
        }
    }
    fprintf(stderr, "Unknown test: %s\n", argv[1]);
    return 1;
}
