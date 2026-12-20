#include "prometheus_push.h"
#include "sdkconfig.h"

#if CONFIG_BABY_HEALTH_CLOUD_PUSH_ENABLED

#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "prometheus_server.h"
#include "remote_write.h"
#include "wifi_app.h"

static const char *TAG = "PROM_PUSH";
static bool s_started;

/* One pending batch, no flash writes or unbounded outage queue. */
#define PENDING_MAX_AGE_US (INT64_C(300) * 1000000)
#define MIN_UNIX_SECONDS INT64_C(1704067200) /* 2024-01-01; reject boot clock. */

typedef struct {
    uint8_t payload[REMOTE_WRITE_BUFFER_SIZE];
    esp_http_client_handle_t client;
    int response_status; /* Reset for each perform; never reuse an old status. */
} push_context_t;

static bool credentials_valid(void)
{
    const char *user = CONFIG_BABY_HEALTH_CLOUD_USERNAME;
    const char *token = CONFIG_BABY_HEALTH_CLOUD_TOKEN;
    if (*user == '\0' || strlen(user) > 32 || *token == '\0' || strlen(token) > 1024) return false;
    for (; *user; user++) if (*user < '0' || *user > '9') return false;
    for (; *token; token++) if ((unsigned char)*token <= 32 || (unsigned char)*token >= 127) return false;
    return true;
}

static esp_err_t encode_sample(const prometheus_sample_t *sample, void *context)
{
    return remote_write_add(context, sample->name, sample->target,
        sample->is_counter ? (double)sample->counter : sample->value) ? ESP_OK : ESP_ERR_NO_MEM;
}

static esp_err_t prepare_payload(push_context_t *context, int64_t timestamp_ms, size_t *length)
{
    remote_write_encoder_t encoder;
    if (!remote_write_begin(&encoder, context->payload, sizeof(context->payload),
        CONFIG_BABY_HEALTH_CLOUD_JOB, CONFIG_BABY_HEALTH_CLOUD_INSTANCE, timestamp_ms)) return ESP_ERR_INVALID_ARG;
    esp_err_t result = prometheus_metrics_visit(encode_sample, &encoder);
    if (result != ESP_OK) return result;
    return remote_write_finish(&encoder, length) ? ESP_OK : ESP_ERR_NO_MEM;
}

static esp_err_t http_event(esp_http_client_event_t *event)
{
    if (event->event_id == HTTP_EVENT_ON_STATUS_CODE && event->data != NULL && event->data_len == sizeof(int)) {
        push_context_t *context = event->user_data;
        memcpy(&context->response_status, event->data, sizeof(int));
    }
    return ESP_OK;
}

static esp_http_client_handle_t create_client(push_context_t *context)
{
    esp_http_client_config_t config = {
        .url = CONFIG_BABY_HEALTH_CLOUD_URL,
        .username = CONFIG_BABY_HEALTH_CLOUD_USERNAME,
        .password = CONFIG_BABY_HEALTH_CLOUD_TOKEN,
        .auth_type = HTTP_AUTH_TYPE_BASIC,
        .method = HTTP_METHOD_POST,
        .transport_type = HTTP_TRANSPORT_OVER_SSL,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = CONFIG_BABY_HEALTH_CLOUD_TIMEOUT_MS,
        .disable_auto_redirect = true,
        .max_authorization_retries = -1,
        .buffer_size_tx = 2048,
        .buffer_size = 1024,
        .user_agent = "baby-health-monitor/1.0",
        // Reuse the HTTP client without sending periodic TCP keepalive probes.
        .keep_alive_enable = false,
        .event_handler = http_event,
        .user_data = context,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) return NULL;
    if (esp_http_client_set_header(client, "Content-Type", "application/x-protobuf") != ESP_OK ||
        esp_http_client_set_header(client, "Content-Encoding", "snappy") != ESP_OK ||
        esp_http_client_set_header(client, "X-Prometheus-Remote-Write-Version", "0.1.0") != ESP_OK) {
        esp_http_client_cleanup(client);
        return NULL;
    }
    return client;
}

