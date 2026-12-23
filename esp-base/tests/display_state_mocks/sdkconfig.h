#pragma once

/* CONFIG_BABY_HEALTH_DISPLAY_ENABLED is set by the host test compiler. */
#define CONFIG_IDF_TARGET "host-test"
#define CONFIG_PM_ENABLE 1
#define CONFIG_FREERTOS_USE_TICKLESS_IDLE 1
#define CONFIG_XTAL_FREQ 40
#define CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ 160

#ifndef CONFIG_BABY_HEALTH_TEMPERATURE_OFFSET_CENTI_C
#define CONFIG_BABY_HEALTH_TEMPERATURE_OFFSET_CENTI_C 0
#endif

#ifndef CONFIG_BABY_HEALTH_TRANSPORT_BLE
#define CONFIG_BABY_HEALTH_TRANSPORT_BLE 0
#endif

/* Fictional credentials only; never include the project's local sdkconfig. */
#if TEST_WIFI_CONFIGURED
#define CONFIG_BABY_HEALTH_WIFI_SSID "test-network"
#define CONFIG_BABY_HEALTH_WIFI_PASSWORD "test-password"
#else
#define CONFIG_BABY_HEALTH_WIFI_SSID ""
#define CONFIG_BABY_HEALTH_WIFI_PASSWORD ""
#endif
