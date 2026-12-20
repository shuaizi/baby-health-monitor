#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize NVS flash and start Wi-Fi connection in STA mode.
 *
 * @param ssid Wi-Fi SSID
 * @param password Wi-Fi Password
 * @return esp_err_t ESP_OK on successful Wi-Fi initialization
 */
esp_err_t wifi_app_init_sta(const char *ssid, const char *password);

/**
 * @brief Check if Wi-Fi is currently connected and assigned an IP address.
 *
 * @return true if connected, false otherwise.
 */
bool wifi_app_is_connected(void);

/** After STA initialization, block until IPv4 is available and return the
 * connection generation. Does not read RSSI or poll the Wi-Fi driver. */
uint32_t wifi_app_wait_for_ip(void);

/**
 * @brief Get assigned IP address as a string.
 *
 * @param buf Buffer to store IP string (at least 16 bytes)
 * @param max_len Size of buffer
 */
void wifi_app_get_ip_string(char *buf, size_t max_len);

/** A coherent Wi-Fi state snapshot. Counters reset when the device restarts. */
typedef struct {
    bool associated;                  /**< Associated with an access point. */
    bool connected;                   /**< Station currently has an IPv4 address. */
    bool rssi_valid;                  /**< RSSI was read from this connection. */
    int8_t rssi_dbm;
    uint64_t disconnects_total;        /**< Disconnects after successful association. */
    uint64_t reconnects_total;         /**< IPv4 recoveries, excluding first acquisition. */
    uint64_t connection_failures_total; /**< Failed attempts before association. */
    uint32_t last_disconnect_reason;   /**< ESP-IDF Wi-Fi reason code, or 0 initially. */
    uint32_t gateway_ipv4;             /**< IPv4 address in network byte order; 0 if absent. */
    uint32_t connection_generation;    /**< Changes invalidate in-flight network probes. */
    double connected_seconds;          /**< Duration of the current uninterrupted IPv4 session. */
} wifi_app_snapshot_t;

/** Read current state safely across tasks. With network monitoring off, RSSI
 * is unavailable and diagnostic counters and session duration stay zero. */
void wifi_app_get_snapshot(wifi_app_snapshot_t *out);

#ifdef __cplusplus
}
#endif
