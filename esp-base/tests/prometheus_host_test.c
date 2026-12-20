#include <assert.h>
#include <float.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

/* Compile the real exporter, including its static request handler. No HTTP
 * server, network stack, or ESP-IDF installation is needed for these tests. */
int g_temperature_offset_centi_c;
#define CONFIG_BABY_HEALTH_TEMPERATURE_OFFSET_CENTI_C g_temperature_offset_centi_c
#include "../main/prometheus_server.c"
#include "../main/network_monitor.h"
#include "../main/wifi_app.h"

#if CONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED
#define DIAGNOSTIC_SERIES 27
#else
#define DIAGNOSTIC_SERIES 0
#endif

static char response[8192];
static size_t response_length;
static size_t largest_chunk;
static int chunk_calls;
static int terminal_chunks;
static int fail_chunk;
static bool lock_available = true;
static bool lock_held;
static bool fail_type;
static bool fail_status;
static bool fail_error_response;
static int response_error;
static int lock_gives;
static int wifi_snapshot_calls;
static int network_snapshot_calls;
static const int SEND_FAILURE = 0x6001;
static const int TYPE_FAILURE = 0x6002;
static const int STATUS_FAILURE = 0x6003;
static wifi_app_snapshot_t wifi_fixture;
static network_monitor_snapshot_t network_fixture;
static httpd_req_t request;

void test_log(const char *tag, const char *format, ...)
{
    (void)tag;
    (void)format;
}

const char *esp_err_to_name(esp_err_t error)
{
    (void)error;
    return "mock error";
}

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    return &lock_available;
}

int xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t ticks)
{
    assert(semaphore == &lock_available);
    assert(ticks == 100 || ticks == 200);
    if (!lock_available) return pdFALSE;
    assert(!lock_held);
    lock_held = true;
    return pdTRUE;
}

int xSemaphoreGive(SemaphoreHandle_t semaphore)
{
    assert(semaphore == &lock_available);
    assert(lock_held);
    lock_held = false;
    lock_gives++;
    return pdTRUE;
}

esp_err_t httpd_start(httpd_handle_t *handle, const httpd_config_t *config)
{
    assert(config->server_port == 80);
    *handle = &request;
    return ESP_OK;
}

esp_err_t httpd_register_uri_handler(httpd_handle_t handle, const httpd_uri_t *uri)
{
    assert(handle == &request);
    assert(strcmp(uri->uri, "/metrics") == 0);
    assert(uri->method == HTTP_GET);
    assert(uri->handler == metrics_get_handler);
    return ESP_OK;
}

esp_err_t httpd_resp_set_type(httpd_req_t *req, const char *type)
{
    assert(req == &request);
    assert(strcmp(type, "text/plain; version=0.0.4; charset=utf-8") == 0 ||
           strcmp(type, "text/plain; charset=utf-8") == 0);
    return fail_type ? TYPE_FAILURE : ESP_OK;
}

esp_err_t httpd_resp_set_status(httpd_req_t *req, const char *status)
{
    assert(req == &request);
    assert(strcmp(status, "503 Service Unavailable") == 0);
    if (fail_status) return STATUS_FAILURE;
    response_error = 503;
    return ESP_OK;
}

esp_err_t httpd_resp_send_chunk(httpd_req_t *req, const char *data, ssize_t length)
{
    assert(!lock_held);
    assert(req == &request);
    assert(length >= 0);
    chunk_calls++;
    if (chunk_calls == fail_chunk) return SEND_FAILURE;
    if (length == 0) {
        assert(data == NULL);
        terminal_chunks++;
        return ESP_OK;
    }
    assert(data != NULL);
    assert((size_t)length == strlen(data));
    assert(response_length + (size_t)length < sizeof(response));
    if ((size_t)length > largest_chunk) largest_chunk = (size_t)length;
    memcpy(response + response_length, data, (size_t)length);
    response_length += (size_t)length;
    response[response_length] = '\0';
    return ESP_OK;
}

esp_err_t httpd_resp_send(httpd_req_t *req, const char *data, ssize_t length)
{
    assert(req == &request);
    assert(response_error == 503);
    assert(strcmp(data, "Metrics snapshot unavailable") == 0);
    assert(length == (ssize_t)strlen(data));
    return fail_error_response ? SEND_FAILURE : ESP_OK;
}

void wifi_app_get_snapshot(wifi_app_snapshot_t *out)
{
    wifi_snapshot_calls++;
    *out = wifi_fixture;
}

void network_monitor_get_snapshot(network_monitor_snapshot_t *out)
{
    network_snapshot_calls++;
    *out = network_fixture;
}

static void assert_snapshot_calls(void)
{
    const int expected = DIAGNOSTIC_SERIES != 0;
    assert(wifi_snapshot_calls == expected);
    assert(network_snapshot_calls == expected);
}

