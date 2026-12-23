#include "ble_reporter.h"
#include "sdkconfig.h"

#if CONFIG_BABY_HEALTH_TRANSPORT_BLE && CONFIG_BT_NIMBLE_ENABLED

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "host/ble_hs.h"
#include "host/ble_uuid.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs_flash.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#include "ble_payload.h"

static const char *TAG = "BLE_REPORT";

#ifndef CONFIG_BABY_HEALTH_BLE_NOTIFY_INTERVAL_SECONDS
#define CONFIG_BABY_HEALTH_BLE_NOTIFY_INTERVAL_SECONDS 5
#endif

#ifndef CONFIG_BABY_HEALTH_BLE_DEVICE_NAME_PREFIX
#define CONFIG_BABY_HEALTH_BLE_DEVICE_NAME_PREFIX "BabyHealth"
#endif

#ifndef CONFIG_BABY_HEALTH_TEMPERATURE_OFFSET_CENTI_C
#define CONFIG_BABY_HEALTH_TEMPERATURE_OFFSET_CENTI_C 0
#endif

/* Subtract a small margin from multi-second intervals so 1 Hz UART sensor
 * jitter does not slip every notification by an extra full second. */
#define NOTIFY_JITTER_MARGIN_US INT64_C(100000)

/* 100-200 ms advertising interval (in 0.625 ms BLE units) balances fast
 * laptop discovery with low idle radio consumption during light sleep. */
#define ADV_ITVL_MIN_UNITS 160
#define ADV_ITVL_MAX_UNITS 320

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_started;
static uint8_t s_own_addr_type;
static uint16_t s_measurement_val_handle;
static uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static bool s_subscribed;
static bool s_notified_since_subscribe;
static bool s_last_notified_online;
static uint16_t s_notify_sequence;
static int64_t s_last_notify_us;
static ble_measurement_t s_latest_measurement;
static char s_device_name[29]; /* Fits 31-byte scan response PDU (2 + 28 <= 30). */

static const ble_uuid128_t s_service_uuid = BLE_UUID128_INIT(BLE_SERVICE_UUID_LE);
static const ble_uuid128_t s_measurement_uuid = BLE_UUID128_INIT(BLE_MEASUREMENT_UUID_LE);

static void start_advertising(void);

static int gatt_measurement_access(uint16_t conn_handle, uint16_t attr_handle,
                                   struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;

    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) {
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    }

    ble_measurement_t snapshot;
    uint16_t seq;
    portENTER_CRITICAL(&s_lock);
    snapshot = s_latest_measurement;
    seq = s_notify_sequence;
    portEXIT_CRITICAL(&s_lock);

    uint8_t payload[BLE_PAYLOAD_SIZE];
    ble_payload_encode(&snapshot, seq, payload);
    int rc = os_mbuf_append(ctxt->om, payload, sizeof(payload));
    return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static const struct ble_gatt_svc_def s_gatt_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &s_service_uuid.u,
        .characteristics = (struct ble_gatt_chr_def[]){
            {
                .uuid = &s_measurement_uuid.u,
                .access_cb = gatt_measurement_access,
                .val_handle = &s_measurement_val_handle,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
            },
            { 0 },
        },
    },
    { 0 },
};

static int gap_event_handler(struct ble_gap_event *event, void *arg)
{
    (void)arg;

    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            portENTER_CRITICAL(&s_lock);
            s_conn_handle = event->connect.conn_handle;
            s_subscribed = false;
            s_notified_since_subscribe = false;
            portEXIT_CRITICAL(&s_lock);
            ESP_LOGI(TAG, "Central connected (handle=%u)",
                     (unsigned)event->connect.conn_handle);
        } else {
            ESP_LOGW(TAG, "Connection attempt failed (status=%d); restarting advertising",
                     event->connect.status);
            start_advertising();
        }
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        portENTER_CRITICAL(&s_lock);
        s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        s_subscribed = false;
        s_notified_since_subscribe = false;
        portEXIT_CRITICAL(&s_lock);
        ESP_LOGI(TAG, "Central disconnected (reason=%d); restarting advertising",
                 event->disconnect.reason);
        start_advertising();
        return 0;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        if (s_conn_handle == BLE_HS_CONN_HANDLE_NONE) {
            start_advertising();
        }
        return 0;

    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == s_measurement_val_handle) {
            const bool enabled = event->subscribe.cur_notify != 0;
            portENTER_CRITICAL(&s_lock);
            s_subscribed = enabled;
            if (enabled) {
                s_notified_since_subscribe = false;
            }
            portEXIT_CRITICAL(&s_lock);
            ESP_LOGI(TAG, "Measurement notifications %s",
                     enabled ? "enabled" : "disabled");
        }
        return 0;

    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "ATT MTU updated to %u", (unsigned)event->mtu.value);
        return 0;

    default:
        return 0;
    }
}

