#include "prometheus_server.h"

#include <stdio.h>
#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "climate_compensation.h"
#include "sdkconfig.h"
#if CONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED
#include "network_monitor.h"
#include "wifi_app.h"
#endif

static const char *TAG = "PROM_SERVER";
static httpd_handle_t s_server;
static SemaphoreHandle_t s_lock;
static tvoc301_reading_t s_latest_reading;
static air_quality_sensor_reading_t s_latest_air_quality_reading;
/* Default to the new sensor even while waiting for its first valid frame. */
static bool s_legacy_sensor_mode;
static bool s_air_quality_reading_valid;
static bool s_sensor_online;

esp_err_t prometheus_metrics_init(void)
{
    if (s_lock == NULL) s_lock = xSemaphoreCreateMutex();
    return s_lock != NULL ? ESP_OK : ESP_ERR_NO_MEM;
}

void prometheus_server_update_reading(const tvoc301_reading_t *reading, bool is_online)
{
    if (s_lock != NULL && xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        s_legacy_sensor_mode = true;
        if (reading != NULL) s_latest_reading = *reading;
        s_sensor_online = is_online;
        xSemaphoreGive(s_lock);
    }
}

void prometheus_server_update_air_quality_reading(const air_quality_sensor_reading_t *reading,
                                                bool is_online)
{
    if (s_lock != NULL && xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        s_legacy_sensor_mode = false;
        if (reading != NULL) s_latest_air_quality_reading = *reading;
        /* An online flag without a new reading cannot revive stale data. */
        s_air_quality_reading_valid = reading != NULL && is_online;
        s_sensor_online = s_air_quality_reading_valid;
        xSemaphoreGive(s_lock);
    }
}

#define GAUGE(n, h, t, milli, v) do { \
    const prometheus_sample_t sample = {.name = n, .help = h, .target = t, \
        .fixed_milli = milli, .value = (v)}; \
    esp_err_t err = visitor(&sample, context); \
    if (err != ESP_OK) return err; \
} while (0)
#define COUNTER(n, h, t, v) do { \
    const prometheus_sample_t sample = {.name = n, .help = h, .target = t, \
        .is_counter = true, .counter = (v)}; \
    esp_err_t err = visitor(&sample, context); \
    if (err != ESP_OK) return err; \
} while (0)
#define PROBE_GAUGE(n, h, expression) do { \
    for (int i = 0; i < NETWORK_PROBE_COUNT; i++) { \
        const network_probe_snapshot_t *p = &network.probes[i]; \
        GAUGE(n, h, i == NETWORK_PROBE_GATEWAY ? "gateway" : "internet", false, expression); \
    } \
} while (0)
#define PROBE_COUNTER(n, h, field) do { \
    for (int i = 0; i < NETWORK_PROBE_COUNT; i++) { \
        COUNTER(n, h, i == NETWORK_PROBE_GATEWAY ? "gateway" : "internet", network.probes[i].field); \
    } \
} while (0)

