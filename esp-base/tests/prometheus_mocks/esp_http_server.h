#pragma once

#include <stddef.h>
#include <sys/types.h>
#include "esp_err.h"

typedef void *httpd_handle_t;
typedef struct { int unused; } httpd_req_t;
typedef struct {
    unsigned server_port;
    unsigned ctrl_port;
    unsigned max_uri_handlers;
} httpd_config_t;
typedef struct {
    const char *uri;
    int method;
    esp_err_t (*handler)(httpd_req_t *req);
    void *user_ctx;
} httpd_uri_t;

#define HTTP_GET 0
#define HTTPD_DEFAULT_CONFIG() ((httpd_config_t){0})

esp_err_t httpd_start(httpd_handle_t *handle, const httpd_config_t *config);
esp_err_t httpd_register_uri_handler(httpd_handle_t handle, const httpd_uri_t *uri);
esp_err_t httpd_resp_set_type(httpd_req_t *req, const char *type);
esp_err_t httpd_resp_set_status(httpd_req_t *req, const char *status);
esp_err_t httpd_resp_send_chunk(httpd_req_t *req, const char *data, ssize_t length);
esp_err_t httpd_resp_send(httpd_req_t *req, const char *data, ssize_t length);
