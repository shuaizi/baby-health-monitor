#include <assert.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#ifdef TEST_PUSH_DISABLED
#include "../main/prometheus_push.c"
int main(void) { assert(prometheus_push_start() == ESP_OK); return 0; }
#else
/* Replace only environmental APIs. The real task, configuration validation,
 * retry state machine, and binary remote_write encoder execute below. */
static void *test_calloc(size_t count, size_t size);
static void test_free(void *allocation);
static int test_gettimeofday(struct timeval *now, void *timezone);
#define calloc test_calloc
#define free test_free
#define gettimeofday test_gettimeofday
#include "../main/prometheus_push.c"
#undef calloc
#undef free
#undef gettimeofday
#include "../main/remote_write.c"

const char *test_cloud_url = "https://prometheus-example.grafana.net/api/prom/push";
const char *test_cloud_username = "123456";
const char *test_cloud_token = "test-placeholder-not-a-real-token";
const char *test_cloud_job = "baby-health-monitor";
const char *test_cloud_instance = "esp32s3-test";
const char *test_cloud_ntp_server = "pool.ntp.org";

static const char *scenario;
static jmp_buf task_exit;
static void (*created_task)(void *);
static void *created_argument;
static void *live_allocation;
static unsigned creates, frees, ip_waits, delays, visits, init_metrics_calls;
static unsigned sntp_inits, sntp_starts, sntp_waits, sntp_deinits;
static unsigned client_inits, cleanups, header_calls, performs, status_reads;
static unsigned loop_limit = 200;
static bool live_client;
static int client_cookie;
static esp_log_level_t log_level = ESP_LOG_INFO;
static int64_t monotonic_us = 1000000;
static const char *post_data;
static int post_length;
static uint8_t sent[8][REMOTE_WRITE_BUFFER_SIZE];
static size_t sent_lengths[8];
static int64_t sent_times[8];
static int statuses[8] = {403};
static esp_err_t perform_results[8];
static unsigned status_count = 1;
static esp_err_t (*on_http_event)(esp_http_client_event_t *);
static void *event_user_data;

static bool is(const char *name) { return strcmp(scenario, name) == 0; }

static void *test_calloc(size_t count, size_t size)
{
    assert(live_allocation == NULL);
    if (is("allocation_failure")) return NULL;
    live_allocation = calloc(count, size);
    assert(live_allocation != NULL);
    return live_allocation;
}

static void test_free(void *allocation)
{
    assert(allocation != NULL && allocation == live_allocation);
    free(allocation);
    live_allocation = NULL;
    frees++;
}

static int test_gettimeofday(struct timeval *now, void *timezone)
{
    assert(timezone == NULL);
    if (is("clock_error")) return -1;
    now->tv_sec = 1735689600 + monotonic_us / 1000000;
    now->tv_usec = monotonic_us % 1000000;
    if (is("boot_clock")) now->tv_sec = 100;
    if (is("clock_rollback") && performs > 0) now->tv_sec -= 300;
    return 0;
}

void test_log(const char *tag, const char *format, ...)
{
    assert(strcmp(tag, "PROM_PUSH") == 0);
    char message[1024];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(message, sizeof(message), format, arguments);
    va_end(arguments);
    /* The credential itself must never be a log argument. */
    if (strlen(test_cloud_token) >= 8) assert(strstr(message, test_cloud_token) == NULL);
}

const char *esp_err_to_name(esp_err_t error) { (void)error; return "mock error"; }
esp_log_level_t esp_log_level_get(const char *tag)
{
    assert(strcmp(tag, "HTTP_CLIENT") == 0 || strcmp(tag, "HTTP_AUTH") == 0);
    return log_level;
}
void esp_log_level_set(const char *tag, esp_log_level_t level)
{
    assert(strcmp(tag, "HTTP_CLIENT") == 0 || strcmp(tag, "HTTP_AUTH") == 0);
    assert(level == ESP_LOG_WARN);
    log_level = level;
}

