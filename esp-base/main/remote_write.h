#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define REMOTE_WRITE_LABEL_MAX 63
#define REMOTE_WRITE_BUFFER_SIZE 8192

/* Bounded Prometheus remote_write v1 encoder. No allocation or dependencies.
 * Snappy uses a single literal (valid block format, no compression savings). */
typedef struct {
    uint8_t *data;
    size_t capacity;
    size_t length;
    const char *job;
    const char *instance;
    int64_t timestamp_ms;
    bool failed;
    bool finished;
} remote_write_encoder_t;

bool remote_write_begin(remote_write_encoder_t *encoder, uint8_t *buffer, size_t capacity,
                        const char *job, const char *instance, int64_t timestamp_ms);
bool remote_write_add(remote_write_encoder_t *encoder, const char *name, const char *target, double value);
bool remote_write_finish(remote_write_encoder_t *encoder, size_t *length);
bool remote_write_label_valid(const char *label);
bool remote_write_url_valid(const char *url);
bool remote_write_retryable(int status); /* 0 means transport failure. */
unsigned remote_write_backoff_seconds(unsigned consecutive_failures);
