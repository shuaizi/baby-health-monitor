/* Integration coverage for the five-in-one production snapshot and wire encoder.
 * Reuse mocks without replacing the production metric list or serializer. */
#define main prometheus_fixture_main
#include "prometheus_host_test.c"
#undef main
#include "../main/remote_write.h"

static esp_err_t encode_air_quality_sample(const prometheus_sample_t *sample, void *context)
{
    assert(!lock_held);
    return remote_write_add(context, sample->name, sample->target,
                            sample->is_counter ? (double)sample->counter : sample->value)
        ? ESP_OK : ESP_FAIL;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    if (strcmp(argv[1], "initial") == 0) {
        assert(prometheus_metrics_init() == ESP_OK);
    } else if (strcmp(argv[1], "legacy") == 0) {
        set_normal_fixture();
    } else {
        set_normal_fixture();
        set_air_quality_fixture();
        if (strcmp(argv[1], "compensated") == 0) {
            g_temperature_offset_centi_c = 100;
        } else if (strcmp(argv[1], "offline") == 0) {
            prometheus_server_update_air_quality_reading(NULL, false);
        } else if (strcmp(argv[1], "null_online") == 0) {
            prometheus_server_update_air_quality_reading(NULL, true);
        } else if (strcmp(argv[1], "negative") == 0 || strcmp(argv[1], "recovered") == 0) {
            if (strcmp(argv[1], "recovered") == 0) {
                prometheus_server_update_air_quality_reading(NULL, false);
            }
            const air_quality_sensor_reading_t reading = {6, 0, 362, -1.0f, 26.1f};
            prometheus_server_update_air_quality_reading(&reading, true);
        } else {
            assert(strcmp(argv[1], "normal") == 0 || strcmp(argv[1], "max_labels") == 0);
        }
    }

    char job[REMOTE_WRITE_LABEL_MAX + 1] = "baby-health-monitor";
    char instance[REMOTE_WRITE_LABEL_MAX + 1] = "esp32s3-01";
    if (strcmp(argv[1], "max_labels") == 0) {
        memset(job, 'j', sizeof(job) - 1);
        memset(instance, 'i', sizeof(instance) - 1);
        job[sizeof(job) - 1] = instance[sizeof(instance) - 1] = '\0';
    }
    uint8_t buffer[REMOTE_WRITE_BUFFER_SIZE];
    remote_write_encoder_t encoder;
    assert(remote_write_begin(&encoder, buffer, sizeof(buffer), job, instance,
                              INT64_C(1790769600123)));
    assert(prometheus_metrics_visit(encode_air_quality_sample, &encoder) == ESP_OK);
    assert_snapshot_calls();
    size_t length = 0;
    assert(remote_write_finish(&encoder, &length));
    for (size_t i = 0; i < length; i++) printf("%02x", buffer[i]);
    putchar('\n');
    reset_response();
    export_and_print();
    return 0;
}