int xTaskCreate(void (*task)(void *), const char *name, uint32_t stack_size,
                void *argument, unsigned priority, void *handle)
{
    creates++;
    assert(strcmp(name, "prom_push") == 0 && stack_size >= 8192 && priority == 3 && handle == NULL);
    assert(argument == live_allocation);
    if (is("task_failure")) return 0;
    created_task = task;
    created_argument = argument;
    return pdPASS;
}
void vTaskDelay(TickType_t ticks)
{
    assert(ticks > 0);
    ++delays;
    monotonic_us += (int64_t)ticks * 1000;
}
void vTaskDelete(void *handle) { assert(handle == NULL); longjmp(task_exit, 1); }
int64_t esp_timer_get_time(void) { return monotonic_us; }
uint32_t esp_random(void) { return 0; }

uint32_t wifi_app_wait_for_ip(void)
{
    if (++ip_waits > loop_limit || is("wifi_offline")) longjmp(task_exit, 2);
    if (is("expired_batch") && ip_waits == 2) monotonic_us += INT64_C(301000000);
    if (is("unsafe_logging")) log_level = ESP_LOG_DEBUG;
    return is("reconnect") && ip_waits > 1 ? 2 : 1;
}

esp_err_t prometheus_metrics_init(void)
{
    init_metrics_calls++;
    return is("metrics_init_failure") ? ESP_FAIL : ESP_OK;
}

esp_err_t prometheus_metrics_visit(prometheus_sample_visitor_t visitor, void *context)
{
    visits++;
    if (is("snapshot_failure") && visits == 1) return ESP_ERR_TIMEOUT;
    prometheus_sample_t gauge = {.name = "baby_temperature_celsius", .value = 25.5};
    esp_err_t result = visitor(&gauge, context);
    if (result != ESP_OK || !is("diagnostics_enabled")) return result;
    prometheus_sample_t counter = {.name = "baby_network_probe_attempts_total", .target = "gateway", .is_counter = true, .counter = 7};
    return visitor(&counter, context);
}

esp_err_t esp_netif_sntp_init(const esp_sntp_config_t *configuration)
{
    sntp_inits++;
    assert(strcmp(configuration->server, test_cloud_ntp_server) == 0 && !configuration->start);
    return is("sntp_init_failure") ? ESP_FAIL : ESP_OK;
}
esp_err_t esp_netif_sntp_start(void) { sntp_starts++; return is("sntp_start_failure") ? ESP_FAIL : ESP_OK; }
esp_err_t esp_netif_sntp_sync_wait(TickType_t ticks)
{
    assert(ticks == 10000);
    sntp_waits++;
    if (is("ntp_unsynced")) { monotonic_us += 10000000; return ESP_ERR_TIMEOUT; }
    return ESP_OK;
}
void esp_netif_sntp_deinit(void) { sntp_deinits++; }
esp_err_t esp_crt_bundle_attach(void *configuration) { (void)configuration; return ESP_OK; }

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *configuration)
{
    assert(!live_client);
    client_inits++;
    assert(strcmp(configuration->url, test_cloud_url) == 0);
    assert(strcmp(configuration->username, test_cloud_username) == 0);
    assert(strcmp(configuration->password, test_cloud_token) == 0);
    assert(configuration->auth_type == HTTP_AUTH_TYPE_BASIC);
    assert(configuration->method == HTTP_METHOD_POST);
    assert(configuration->transport_type == HTTP_TRANSPORT_OVER_SSL);
    assert(configuration->crt_bundle_attach == esp_crt_bundle_attach);
    assert(configuration->disable_auto_redirect && configuration->max_authorization_retries == -1);
    assert(configuration->timeout_ms == 5000 && configuration->buffer_size_tx >= 2048);
    assert(!configuration->keep_alive_enable);
    assert(configuration->event_handler != NULL && configuration->user_data == live_allocation);
    on_http_event = configuration->event_handler;
    event_user_data = configuration->user_data;
    if (is("client_init_failure")) return NULL;
    live_client = true;
    return &client_cookie;
}

