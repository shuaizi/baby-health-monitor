#include "ble_payload.h"

#include <math.h>
#include <string.h>

#include "climate_compensation.h"

void ble_measurement_build(const ble_raw_reading_t *raw, bool online,
                           int temperature_offset_centi_c, ble_measurement_t *out)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->sensor_online = online;
    out->temperature_raw_c = NAN;
    out->humidity_raw_percent = NAN;
    out->temperature_c = NAN;
    out->humidity_percent = NAN;
    if (raw == NULL || !online) {
        return;
    }

    out->reading_valid = true;
    out->voc_ug_m3 = raw->voc_ug_m3;
    out->hcho_ug_m3 = raw->hcho_ug_m3;
    out->eco2_ppm = raw->eco2_ppm;
    out->temperature_raw_c = raw->temperature_c;
    out->humidity_raw_percent = raw->humidity_percent;
    climate_compensate(raw->temperature_c, raw->humidity_percent, temperature_offset_centi_c,
                       &out->temperature_c, &out->humidity_percent);
}

void ble_measurement_build_legacy(const ble_legacy_reading_t *raw, bool online,
                                  ble_measurement_t *out)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->sensor_online = online;
    out->legacy_tvoc301 = true;
    out->temperature_raw_c = NAN;
    out->humidity_raw_percent = NAN;
    out->temperature_c = NAN;
    out->humidity_percent = NAN;
    if (raw == NULL || !online) {
        return;
    }

    out->reading_valid = true;
    out->voc_ug_m3 = raw->tvoc;
    out->hcho_ug_m3 = raw->ch2o;
    out->eco2_ppm = raw->co2;
}

static void put_u16(uint8_t *out, uint16_t value)
{
    out[0] = (uint8_t)(value & 0xffu);
    out[1] = (uint8_t)(value >> 8);
}

/* Out-of-range or non-finite values are reported as unavailable, never clamped
 * into plausible-looking numbers. */
static uint16_t encode_temperature(float celsius)
{
    const double scaled = round((double)celsius * 100.0);
    if (!isfinite(scaled) || scaled < -32767.0 || scaled > 32767.0) {
        return (uint16_t)BLE_PAYLOAD_TEMPERATURE_UNAVAILABLE;
    }
    return (uint16_t)(int16_t)scaled;
}

static uint16_t encode_humidity(float percent)
{
    const double scaled = round((double)percent * 100.0);
    if (!isfinite(scaled) || scaled < 0.0 || scaled > 65534.0) {
        return BLE_PAYLOAD_HUMIDITY_UNAVAILABLE;
    }
    return (uint16_t)scaled;
}

void ble_payload_encode(const ble_measurement_t *measurement, uint16_t sequence,
                        uint8_t out[BLE_PAYLOAD_SIZE])
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, BLE_PAYLOAD_SIZE);
    out[0] = BLE_PAYLOAD_VERSION;
    put_u16(&out[2], sequence);

    const bool valid = measurement != NULL && measurement->sensor_online &&
                       measurement->reading_valid;
    if (measurement != NULL && measurement->sensor_online) {
        out[1] |= BLE_PAYLOAD_FLAG_SENSOR_ONLINE;
    }
    if (measurement != NULL && measurement->legacy_tvoc301) {
        out[1] |= BLE_PAYLOAD_FLAG_LEGACY_TVOC301;
    }
    if (!valid) {
        put_u16(&out[10], (uint16_t)BLE_PAYLOAD_TEMPERATURE_UNAVAILABLE);
        put_u16(&out[12], BLE_PAYLOAD_HUMIDITY_UNAVAILABLE);
        put_u16(&out[14], (uint16_t)BLE_PAYLOAD_TEMPERATURE_UNAVAILABLE);
        put_u16(&out[16], BLE_PAYLOAD_HUMIDITY_UNAVAILABLE);
        return;
    }

    out[1] |= BLE_PAYLOAD_FLAG_READING_VALID;
    put_u16(&out[4], measurement->voc_ug_m3);
    put_u16(&out[6], measurement->hcho_ug_m3);
    put_u16(&out[8], measurement->eco2_ppm);
    put_u16(&out[10], encode_temperature(measurement->temperature_raw_c));
    put_u16(&out[12], encode_humidity(measurement->humidity_raw_percent));
    put_u16(&out[14], encode_temperature(measurement->temperature_c));
    put_u16(&out[16], encode_humidity(measurement->humidity_percent));
}
