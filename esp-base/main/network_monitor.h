#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NETWORK_PROBE_GATEWAY = 0,
    NETWORK_PROBE_INTERNET,
    NETWORK_PROBE_COUNT,
} network_probe_target_t;

typedef struct {
    bool configured;
    bool in_flight;
    bool valid;
    bool success;
    uint64_t attempts_total;
    uint64_t replies_total;
    uint64_t errors_total;
    double rtt_seconds;
    double result_age_seconds;
} network_probe_snapshot_t;

typedef struct {
    bool enabled;
    network_probe_snapshot_t probes[NETWORK_PROBE_COUNT];
} network_monitor_snapshot_t;

/* Start once after Wi-Fi initialization. Disabled configuration is a no-op.
 * ICMP runs in background tasks; no network I/O is done by the snapshot API. */
esp_err_t network_monitor_start(void);

/* Counters are since boot. A result is valid only for the current Wi-Fi
 * connection and for at most two probe intervals plus one timeout.
 * Unknown/failed RTT and unavailable result ages are represented by NaN. */
void network_monitor_get_snapshot(network_monitor_snapshot_t *out);

#ifdef __cplusplus
}
#endif