static void push_task(void *argument)
{
    push_context_t *context = argument;
    bool sntp_initialized = false;
    bool time_synced = false;
    bool connection_seen = false;
    bool waiting_for_time_logged = false;
    uint32_t connection_generation = 0;
    int64_t last_timestamp_ms = 0;
    int64_t next_attempt_us = 0;
    int64_t pending_since_us = 0;
    size_t pending_length = 0;
    unsigned failures = 0;

    for (;;) {
        // Sleep to the next upload or retry deadline before touching Wi-Fi.
        const int64_t remaining_us = next_attempt_us - esp_timer_get_time();
        if (remaining_us > 0) {
            const TickType_t ticks = pdMS_TO_TICKS((remaining_us + 999) / 1000);
            vTaskDelay(ticks ? ticks : 1);
            continue;
        }
        const uint32_t generation = wifi_app_wait_for_ip();
        if (!sntp_initialized) {
            esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG(CONFIG_BABY_HEALTH_CLOUD_NTP_SERVER);
            config.start = false;
            if (esp_netif_sntp_init(&config) != ESP_OK) {
                ESP_LOGE(TAG, "SNTP initialization failed; cloud push stopped, local metrics remain available");
                break;
            }
            sntp_initialized = true;
        }
        if (!connection_seen || connection_generation != generation) {
            if (context->client != NULL) {
                esp_http_client_cleanup(context->client);
                context->client = NULL;
            }
            if (esp_netif_sntp_start() != ESP_OK) {
                ESP_LOGE(TAG, "SNTP start failed; cloud push stopped");
                break;
            }
            connection_seen = true;
            connection_generation = generation;
        }
        if (!time_synced) {
            if (esp_netif_sntp_sync_wait(pdMS_TO_TICKS(10000)) != ESP_OK) {
                if (!waiting_for_time_logged) {
                    ESP_LOGW(TAG, "Waiting for NTP time; no cloud samples sent until synchronized");
                    waiting_for_time_logged = true;
                }
                continue;
            }
            time_synced = true;
            ESP_LOGI(TAG, "NTP synchronized; cloud push ready");
        }

        int64_t monotonic_us = esp_timer_get_time();
        if (pending_length != 0 && monotonic_us - pending_since_us >= PENDING_MAX_AGE_US) {
            pending_length = 0;
            ESP_LOGW(TAG, "Pending cloud batch expired after 5 minutes; dropping it (no persistent queue)");
        }
        if (pending_length == 0) {
            struct timeval now;
            if (gettimeofday(&now, NULL) != 0 || now.tv_sec < MIN_UNIX_SECONDS) {
                vTaskDelay(pdMS_TO_TICKS(5000));
                continue;
            }
            int64_t timestamp_ms = (int64_t)now.tv_sec * 1000 + now.tv_usec / 1000;
            /* Do not manufacture timestamps if NTP moves the clock backwards. */
            if (timestamp_ms <= last_timestamp_ms) {
                vTaskDelay(pdMS_TO_TICKS(5000));
                continue;
            }
            esp_err_t result = prepare_payload(context, timestamp_ms, &pending_length);
            if (result != ESP_OK) {
                pending_length = 0;
                ESP_LOGW(TAG, "Metric snapshot/encoding unavailable: %s", esp_err_to_name(result));
                next_attempt_us = monotonic_us + INT64_C(5000000);
                continue;
            }
            last_timestamp_ms = timestamp_ms;
            pending_since_us = monotonic_us;
        }

        /* IDF's HTTP_CLIENT DEBUG logging includes Authorization. Fail closed
         * if another component has re-enabled these debug logs. */
        if (esp_log_level_get("HTTP_CLIENT") > ESP_LOG_WARN || esp_log_level_get("HTTP_AUTH") > ESP_LOG_WARN) {
            ESP_LOGE(TAG, "Unsafe HTTP debug logging detected; cloud push stopped to protect credentials");
            break;
        }
        if (context->client == NULL) context->client = create_client(context);
        esp_err_t result = ESP_ERR_NO_MEM;
        int status = 0;
        if (context->client != NULL) {
            context->response_status = 0;
            result = esp_http_client_set_post_field(context->client, (const char *)context->payload, (int)pending_length);
            if (result == ESP_OK) result = esp_http_client_perform(context->client);
            /* perform() can return ESP_FAIL for a valid HTTP 401. The status
             * event also avoids the client's cached status after transport failure. */
            status = context->response_status;
        }
        if (result == ESP_OK && status >= 200 && status <= 299) {
            ESP_LOGI(TAG, "Cloud metrics accepted: HTTP %d, %u bytes", status, (unsigned)pending_length);
            pending_length = 0;
            failures = 0;
            next_attempt_us = esp_timer_get_time() + (int64_t)CONFIG_BABY_HEALTH_CLOUD_INTERVAL_SECONDS * 1000000;
        } else if (remote_write_retryable(status) || (result != ESP_OK && status >= 200 && status <= 299)) {
            if (failures < 7) failures++;
            unsigned delay = remote_write_backoff_seconds(failures);
            /* Bounded positive jitter, same payload/timestamp on retry. */
            unsigned jitter_ms = esp_random() % 1001;
            next_attempt_us = esp_timer_get_time() + (int64_t)delay * 1000000 + (int64_t)jitter_ms * 1000;
            ESP_LOGW(TAG, "Cloud write failed (HTTP %d, %s); retry in about %u seconds",
                status, esp_err_to_name(result), delay);
            if (context->client != NULL) {
                esp_http_client_cleanup(context->client);
                context->client = NULL;
            }
        } else {
            /* Never send the token to a redirect or spin on invalid credentials.
             * Response bodies are not logged (could contain sensitive data). */
            ESP_LOGE(TAG, "Cloud rejected metrics (HTTP %d); check endpoint/token/metrics:write permission and restart. Push stopped", status);
            break;
        }
    }
    if (context->client != NULL) esp_http_client_cleanup(context->client);
    if (sntp_initialized) esp_netif_sntp_deinit();
    free(context);
    /* Keep s_started set: fatal configuration errors require a restart. */
    vTaskDelete(NULL);
}

