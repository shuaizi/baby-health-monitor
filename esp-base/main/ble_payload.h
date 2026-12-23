#pragma once

/* Bluetooth LE measurement payload, version 1.
 *
 * Pure encoding helpers with no NimBLE dependency so they can be host tested.
 * The same layout is decoded by monitoring/ble-bridge/ble_payload.py.
 *
 * Little-endian, 18 bytes (fits the default 20-byte ATT notification):
 *   0  u8   version (1)
 *   1  u8   flags: bit0 sensor online, bit1 reading valid, bit2 legacy TVOC301
 *   2  u16  sequence, incremented for every notification
 *   4  u16  VOC ug/m3
 *   6  u16  HCHO ug/m3
 *   8  u16  eCO2 ppm
 *   10 i16  raw module temperature, 0.01 C (INT16_MIN = unavailable)
 *   12 u16  raw module relative humidity, 0.01 % (UINT16_MAX = unavailable)
 *   14 i16  compensated temperature, 0.01 C (INT16_MIN = unavailable)
 *   16 u16  compensated relative humidity, 0.01 % (UINT16_MAX = unavailable)
 * Measurement fields are zero/unavailable unless the reading-valid flag is set.
 */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_PAYLOAD_VERSION 1
#define BLE_PAYLOAD_SIZE 18
#define BLE_PAYLOAD_FLAG_SENSOR_ONLINE 0x01
#define BLE_PAYLOAD_FLAG_READING_VALID 0x02
#define BLE_PAYLOAD_FLAG_LEGACY_TVOC301 0x04
#define BLE_PAYLOAD_TEMPERATURE_UNAVAILABLE INT16_MIN
#define BLE_PAYLOAD_HUMIDITY_UNAVAILABLE UINT16_MAX

/* Canonical UUID strings, shared with the laptop bridge. */
#define BLE_SERVICE_UUID_STR "8f9a1c20-5b7e-4d3a-9e61-2c4b7a1d0e01"
#define BLE_MEASUREMENT_UUID_STR "8f9a1c21-5b7e-4d3a-9e61-2c4b7a1d0e01"

/* The same UUIDs in NimBLE BLE_UUID128_INIT (little-endian) byte order. */
#define BLE_SERVICE_UUID_LE \
    0x01, 0x0e, 0x1d, 0x7a, 0x4b, 0x2c, 0x61, 0x9e, 0x3a, 0x4d, 0x7e, 0x5b, 0x20, 0x1c, 0x9a, 0x8f
#define BLE_MEASUREMENT_UUID_LE \
    0x01, 0x0e, 0x1d, 0x7a, 0x4b, 0x2c, 0x61, 0x9e, 0x3a, 0x4d, 0x7e, 0x5b, 0x21, 0x1c, 0x9a, 0x8f

/* Unmodified five-in-one module values. */
typedef struct {
    uint16_t voc_ug_m3;
    uint16_t hcho_ug_m3;
    uint16_t eco2_ppm;
    float temperature_c;
    float humidity_percent;
} ble_raw_reading_t;

/* Unmodified legacy TVOC301 milli-unit values. */
typedef struct {
    uint16_t tvoc;
    uint16_t ch2o;
    uint16_t co2;
} ble_legacy_reading_t;

typedef struct {
    bool sensor_online;
    bool reading_valid;
    bool legacy_tvoc301;
    uint16_t voc_ug_m3;
    uint16_t hcho_ug_m3;
    uint16_t eco2_ppm;
    float temperature_raw_c;
    float humidity_raw_percent;
    float temperature_c;
    float humidity_percent;
} ble_measurement_t;

/* A reading is valid only when it is non-NULL and the sensor is online, the
 * same rule as the Prometheus exporter. Compensation uses climate_compensate(). */
void ble_measurement_build(const ble_raw_reading_t *raw, bool online,
                           int temperature_offset_centi_c, ble_measurement_t *out);

void ble_measurement_build_legacy(const ble_legacy_reading_t *raw, bool online,
                                  ble_measurement_t *out);

void ble_payload_encode(const ble_measurement_t *measurement, uint16_t sequence,
                        uint8_t out[BLE_PAYLOAD_SIZE]);

#ifdef __cplusplus
}
#endif