static void reset_response(void)
{
    memset(response, 0, sizeof(response));
    response_length = 0;
    largest_chunk = 0;
    chunk_calls = 0;
    terminal_chunks = 0;
    fail_chunk = 0;
    response_error = 0;
    wifi_snapshot_calls = 0;
    network_snapshot_calls = 0;
}

static void set_normal_fixture(void)
{
    s_lock = xSemaphoreCreateMutex();
    tvoc301_reading_t reading = {.tvoc = 1234, .ch2o = 25, .co2 = 54321};
    prometheus_server_update_reading(&reading, true);
    wifi_fixture = (wifi_app_snapshot_t){
        .associated = true, .connected = true, .rssi_valid = true,
        .rssi_dbm = -56, .disconnects_total = 3, .reconnects_total = 2,
        .connection_failures_total = 1, .last_disconnect_reason = 201,
        .connected_seconds = 120.25,
    };
    network_fixture.enabled = true;
    for (int i = 0; i < NETWORK_PROBE_COUNT; i++) {
        network_fixture.probes[i] = (network_probe_snapshot_t){
            .configured = true, .in_flight = i == 1, .valid = true,
            .success = true, .attempts_total = 10, .replies_total = 9,
            .errors_total = 1, .rtt_seconds = 0.00325 * (i + 1),
            .result_age_seconds = 2.5,
        };
    }
}

static void set_air_quality_fixture(void)
{
    const air_quality_sensor_reading_t reading = {
        .voc_ug_m3 = 1234, .hcho_ug_m3 = 25, .eco2_ppm = 54321,
        .temperature_c = 27.1f, .humidity_percent = 30.2f,
    };
    prometheus_server_update_air_quality_reading(&reading, true);
}

typedef struct {
    prometheus_sample_t samples[40];
    size_t count;
    bool mutate_on_first;
} captured_samples_t;

static esp_err_t capture_sample(const prometheus_sample_t *sample, void *context)
{
    captured_samples_t *captured = context;
    assert(!lock_held);
    assert(captured->count < sizeof(captured->samples) / sizeof(captured->samples[0]));
    captured->samples[captured->count++] = *sample;
    if (captured->mutate_on_first && captured->count == 1) {
        /* A concurrent update after snapshot creation cannot mix sensor values. */
        const air_quality_sensor_reading_t replacement = {0};
        prometheus_server_update_air_quality_reading(&replacement, true);
    }
    return ESP_OK;
}

static void assert_air_quality_samples(const captured_samples_t *captured, bool valid)
{
    static const char *names[] = {
        "baby_voc_ug_m3", "baby_hcho_ug_m3", "baby_eco2_ppm",
        "baby_temperature_celsius", "baby_humidity_percent",
        "baby_temperature_raw_celsius", "baby_humidity_raw_percent",
    };
    static const double expected[] = {
        1234, 25, 54321, (double)27.1f, (double)30.2f, (double)27.1f, (double)30.2f,
    };
    assert(captured->count == 8 + DIAGNOSTIC_SERIES);
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        const prometheus_sample_t *sample = &captured->samples[i];
        assert(strcmp(sample->name, names[i]) == 0);
        assert(!sample->is_counter && !sample->fixed_milli && sample->target == NULL);
        if (valid) assert(sample->value == expected[i]);
        else assert(isnan(sample->value));
    }
    assert(strcmp(captured->samples[7].name, "baby_sensor_online") == 0);
    assert(captured->samples[7].value == (valid ? 1 : 0));
}