esp_err_t prometheus_push_start(void)
{
    if (s_started) return ESP_OK;
    if (CONFIG_BABY_HEALTH_CLOUD_TOKEN[0] == '\0') {
        ESP_LOGI(TAG, "Cloud token not configured; push disabled, local /metrics unchanged");
        return ESP_OK;
    }
    if (!credentials_valid() || !remote_write_url_valid(CONFIG_BABY_HEALTH_CLOUD_URL) ||
        !remote_write_label_valid(CONFIG_BABY_HEALTH_CLOUD_JOB) ||
        !remote_write_label_valid(CONFIG_BABY_HEALTH_CLOUD_INSTANCE) ||
        CONFIG_BABY_HEALTH_CLOUD_NTP_SERVER[0] == '\0') {
        ESP_LOGE(TAG, "Invalid cloud configuration; refusing to start (values omitted)");
        return ESP_ERR_INVALID_ARG;
    }
    esp_log_level_set("HTTP_CLIENT", ESP_LOG_WARN);
    esp_log_level_set("HTTP_AUTH", ESP_LOG_WARN);
    esp_err_t result = prometheus_metrics_init();
    if (result != ESP_OK) return result;
    push_context_t *context = calloc(1, sizeof(*context));
    if (context == NULL) return ESP_ERR_NO_MEM;
    if (xTaskCreate(push_task, "prom_push", 8192, context, 3, NULL) != pdPASS) {
        free(context);
        return ESP_ERR_NO_MEM;
    }
    s_started = true;
    ESP_LOGI(TAG, "Cloud push task started; interval %d seconds", CONFIG_BABY_HEALTH_CLOUD_INTERVAL_SECONDS);
    return ESP_OK;
}

#else
esp_err_t prometheus_push_start(void) { return ESP_OK; }
#endif
