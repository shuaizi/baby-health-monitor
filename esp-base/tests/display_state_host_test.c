/* Exercise real static helpers without starting app_main, hardware, or networking. */
#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "../main/hello_world_main.c"

struct ssd1306_device {
    int placeholder;
};

static struct ssd1306_device mock_device;
static esp_err_t init_result = ESP_OK;
static esp_err_t show_result = ESP_OK;
static esp_err_t deinit_result = ESP_OK;
#if CONFIG_BABY_HEALTH_TRANSPORT_BLE
static esp_err_t ble_result = ESP_OK;
static unsigned ble_calls;
#else
static esp_err_t wifi_result = ESP_OK;
static esp_err_t http_result = ESP_OK;
static esp_err_t monitor_result = ESP_OK;
static unsigned wifi_calls;
static unsigned http_calls;
static unsigned monitor_calls;
static unsigned push_calls;
#endif
static unsigned sensor_init_calls;
static unsigned sensor_read_calls;
static unsigned sensor_update_calls;
static esp_err_t sensor_result = ESP_OK;
static esp_err_t pm_result = ESP_OK;
static esp_err_t lock_result = ESP_OK;
static struct esp_pm_lock { bool held; } rx_lock;
static bool pm_configured;
static bool light_sleep;
static bool lock_deleted;
static bool sensor_online;
static const sensor_reading_t *last_sensor_update;

typedef struct {
    unsigned init;
    unsigned clear;
    unsigned draw;
    unsigned show;
    unsigned deinit;
} display_calls_t;

static display_calls_t calls;
static char lines[32][32];
#if CONFIG_BABY_HEALTH_SENSOR_TVOC301
static const sensor_reading_t sample = { .tvoc = 1234, .ch2o = 5678, .co2 = 42001 };
typedef tvoc301_config_t sensor_config_t;
#define selected_init tvoc301_init
#define selected_read tvoc301_read
#if CONFIG_BABY_HEALTH_TRANSPORT_BLE
#define selected_update ble_reporter_update_tvoc301
#else
#define selected_update prometheus_server_update_reading
#endif
#else
static const sensor_reading_t sample = {
    .voc_ug_m3 = 6, .hcho_ug_m3 = 0, .eco2_ppm = 362,
    .temperature_c = 27.1f, .humidity_percent = 30.0f,
};
typedef air_quality_sensor_config_t sensor_config_t;
#define selected_init air_quality_sensor_init
#define selected_read air_quality_sensor_read
#if CONFIG_BABY_HEALTH_TRANSPORT_BLE
#define selected_update ble_reporter_update_air_quality
#else
#define selected_update prometheus_server_update_air_quality_reading
#endif
#endif

esp_err_t ssd1306_init(ssd1306_device_t **device, const ssd1306_config_t *config)
{
    ++calls.init;
    assert(*device == NULL);
    assert(config->sda_pin == GPIO_NUM_8);
    assert(config->scl_pin == GPIO_NUM_9);
    assert(config->i2c_address == 0x3c);
    assert(config->i2c_clock_hz == 400000);
    *device = init_result == ESP_OK ? &mock_device : NULL;
    return init_result;
}

esp_err_t ssd1306_deinit(ssd1306_device_t *device)
{
    assert(device == &mock_device);
    ++calls.deinit;
    return deinit_result;
}

void ssd1306_clear(ssd1306_device_t *device)
{
    assert(device == &mock_device);
    ++calls.clear;
    memset(lines, 0, sizeof(lines));
}

void ssd1306_draw_text(ssd1306_device_t *device, uint8_t x, uint8_t y, const char *text)
{
    assert(device == &mock_device);
    assert(x == 0);
    assert(y == 0 || y == 8 || y == 12 || y == 16 || y == 24);
    assert(strlen(text) <= 21); /* 21 * 6 pixels fit the 128-pixel width. */
    ++calls.draw;
    strcpy(lines[y], text);
}

