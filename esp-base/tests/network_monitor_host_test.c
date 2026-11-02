/* Drive real production C deterministically; no threads, network, or hardware. */
#include <arpa/inet.h>
#include <assert.h>
#include <math.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "esp_netif.h"
#include "ping/ping_sock.h"

#include "../main/network_monitor.c"

typedef struct {
    esp_ping_config_t config;
    esp_ping_callbacks_t callbacks;
    uint32_t requests;
    uint32_t replies;
    uint32_t rtt_ms;
    bool started;
    bool deleted;
    bool completed;
} fake_session_t;

static fake_session_t sessions[16];
static unsigned session_count;
static unsigned new_calls;
static unsigned start_calls;
static unsigned delete_calls;
static unsigned task_calls;
static esp_err_t new_error = ESP_OK;
static esp_err_t start_error = ESP_OK;
static esp_err_t profile_error = ESP_OK;
static bool time_profile_error_only;
static bool complete_during_start;
static BaseType_t task_result = pdPASS;
static int64_t now_us = 1000000;
static TaskFunction_t captured_task;
static void *monitor_task_arg;
static jmp_buf one_cycle;
static bool driving_task;
static wifi_app_snapshot_t wifi;
static esp_netif_t station_netif;
static bool netif_available = true;
static int netif_index = 2;

int64_t esp_timer_get_time(void) { return now_us; }
const char *esp_err_to_name(esp_err_t error)
{
    return error == ESP_OK ? "ESP_OK" : "MOCK_ERROR";
}

void wifi_app_get_snapshot(wifi_app_snapshot_t *out)
{
    assert(out != NULL);
    *out = wifi;
}

esp_netif_t *esp_netif_get_handle_from_ifkey(const char *key)
{
    assert(strcmp(key, "WIFI_STA_DEF") == 0);
    return netif_available ? &station_netif : NULL;
}

int esp_netif_get_netif_impl_index(esp_netif_t *netif)
{
    assert(netif == &station_netif);
    return netif_index;
}

BaseType_t xTaskCreate(TaskFunction_t task, const char *name, uint32_t stack_size,
                       void *arg, UBaseType_t priority, TaskHandle_t *handle)
{
    assert(task && name && stack_size && priority);
    ++task_calls;
    if (task_result == pdPASS) {
        captured_task = task;
        monitor_task_arg = arg;
        if (handle) {
            *handle = &captured_task;
        }
    }
    return task_result;
}

void vTaskDelay(TickType_t ticks)
{
    assert(driving_task);
    assert(ticks == pdMS_TO_TICKS(CONFIG_BABY_HEALTH_NETWORK_PROBE_INTERVAL_SECONDS * 1000));
    longjmp(one_cycle, 1);
}

void vTaskDelayUntil(TickType_t *last_wake, TickType_t ticks)
{
    assert(last_wake);
    vTaskDelay(ticks);
}

TickType_t xTaskGetTickCount(void) { return (TickType_t)(now_us / 1000); }
void vTaskDelete(TaskHandle_t task) { (void)task; abort(); }

int ip4addr_aton(const char *text, ip4_addr_t *address)
{
    struct in_addr parsed;
    const int result = inet_pton(AF_INET, text, &parsed);
    if (result == 1 && address) {
        address->addr = parsed.s_addr;
    }
    return result == 1;
}

int ipaddr_aton(const char *text, ip_addr_t *address)
{
    const int result = ip4addr_aton(text, address ? &address->u_addr.ip4 : NULL);
    if (result && address) {
        address->type = IPADDR_TYPE_V4;
    }
    return result;
}

