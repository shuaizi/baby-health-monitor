#include "wifi_app.h"
#include "sdkconfig.h"

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs_flash.h"

static const char *TAG = "WIFI_APP";

static portMUX_TYPE s_state_lock = portMUX_INITIALIZER_UNLOCKED;
static EventGroupHandle_t s_connection_events;
#define IPV4_READY (1U << 0)
static wifi_app_snapshot_t s_state;
#if CONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED
static bool s_ever_connected;
static int64_t s_connected_since_us;
#endif
static uint32_t s_ipv4;
static char s_ip_str[16] = "0.0.0.0";
static int s_retry_num = 0;
#define MAXIMUM_RETRY 10

static void log_disconnect_reason(uint8_t reason)
{
    switch (reason) {
        case WIFI_REASON_NO_AP_FOUND:
            ESP_LOGE(TAG, "Disconnect Reason %d: AP not found! Note: ESP32-S3 ONLY supports 2.4GHz Wi-Fi networks.", reason);
            break;
        case WIFI_REASON_AUTH_EXPIRE:
        case WIFI_REASON_AUTH_LEAVE:
        case WIFI_REASON_ASSOC_NOT_AUTHED:
            ESP_LOGE(TAG, "Disconnect Reason %d: Authentication or security mode mismatch.", reason);
            break;
        case WIFI_REASON_HANDSHAKE_TIMEOUT:
            ESP_LOGE(TAG, "Disconnect Reason %d: Handshake timeout. Check Wi-Fi password or signal quality.", reason);
            break;
        default:
            ESP_LOGE(TAG, "Disconnect Reason code: %d", reason);
            break;
    }
}

static void event_handler(void* arg, esp_event_base_t event_base,
                            int32_t event_id, void* event_data)
{
    (void)arg;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
        ESP_LOGI(TAG, "Connecting to AP...");
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_CONNECTED) {
        portENTER_CRITICAL(&s_state_lock);
        s_state.associated = true;
        portEXIT_CRITICAL(&s_state_lock);
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t* event = event_data;
        const uint8_t reason = event != NULL ? event->reason : 0;
        xEventGroupClearBits(s_connection_events, IPV4_READY);
        portENTER_CRITICAL(&s_state_lock);
#if CONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED
        if (s_state.associated) {
            ++s_state.disconnects_total;
        } else {
            ++s_state.connection_failures_total;
        }
        s_state.last_disconnect_reason = reason;
        s_connected_since_us = 0;
#endif
        s_state.associated = false;
        s_state.connected = false;
        s_state.gateway_ipv4 = 0;
        ++s_state.connection_generation;
        s_ipv4 = 0;
        memcpy(s_ip_str, "0.0.0.0", sizeof("0.0.0.0"));
        portEXIT_CRITICAL(&s_state_lock);

        log_disconnect_reason(reason);

        if (s_retry_num < MAXIMUM_RETRY) {
            esp_wifi_connect();
            s_retry_num++;
            ESP_LOGI(TAG, "Retry connecting to AP (%d/%d)...", s_retry_num, MAXIMUM_RETRY);
        } else {
            ESP_LOGW(TAG, "Failed to connect to AP after maximum retries");
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t* event = event_data;
        if (event == NULL) {
            return;
        }
#if CONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED
        const int64_t now_us = esp_timer_get_time();
#endif
        char ip_str[sizeof(s_ip_str)] = {0};
        snprintf(ip_str, sizeof(ip_str), IPSTR, IP2STR(&event->ip_info.ip));
        portENTER_CRITICAL(&s_state_lock);
#if CONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED
        if (!s_state.connected) {
            if (s_ever_connected) {
                ++s_state.reconnects_total;
            }
            s_connected_since_us = now_us;
            s_ever_connected = true;
        }
#endif
        if (!s_state.connected || s_ipv4 != event->ip_info.ip.addr ||
            s_state.gateway_ipv4 != event->ip_info.gw.addr) {
            ++s_state.connection_generation;
        }
        s_state.associated = true;
        s_state.connected = true;
        s_state.gateway_ipv4 = event->ip_info.gw.addr;
        s_ipv4 = event->ip_info.ip.addr;
        memcpy(s_ip_str, ip_str, sizeof(s_ip_str));
        portEXIT_CRITICAL(&s_state_lock);
        xEventGroupSetBits(s_connection_events, IPV4_READY);
        s_retry_num = 0;
        ESP_LOGI(TAG, "Wi-Fi Connected! Got IP: %s", ip_str);
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_LOST_IP) {
        xEventGroupClearBits(s_connection_events, IPV4_READY);
        portENTER_CRITICAL(&s_state_lock);
        s_state.connected = false;
        s_state.gateway_ipv4 = 0;
        ++s_state.connection_generation;
#if CONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED
        s_connected_since_us = 0;
#endif
        s_ipv4 = 0;
        memcpy(s_ip_str, "0.0.0.0", sizeof("0.0.0.0"));
        portEXIT_CRITICAL(&s_state_lock);
        ESP_LOGW(TAG, "Wi-Fi station lost its IPv4 address");
    }
}

