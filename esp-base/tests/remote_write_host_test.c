#include <stdlib.h>

/* Reuse the existing exporter fixtures and ESP-IDF mocks. Both encodings below
 * consume the real production snapshot, not a second list of metric names. */
#define main prometheus_fixture_main
#include "prometheus_host_test.c"
#undef main
#include "../main/remote_write.h"

static const int64_t SAMPLE_TIMESTAMP_MS = INT64_C(1790769600123);

static esp_err_t encode_sample(const prometheus_sample_t *sample, void *context)
{
    assert(lock_gives > 0); /* snapshot lock was released before callback */
    return remote_write_add(context, sample->name, sample->target,
                            sample->is_counter ? (double)sample->counter : sample->value)
        ? ESP_OK : ESP_FAIL;
}

static void print_hex(const uint8_t *buffer, size_t length)
{
    for (size_t i = 0; i < length; i++) printf("%02x", buffer[i]);
    putchar('\n');
}

static void choose_fixture(const char *name)
{
    set_normal_fixture();
    if (strcmp(name, "normal") == 0) return;
    if (strcmp(name, "unknown") == 0) {
        memset(&wifi_fixture, 0, sizeof(wifi_fixture));
        memset(&network_fixture, 0, sizeof(network_fixture));
        for (int i = 0; i < NETWORK_PROBE_COUNT; i++) {
            network_fixture.probes[i].rtt_seconds = NAN;
            network_fixture.probes[i].result_age_seconds = NAN;
        }
    } else if (strcmp(name, "failed") == 0 || strcmp(name, "stale") == 0) {
        for (int i = 0; i < NETWORK_PROBE_COUNT; i++) {
            network_fixture.probes[i].success = strcmp(name, "stale") == 0;
            network_fixture.probes[i].valid = strcmp(name, "failed") == 0;
            network_fixture.probes[i].result_age_seconds = 90;
            network_fixture.probes[i].rtt_seconds = 0;
        }
    } else if (strcmp(name, "maximum") == 0) {
        s_latest_reading = (tvoc301_reading_t){UINT16_MAX, UINT16_MAX, UINT16_MAX};
        wifi_fixture.rssi_dbm = INT8_MIN;
        wifi_fixture.disconnects_total = UINT64_MAX;
        wifi_fixture.reconnects_total = UINT64_MAX;
        wifi_fixture.connection_failures_total = UINT64_MAX;
        wifi_fixture.last_disconnect_reason = UINT32_MAX;
        wifi_fixture.connected_seconds = DBL_MAX;
        for (int i = 0; i < NETWORK_PROBE_COUNT; i++) {
            network_fixture.probes[i].attempts_total = UINT64_MAX;
            network_fixture.probes[i].replies_total = UINT64_MAX;
            network_fixture.probes[i].errors_total = UINT64_MAX;
            network_fixture.probes[i].rtt_seconds = DBL_MAX;
            network_fixture.probes[i].result_age_seconds = DBL_MAX;
        }
    } else {
        assert(!"unknown fixture");
    }
}

static void fixture_pair(const char *name)
{
    choose_fixture(name);
    uint8_t buffer[REMOTE_WRITE_BUFFER_SIZE];
    remote_write_encoder_t encoder;
    assert(remote_write_begin(&encoder, buffer, sizeof(buffer),
                              "baby-health-monitor", "esp32s3-01", SAMPLE_TIMESTAMP_MS));
    assert(prometheus_metrics_visit(encode_sample, &encoder) == ESP_OK);
    assert(wifi_snapshot_calls == 1 && network_snapshot_calls == 1);
    size_t length = 0;
    assert(remote_write_finish(&encoder, &length));
    print_hex(buffer, length);
    reset_response();
    export_and_print();
}

