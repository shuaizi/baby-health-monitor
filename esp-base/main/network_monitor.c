#include "network_monitor.h"

#include <math.h>
#include <string.h>
#include "sdkconfig.h"
#include "wifi_app.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"

#if CONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED
#include "esp_log.h"
#include "esp_netif.h"
#include "lwip/ip4_addr.h"
#include "ping/ping_sock.h"

static const char *TAG = "NETWORK_MONITOR";

typedef struct {
    bool in_flight;
    bool has_result;
    bool success;
    uint32_t generation;
    uint32_t target_ipv4;
    uint64_t attempts_total;
    uint64_t replies_total;
    uint64_t errors_total;
    uint32_t rtt_ms;
    int64_t completed_us;
} probe_state_t;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static probe_state_t s_probes[NETWORK_PROBE_COUNT];
static uint32_t s_internet_ipv4;
static bool s_enabled;

static void probe_error(probe_state_t *probe)
{
    portENTER_CRITICAL(&s_lock);
    probe->errors_total++;
    probe->has_result = false;
    probe->success = false;
    probe->in_flight = false;
    portEXIT_CRITICAL(&s_lock);
}

static void on_ping_end(esp_ping_handle_t handle, void *args)
{
    probe_state_t *probe = args;
    uint32_t sent = 0, received = 0, rtt_ms = 0;
    esp_err_t sent_result = esp_ping_get_profile(handle, ESP_PING_PROF_REQUEST, &sent, sizeof(sent));
    esp_err_t reply_result = esp_ping_get_profile(handle, ESP_PING_PROF_REPLY, &received, sizeof(received));
    esp_err_t time_result = ESP_OK;
    if (received > 0) {
        time_result = esp_ping_get_profile(handle, ESP_PING_PROF_TIMEGAP, &rtt_ms, sizeof(rtt_ms));
    }
    const int64_t now_us = esp_timer_get_time();
    // IDF retires this task asynchronously. The context is static, and remains
    // busy until all handle accesses and result updates are complete.
    esp_err_t delete_result = esp_ping_delete_session(handle);

    portENTER_CRITICAL(&s_lock);
    const bool counts_valid = sent_result == ESP_OK && reply_result == ESP_OK && received <= sent;
    if (counts_valid) {
        probe->attempts_total += sent;
        probe->replies_total += received;
    }
    probe->has_result = counts_valid && sent > 0 && time_result == ESP_OK;
    probe->success = probe->has_result && received > 0;
    if (!probe->has_result || delete_result != ESP_OK) {
        probe->errors_total++;
    }
    probe->rtt_ms = rtt_ms;
    probe->completed_us = now_us;
    probe->in_flight = false;
    portEXIT_CRITICAL(&s_lock);
}

static void start_probe(network_probe_target_t target, uint32_t ipv4,
                        uint32_t generation, uint32_t interface)
{
    probe_state_t *probe = &s_probes[target];
    portENTER_CRITICAL(&s_lock);
    if (probe->in_flight) {
        portEXIT_CRITICAL(&s_lock);
        return;
    }
    // Retain a completed sample during the next probe, but never reuse it for
    // a different network or gateway. Counters remain cumulative since boot.
    if (probe->generation != generation || probe->target_ipv4 != ipv4) {
        probe->has_result = false;
    }
    probe->generation = generation;
    probe->target_ipv4 = ipv4;
    probe->in_flight = true;
    portEXIT_CRITICAL(&s_lock);

    esp_ping_config_t config = ESP_PING_DEFAULT_CONFIG();
    config.count = 1;
    config.interval_ms = 0;
    config.timeout_ms = CONFIG_BABY_HEALTH_NETWORK_PROBE_TIMEOUT_MS;
    config.data_size = 32;
    config.interface = interface;
    ip_addr_set_ip4_u32(&config.target_addr, ipv4);
    esp_ping_callbacks_t callbacks = {
        .on_ping_end = on_ping_end,
        .cb_args = probe,
    };
    esp_ping_handle_t handle = NULL;
    esp_err_t result = esp_ping_new_session(&config, &callbacks, &handle);
    if (result != ESP_OK) {
        probe_error(probe);
        ESP_LOGW(TAG, "Could not create probe %d: %s", target, esp_err_to_name(result));
        return;
    }
    result = esp_ping_start(handle);
    if (result != ESP_OK) {
        esp_ping_delete_session(handle);
        probe_error(probe);
        ESP_LOGW(TAG, "Could not start probe %d: %s", target, esp_err_to_name(result));
    }
}

static void monitor_round(void)
{
    wifi_app_snapshot_t wifi;
    wifi_app_get_snapshot(&wifi);
    if (!wifi.connected) {
        return;
    }
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    int interface = netif != NULL ? esp_netif_get_netif_impl_index(netif) : -1;
    if (interface <= 0) {
        // Do not silently route a Wi-Fi health probe over another interface.
        portENTER_CRITICAL(&s_lock);
        for (int i = 0; i < NETWORK_PROBE_COUNT; ++i) {
            if ((i == NETWORK_PROBE_GATEWAY ? wifi.gateway_ipv4 : s_internet_ipv4) != 0) {
                s_probes[i].errors_total++;
                s_probes[i].has_result = false;
            }
        }
        portEXIT_CRITICAL(&s_lock);
        return;
    }
    if (wifi.gateway_ipv4 != 0) {
        start_probe(NETWORK_PROBE_GATEWAY, wifi.gateway_ipv4, wifi.connection_generation, (uint32_t)interface);
    }
    if (s_internet_ipv4 != 0) {
        start_probe(NETWORK_PROBE_INTERNET, s_internet_ipv4, wifi.connection_generation, (uint32_t)interface);
    }
}