esp_err_t ssd1306_show(ssd1306_device_t *device)
{
    assert(device == &mock_device);
    ++calls.show;
    return show_result;
}

const char *esp_err_to_name(esp_err_t error)
{
    switch (error) {
    case ESP_OK: return "ESP_OK";
    case ESP_ERR_NOT_FOUND: return "ESP_ERR_NOT_FOUND";
    case ESP_ERR_TIMEOUT: return "ESP_ERR_TIMEOUT";
    default: return "ESP_FAIL";
    }
}

/* These satisfy the compiled production entry point, but must never execute. */
esp_err_t gpio_config(const gpio_config_t *config) { (void)config; abort(); }
esp_err_t gpio_set_level(gpio_num_t pin, uint32_t level) { (void)pin; (void)level; abort(); }
void esp_chip_info(esp_chip_info_t *info) { (void)info; abort(); }
esp_err_t esp_flash_get_size(void *chip, uint32_t *size) { (void)chip; (void)size; abort(); }
uint32_t esp_get_minimum_free_heap_size(void) { abort(); }
void vTaskDelay(TickType_t ticks) { (void)ticks; abort(); }
TickType_t xTaskGetTickCount(void) { abort(); }

esp_err_t esp_pm_lock_create(int type, int arg, const char *name, esp_pm_lock_handle_t *handle)
{
    assert(type == ESP_PM_NO_LIGHT_SLEEP && arg == 0 && name);
    if (lock_result == ESP_OK) *handle = &rx_lock;
    return lock_result;
}

esp_err_t esp_pm_configure(const void *settings)
{
    const esp_pm_config_t *config = settings;
    assert(config->min_freq_mhz == 40 && config->max_freq_mhz == 160);
    assert(config->light_sleep_enable == (lock_result == ESP_OK));
    pm_configured = true;
    light_sleep = config->light_sleep_enable && pm_result == ESP_OK;
    return pm_result;
}

esp_err_t esp_pm_lock_acquire(esp_pm_lock_handle_t lock)
{
    assert(lock == &rx_lock && !lock->held && !lock_deleted);
    lock->held = true;
    return ESP_OK;
}

esp_err_t esp_pm_lock_release(esp_pm_lock_handle_t lock)
{
    assert(lock == &rx_lock && lock->held);
    lock->held = false;
    return ESP_OK;
}

esp_err_t esp_pm_lock_delete(esp_pm_lock_handle_t lock)
{
    assert(lock == &rx_lock && !lock->held);
    lock_deleted = true;
    return ESP_OK;
}
/* Only the selected driver's symbols are provided: linking also verifies
 * that the other sensor is never initialized/read by the production main. */
esp_err_t selected_init(const sensor_config_t *config)
{
    assert(config->uart_port == UART_NUM_1);
    assert(config->rx_pin == GPIO_NUM_18 && config->tx_pin == GPIO_NUM_17);
    assert(config->baud_rate == 9600);
    ++sensor_init_calls;
    return sensor_result;
}
esp_err_t selected_read(sensor_reading_t *reading, uint32_t timeout_ms)
{
    assert(rx_lock.held == light_sleep);
    assert(timeout_ms == 3000);
    ++sensor_read_calls;
    if (sensor_result == ESP_OK) *reading = sample;
    return sensor_result;
}
void selected_update(const sensor_reading_t *reading, bool online)
{
    ++sensor_update_calls;
    last_sensor_update = reading;
    sensor_online = online;
}
#if !CONFIG_BABY_HEALTH_TRANSPORT_BLE
esp_err_t prometheus_metrics_init(void) { return ESP_OK; }
#endif