static void start_advertising(void)
{
    /* Keep the 128-bit service UUID in the primary 31-byte advertising PDU
     * (3-byte flags + 18-byte UUID = 21 bytes) so macOS CoreBluetooth service
     * filters match immediately, and place the complete device name in the
     * 31-byte scan response PDU. */
    struct ble_hs_adv_fields adv_fields;
    memset(&adv_fields, 0, sizeof(adv_fields));
    adv_fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    adv_fields.uuids128 = (ble_uuid128_t *)&s_service_uuid;
    adv_fields.num_uuids128 = 1;
    adv_fields.uuids128_is_complete = 1;

    int rc = ble_gap_adv_set_fields(&adv_fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_adv_set_fields failed: %d", rc);
        return;
    }

    struct ble_hs_adv_fields rsp_fields;
    memset(&rsp_fields, 0, sizeof(rsp_fields));
    rsp_fields.name = (const uint8_t *)s_device_name;
    rsp_fields.name_len = (uint8_t)strlen(s_device_name);
    rsp_fields.name_is_complete = 1;

    rc = ble_gap_adv_rsp_set_fields(&rsp_fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_adv_rsp_set_fields failed: %d", rc);
        return;
    }

    struct ble_gap_adv_params adv_params;
    memset(&adv_params, 0, sizeof(adv_params));
    adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    adv_params.itvl_min = ADV_ITVL_MIN_UNITS;
    adv_params.itvl_max = ADV_ITVL_MAX_UNITS;

    rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER,
                           &adv_params, gap_event_handler, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGE(TAG, "ble_gap_adv_start failed: %d", rc);
    }
}

static void ble_on_reset(int reason)
{
    ESP_LOGW(TAG, "NimBLE host reset (reason=%d)", reason);
}

static void ble_on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_hs_util_ensure_addr failed: %d", rc);
        return;
    }
    rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_hs_id_infer_auto failed: %d", rc);
        return;
    }

    uint8_t addr_val[6] = {0};
    ble_hs_id_copy_addr(s_own_addr_type, addr_val, NULL);

    const char *prefix = CONFIG_BABY_HEALTH_BLE_DEVICE_NAME_PREFIX;
    if (prefix[0] == '\0') {
        prefix = "BabyHealth";
    }
    /* Cap prefix at 22 bytes so "<prefix>-XXXX" is <= 27 bytes (scan response <= 29). */
    snprintf(s_device_name, sizeof(s_device_name), "%.22s-%02X%02X",
             prefix, (unsigned)addr_val[1], (unsigned)addr_val[0]);

    rc = ble_svc_gap_device_name_set(s_device_name);
    if (rc != 0) {
        ESP_LOGW(TAG, "ble_svc_gap_device_name_set failed: %d", rc);
    }

    ESP_LOGI(TAG, "Advertising as %s (service %s, notify every %ds)",
             s_device_name, BLE_SERVICE_UUID_STR,
             CONFIG_BABY_HEALTH_BLE_NOTIFY_INTERVAL_SECONDS);
    start_advertising();
}