static void monitor_task(void *arg)
{
    (void)arg;
    while (true) {
        monitor_round();
        vTaskDelay(pdMS_TO_TICKS(CONFIG_BABY_HEALTH_NETWORK_PROBE_INTERVAL_SECONDS * 1000));
    }
}
#endif

esp_err_t network_monitor_start(void)
{
#if CONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED
    portENTER_CRITICAL(&s_lock);
    bool already_started = s_enabled;
    portEXIT_CRITICAL(&s_lock);
    if (already_started) {
        return ESP_OK;
    }

    uint32_t internet_ipv4 = 0;
    if (CONFIG_BABY_HEALTH_NETWORK_PROBE_IPV4[0] != '\0') {
        ip4_addr_t address;
        if (!ip4addr_aton(CONFIG_BABY_HEALTH_NETWORK_PROBE_IPV4, &address)) {
            ESP_LOGE(TAG, "Internet probe target must be an IPv4 literal or empty");
            return ESP_ERR_INVALID_ARG;
        }
        uint32_t host_address = lwip_ntohl(ip4_addr_get_u32(&address));
        if ((host_address >> 24) == 0 || (host_address >> 24) == 127 || host_address >= 0xe0000000U) {
            ESP_LOGE(TAG, "Internet probe target must be a unicast IPv4 address");
            return ESP_ERR_INVALID_ARG;
        }
        internet_ipv4 = ip4_addr_get_u32(&address);
    }

    portENTER_CRITICAL(&s_lock);
    s_internet_ipv4 = internet_ipv4;
    s_enabled = true;
    portEXIT_CRITICAL(&s_lock);
    if (xTaskCreate(monitor_task, "network_monitor", 3072, NULL, 2, NULL) != pdPASS) {
        portENTER_CRITICAL(&s_lock);
        s_enabled = false;
        portEXIT_CRITICAL(&s_lock);
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "Background ICMP probes enabled: interval=%ds timeout=%dms, internet=%s",
             CONFIG_BABY_HEALTH_NETWORK_PROBE_INTERVAL_SECONDS,
             CONFIG_BABY_HEALTH_NETWORK_PROBE_TIMEOUT_MS,
             internet_ipv4 != 0 ? "enabled" : "disabled");
#endif
    return ESP_OK;
}

void network_monitor_get_snapshot(network_monitor_snapshot_t *out)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    for (int i = 0; i < NETWORK_PROBE_COUNT; ++i) {
        out->probes[i].rtt_seconds = NAN;
        out->probes[i].result_age_seconds = NAN;
    }
#if CONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED
    wifi_app_snapshot_t wifi;
    wifi_app_get_snapshot(&wifi);
    const int64_t now_us = esp_timer_get_time();
    probe_state_t probes[NETWORK_PROBE_COUNT];
    uint32_t internet_ipv4;
    portENTER_CRITICAL(&s_lock);
    out->enabled = s_enabled;
    internet_ipv4 = s_internet_ipv4;
    memcpy(probes, s_probes, sizeof(probes));
    portEXIT_CRITICAL(&s_lock);

    const double max_age_seconds = 2.0 * CONFIG_BABY_HEALTH_NETWORK_PROBE_INTERVAL_SECONDS
                                  + CONFIG_BABY_HEALTH_NETWORK_PROBE_TIMEOUT_MS / 1000.0;
    for (int i = 0; i < NETWORK_PROBE_COUNT; ++i) {
        const probe_state_t *probe = &probes[i];
        network_probe_snapshot_t *snapshot = &out->probes[i];
        const uint32_t target = i == NETWORK_PROBE_GATEWAY ? wifi.gateway_ipv4 : internet_ipv4;
        snapshot->configured = out->enabled && target != 0;
        snapshot->in_flight = probe->in_flight;
        snapshot->attempts_total = probe->attempts_total;
        snapshot->replies_total = probe->replies_total;
        snapshot->errors_total = probe->errors_total;
        if (!snapshot->configured || !wifi.connected || !probe->has_result ||
            probe->generation != wifi.connection_generation || probe->target_ipv4 != target) {
            continue;
        }
        // A callback may finish after now_us was sampled; clamp that tiny race.
        snapshot->result_age_seconds = now_us > probe->completed_us
                                      ? (now_us - probe->completed_us) / 1000000.0 : 0.0;
        snapshot->valid = snapshot->result_age_seconds <= max_age_seconds;
        snapshot->success = snapshot->valid && probe->success;
        if (snapshot->success) {
            snapshot->rtt_seconds = probe->rtt_ms / 1000.0;
        }
    }
#endif
}