esp_err_t esp_ping_new_session(const esp_ping_config_t *config,
                               const esp_ping_callbacks_t *callbacks,
                               esp_ping_handle_t *handle)
{
    ++new_calls;
    assert(config && callbacks && handle);
    assert(config->count == 1);
    assert(config->interval_ms == 0);
    assert(config->timeout_ms == 1000);
    assert(config->interface == 2);
    assert(IP_IS_V4(&config->target_addr));
    assert(ip4_addr_get_u32(ip_2_ip4(&config->target_addr)) != 0);
    assert(callbacks->on_ping_end != NULL);
    if (new_error != ESP_OK) {
        return new_error;
    }
    assert(session_count < sizeof(sessions) / sizeof(sessions[0]));
    fake_session_t *session = &sessions[session_count++];
    session->config = *config;
    session->callbacks = *callbacks;
    *handle = session;
    return ESP_OK;
}

esp_err_t esp_ping_start(esp_ping_handle_t handle)
{
    fake_session_t *session = handle;
    ++start_calls;
    assert(session && !session->deleted && !session->started);
    if (start_error == ESP_OK) {
        session->started = true;
        if (complete_during_start) {
            session->requests = 1;
            session->replies = 1;
            session->rtt_ms = 7;
            session->completed = true;
            session->callbacks.on_ping_end(session, session->callbacks.cb_args);
        }
    }
    return start_error;
}

esp_err_t esp_ping_stop(esp_ping_handle_t handle)
{
    assert(handle != NULL);
    return ESP_OK;
}

esp_err_t esp_ping_delete_session(esp_ping_handle_t handle)
{
    fake_session_t *session = handle;
    ++delete_calls;
    assert(session && !session->deleted);
    session->deleted = true;
    /* IDF deletion is asynchronous; keep the callback args and session alive. */
    return ESP_OK;
}

esp_err_t esp_ping_get_profile(esp_ping_handle_t handle,
                               esp_ping_profile_t profile, void *data, uint32_t size)
{
    fake_session_t *session = handle;
    assert(session && !session->deleted && data && size >= sizeof(uint32_t));
    if (profile_error != ESP_OK && (!time_profile_error_only || profile == ESP_PING_PROF_TIMEGAP)) {
        return profile_error;
    }
    uint32_t value;
    switch (profile) {
    case ESP_PING_PROF_REQUEST: value = session->requests; break;
    case ESP_PING_PROF_REPLY: value = session->replies; break;
    case ESP_PING_PROF_TIMEGAP: value = session->rtt_ms; break;
    default: abort();
    }
    memcpy(data, &value, sizeof(value));
    return ESP_OK;
}

static void run_cycle(void)
{
    assert(captured_task != NULL);
    driving_task = true;
    if (setjmp(one_cycle) == 0) {
        captured_task(monitor_task_arg);
        abort();
    }
    driving_task = false;
}

static void finish(unsigned index, uint32_t requests, uint32_t replies, uint32_t rtt_ms)
{
    assert(index < session_count);
    fake_session_t *session = &sessions[index];
    assert(session->started && !session->completed && !session->deleted);
    session->requests = requests;
    session->replies = replies;
    session->rtt_ms = rtt_ms;
    session->completed = true;
    if (replies && session->callbacks.on_ping_success) {
        session->callbacks.on_ping_success(session, session->callbacks.cb_args);
    } else if (!replies && session->callbacks.on_ping_timeout) {
        session->callbacks.on_ping_timeout(session, session->callbacks.cb_args);
    }
    session->callbacks.on_ping_end(session, session->callbacks.cb_args);
    assert(session->deleted);
}

static network_monitor_snapshot_t snapshot(void)
{
    const unsigned previous_new_calls = new_calls;
    const unsigned previous_start_calls = start_calls;
    network_monitor_snapshot_t result;
    memset(&result, 0xa5, sizeof(result));
    network_monitor_get_snapshot(&result);
    assert(new_calls == previous_new_calls && start_calls == previous_start_calls);
    return result;
}

static void assert_unknown(const network_probe_snapshot_t *probe)
{
    assert(!probe->valid);
    assert(isnan(probe->rtt_seconds));
}