static void test_sensor_selection(void)
{
    assert(init_sensor() == ESP_OK);
    assert(sensor_init_calls == 1);
    sensor_reading_t reading = {0};
    assert(read_sensor(&reading, 3000) == ESP_OK);
    assert(!rx_lock.held);
    assert(sensor_read_calls == 1);
#if CONFIG_BABY_HEALTH_SENSOR_TVOC301
    assert(reading.tvoc == sample.tvoc && reading.co2 == sample.co2);
#else
    assert(reading.voc_ug_m3 == sample.voc_ug_m3 && reading.hcho_ug_m3 == 0);
    assert(reading.eco2_ppm == sample.eco2_ppm);
    assert(reading.temperature_c == sample.temperature_c);
    assert(reading.humidity_percent == sample.humidity_percent);
#endif
    update_sensor_reading(&reading, true);
    assert(sensor_update_calls == 1 && sensor_online && last_sensor_update == &reading);
    sensor_result = ESP_ERR_TIMEOUT;
    assert(read_sensor(&reading, 3000) == ESP_ERR_TIMEOUT);
    assert(!rx_lock.held);
    update_sensor_reading(NULL, false);
    assert(sensor_update_calls == 2 && !sensor_online && last_sensor_update == NULL);
    sensor_result = ESP_FAIL;
    assert(init_sensor() == ESP_FAIL);
}

#if CONFIG_BABY_HEALTH_TRANSPORT_BLE
esp_err_t ble_reporter_start(void)
{
    ++ble_calls;
    return ble_result;
}

static void test_ble_transport(esp_err_t error)
{
    ble_result = error;
    init_network();
    assert(ble_calls == 1);
}
#else
esp_err_t wifi_app_init_sta(const char *ssid, const char *password)
{
    assert(TEST_WIFI_CONFIGURED);
    assert(strcmp(ssid, "test-network") == 0);
    assert(strcmp(password, "test-password") == 0);
    assert(http_calls == 0);
    ++wifi_calls;
    return wifi_result;
}

esp_err_t prometheus_server_start(void)
{
    assert(wifi_calls == 1);
    assert(wifi_result == ESP_OK);
    assert(monitor_calls == CONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED);
    ++http_calls;
    return http_result;
}

esp_err_t network_monitor_start(void)
{
    assert(wifi_calls == 1 && wifi_result == ESP_OK);
    assert(http_calls == 0);
    ++monitor_calls;
    return monitor_result;
}

esp_err_t prometheus_push_start(void)
{
    assert(wifi_calls == 1 && wifi_result == ESP_OK);
    assert(http_calls == 1);
    ++push_calls;
    return ESP_OK;
}

static void test_network_unconfigured(void)
{
    assert(!TEST_WIFI_CONFIGURED);
    init_network();
    assert(wifi_calls == 0);
    assert(http_calls == 0);
    assert(monitor_calls == 0);
    assert(push_calls == 0);
}

static void test_network_configured(esp_err_t wifi_error, esp_err_t http_error)
{
    assert(TEST_WIFI_CONFIGURED);
    wifi_result = wifi_error;
    http_result = http_error;
    init_network();
    assert(wifi_calls == 1);
    assert(http_calls == (wifi_error == ESP_OK ? 1U : 0U));
    assert(monitor_calls == (wifi_error == ESP_OK && CONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED));
    assert(push_calls == (wifi_error == ESP_OK ? 1U : 0U));
}
#endif

static void assert_no_more_output(display_state_t *display)
{
    assert(!display->enabled);
    const display_calls_t previous = calls;
    for (int i = 0; i < 3; ++i) {
        draw_reading(display, &sample);
        draw_status(display, "TVOC TIMEOUT", "CHECK UART", "RX GPIO18");
    }
    assert(calls.init == previous.init);
    assert(calls.clear == previous.clear);
    assert(calls.draw == previous.draw);
    assert(calls.show == previous.show);
    assert(calls.deinit == previous.deinit);
}