static void api_edges(void)
{
    uint8_t buffer[512];
    remote_write_encoder_t encoder;
    size_t length = 99;
    assert(!remote_write_begin(NULL, buffer, sizeof(buffer), "a", "b", 1));
    assert(!remote_write_begin(&encoder, NULL, sizeof(buffer), "a", "b", 1));
    assert(!remote_write_begin(&encoder, buffer, 0, "a", "b", 1));
    assert(!remote_write_begin(&encoder, buffer, 10, "a", "b", 1));
#if SIZE_MAX > UINT32_MAX
    assert(!remote_write_begin(&encoder, buffer, (size_t)UINT32_MAX + 1, "a", "b", 1));
#endif
    assert(!remote_write_begin(&encoder, buffer, sizeof(buffer), "a", "b", 0));
    assert(!remote_write_begin(&encoder, buffer, sizeof(buffer), "a", "b", -1));
    assert(!remote_write_begin(&encoder, buffer, sizeof(buffer), NULL, "b", 1));
    assert(!remote_write_begin(&encoder, buffer, sizeof(buffer), "a", "", 1));
    assert(!remote_write_add(NULL, "test", NULL, 1));
    assert(!remote_write_finish(NULL, &length) && length == 0);
    assert(remote_write_begin(&encoder, buffer, sizeof(buffer), "a", "b", 1));
    assert(!remote_write_finish(&encoder, &length) && length == 0);
    assert(remote_write_add(&encoder, "test", NULL, 1));
    assert(!remote_write_finish(&encoder, NULL));
    assert(remote_write_finish(&encoder, &length) && length > 0);
    assert(!remote_write_add(&encoder, "test", NULL, 2));
    assert(!remote_write_finish(&encoder, &length) && length == 0);
    assert(!remote_write_label_valid(NULL));
    assert(!remote_write_url_valid(NULL));

    const char *invalid_names[] = {NULL, "", "1test", "a-b", "x.y", "white space", "bad\nname"};
    for (size_t i = 0; i < sizeof(invalid_names) / sizeof(invalid_names[0]); i++) {
        assert(remote_write_begin(&encoder, buffer, sizeof(buffer), "a", "b", 1));
        assert(!remote_write_add(&encoder, invalid_names[i], NULL, 1));
        assert(!remote_write_finish(&encoder, &length) && length == 0);
    }
    char long_name[129];
    memset(long_name, 'a', sizeof(long_name) - 1);
    long_name[sizeof(long_name) - 1] = '\0';
    assert(remote_write_begin(&encoder, buffer, sizeof(buffer), "a", "b", 1));
    assert(!remote_write_add(&encoder, long_name, NULL, 1));
    long_name[127] = '\0';
    assert(remote_write_begin(&encoder, buffer, sizeof(buffer), "a", "b", 1));
    assert(remote_write_add(&encoder, long_name, NULL, 1));
    assert(remote_write_finish(&encoder, &length));
    assert(remote_write_begin(&encoder, buffer, sizeof(buffer), "a", "b", 1));
    assert(!remote_write_add(&encoder, "test", "", 1));

    /* Every undersized capacity must fail without touching either canary. */
    assert(remote_write_begin(&encoder, buffer, sizeof(buffer), "a", "b", 1));
    assert(remote_write_add(&encoder, "test", NULL, 1));
    const size_t required = encoder.length;
    for (size_t capacity = 0; capacity <= required; capacity++) {
        memset(buffer, 0xa5, sizeof(buffer));
        bool success = remote_write_begin(&encoder, buffer + 1, capacity, "a", "b", 1);
        if (success) success = remote_write_add(&encoder, "test", NULL, 1);
        if (success) success = remote_write_finish(&encoder, &length);
        else assert(!remote_write_finish(&encoder, &length) && length == 0);
        assert(success == (capacity == required));
        assert(buffer[0] == 0xa5 && buffer[capacity + 1] == 0xa5);
    }

    set_normal_fixture();
    assert(remote_write_begin(&encoder, buffer, 11, "a", "b", 1));
    assert(prometheus_metrics_visit(encode_sample, &encoder) == ESP_FAIL);
    assert(!remote_write_finish(&encoder, &length) && length == 0);
    set_normal_fixture();
    lock_available = false;
    assert(remote_write_begin(&encoder, buffer, sizeof(buffer), "a", "b", 1));
    assert(prometheus_metrics_visit(encode_sample, &encoder) != ESP_OK);
    assert(!remote_write_finish(&encoder, &length) && length == 0);
    puts("ok");
}

int main(int argc, char **argv)
{
    assert(argc >= 2);
    if (strcmp(argv[1], "fixture") == 0) {
        assert(argc == 3);
        fixture_pair(argv[2]);
    } else if (strcmp(argv[1], "scalar") == 0) {
        assert(argc == 4);
        uint8_t buffer[512];
        remote_write_encoder_t encoder;
        assert(remote_write_begin(&encoder, buffer, sizeof(buffer), "a", "b", strtoll(argv[3], NULL, 10)));
        assert(remote_write_add(&encoder, "test:value", "internet", strtod(argv[2], NULL)));
        size_t length;
        assert(remote_write_finish(&encoder, &length));
        assert(fwrite(buffer, 1, length, stdout) == length);
    } else if (strcmp(argv[1], "literal") == 0) {
        assert(argc == 3);
        const size_t payload = (size_t)strtoul(argv[2], NULL, 10);
        assert(payload > 0 && payload <= 65537);
        uint8_t *buffer = malloc(payload + 10);
        assert(buffer != NULL);
        for (size_t i = 0; i < payload; i++) buffer[10 + i] = (uint8_t)(i * 37 + 11);
        remote_write_encoder_t encoder = {.data = buffer, .capacity = payload + 10, .length = payload + 10};
        size_t length;
        assert(remote_write_finish(&encoder, &length));
        assert(fwrite(buffer, 1, length, stdout) == length);
        free(buffer);
    } else if (strcmp(argv[1], "max_labels") == 0) {
        set_normal_fixture();
        char job[REMOTE_WRITE_LABEL_MAX + 1];
        char instance[REMOTE_WRITE_LABEL_MAX + 1];
        memset(job, 'j', sizeof(job) - 1);
        memset(instance, 'i', sizeof(instance) - 1);
        job[sizeof(job) - 1] = instance[sizeof(instance) - 1] = '\0';
        uint8_t buffer[REMOTE_WRITE_BUFFER_SIZE];
        remote_write_encoder_t encoder;
        assert(remote_write_begin(&encoder, buffer, sizeof(buffer), job, instance, SAMPLE_TIMESTAMP_MS));
        assert(prometheus_metrics_visit(encode_sample, &encoder) == ESP_OK);
        size_t length;
        assert(remote_write_finish(&encoder, &length));
        assert(fwrite(buffer, 1, length, stdout) == length);
    } else if (strcmp(argv[1], "label") == 0) {
        assert(argc == 3);
        printf("%d\n", remote_write_label_valid(argv[2]));
    } else if (strcmp(argv[1], "url") == 0) {
        assert(argc == 3);
        printf("%d\n", remote_write_url_valid(argv[2]));
    } else if (strcmp(argv[1], "policy") == 0) {
        assert(argc == 3);
        printf("%d\n", remote_write_retryable(atoi(argv[2])));
    } else if (strcmp(argv[1], "backoff") == 0) {
        assert(argc == 3);
        printf("%u\n", remote_write_backoff_seconds((unsigned)strtoul(argv[2], NULL, 10)));
    } else if (strcmp(argv[1], "api") == 0) {
        api_edges();
    } else {
        assert(!"unknown scenario");
    }
    return 0;
}