/* Scenario helpers follow the public Wi-Fi snapshot contract. */
static void connect_wifi(void)
{
    wifi.associated = true;
    wifi.connected = true;
    wifi.connection_generation = 1;
    wifi.gateway_ipv4 = inet_addr("192.168.4.1");
}

static void start_and_round(void)
{
    connect_wifi();
    assert(network_monitor_start() == ESP_OK);
    assert(task_calls == 1);
    run_cycle();
}

static void test_disabled(void)
{
    connect_wifi();
    assert(network_monitor_start() == ESP_OK);
    assert(task_calls == 0);
    const network_monitor_snapshot_t result = snapshot();
    assert(!result.enabled);
    assert_unknown(&result.probes[NETWORK_PROBE_GATEWAY]);
    assert_unknown(&result.probes[NETWORK_PROBE_INTERNET]);
    assert(new_calls == 0);
}

static void test_no_wifi(void)
{
    assert(network_monitor_start() == ESP_OK);
    run_cycle();
    const network_monitor_snapshot_t result = snapshot();
    assert(result.enabled);
    assert(new_calls == 0);
    for (unsigned i = 0; i < NETWORK_PROBE_COUNT; ++i) {
        assert_unknown(&result.probes[i]);
        assert(isnan(result.probes[i].result_age_seconds));
        assert(result.probes[i].attempts_total == 0);
        assert(result.probes[i].errors_total == 0);
    }
}

static void test_parallel(void)
{
    start_and_round();
    assert(new_calls == 2 && start_calls == 2 && session_count == 2);
    assert(sessions[0].config.target_addr.u_addr.ip4.addr == wifi.gateway_ipv4);
    assert(sessions[1].config.target_addr.u_addr.ip4.addr == inet_addr("114.114.114.114"));
    const network_monitor_snapshot_t result = snapshot();
    for (unsigned i = 0; i < NETWORK_PROBE_COUNT; ++i) {
        assert(result.probes[i].configured && result.probes[i].in_flight);
        assert_unknown(&result.probes[i]);
    }
}

static void test_success(void)
{
    start_and_round();
    finish(0, 1, 1, 37);
    network_monitor_snapshot_t result = snapshot();
    network_probe_snapshot_t probe = result.probes[NETWORK_PROBE_GATEWAY];
    assert(probe.valid && probe.success && !probe.in_flight);
    assert(probe.attempts_total == 1 && probe.replies_total == 1 && probe.errors_total == 0);
    assert(fabs(probe.rtt_seconds - 0.037) < 0.0000001);
    assert(probe.result_age_seconds == 0);
    assert(result.probes[NETWORK_PROBE_INTERNET].in_flight);
    finish(1, 1, 1, 200);
    now_us += 10000000;
    run_cycle();
    finish(2, 1, 1, 12);
    result = snapshot();
    assert(result.probes[NETWORK_PROBE_GATEWAY].attempts_total == 2);
    assert(result.probes[NETWORK_PROBE_GATEWAY].replies_total == 2);
    assert(fabs(result.probes[NETWORK_PROBE_GATEWAY].rtt_seconds - 0.012) < 0.0000001);
}

static void test_timeout(void)
{
    start_and_round();
    finish(0, 1, 0, 1000);
    const network_monitor_snapshot_t result = snapshot();
    const network_probe_snapshot_t probe = result.probes[NETWORK_PROBE_GATEWAY];
    assert(probe.valid && !probe.success && !probe.in_flight);
    assert(probe.attempts_total == 1 && probe.replies_total == 0 && probe.errors_total == 0);
    assert(isnan(probe.rtt_seconds));
    assert(probe.result_age_seconds == 0);
}

static void test_busy(void)
{
    start_and_round();
    run_cycle();
    run_cycle();
    assert(session_count == 2 && start_calls == 2);
    const network_monitor_snapshot_t result = snapshot();
    assert(result.probes[0].in_flight && result.probes[1].in_flight);
    assert(result.probes[0].errors_total == 0 && result.probes[1].errors_total == 0);
}

