#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "../main/ble_payload.h"

static uint16_t get_u16(const uint8_t *buf)
{
    return (uint16_t)buf[0] | ((uint16_t)buf[1] << 8);
}

static int16_t get_i16(const uint8_t *buf)
{
    return (int16_t)get_u16(buf);
}

static void test_canonical_five_in_one_vector(void)
{
    /* Shared test vector also verified in monitoring/ble-bridge tests:
     * VOC=18 ug/m3, HCHO=7 ug/m3, eCO2=615 ppm, T_raw=26.00 C, RH_raw=50.00%,
     * offset=100 (1.00 C) -> T_comp=25.00 C, RH_comp=53.06% (5306). */
    const ble_raw_reading_t raw = {
        .voc_ug_m3 = 18,
        .hcho_ug_m3 = 7,
        .eco2_ppm = 615,
        .temperature_c = 26.0f,
        .humidity_percent = 50.0f,
    };
    ble_measurement_t m;
    ble_measurement_build(&raw, true, 100, &m);
    assert(m.sensor_online && m.reading_valid && !m.legacy_tvoc301);

    uint8_t payload[BLE_PAYLOAD_SIZE];
    ble_payload_encode(&m, 0x1234, payload);

    const uint8_t expected[BLE_PAYLOAD_SIZE] = {
        0x01,                   /* version = 1 */
        0x03,                   /* flags: online | valid */
        0x34, 0x12,             /* sequence = 0x1234 */
        0x12, 0x00,             /* voc = 18 */
        0x07, 0x00,             /* hcho = 7 */
        0x67, 0x02,             /* eco2 = 615 */
        0x28, 0x0a,             /* raw temp = 2600 */
        0x88, 0x13,             /* raw humidity = 5000 */
        0xc4, 0x09,             /* compensated temp = 2500 */
        0xba, 0x14,             /* compensated humidity = 5306 */
    };
    assert(memcmp(payload, expected, BLE_PAYLOAD_SIZE) == 0);
}

static void test_offline_and_invalid_states(void)
{
    const ble_raw_reading_t raw = {
        .voc_ug_m3 = 100,
        .hcho_ug_m3 = 20,
        .eco2_ppm = 800,
        .temperature_c = 24.5f,
        .humidity_percent = 45.0f,
    };
    ble_measurement_t m;
    uint8_t payload[BLE_PAYLOAD_SIZE];

    /* Offline even if raw pointer is non-NULL: measurements must not leak. */
    ble_measurement_build(&raw, false, 0, &m);
    assert(!m.sensor_online && !m.reading_valid);
    ble_payload_encode(&m, 7, payload);
    assert(payload[0] == BLE_PAYLOAD_VERSION);
    assert(payload[1] == 0x00);
    assert(get_u16(&payload[2]) == 7);
    assert(get_u16(&payload[4]) == 0);
    assert(get_u16(&payload[6]) == 0);
    assert(get_u16(&payload[8]) == 0);
    assert(get_i16(&payload[10]) == BLE_PAYLOAD_TEMPERATURE_UNAVAILABLE);
    assert(get_u16(&payload[12]) == BLE_PAYLOAD_HUMIDITY_UNAVAILABLE);
    assert(get_i16(&payload[14]) == BLE_PAYLOAD_TEMPERATURE_UNAVAILABLE);
    assert(get_u16(&payload[16]) == BLE_PAYLOAD_HUMIDITY_UNAVAILABLE);

    /* Online flag with NULL reading: online bit stays 1, valid bit stays 0. */
    ble_measurement_build(NULL, true, 0, &m);
    ble_payload_encode(&m, 8, payload);
    assert(payload[1] == BLE_PAYLOAD_FLAG_SENSOR_ONLINE);
    assert(get_i16(&payload[10]) == BLE_PAYLOAD_TEMPERATURE_UNAVAILABLE);
    assert(get_u16(&payload[12]) == BLE_PAYLOAD_HUMIDITY_UNAVAILABLE);

    /* NULL measurement pointer produces safe offline frame. */
    ble_payload_encode(NULL, 65535, payload);
    assert(payload[0] == BLE_PAYLOAD_VERSION);
    assert(payload[1] == 0);
    assert(get_u16(&payload[2]) == 65535);
    assert(get_i16(&payload[14]) == BLE_PAYLOAD_TEMPERATURE_UNAVAILABLE);
}