esp_err_t esp_http_client_set_header(esp_http_client_handle_t client, const char *name, const char *value)
{
    assert(client == &client_cookie && live_client);
    header_calls++;
    if (is("header_failure")) return ESP_FAIL;
    if (strcmp(name, "Content-Type") == 0) assert(strcmp(value, "application/x-protobuf") == 0);
    else if (strcmp(name, "Content-Encoding") == 0) assert(strcmp(value, "snappy") == 0);
    else { assert(strcmp(name, "X-Prometheus-Remote-Write-Version") == 0); assert(strcmp(value, "0.1.0") == 0); }
    return ESP_OK;
}
esp_err_t esp_http_client_set_post_field(esp_http_client_handle_t client, const char *data, int length)
{
    assert(client == &client_cookie && live_client && data != NULL && length > 0);
    post_data = data;
    post_length = length;
    return ESP_OK;
}
esp_err_t esp_http_client_perform(esp_http_client_handle_t client)
{
    assert(client == &client_cookie && live_client && performs < status_count);
    assert(post_length <= REMOTE_WRITE_BUFFER_SIZE);
    memcpy(sent[performs], post_data, (size_t)post_length);
    sent_lengths[performs] = (size_t)post_length;
    sent_times[performs] = monotonic_us;
    if (statuses[performs] != 0) {
        esp_http_client_event_t event = {.event_id = HTTP_EVENT_ON_STATUS_CODE,
            .data = &statuses[performs], .data_len = sizeof(int), .user_data = event_user_data};
        assert(on_http_event(&event) == ESP_OK);
    }
    performs++;
    return statuses[performs - 1] == 0 ? ESP_FAIL : perform_results[performs - 1];
}
int esp_http_client_get_status_code(esp_http_client_handle_t client)
{
    assert(client == &client_cookie && live_client && performs > 0);
    status_reads++;
    return statuses[performs - 1];
}
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t client)
{
    assert(client == &client_cookie && live_client);
    live_client = false;
    cleanups++;
    return ESP_OK;
}