static void test_gateway_change(void)
{
    start_and_round();
    finish(0, 1, 1, 20);
    wifi.gateway_ipv4 = inet_addr("192.168.4.254");
    const network_monitor_snapshot_t old = snapshot();
    assert_unknown(&old.probes[NETWORK_PROBE_GATEWAY]);
    run_cycle();
    assert(session_count == 3);
    assert(sessions[2].config.target_addr.u_addr.ip4.addr == wifi.gateway_ipv4);
    finish(2, 1, 1, 14);
    const network_monitor_snapshot_t current = snapshot();
    assert(current.probes[NETWORK_PROBE_GATEWAY].valid);
    assert(current.probes[NETWORK_PROBE_GATEWAY].attempts_total == 2);
}

static void test_late_callback(void)
{
    start_and_round();
    ++wifi.connection_generation;
    finish(0, 1, 1, 20);
    network_monitor_snapshot_t result = snapshot();
    assert_unknown(&result.probes[NETWORK_PROBE_GATEWAY]);
    assert(!result.probes[NETWORK_PROBE_GATEWAY].in_flight);
    /* Actual wire counters remain cumulative even when the old result is stale. */
    assert(result.probes[NETWORK_PROBE_GATEWAY].attempts_total == 1);
    assert(result.probes[NETWORK_PROBE_GATEWAY].replies_total == 1);
    run_cycle();
    finish(2, 1, 1, 19);
    result = snapshot();
    assert(result.probes[NETWORK_PROBE_GATEWAY].valid);
    assert(result.probes[NETWORK_PROBE_GATEWAY].success);
}

static void test_disconnect(void)
{
    start_and_round();
    finish(0, 1, 1, 20);
    wifi.connected = false;
    wifi.associated = false;
    const network_monitor_snapshot_t result = snapshot();
    assert_unknown(&result.probes[NETWORK_PROBE_GATEWAY]);
    assert(result.probes[NETWORK_PROBE_GATEWAY].attempts_total == 1);
    run_cycle();
    assert(session_count == 2);
}

static void test_expiry(void)
{
    start_and_round();
    finish(0, 1, 1, 20);
    now_us += 21000000;
    network_monitor_snapshot_t result = snapshot();
    assert(result.probes[NETWORK_PROBE_GATEWAY].valid);
    assert(fabs(result.probes[NETWORK_PROBE_GATEWAY].result_age_seconds - 21.0) < 0.000001);
    ++now_us;
    result = snapshot();
    assert_unknown(&result.probes[NETWORK_PROBE_GATEWAY]);
    assert(result.probes[NETWORK_PROBE_GATEWAY].attempts_total == 1);
    assert(session_count == 2);
}

static void assert_error_without_loss(network_monitor_snapshot_t result, unsigned target)
{
    assert_unknown(&result.probes[target]);
    assert(result.probes[target].errors_total == 1);
    assert(result.probes[target].attempts_total == 0);
    assert(result.probes[target].replies_total == 0);
    assert(!result.probes[target].in_flight);
}

static void test_resource_error(const char *kind)
{
    if (strcmp(kind, "new_error") == 0) {
        new_error = ESP_ERR_NO_MEM;
    } else {
        start_error = ESP_FAIL;
    }
    start_and_round();
    const network_monitor_snapshot_t result = snapshot();
    assert_error_without_loss(result, NETWORK_PROBE_GATEWAY);
    assert_error_without_loss(result, NETWORK_PROBE_INTERNET);
    if (new_error != ESP_OK) {
        assert(start_calls == 0 && delete_calls == 0);
    } else {
        assert(start_calls == 2 && delete_calls == 2);
    }
    new_error = ESP_OK;
    start_error = ESP_OK;
    run_cycle();
    assert(start_calls >= 2);
    assert(snapshot().probes[NETWORK_PROBE_GATEWAY].in_flight);
}