static void assert_successful_start(display_state_t *display)
{
    assert(display->enabled);
    assert(display->device == &mock_device);
    assert(calls.init == 1 && calls.clear == 1 && calls.draw == 3);
    assert(calls.show == 1 && calls.deinit == 0);
    assert(strcmp(lines[0], "BABY HEALTH") == 0);
    assert(strcmp(lines[12], SENSOR_READY) == 0);
    assert(strcmp(lines[24], "WAIT DATA") == 0);
}

static void test_config_disabled(void)
{
    assert(!CONFIG_BABY_HEALTH_DISPLAY_ENABLED);
    display_state_t display = init_display();
    assert(display.device == NULL);
    assert(calls.init == 0 && calls.clear == 0 && calls.draw == 0);
    assert(calls.show == 0 && calls.deinit == 0);
    assert_no_more_output(&display);
}

static void test_initialization_error(esp_err_t error)
{
    init_result = error;
    display_state_t display = init_display();
    assert(display.device == NULL);
    assert(calls.init == 1 && calls.clear == 0 && calls.draw == 0);
    assert(calls.show == 0 && calls.deinit == 0);
    assert_no_more_output(&display);
}

static void test_normal_rendering(void)
{
    display_state_t display = init_display();
    assert_successful_start(&display);
    draw_reading(&display, &sample);
#if CONFIG_BABY_HEALTH_SENSOR_TVOC301
    assert(strcmp(lines[0], "TVOC:1.234") == 0);
    assert(strcmp(lines[12], "CH2O:5.678") == 0);
    assert(strcmp(lines[24], "CO2 :42.001") == 0);
    assert(calls.clear == 2 && calls.draw == 6 && calls.show == 2);
#else
    assert(strcmp(lines[0], "VOC:6 UG/M3") == 0);
    assert(strcmp(lines[8], "HCHO:0 UG/M3") == 0);
    assert(strcmp(lines[16], "ECO2:362 PPM") == 0);
    assert(strcmp(lines[24], "T:27.1C RH:30.0%") == 0);
    assert(calls.clear == 2 && calls.draw == 7 && calls.show == 2);
#endif
    draw_status(&display, "TVOC TIMEOUT", "CHECK UART", "RX GPIO18");
    assert(strcmp(lines[0], "TVOC TIMEOUT") == 0);
    assert(strcmp(lines[12], "CHECK UART") == 0);
    assert(strcmp(lines[24], "RX GPIO18") == 0);
    assert(lines[8][0] == '\0' && lines[16][0] == '\0');
    assert(calls.clear == 3 && calls.show == 3);
    assert(display.enabled && calls.deinit == 0);
    draw_reading(&display, &sample);
    assert(display.enabled && calls.show == 4 && calls.deinit == 0);
#if !CONFIG_BABY_HEALTH_SENSOR_TVOC301
    sensor_reading_t extremes = {
        .voc_ug_m3 = UINT16_MAX, .hcho_ug_m3 = UINT16_MAX, .eco2_ppm = UINT16_MAX,
        .temperature_c = -3276.7f, .humidity_percent = 6553.5f,
    };
    draw_reading(&display, &extremes);
    assert(strcmp(lines[0], "VOC:65535 UG/M3") == 0);
    assert(strcmp(lines[8], "HCHO:65535 UG/M3") == 0);
    assert(strcmp(lines[16], "ECO2:65535 PPM") == 0);
    assert(strcmp(lines[24], "T:-3276.7C RH:6553.5%") == 0);
#endif
}