esp_err_t prometheus_metrics_visit(prometheus_sample_visitor_t visitor, void *context)
{
    if (visitor == NULL) return ESP_ERR_INVALID_ARG;
    if (s_lock == NULL || xSemaphoreTake(s_lock, pdMS_TO_TICKS(200)) != pdTRUE) return ESP_ERR_TIMEOUT;
    tvoc301_reading_t reading = s_latest_reading;
    air_quality_sensor_reading_t air_quality = s_latest_air_quality_reading;
    bool legacy_mode = s_legacy_sensor_mode;
    bool air_quality_valid = s_air_quality_reading_valid;
    bool online = s_sensor_online;
    xSemaphoreGive(s_lock);
#if CONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED
    wifi_app_snapshot_t wifi = {0};
    network_monitor_snapshot_t network = {0};
    wifi_app_get_snapshot(&wifi);
    network_monitor_get_snapshot(&network);
#endif

    if (legacy_mode) {
        GAUGE("baby_tvoc_ug_m3", "TVOC concentration in ug/m3", NULL, true, (double)reading.tvoc / 1000.0);
        GAUGE("baby_ch2o_mg_m3", "Formaldehyde concentration in mg/m3", NULL, true, (double)reading.ch2o / 1000.0);
        GAUGE("baby_co2_ppm", "Carbon dioxide concentration in ppm", NULL, true, (double)reading.co2 / 1000.0);
    } else {
        bool valid = online && air_quality_valid;
        float corrected_temperature = NAN;
        float corrected_humidity = NAN;
        if (valid) {
            climate_compensate(air_quality.temperature_c, air_quality.humidity_percent,
                               CONFIG_BABY_HEALTH_TEMPERATURE_OFFSET_CENTI_C,
                               &corrected_temperature, &corrected_humidity);
        }
        GAUGE("baby_voc_ug_m3", "VOC concentration in ug/m3; NaN if unavailable", NULL, false, valid ? air_quality.voc_ug_m3 : NAN);
        GAUGE("baby_hcho_ug_m3", "Formaldehyde concentration in ug/m3; NaN if unavailable", NULL, false, valid ? air_quality.hcho_ug_m3 : NAN);
        GAUGE("baby_eco2_ppm", "Equivalent carbon dioxide concentration in ppm; NaN if unavailable", NULL, false, valid ? air_quality.eco2_ppm : NAN);
        GAUGE("baby_temperature_celsius", "Temperature in degrees Celsius after the configured board-heat offset; NaN if unavailable", NULL, false, corrected_temperature);
        GAUGE("baby_humidity_percent", "Relative humidity in percent at the corrected temperature; NaN if unavailable", NULL, false, corrected_humidity);
        GAUGE("baby_temperature_raw_celsius", "Unmodified module temperature in degrees Celsius; NaN if unavailable", NULL, false, valid ? air_quality.temperature_c : NAN);
        GAUGE("baby_humidity_raw_percent", "Unmodified module relative humidity in percent; NaN if unavailable", NULL, false, valid ? air_quality.humidity_percent : NAN);
    }
    GAUGE("baby_sensor_online", "Sensor online status (1=OK, 0=Error)", NULL, false, online ? 1 : 0);
#if CONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED
    GAUGE("baby_wifi_associated", "Wi-Fi station associated with an access point", NULL, false, wifi.associated ? 1 : 0);
    GAUGE("baby_wifi_connected", "Wi-Fi station has an IPv4 address", NULL, false, wifi.connected ? 1 : 0);
    GAUGE("baby_wifi_rssi_dbm", "Access point signal strength in dBm; NaN if unknown", NULL, false, wifi.rssi_valid ? wifi.rssi_dbm : NAN);
    COUNTER("baby_wifi_disconnects_total", "Wi-Fi disconnection events since boot", NULL, wifi.disconnects_total);
    COUNTER("baby_wifi_reconnects_total", "Wi-Fi IPv4 reconnections after the first connection", NULL, wifi.reconnects_total);
    COUNTER("baby_wifi_connection_failures_total", "Wi-Fi connection attempts failing before association", NULL, wifi.connection_failures_total);
    GAUGE("baby_wifi_last_disconnect_reason", "Most recent ESP-IDF Wi-Fi disconnection reason; zero if none", NULL, false, wifi.last_disconnect_reason);
    GAUGE("baby_wifi_connected_seconds", "Seconds with IPv4 on the current Wi-Fi connection", NULL, false, wifi.connected_seconds);
    GAUGE("baby_network_monitor_enabled", "Background network probing is enabled", NULL, false, network.enabled ? 1 : 0);
    PROBE_GAUGE("baby_network_probe_configured", "Probe target address is available", p->configured ? 1 : 0);
    PROBE_GAUGE("baby_network_probe_in_flight", "A probe is currently in progress", p->in_flight ? 1 : 0);
    PROBE_GAUGE("baby_network_probe_valid", "Last result is fresh and for the current connection", p->valid ? 1 : 0);
    PROBE_GAUGE("baby_network_probe_success", "Last valid probe received an ICMP reply", p->valid && p->success ? 1 : 0);
    PROBE_GAUGE("baby_network_probe_rtt_seconds", "ICMP round-trip time in seconds; NaN unless valid success", p->valid && p->success ? p->rtt_seconds : NAN);
    PROBE_GAUGE("baby_network_probe_result_age_seconds", "Age of the last probe result in seconds; NaN if unknown", p->result_age_seconds);
    PROBE_COUNTER("baby_network_probe_attempts_total", "ICMP probe attempts since boot", attempts_total);
    PROBE_COUNTER("baby_network_probe_replies_total", "ICMP probe replies since boot", replies_total);
    PROBE_COUNTER("baby_network_probe_errors_total", "Probe setup or local execution errors since boot", errors_total);
#endif
    return ESP_OK;
}

