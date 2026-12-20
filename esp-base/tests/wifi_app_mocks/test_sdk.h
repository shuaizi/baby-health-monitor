#pragma once

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 102
#define ESP_ERR_NVS_NO_FREE_PAGES 100
#define ESP_ERR_NVS_NEW_VERSION_FOUND 101
#define ESP_ERROR_CHECK(expression) assert((expression) == ESP_OK)
const char *esp_err_to_name(esp_err_t error);

typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
void mock_enter_critical(portMUX_TYPE *lock);
void mock_exit_critical(portMUX_TYPE *lock);
#define portENTER_CRITICAL(lock) mock_enter_critical(lock)
#define portEXIT_CRITICAL(lock) mock_exit_critical(lock)

typedef const char *esp_event_base_t;
extern const char mock_wifi_event[];
extern const char mock_ip_event[];
#define WIFI_EVENT mock_wifi_event
#define IP_EVENT mock_ip_event
#define ESP_EVENT_ANY_ID -1
#define WIFI_EVENT_STA_START 1
#define WIFI_EVENT_STA_CONNECTED 2
#define WIFI_EVENT_STA_DISCONNECTED 3
#define IP_EVENT_STA_GOT_IP 4
#define IP_EVENT_STA_LOST_IP 5
typedef void (*esp_event_handler_t)(void *, esp_event_base_t, int32_t, void *);
typedef void *esp_event_handler_instance_t;
esp_err_t esp_event_loop_create_default(void);
esp_err_t esp_event_handler_instance_register(esp_event_base_t base, int32_t id,
    esp_event_handler_t handler, void *arg, esp_event_handler_instance_t *instance);

typedef struct { uint32_t addr; } esp_ip4_addr_t;
typedef struct { esp_ip4_addr_t ip; esp_ip4_addr_t gw; } esp_netif_ip_info_t;
typedef struct { esp_netif_ip_info_t ip_info; } ip_event_got_ip_t;
#define IPSTR "%u.%u.%u.%u"
#define IP2STR(address) ((const unsigned char *)(address))[0], \
    ((const unsigned char *)(address))[1], ((const unsigned char *)(address))[2], \
    ((const unsigned char *)(address))[3]
esp_err_t esp_netif_init(void);
void *esp_netif_create_default_wifi_sta(void);

typedef struct { uint8_t reason; } wifi_event_sta_disconnected_t;
typedef struct { int8_t rssi; } wifi_ap_record_t;
typedef struct { int unused; } wifi_init_config_t;
#define WIFI_INIT_CONFIG_DEFAULT() ((wifi_init_config_t){0})
#define WIFI_ALL_CHANNEL_SCAN 1
#define WIFI_CONNECT_AP_BY_SIGNAL 1
#define WIFI_AUTH_OPEN 1
#define WPA3_SAE_PWE_BOTH 1
#define WIFI_MODE_STA 1
#define WIFI_PS_MIN_MODEM 1
#define WIFI_IF_STA 1
#define WIFI_REASON_NO_AP_FOUND 200
#define WIFI_REASON_AUTH_EXPIRE 2
#define WIFI_REASON_AUTH_LEAVE 3
#define WIFI_REASON_ASSOC_NOT_AUTHED 9
#define WIFI_REASON_HANDSHAKE_TIMEOUT 204
typedef struct {
    struct {
        uint8_t ssid[32];
        uint8_t password[64];
        int scan_method;
        int sort_method;
        struct { int authmode; } threshold;
        struct { bool capable; bool required; } pmf_cfg;
        int sae_pwe_h2e;
    } sta;
} wifi_config_t;
esp_err_t esp_wifi_init(const wifi_init_config_t *config);
esp_err_t esp_wifi_connect(void);
esp_err_t esp_wifi_set_mode(int mode);
esp_err_t esp_wifi_set_config(int interface, const wifi_config_t *config);
esp_err_t esp_wifi_start(void);
esp_err_t esp_wifi_set_ps(int mode);
esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t *info);
esp_err_t nvs_flash_init(void);
esp_err_t nvs_flash_erase(void);
int64_t esp_timer_get_time(void);
void mock_log(const char *tag, const char *format, ...);
#define ESP_LOGI(...) mock_log(__VA_ARGS__)
#define ESP_LOGW(...) mock_log(__VA_ARGS__)
#define ESP_LOGE(...) mock_log(__VA_ARGS__)
