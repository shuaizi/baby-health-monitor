#include "remote_write.h"

#include <float.h>
#include <math.h>
#include <string.h>

_Static_assert(sizeof(double) == 8 && DBL_MANT_DIG == 53, "remote_write requires IEEE float64");

/* 5-byte uint32 Snappy size + tag + up to 4 literal-length bytes. */
#define PREFIX_RESERVE 10

static size_t varint_size(uint64_t value)
{
    size_t size = 1;
    while (value >= 128) { size++; value >>= 7; }
    return size;
}

static void byte(remote_write_encoder_t *e, uint8_t value)
{
    if (e->failed) return;
    if (e->length == e->capacity) { e->failed = true; return; }
    e->data[e->length++] = value;
}

static void varint(remote_write_encoder_t *e, uint64_t value)
{
    while (value >= 128) { byte(e, (uint8_t)(value | 0x80)); value >>= 7; }
    byte(e, (uint8_t)value);
}

static void bytes(remote_write_encoder_t *e, const void *data, size_t size)
{
    if (e->failed) return;
    if (size > e->capacity - e->length) { e->failed = true; return; }
    memcpy(e->data + e->length, data, size);
    e->length += size;
}

static size_t string_size(const char *value)
{
    size_t length = strlen(value);
    return 1 + varint_size(length) + length;
}

static size_t label_size(const char *name, const char *value)
{
    size_t inner = string_size(name) + string_size(value);
    return 1 + varint_size(inner) + inner;
}

static void string_field(remote_write_encoder_t *e, uint8_t tag, const char *value)
{
    byte(e, tag);
    varint(e, strlen(value));
    bytes(e, value, strlen(value));
}

static void label(remote_write_encoder_t *e, const char *name, const char *value)
{
    byte(e, 0x0a); /* TimeSeries.labels */
    varint(e, string_size(name) + string_size(value));
    string_field(e, 0x0a, name);
    string_field(e, 0x12, value);
}

bool remote_write_label_valid(const char *value)
{
    if (value == NULL || value[0] == '\0') return false;
    size_t i = 0;
    for (; value[i] != '\0'; i++) {
        unsigned char c = (unsigned char)value[i];
        if (i >= REMOTE_WRITE_LABEL_MAX || !((c >= 'a' && c <= 'z') ||
            (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '_' || c == '-' || c == '.' || c == ':')) return false;
    }
    return true;
}

bool remote_write_url_valid(const char *url)
{
    /* Keep the token within Grafana Cloud: no redirects, userinfo, query,
     * fragment, custom port, or non-TLS endpoint is accepted. */
    if (url == NULL || strncmp(url, "https://", 8) != 0 || strlen(url) > 255) return false;
    const char *host = url + 8;
    const char *slash = strchr(host, '/');
    static const char suffix[] = ".grafana.net";
    if (slash == NULL || strcmp(slash, "/api/prom/push") != 0) return false;
    size_t length = (size_t)(slash - host);
    if (length <= sizeof(suffix) - 1 ||
        memcmp(slash - (sizeof(suffix) - 1), suffix, sizeof(suffix) - 1) != 0) return false;
    for (const char *p = host; p < slash; p++) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '.')) return false;
    }
    return true;
}

bool remote_write_begin(remote_write_encoder_t *e, uint8_t *buffer, size_t capacity,
                        const char *job, const char *instance, int64_t timestamp_ms)
{
    if (e == NULL) return false;
    *e = (remote_write_encoder_t){.data = buffer, .capacity = capacity,
        .length = PREFIX_RESERVE, .job = job, .instance = instance, .timestamp_ms = timestamp_ms};
    e->failed = buffer == NULL || capacity <= PREFIX_RESERVE || capacity > UINT32_MAX ||
        timestamp_ms <= 0 || !remote_write_label_valid(job) || !remote_write_label_valid(instance);
    return !e->failed;
}

bool remote_write_add(remote_write_encoder_t *e, const char *name, const char *target, double value)
{
    if (e == NULL || e->failed || e->finished) return false;
    /* Metric names come from the shared exporter, not user input. */
    if (name == NULL || strlen(name) > 127 || name[0] == '\0' ||
        (target != NULL && !remote_write_label_valid(target))) { e->failed = true; return false; }
    for (size_t i = 0; name[i]; i++) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':' ||
            (i > 0 && c >= '0' && c <= '9'))) { e->failed = true; return false; }
    }
    size_t sample_size = 9 + 1 + varint_size((uint64_t)e->timestamp_ms);
    size_t series_size = label_size("__name__", name) + label_size("instance", e->instance) +
        label_size("job", e->job) + (target ? label_size("target", target) : 0) +
        1 + varint_size(sample_size) + sample_size;
    byte(e, 0x0a); /* WriteRequest.timeseries */
    varint(e, series_size);
    /* Labels MUST be lexicographically sorted. */
    label(e, "__name__", name);
    label(e, "instance", e->instance);
    label(e, "job", e->job);
    if (target != NULL) label(e, "target", target);
    byte(e, 0x12); /* TimeSeries.samples */
    varint(e, sample_size);
    byte(e, 0x09); /* Sample.value: fixed64 little endian */
    uint64_t bits;
    if (!isfinite(value)) bits = UINT64_C(0x7ff8000000000000); /* Ordinary NaN, not stale marker. */
    else memcpy(&bits, &value, sizeof(bits));
    for (unsigned i = 0; i < 8; i++) byte(e, (uint8_t)(bits >> (8 * i)));
    byte(e, 0x10); /* Sample.timestamp: int64 milliseconds, NOT seconds/sint64 */
    varint(e, (uint64_t)e->timestamp_ms);
    return !e->failed;
}

bool remote_write_finish(remote_write_encoder_t *e, size_t *length)
{
    if (length == NULL) return false;
    *length = 0;
    if (e == NULL || e->failed || e->finished || e->length <= PREFIX_RESERVE) return false;
    size_t payload = e->length - PREFIX_RESERVE;
    uint8_t header[PREFIX_RESERVE];
    remote_write_encoder_t prefix = {.data = header, .capacity = sizeof(header)};
    varint(&prefix, payload);
    if (payload <= 60) byte(&prefix, (uint8_t)((payload - 1) << 2));
    else {
        uint32_t size_minus_one = (uint32_t)(payload - 1);
        unsigned width = 1;
        while (width < 4 && (size_minus_one >> (8 * width)) != 0) width++;
        byte(&prefix, (uint8_t)((59 + width) << 2));
        for (unsigned i = 0; i < width; i++) byte(&prefix, (uint8_t)(size_minus_one >> (8 * i)));
    }
    if (prefix.failed) { e->failed = true; return false; }
    memmove(e->data + prefix.length, e->data + PREFIX_RESERVE, payload);
    memcpy(e->data, header, prefix.length);
    e->length = payload + prefix.length;
    e->finished = true;
    *length = e->length;
    return true;
}

bool remote_write_retryable(int status)
{
    return status == 0 || status == 429 || (status >= 500 && status <= 599);
}

unsigned remote_write_backoff_seconds(unsigned failures)
{
    if (failures == 0) return 0;
    if (failures >= 7) return 300;
    return 5U << (failures - 1);
}