esp_err_t wifi_app_init_sta(const char *ssid, const char *password)
{
    // Initialize NVS
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize NVS flash: %s", esp_err_to_name(ret));
        return ret;
    }

    s_connection_events = xEventGroupCreate();
    if (s_connection_events == NULL) return ESP_ERR_NO_MEM;
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    esp_event_handler_instance_t instance_any_id;
    esp_event_handler_instance_t instance_ip;
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT,
                                                        ESP_EVENT_ANY_ID,
                                                        &event_handler,
                                                        NULL,
                                                        &instance_any_id));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT,
                                                        ESP_EVENT_ANY_ID,
                                                        &event_handler,
                                                        NULL,
                                                        &instance_ip));

    wifi_config_t wifi_config = {
        .sta = {
            .scan_method = WIFI_ALL_CHANNEL_SCAN,
            .sort_method = WIFI_CONNECT_AP_BY_SIGNAL,
            .threshold.authmode = WIFI_AUTH_OPEN,
            .pmf_cfg = {
                .capable = true,
                .required = false,
            },
            .sae_pwe_h2e = WPA3_SAE_PWE_BOTH,
        },
    };

    if (ssid != NULL) {
        strncpy((char *)wifi_config.sta.ssid, ssid, sizeof(wifi_config.sta.ssid) - 1);
    }
    if (password != NULL) {
        strncpy((char *)wifi_config.sta.password, password, sizeof(wifi_config.sta.password) - 1);
    }

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    ret = esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Cannot enable Wi-Fi modem sleep: %s", esp_err_to_name(ret));
    }

    ESP_LOGI(TAG, "Wi-Fi initialization STA finished for SSID: %s", ssid ? ssid : "");
    return ESP_OK;
}

bool wifi_app_is_connected(void)
{
    portENTER_CRITICAL(&s_state_lock);
    const bool connected = s_state.connected;
    portEXIT_CRITICAL(&s_state_lock);
    return connected;
}

uint32_t wifi_app_wait_for_ip(void)
{
    for (;;) {
        xEventGroupWaitBits(s_connection_events, IPV4_READY, pdFALSE, pdTRUE, portMAX_DELAY);
        // The address may have been lost before this task was scheduled.
        portENTER_CRITICAL(&s_state_lock);
        const bool connected = s_state.connected;
        const uint32_t generation = s_state.connection_generation;
        portEXIT_CRITICAL(&s_state_lock);
        if (connected) return generation;
    }
}

void wifi_app_get_ip_string(char *buf, size_t max_len)
{
    if (buf == NULL || max_len == 0) return;
    char ip_str[sizeof(s_ip_str)];
    portENTER_CRITICAL(&s_state_lock);
    memcpy(ip_str, s_ip_str, sizeof(ip_str));
    portEXIT_CRITICAL(&s_state_lock);
    strncpy(buf, ip_str, max_len - 1);
    buf[max_len - 1] = '\0';
}

void wifi_app_get_snapshot(wifi_app_snapshot_t *out)
{
    if (out == NULL) {
        return;
    }

#if CONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED
    portENTER_CRITICAL(&s_state_lock);
    const bool associated = s_state.associated;
    const uint32_t generation = s_state.connection_generation;
    portEXIT_CRITICAL(&s_state_lock);

    // Driver calls and the monotonic clock must stay outside the state spinlock.
    wifi_ap_record_t ap_info = {0};
    const bool have_rssi = associated && esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK;
    const int64_t now_us = esp_timer_get_time();

    portENTER_CRITICAL(&s_state_lock);
    *out = s_state;
    out->rssi_valid = have_rssi && s_state.associated &&
                      generation == s_state.connection_generation;
    out->rssi_dbm = out->rssi_valid ? ap_info.rssi : 0;
    const int64_t connected_since_us = s_connected_since_us;
    portEXIT_CRITICAL(&s_state_lock);
    out->connected_seconds = out->connected && now_us >= connected_since_us
        ? (double)(now_us - connected_since_us) / 1000000.0 : 0.0;
#else
    portENTER_CRITICAL(&s_state_lock);
    *out = s_state;
    portEXIT_CRITICAL(&s_state_lock);
#endif
}