static int run_task(void)
{
    assert(prometheus_push_start() == ESP_OK && created_task != NULL && s_started);
    assert(prometheus_push_start() == ESP_OK && creates == 1);
    int result = setjmp(task_exit);
    if (result == 0) { created_task(created_argument); assert(!"task unexpectedly returned"); }
    if (result == 1) {
        assert(live_allocation == NULL && !live_client && frees == 1);
        assert(sntp_deinits == (sntp_inits && !is("sntp_init_failure") ? 1U : 0U));
    } else {
        /* Test loop bound is not a production exit; release its live resources. */
        if (live_client) esp_http_client_cleanup(&client_cookie);
        test_free(live_allocation);
    }
    return result;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    scenario = argv[1];
    if (is("empty_token")) {
        test_cloud_token = "";
        assert(prometheus_push_start() == ESP_OK && !s_started && creates == 0 && init_metrics_calls == 0);
        return 0;
    }
    if (strncmp(scenario, "invalid_", 8) == 0) {
        if (is("invalid_url")) test_cloud_url = "https://example.com/api/prom/push";
        else if (is("invalid_empty_url")) test_cloud_url = "";
        else if (is("invalid_empty_username")) test_cloud_username = "";
        else if (is("invalid_username")) test_cloud_username = "user:admin";
        else if (is("invalid_token")) test_cloud_token = "secret\nheader";
        else if (is("invalid_job")) test_cloud_job = "job\"injection";
        else if (is("invalid_instance")) test_cloud_instance = "";
        else if (is("invalid_ntp")) test_cloud_ntp_server = "";
        else assert(!"unknown validation scenario");
        assert(prometheus_push_start() == ESP_ERR_INVALID_ARG && creates == 0 && init_metrics_calls == 0);
        return 0;
    }
    if (is("task_failure") || is("allocation_failure") || is("metrics_init_failure")) {
        esp_err_t expected = is("metrics_init_failure") ? ESP_FAIL : ESP_ERR_NO_MEM;
        assert(prometheus_push_start() == expected && live_allocation == NULL && !s_started);
        assert(frees == (is("task_failure") ? 1U : 0U));
        return 0;
    }
    if (is("http_401")) statuses[0] = 401;
    if (is("http_401_perform_failure")) { statuses[0] = 401; perform_results[0] = ESP_FAIL; }
    if (is("http_302")) statuses[0] = 302;
    if (is("http_400")) statuses[0] = 400;
    if (is("success_2xx") || is("diagnostics_enabled")) {
        int sequence[] = {200, 204, 299, 403};
        memcpy(statuses, sequence, sizeof(sequence)); status_count = 4;
    }
    if (is("retry_payload")) {
        int sequence[] = {429, 503, 0, 204, 403};
        memcpy(statuses, sequence, sizeof(sequence)); status_count = 5;
    }
    if (is("expired_batch")) { statuses[0] = 503; statuses[1] = 403; status_count = 2; }
    if (is("stale_status_after_success")) {
        int sequence[] = {204, 0, 204, 403};
        memcpy(statuses, sequence, sizeof(sequence)); status_count = 4;
    }
    if (is("partial_2xx_failure")) {
        int sequence[] = {204, 204, 403};
        memcpy(statuses, sequence, sizeof(sequence)); status_count = 3;
        perform_results[0] = ESP_FAIL;
    }
    if (is("clock_rollback") || is("reconnect")) { statuses[0] = 204; statuses[1] = 403; status_count = 2; }
    if (is("clock_rollback") || is("wifi_offline") || is("ntp_unsynced") || is("boot_clock") ||
        is("clock_error")) loop_limit = 30;
    if (is("client_init_failure") || is("header_failure")) loop_limit = 5;
    int exit_kind = run_task();
    if (is("success_2xx") || is("diagnostics_enabled")) {
        assert(exit_kind == 1 && performs == 4 && visits == 4 && client_inits == 1 && cleanups == 1);
        assert(header_calls == 3 && status_reads == 0);
        assert(delays == 3 && ip_waits == 4);
        for (unsigned i = 1; i < performs; i++) {
            assert(sent_times[i] - sent_times[i - 1] == INT64_C(60000000));
            assert(memcmp(sent[i], sent[i - 1], sent_lengths[i]) != 0);
        }
    } else if (is("retry_payload")) {
        assert(exit_kind == 1 && performs == 5 && visits == 2 && client_inits == 4 && cleanups == 4);
        assert(status_reads == 0);
        for (unsigned i = 1; i < 4; i++) {
            assert(sent_lengths[i] == sent_lengths[0] && memcmp(sent[i], sent[0], sent_lengths[0]) == 0);
            assert(sent_times[i] - sent_times[i - 1] == (INT64_C(5000000) << (i - 1)));
        }
        assert(memcmp(sent[4], sent[0], sent_lengths[0]) != 0);
    } else if (is("stale_status_after_success")) {
        assert(exit_kind == 1 && performs == 4 && visits == 3 && client_inits == 2);
        assert(sent_lengths[1] == sent_lengths[2] && memcmp(sent[1], sent[2], sent_lengths[1]) == 0);
        assert(sent_times[2] - sent_times[1] == INT64_C(5000000));
    } else if (is("partial_2xx_failure")) {
        assert(exit_kind == 1 && performs == 3 && visits == 2 && client_inits == 2);
        assert(sent_lengths[0] == sent_lengths[1] && memcmp(sent[0], sent[1], sent_lengths[0]) == 0);
        assert(sent_times[1] - sent_times[0] == INT64_C(5000000));
    } else if (is("expired_batch")) {
        assert(performs == 2 && visits == 2 && memcmp(sent[1], sent[0], sent_lengths[0]) != 0);
    } else if (is("clock_rollback")) {
        assert(exit_kind == 2 && performs == 1 && visits == 1);
    } else if (is("reconnect")) {
        assert(performs == 2 && sntp_inits == 1 && sntp_starts == 2);
        assert(client_inits == 2 && cleanups == 2);
    } else if (is("wifi_offline")) {
        assert(exit_kind == 2 && performs == 0 && sntp_inits == 0);
        assert(ip_waits == 1 && delays == 0);
    } else if (is("ntp_unsynced")) {
        assert(exit_kind == 2 && performs == 0 && visits == 0 && sntp_waits == loop_limit);
    } else if (is("boot_clock") || is("clock_error")) {
        assert(exit_kind == 2 && performs == 0 && visits == 0);
    } else if (is("sntp_init_failure") || is("sntp_start_failure") || is("unsafe_logging")) {
        assert(exit_kind == 1 && performs == 0 && client_inits == 0);
    } else if (is("client_init_failure")) {
        assert(exit_kind == 2 && performs == 0 && visits == 1 && client_inits > 1 && cleanups == 0);
    } else if (is("header_failure")) {
        assert(exit_kind == 2 && performs == 0 && visits == 1 && client_inits > 1 && cleanups == client_inits);
    } else if (is("snapshot_failure")) {
        assert(exit_kind == 1 && visits == 2 && performs == 1 && sent_times[0] >= INT64_C(6000000));
    } else {
        assert(strncmp(scenario, "http_", 5) == 0);
        assert(exit_kind == 1 && performs == 1 && visits == 1 && cleanups == 1);
    }
    return 0;
}
#endif