static void nimble_host_task(void *param)
{
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static void store_and_maybe_notify(const ble_measurement_t *measurement)
{
    const int64_t now_us = esp_timer_get_time();
    const int64_t interval_us =
        (int64_t)CONFIG_BABY_HEALTH_BLE_NOTIFY_INTERVAL_SECONDS * 1000000LL;
    const int64_t threshold_us =
        interval_us > 2 * NOTIFY_JITTER_MARGIN_US ? interval_us - NOTIFY_JITTER_MARGIN_US : interval_us;

    uint16_t conn_handle = BLE_HS_CONN_HANDLE_NONE;
    uint16_t seq = 0;
    bool should_notify = false;

    portENTER_CRITICAL(&s_lock);
    s_latest_measurement = *measurement;
    if (s_started && s_subscribed && s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        const bool state_changed = measurement->sensor_online != s_last_notified_online;
        if (!s_notified_since_subscribe || state_changed ||
            (now_us - s_last_notify_us) >= threshold_us) {
            should_notify = true;
            conn_handle = s_conn_handle;
            seq = ++s_notify_sequence;
            s_last_notify_us = now_us;
            s_notified_since_subscribe = true;
            s_last_notified_online = measurement->sensor_online;
        }
    }
    portEXIT_CRITICAL(&s_lock);

    if (!should_notify) {
        return;
    }

    uint8_t payload[BLE_PAYLOAD_SIZE];
    ble_payload_encode(measurement, seq, payload);
    struct os_mbuf *om = ble_hs_mbuf_from_flat(payload, sizeof(payload));
    if (om == NULL) {
        ESP_LOGW(TAG, "Out of NimBLE mbufs for notification");
        return;
    }
    int rc = ble_gatts_notify_custom(conn_handle, s_measurement_val_handle, om);
    if (rc != 0 && rc != BLE_HS_ENOTCONN) {
        ESP_LOGW(TAG, "ble_gatts_notify_custom failed: %d", rc);
    }
}

void ble_reporter_update_air_quality(const air_quality_sensor_reading_t *reading,
                                     bool is_online)
{
    ble_raw_reading_t raw = {0};
    const ble_raw_reading_t *raw_ptr = NULL;
    if (reading != NULL) {
        raw.voc_ug_m3 = reading->voc_ug_m3;
        raw.hcho_ug_m3 = reading->hcho_ug_m3;
        raw.eco2_ppm = reading->eco2_ppm;
        raw.temperature_c = reading->temperature_c;
        raw.humidity_percent = reading->humidity_percent;
        raw_ptr = &raw;
    }
    ble_measurement_t measurement;
    ble_measurement_build(raw_ptr, is_online,
                          CONFIG_BABY_HEALTH_TEMPERATURE_OFFSET_CENTI_C,
                          &measurement);
    store_and_maybe_notify(&measurement);
}

void ble_reporter_update_tvoc301(const tvoc301_reading_t *reading, bool is_online)
{
    ble_legacy_reading_t raw = {0};
    const ble_legacy_reading_t *raw_ptr = NULL;
    if (reading != NULL) {
        raw.tvoc = reading->tvoc;
        raw.ch2o = reading->ch2o;
        raw.co2 = reading->co2;
        raw_ptr = &raw;
    }
    ble_measurement_t measurement;
    ble_measurement_build_legacy(raw_ptr, is_online, &measurement);
    store_and_maybe_notify(&measurement);
}

esp_err_t ble_reporter_start(void)
{
    if (s_started) {
        return ESP_OK;
    }

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ret = nvs_flash_erase();
        if (ret == ESP_OK) {
            ret = nvs_flash_init();
        }
    }
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize NVS flash: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = nimble_port_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ble_svc_gap_init();
    ble_svc_gatt_init();

    int rc = ble_gatts_count_cfg(s_gatt_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gatts_count_cfg failed: %d", rc);
        return ESP_FAIL;
    }
    rc = ble_gatts_add_svcs(s_gatt_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gatts_add_svcs failed: %d", rc);
        return ESP_FAIL;
    }

    ble_hs_cfg.reset_cb = ble_on_reset;
    ble_hs_cfg.sync_cb = ble_on_sync;

    s_started = true;
    nimble_port_freertos_init(nimble_host_task);
    return ESP_OK;
}

#else

#include "esp_log.h"

esp_err_t ble_reporter_start(void)
{
#if CONFIG_BABY_HEALTH_TRANSPORT_BLE
    ESP_LOGE("BLE_REPORT",
             "NimBLE stack is disabled in sdkconfig; enable CONFIG_BT_ENABLED "
             "and CONFIG_BT_NIMBLE_ENABLED (see sdkconfig.ble.defaults).");
    return ESP_ERR_NOT_SUPPORTED;
#else
    return ESP_OK;
#endif
}

void ble_reporter_update_air_quality(const air_quality_sensor_reading_t *reading,
                                     bool is_online)
{
    (void)reading;
    (void)is_online;
}

void ble_reporter_update_tvoc301(const tvoc301_reading_t *reading, bool is_online)
{
    (void)reading;
    (void)is_online;
}

#endif