static void test_profile_error(void)
{
    start_and_round();
    profile_error = ESP_FAIL;
    finish(0, 1, 1, 20);
    assert_error_without_loss(snapshot(), NETWORK_PROBE_GATEWAY);
}

static void test_rtt_profile_error(void)
{
    start_and_round();
    profile_error = ESP_FAIL;
    time_profile_error_only = true;
    finish(0, 1, 1, 20);
    const network_monitor_snapshot_t result = snapshot();
    const network_probe_snapshot_t probe = result.probes[NETWORK_PROBE_GATEWAY];
    assert_unknown(&probe);
    assert(probe.errors_total == 1);
    assert(probe.attempts_total == 1 && probe.replies_total == 1);
    assert(!probe.in_flight);
}

static void test_fast_callback(void)
{
    complete_during_start = true;
    start_and_round();
    const network_monitor_snapshot_t result = snapshot();
    assert(delete_calls == 2);
    for (unsigned i = 0; i < NETWORK_PROBE_COUNT; ++i) {
        assert(result.probes[i].valid && result.probes[i].success);
        assert(!result.probes[i].in_flight);
        assert(result.probes[i].attempts_total == 1 && result.probes[i].replies_total == 1);
    }
}

static void test_keep_last_sample(void)
{
    start_and_round();
    finish(0, 1, 1, 20);
    now_us += 10000000;
    run_cycle();
    network_monitor_snapshot_t result = snapshot();
    const network_probe_snapshot_t probe = result.probes[NETWORK_PROBE_GATEWAY];
    assert(probe.in_flight && probe.valid && probe.success);
    assert(fabs(probe.rtt_seconds - 0.02) < 0.000001);
    assert(probe.result_age_seconds == 10.0);
    finish(2, 1, 0, 1000);
    result = snapshot();
    assert(result.probes[NETWORK_PROBE_GATEWAY].valid);
    assert(!result.probes[NETWORK_PROBE_GATEWAY].success);
    assert(isnan(result.probes[NETWORK_PROBE_GATEWAY].rtt_seconds));
    assert(result.probes[NETWORK_PROBE_GATEWAY].attempts_total == 2);
    assert(result.probes[NETWORK_PROBE_GATEWAY].replies_total == 1);
}

static void test_late_gateway_result(void)
{
    start_and_round();
    wifi.gateway_ipv4 = inet_addr("192.168.4.254");
    run_cycle();
    assert(session_count == 2); /* Old gateway probe still owns its context. */
    finish(0, 1, 1, 20);
    const network_monitor_snapshot_t result = snapshot();
    assert_unknown(&result.probes[NETWORK_PROBE_GATEWAY]);
    run_cycle();
    assert(sessions[2].config.target_addr.u_addr.ip4.addr == wifi.gateway_ipv4);
}

static void test_inconsistent_counts(void)
{
    start_and_round();
    finish(0, 1, 2, 20);
    assert_error_without_loss(snapshot(), NETWORK_PROBE_GATEWAY);
}

static void test_send_error(void)
{
    start_and_round();
    finish(0, 0, 0, 1000);
    assert_error_without_loss(snapshot(), NETWORK_PROBE_GATEWAY);
}

static void test_no_gateway(void)
{
    connect_wifi();
    wifi.gateway_ipv4 = 0;
    assert(network_monitor_start() == ESP_OK);
    run_cycle();
    assert(session_count == 1);
    assert(sessions[0].config.target_addr.u_addr.ip4.addr == inet_addr("114.114.114.114"));
    const network_monitor_snapshot_t result = snapshot();
    assert(!result.probes[NETWORK_PROBE_GATEWAY].configured);
    assert_unknown(&result.probes[NETWORK_PROBE_GATEWAY]);
    assert(result.probes[NETWORK_PROBE_GATEWAY].errors_total == 0);
}