static void export_and_print(void)
{
    assert(metrics_get_handler(&request) == ESP_OK);
    assert(response_error == 0);
    assert(terminal_chunks == 1);
    assert(largest_chunk < 384);
    assert_snapshot_calls();
    assert(response_length > (DIAGNOSTIC_SERIES ? 3000 : 0));
    assert(response[response_length - 1] == '\n');
    fputs(response, stdout);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    if (strcmp(argv[1], "new_initial") == 0) {
        assert(prometheus_server_start() == ESP_OK);
        captured_samples_t captured = {0};
        assert(prometheus_metrics_visit(capture_sample, &captured) == ESP_OK);
        assert_air_quality_samples(&captured, false);
        reset_response();
        export_and_print();
        return 0;
    }
    set_normal_fixture();
    if (strncmp(argv[1], "new_", 4) == 0) {
        set_air_quality_fixture();
        if (strcmp(argv[1], "new_normal") == 0) {
            export_and_print();
        } else if (strcmp(argv[1], "new_negative") == 0 || strcmp(argv[1], "new_recovery") == 0) {
            if (strcmp(argv[1], "new_recovery") == 0) {
                prometheus_server_update_air_quality_reading(NULL, false);
                prometheus_server_update_air_quality_reading(NULL, true);
                captured_samples_t captured = {0};
                assert(prometheus_metrics_visit(capture_sample, &captured) == ESP_OK);
                assert_air_quality_samples(&captured, false);
                reset_response();
            }
            const air_quality_sensor_reading_t reading = {6, 0, 362, -1.0f, 26.1f};
            prometheus_server_update_air_quality_reading(&reading, true);
            export_and_print();
        } else if (strcmp(argv[1], "new_compensated") == 0) {
            g_temperature_offset_centi_c = 100;
            const air_quality_sensor_reading_t reading = {6, 0, 362, 26.0f, 50.0f};
            float temperature_c, humidity_percent;
            climate_compensate(reading.temperature_c, reading.humidity_percent,
                               g_temperature_offset_centi_c, &temperature_c, &humidity_percent);
            prometheus_server_update_air_quality_reading(&reading, true);
            captured_samples_t captured = {0};
            assert(prometheus_metrics_visit(capture_sample, &captured) == ESP_OK);
            assert(captured.count == 8 + DIAGNOSTIC_SERIES);
            assert(strcmp(captured.samples[3].name, "baby_temperature_celsius") == 0);
            assert(captured.samples[3].value == (double)temperature_c);
            assert(strcmp(captured.samples[4].name, "baby_humidity_percent") == 0);
            assert(captured.samples[4].value == (double)humidity_percent);
            assert(captured.samples[5].value == (double)26.0f);
            assert(captured.samples[6].value == (double)50.0f);
            assert(temperature_c == 25.0f);
            assert(humidity_percent > 50.0f && humidity_percent < 100.0f);
            reset_response();
            export_and_print();
        } else if (strcmp(argv[1], "new_maximum") == 0) {
            const air_quality_sensor_reading_t reading = {
                UINT16_MAX, UINT16_MAX, UINT16_MAX, -3276.7f, 6553.5f,
            };
            prometheus_server_update_air_quality_reading(&reading, true);
            export_and_print();
        } else if (strcmp(argv[1], "new_offline") == 0 || strcmp(argv[1], "new_null_online") == 0 ||
                   strcmp(argv[1], "new_offline_with_reading") == 0) {
            const air_quality_sensor_reading_t reading = {6, 0, 362, 27, 30};
            prometheus_server_update_air_quality_reading(
                strcmp(argv[1], "new_offline_with_reading") == 0 ? &reading : NULL,
                strcmp(argv[1], "new_null_online") == 0);
            export_and_print();
        } else if (strcmp(argv[1], "new_visitor") == 0) {
            captured_samples_t captured = {.mutate_on_first = true};
            assert(prometheus_metrics_visit(capture_sample, &captured) == ESP_OK);
            assert_air_quality_samples(&captured, true);
            assert(prometheus_metrics_visit(NULL, NULL) == ESP_ERR_INVALID_ARG);
        } else if (strcmp(argv[1], "new_update_timeout") == 0 || strcmp(argv[1], "new_update_no_lock") == 0) {
            lock_available = false;
            if (strcmp(argv[1], "new_update_no_lock") == 0) s_lock = NULL;
            int old_gives = lock_gives;
            const air_quality_sensor_reading_t replacement = {0};
            prometheus_server_update_air_quality_reading(&replacement, false);
            assert(lock_gives == old_gives);
            assert(!s_legacy_sensor_mode && s_sensor_online && s_air_quality_reading_valid);
            assert(s_latest_air_quality_reading.voc_ug_m3 == 1234);
            captured_samples_t captured = {0};
            assert(prometheus_metrics_visit(capture_sample, &captured) == ESP_ERR_TIMEOUT);
            assert(captured.count == 0);
            assert(metrics_get_handler(&request) == ESP_OK);
            assert(response_error == 503 && chunk_calls == 0);
        } else if (strcmp(argv[1], "new_switch_modes") == 0) {
            const tvoc301_reading_t legacy = {1000, 2000, 3000};
            prometheus_server_update_reading(&legacy, false);
            captured_samples_t captured = {0};
            assert(prometheus_metrics_visit(capture_sample, &captured) == ESP_OK);
            assert(captured.count == 4 + DIAGNOSTIC_SERIES);
            assert(strcmp(captured.samples[0].name, "baby_tvoc_ug_m3") == 0);
            assert(captured.samples[0].value == 1.0 && captured.samples[0].fixed_milli);
            assert(captured.samples[3].value == 0);
            prometheus_server_update_air_quality_reading(NULL, true);
            reset_response();
            export_and_print();
        } else {
            assert(!"unknown new-sensor scenario");
        }
    } else if (strcmp(argv[1], "normal") == 0) {
        assert(prometheus_server_start() == ESP_OK);
        export_and_print();
    } else if (strcmp(argv[1], "maximum") == 0) {
        s_latest_reading = (tvoc301_reading_t){UINT16_MAX, UINT16_MAX, UINT16_MAX};
        wifi_fixture.rssi_dbm = INT8_MIN;
        wifi_fixture.disconnects_total = UINT64_MAX;
        wifi_fixture.reconnects_total = UINT64_MAX;
        wifi_fixture.connection_failures_total = UINT64_MAX;
        wifi_fixture.last_disconnect_reason = UINT32_MAX;
        wifi_fixture.connected_seconds = DBL_MAX;
        for (int i = 0; i < NETWORK_PROBE_COUNT; i++) {
            network_fixture.probes[i].attempts_total = UINT64_MAX;
            network_fixture.probes[i].replies_total = UINT64_MAX;
            network_fixture.probes[i].errors_total = UINT64_MAX;
            network_fixture.probes[i].rtt_seconds = DBL_MAX;
            network_fixture.probes[i].result_age_seconds = DBL_MAX;
        }
        export_and_print();
    } else if (strcmp(argv[1], "unknown") == 0) {
        memset(&wifi_fixture, 0, sizeof(wifi_fixture));
        memset(&network_fixture, 0, sizeof(network_fixture));
        for (int i = 0; i < NETWORK_PROBE_COUNT; i++) {
            network_fixture.probes[i].rtt_seconds = NAN;
            network_fixture.probes[i].result_age_seconds = NAN;
        }
        export_and_print();
    } else if (strcmp(argv[1], "failed") == 0) {
        for (int i = 0; i < NETWORK_PROBE_COUNT; i++) {
            network_fixture.probes[i].success = false;
            /* A stale numeric value must never be exported as successful RTT. */
            network_fixture.probes[i].rtt_seconds = 0.0;
        }
        export_and_print();
    } else if (strcmp(argv[1], "stale") == 0) {
        for (int i = 0; i < NETWORK_PROBE_COUNT; i++) {
            network_fixture.probes[i].valid = false;
            network_fixture.probes[i].result_age_seconds = 90;
        }
        export_and_print();
    } else if (strcmp(argv[1], "lock_timeout") == 0 || strcmp(argv[1], "no_lock") == 0) {
        lock_available = false;
        if (strcmp(argv[1], "no_lock") == 0) s_lock = NULL;
        assert(metrics_get_handler(&request) == ESP_OK);
        assert(response_error == 503);
        assert(chunk_calls == 0);
        assert(wifi_snapshot_calls == 0 && network_snapshot_calls == 0);
    } else if (strcmp(argv[1], "error_status_failure") == 0) {
        lock_available = false;
        fail_status = true;
        assert(metrics_get_handler(&request) == STATUS_FAILURE);
        assert(chunk_calls == 0);
        assert(response_error == 0);
    } else if (strcmp(argv[1], "error_type_failure") == 0) {
        lock_available = false;
        fail_type = true;
        assert(metrics_get_handler(&request) == TYPE_FAILURE);
        assert(chunk_calls == 0);
    } else if (strcmp(argv[1], "error_send_failure") == 0) {
        lock_available = false;
        fail_error_response = true;
        assert(metrics_get_handler(&request) == SEND_FAILURE);
        assert(chunk_calls == 0);
    } else if (strcmp(argv[1], "send_failure") == 0) {
        assert(metrics_get_handler(&request) == ESP_OK);
        int total_chunks = chunk_calls;
        assert(total_chunks == (DIAGNOSTIC_SERIES ? 54 : 9));
        for (int i = 1; i <= total_chunks; i++) {
            reset_response();
            fail_chunk = i;
            assert(metrics_get_handler(&request) == SEND_FAILURE);
            assert(chunk_calls == i);
            assert(terminal_chunks == 0);
        }
    } else if (strcmp(argv[1], "type_failure") == 0) {
        fail_type = true;
        assert(metrics_get_handler(&request) == TYPE_FAILURE);
        assert(chunk_calls == 0);
    } else if (strcmp(argv[1], "oversized_chunk") == 0) {
        assert(send_metrics_chunk(&request, "%0500d", 1) == ESP_FAIL);
        assert(chunk_calls == 0);
    } else if (strcmp(argv[1], "update_timeout") == 0) {
        lock_available = false;
        tvoc301_reading_t replacement = {0};
        int old_gives = lock_gives;
        prometheus_server_update_reading(&replacement, false);
        assert(s_latest_reading.tvoc == 1234 && s_sensor_online);
        assert(lock_gives == old_gives);
    } else {
        assert(!"unknown scenario");
    }
    return 0;
}
