#pragma once
#include "esp_err.h"

/* Start once after Wi-Fi initialization. Disabled/unconfigured is a no-op.
 * Does not wait for Wi-Fi, NTP or HTTPS, and does not affect /metrics. */
esp_err_t prometheus_push_start(void);