#undef GAUGE
#undef COUNTER
#undef PROBE_GAUGE
#undef PROBE_COUNTER

static esp_err_t send_metrics_chunk(httpd_req_t *req, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

static esp_err_t send_metrics_chunk(httpd_req_t *req, const char *format, ...)
{
    char buffer[384];
    va_list args;
    va_start(args, format);
    int length = vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    if (length < 0 || (size_t)length >= sizeof(buffer)) return ESP_FAIL;
    return httpd_resp_send_chunk(req, buffer, (ssize_t)length);
}

static const char *format_gauge(double value, char buffer[32])
{
    if (!isfinite(value)) return "NaN";
    int length = value >= INT32_MIN && value <= UINT32_MAX && floor(value) == value
        ? snprintf(buffer, 32, "%.0f", value) : snprintf(buffer, 32, "%.9g", value);
    return length < 0 || length >= 32 ? "NaN" : buffer;
}

typedef struct {
    httpd_req_t *req;
    const char *last_name;
    bool started;
} text_context_t;

static esp_err_t send_text_sample(const prometheus_sample_t *sample, void *context)
{
    text_context_t *text = context;
    if (!text->started) {
        text->started = true;
        esp_err_t err = httpd_resp_set_type(text->req, "text/plain; version=0.0.4; charset=utf-8");
        if (err != ESP_OK) return err;
    }
    if (text->last_name == NULL || strcmp(text->last_name, sample->name) != 0) {
        esp_err_t err = send_metrics_chunk(text->req, "# HELP %s %s\n# TYPE %s %s\n",
            sample->name, sample->help, sample->name, sample->is_counter ? "counter" : "gauge");
        if (err != ESP_OK) return err;
        text->last_name = sample->name;
    }
    char buffer[32];
    const char *value = buffer;
    if (sample->is_counter) snprintf(buffer, sizeof(buffer), "%" PRIu64, sample->counter);
    else if (sample->fixed_milli) snprintf(buffer, sizeof(buffer), "%.3f", sample->value);
    else value = format_gauge(sample->value, buffer);
    if (sample->target != NULL) return send_metrics_chunk(text->req, "%s{target=\"%s\"} %s\n", sample->name, sample->target, value);
    return send_metrics_chunk(text->req, "%s %s\n", sample->name, value);
}

static esp_err_t metrics_get_handler(httpd_req_t *req)
{
    text_context_t text = {.req = req};
    esp_err_t result = prometheus_metrics_visit(send_text_sample, &text);
    if (result != ESP_OK) {
        if (text.started) return result;
        static const char unavailable[] = "Metrics snapshot unavailable";
        result = httpd_resp_set_status(req, "503 Service Unavailable");
        if (result != ESP_OK) return result;
        result = httpd_resp_set_type(req, "text/plain; charset=utf-8");
        if (result != ESP_OK) return result;
        return httpd_resp_send(req, unavailable, sizeof(unavailable) - 1);
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}

esp_err_t prometheus_server_start(void)
{
    esp_err_t ret = prometheus_metrics_init();
    if (ret != ESP_OK) return ret;
    if (s_server != NULL) return ESP_OK;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.ctrl_port = 5000;
    config.max_uri_handlers = 8;
    ESP_LOGI(TAG, "Starting Prometheus HTTP server on port %d...", config.server_port);
    ret = httpd_start(&s_server, &config);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Error starting HTTP server: %s", esp_err_to_name(ret));
        return ret;
    }
    httpd_uri_t metrics_uri = {
        .uri = "/metrics", .method = HTTP_GET,
        .handler = metrics_get_handler, .user_ctx = NULL,
    };
    ESP_ERROR_CHECK(httpd_register_uri_handler(s_server, &metrics_uri));
    ESP_LOGI(TAG, "Prometheus metrics endpoint registered at /metrics");
    return ESP_OK;
}