static void test_gateway_only(void)
{
    start_and_round();
    assert(session_count == 1);
    assert(sessions[0].config.target_addr.u_addr.ip4.addr == wifi.gateway_ipv4);
    const network_monitor_snapshot_t result = snapshot();
    assert(!result.probes[NETWORK_PROBE_INTERNET].configured);
    assert_unknown(&result.probes[NETWORK_PROBE_INTERNET]);
}

static void test_invalid_target(void)
{
    connect_wifi();
    assert(network_monitor_start() == ESP_ERR_INVALID_ARG);
    assert(task_calls == 0 && new_calls == 0);
    const network_monitor_snapshot_t result = snapshot();
    assert(!result.enabled);
    assert_unknown(&result.probes[NETWORK_PROBE_GATEWAY]);
    assert_unknown(&result.probes[NETWORK_PROBE_INTERNET]);
}

static void test_netif_error(bool missing)
{
    netif_available = !missing;
    netif_index = missing ? 2 : 0;
    start_and_round();
    assert(new_calls == 0);
    const network_monitor_snapshot_t result = snapshot();
    assert_error_without_loss(result, NETWORK_PROBE_GATEWAY);
    assert_error_without_loss(result, NETWORK_PROBE_INTERNET);
}

static void test_idempotent(void)
{
    assert(network_monitor_start() == ESP_OK);
    assert(network_monitor_start() == ESP_OK);
    assert(task_calls == 1);
}

static void test_task_error(void)
{
    task_result = pdFAIL;
    assert(network_monitor_start() == ESP_ERR_NO_MEM);
    task_result = pdPASS;
    assert(network_monitor_start() == ESP_OK);
    assert(task_calls == 2);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    const char *scenario = argv[1];
    if (strcmp(scenario, "disabled") == 0) test_disabled();
    else if (strcmp(scenario, "no_wifi") == 0) test_no_wifi();
    else if (strcmp(scenario, "parallel") == 0) test_parallel();
    else if (strcmp(scenario, "success") == 0) test_success();
    else if (strcmp(scenario, "timeout") == 0) test_timeout();
    else if (strcmp(scenario, "busy") == 0) test_busy();
    else if (strcmp(scenario, "gateway_change") == 0) test_gateway_change();
    else if (strcmp(scenario, "late_callback") == 0) test_late_callback();
    else if (strcmp(scenario, "disconnect") == 0) test_disconnect();
    else if (strcmp(scenario, "expiry") == 0) test_expiry();
    else if (strcmp(scenario, "new_error") == 0 || strcmp(scenario, "start_error") == 0)
        test_resource_error(scenario);
    else if (strcmp(scenario, "profile_error") == 0) test_profile_error();
    else if (strcmp(scenario, "rtt_profile_error") == 0) test_rtt_profile_error();
    else if (strcmp(scenario, "fast_callback") == 0) test_fast_callback();
    else if (strcmp(scenario, "keep_last_sample") == 0) test_keep_last_sample();
    else if (strcmp(scenario, "late_gateway_result") == 0) test_late_gateway_result();
    else if (strcmp(scenario, "inconsistent_counts") == 0) test_inconsistent_counts();
    else if (strcmp(scenario, "send_error") == 0) test_send_error();
    else if (strcmp(scenario, "no_gateway") == 0) test_no_gateway();
    else if (strcmp(scenario, "gateway_only") == 0) test_gateway_only();
    else if (strcmp(scenario, "invalid_target") == 0) test_invalid_target();
    else if (strcmp(scenario, "netif_missing") == 0) test_netif_error(true);
    else if (strcmp(scenario, "netif_index_error") == 0) test_netif_error(false);
    else if (strcmp(scenario, "idempotent") == 0) test_idempotent();
    else if (strcmp(scenario, "task_error") == 0) test_task_error();
    else abort();
    return 0;
}