static void test_show_error(bool during_init, bool status_screen, bool cleanup_fails)
{
    if (during_init) {
        show_result = ESP_ERR_TIMEOUT;
    }
    deinit_result = cleanup_fails ? ESP_FAIL : ESP_OK;
    display_state_t display = init_display();
    if (!during_init) {
        assert_successful_start(&display);
        show_result = ESP_ERR_TIMEOUT;
        if (status_screen) {
            draw_status(&display, "TVOC TIMEOUT", "CHECK UART", "RX GPIO18");
        } else {
            draw_reading(&display, &sample);
        }
    }
    assert(!display.enabled);
    assert(display.device == (cleanup_fails ? &mock_device : NULL));
    assert(calls.show == (during_init ? 1U : 2U));
    assert(calls.deinit == 1);
    /* Even if the I2C errors clear, output and cleanup are not retried. */
    show_result = ESP_OK;
    deinit_result = ESP_OK;
    assert_no_more_output(&display);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    const char *scenario = argv[1];
    if (strcmp(scenario, "sensor_selection") == 0) {
        test_sensor_selection();
    } else if (strcmp(scenario, "power") == 0 || strcmp(scenario, "power_no_lock") == 0 ||
               strcmp(scenario, "power_error") == 0) {
        if (strcmp(scenario, "power_no_lock") == 0) lock_result = ESP_FAIL;
        if (strcmp(scenario, "power_error") == 0) pm_result = ESP_FAIL;
        init_power_management();
        assert(pm_configured && (sensor_rx_lock != NULL) == light_sleep);
        assert(lock_deleted == (pm_result != ESP_OK));
        test_sensor_selection();
#if !CONFIG_BABY_HEALTH_SENSOR_TVOC301
        assert(sensor_idle_ticks(1000, 30) == 770);
        assert(sensor_idle_ticks(500, 0) == 300);
        assert(sensor_idle_ticks(2000, 0) == 800);
        assert(sensor_idle_ticks(1000, 820) == 0);
        assert(sensor_idle_ticks(100, 0) == 0);
        assert(sensor_idle_ticks(0, 0) == 0);
#endif
#if CONFIG_BABY_HEALTH_TRANSPORT_BLE
    } else if (strcmp(scenario, "ble_normal") == 0) {
        test_ble_transport(ESP_OK);
    } else if (strcmp(scenario, "ble_error") == 0) {
        test_ble_transport(ESP_FAIL);
#else
    } else if (strcmp(scenario, "network_unconfigured") == 0) {
        test_network_unconfigured();
    } else if (strcmp(scenario, "network_normal") == 0) {
        test_network_configured(ESP_OK, ESP_OK);
    } else if (strcmp(scenario, "network_wifi_error") == 0) {
        test_network_configured(ESP_FAIL, ESP_OK);
    } else if (strcmp(scenario, "network_http_error") == 0) {
        test_network_configured(ESP_OK, ESP_FAIL);
    } else if (strcmp(scenario, "network_monitor_error") == 0) {
        monitor_result = ESP_FAIL;
        test_network_configured(ESP_OK, ESP_OK);
#endif
    } else if (strcmp(scenario, "disabled") == 0) {
        test_config_disabled();
    } else {
        assert(CONFIG_BABY_HEALTH_DISPLAY_ENABLED);
        if (strcmp(scenario, "missing") == 0) {
            test_initialization_error(ESP_ERR_NOT_FOUND);
        } else if (strcmp(scenario, "bus_error") == 0) {
            test_initialization_error(ESP_ERR_TIMEOUT);
        } else if (strcmp(scenario, "normal") == 0) {
            test_normal_rendering();
        } else if (strcmp(scenario, "initial_show_error") == 0) {
            test_show_error(true, false, false);
        } else if (strcmp(scenario, "reading_show_error") == 0) {
            test_show_error(false, false, false);
        } else if (strcmp(scenario, "status_show_error") == 0) {
            test_show_error(false, true, false);
        } else if (strcmp(scenario, "initial_cleanup_error") == 0) {
            test_show_error(true, false, true);
        } else if (strcmp(scenario, "reading_cleanup_error") == 0) {
            test_show_error(false, false, true);
        } else if (strcmp(scenario, "status_cleanup_error") == 0) {
            test_show_error(false, true, true);
        } else {
            assert(!"unknown test scenario");
        }
    }
    return 0;
}
