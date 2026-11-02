#pragma once
#include <stdbool.h>
#include "esp_err.h"

typedef void *esp_http_client_handle_t;
enum { HTTP_AUTH_TYPE_BASIC = 1, HTTP_METHOD_POST = 2, HTTP_TRANSPORT_OVER_SSL = 3 };
enum { HTTP_EVENT_ON_STATUS_CODE = 4 };
typedef struct {
    int event_id;
    void *data;
    int data_len;
    void *user_data;
} esp_http_client_event_t;
typedef struct {
    const char *url;
    const char *username;
    const char *password;
    int auth_type;
    int method;
    int transport_type;
    esp_err_t (*crt_bundle_attach)(void *);
    int timeout_ms;
    bool disable_auto_redirect;
    int max_authorization_retries;
    int buffer_size_tx;
    int buffer_size;
    const char *user_agent;
    bool keep_alive_enable;
    esp_err_t (*event_handler)(esp_http_client_event_t *);
    void *user_data;
} esp_http_client_config_t;

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *configuration);
esp_err_t esp_http_client_set_header(esp_http_client_handle_t client, const char *name, const char *value);
esp_err_t esp_http_client_set_post_field(esp_http_client_handle_t client, const char *data, int length);
esp_err_t esp_http_client_perform(esp_http_client_handle_t client);
int esp_http_client_get_status_code(esp_http_client_handle_t client);
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t client);