static void test_extremes_negative_temp_and_nan(void)
{
    /* Sub-zero temperature and humidity capping at 100% after compensation. */
    const ble_raw_reading_t cold = {
        .voc_ug_m3 = 0,
        .hcho_ug_m3 = 0,
        .eco2_ppm = 400,
        .temperature_c = -5.25f,
        .humidity_percent = 98.0f,
    };
    ble_measurement_t m;
    ble_measurement_build(&cold, true, 200, &m);

    uint8_t payload[BLE_PAYLOAD_SIZE];
    ble_payload_encode(&m, 0xffff, payload);
    assert(get_u16(&payload[2]) == 0xffff);
    assert(get_i16(&payload[10]) == -525);
    assert(get_u16(&payload[12]) == 9800);
    assert(get_i16(&payload[14]) == -725);
    assert(get_u16(&payload[16]) == 10000); /* Capped at 100.00% */

    /* Sequence rollover from 0xffff to 0x0000. */
    uint16_t seq = 0xffff;
    ++seq;
    ble_payload_encode(&m, seq, payload);
    assert(get_u16(&payload[2]) == 0);

    /* Out-of-range and NaN climate fields encode as unavailable sentinels. */
    m.temperature_raw_c = NAN;
    m.humidity_raw_percent = -1.0f;
    m.temperature_c = 400.0f; /* 40000 > INT16_MAX */
    m.humidity_percent = 700.0f; /* 70000 > 65534 */
    ble_payload_encode(&m, 1, payload);
    assert(get_i16(&payload[10]) == BLE_PAYLOAD_TEMPERATURE_UNAVAILABLE);
    assert(get_u16(&payload[12]) == BLE_PAYLOAD_HUMIDITY_UNAVAILABLE);
    assert(get_i16(&payload[14]) == BLE_PAYLOAD_TEMPERATURE_UNAVAILABLE);
    assert(get_u16(&payload[16]) == BLE_PAYLOAD_HUMIDITY_UNAVAILABLE);
}

static void test_legacy_tvoc301_encoding(void)
{
    const ble_legacy_reading_t legacy = {
        .tvoc = 1234,
        .ch2o = 56,
        .co2 = 42000,
    };
    ble_measurement_t m;
    ble_measurement_build_legacy(&legacy, true, &m);
    uint8_t payload[BLE_PAYLOAD_SIZE];
    ble_payload_encode(&m, 42, payload);

    assert(payload[1] == (BLE_PAYLOAD_FLAG_SENSOR_ONLINE |
                          BLE_PAYLOAD_FLAG_READING_VALID |
                          BLE_PAYLOAD_FLAG_LEGACY_TVOC301));
    assert(get_u16(&payload[4]) == 1234);
    assert(get_u16(&payload[6]) == 56);
    assert(get_u16(&payload[8]) == 42000);
    assert(get_i16(&payload[10]) == BLE_PAYLOAD_TEMPERATURE_UNAVAILABLE);
    assert(get_u16(&payload[12]) == BLE_PAYLOAD_HUMIDITY_UNAVAILABLE);
}

static void test_uuid_little_endian_matches_string(void)
{
    /* Verify BLE_SERVICE_UUID_LE reverses BLE_SERVICE_UUID_STR bytes. */
    const uint8_t svc_le[16] = { BLE_SERVICE_UUID_LE };
    const uint8_t chr_le[16] = { BLE_MEASUREMENT_UUID_LE };
    assert(svc_le[15] == 0x8f && svc_le[14] == 0x9a && svc_le[13] == 0x1c && svc_le[12] == 0x20);
    assert(chr_le[15] == 0x8f && chr_le[14] == 0x9a && chr_le[13] == 0x1c && chr_le[12] == 0x21);
    assert(svc_le[0] == 0x01 && chr_le[0] == 0x01);
}

int main(void)
{
    /* Guard NULL output arguments. */
    ble_measurement_build(NULL, false, 0, NULL);
    ble_measurement_build_legacy(NULL, false, NULL);
    ble_payload_encode(NULL, 0, NULL);

    test_canonical_five_in_one_vector();
    test_offline_and_invalid_states();
    test_extremes_negative_temp_and_nan();
    test_legacy_tvoc301_encoding();
    test_uuid_little_endian_matches_string();
    return 0;
}
