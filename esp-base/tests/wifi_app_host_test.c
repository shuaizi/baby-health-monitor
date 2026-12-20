/* Compile and exercise the production Wi-Fi event handler without hardware. */
#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "../main/wifi_app.c"

const char mock_wifi_event[] = "wifi";
const char mock_ip_event[] = "ip";
static bool critical_active;
static int64_t now_us;
static esp_err_t ap_info_result = ESP_OK;
static unsigned ap_info_calls;
static unsigned connect_calls;
static unsigned registered_events;
static unsigned power_save_calls;
static esp_err_t power_save_result = ESP_OK;
static bool event_allocation_failure;
static unsigned timer_calls;
static bool wifi_started;
static EventBits_t event_bits;
static unsigned waits_for_ip;
static void (*during_ap_info)(void);

void mock_enter_critical(portMUX_TYPE *lock)
{
    (void)lock;
    assert(!critical_active);
    critical_active = true;
}

void mock_exit_critical(portMUX_TYPE *lock)
{
    (void)lock;
    assert(critical_active);
    critical_active = false;
}

void mock_log(const char *tag, const char *format, ...)
{
    (void)tag;
    (void)format;
    assert(!critical_active);
}

int64_t esp_timer_get_time(void)
{
    assert(!critical_active);
    ++timer_calls;
    return now_us;
}

esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t *info)
{
    assert(!critical_active);
    ++ap_info_calls;
    info->rssi = -64;
    if (during_ap_info != NULL) {
        during_ap_info();
    }
    return ap_info_result;
}

esp_err_t esp_wifi_connect(void)
{
    assert(!critical_active);
    ++connect_calls;
    return ESP_OK;
}

const char *esp_err_to_name(esp_err_t error) { (void)error; return "mock"; }
esp_err_t nvs_flash_init(void) { assert(!critical_active); return ESP_OK; }
esp_err_t nvs_flash_erase(void) { assert(!critical_active); return ESP_OK; }
esp_err_t esp_netif_init(void) { assert(!critical_active); return ESP_OK; }
void *esp_netif_create_default_wifi_sta(void) { assert(!critical_active); return NULL; }
esp_err_t esp_event_loop_create_default(void) { assert(!critical_active); return ESP_OK; }
esp_err_t esp_wifi_init(const wifi_init_config_t *config)
{ (void)config; assert(!critical_active); return ESP_OK; }
esp_err_t esp_wifi_set_mode(int mode)
{ assert(mode == WIFI_MODE_STA && !critical_active); return ESP_OK; }
esp_err_t esp_wifi_set_config(int interface, const wifi_config_t *config)
{
    assert(interface == WIFI_IF_STA && !critical_active);
    assert(strcmp((const char *)config->sta.ssid, "test-network") == 0);
    assert(strcmp((const char *)config->sta.password, "test-password") == 0);
    return ESP_OK;
}
esp_err_t esp_wifi_start(void) { assert(!critical_active); wifi_started = true; return ESP_OK; }
esp_err_t esp_wifi_set_ps(int mode)
{
    assert(!critical_active && wifi_started && mode == WIFI_PS_MIN_MODEM);
    ++power_save_calls;
    return power_save_result;
}
esp_err_t esp_event_handler_instance_register(esp_event_base_t base, int32_t id,
    esp_event_handler_t handler, void *arg, esp_event_handler_instance_t *instance)
{
    (void)arg;
    (void)instance;
    assert(!critical_active);
    assert((base == WIFI_EVENT || base == IP_EVENT) && id == ESP_EVENT_ANY_ID);
    assert(handler == event_handler);
    ++registered_events;
    return ESP_OK;
}

static void associate(void)
{
    event_handler(NULL, WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, NULL);
}

static void disconnect(uint8_t reason)
{
    wifi_event_sta_disconnected_t event = {.reason = reason};
    event_handler(NULL, WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &event);
}

static void get_ip(uint8_t host, uint8_t gateway)
{
    ip_event_got_ip_t event = {0};
    const uint8_t ip_bytes[] = {192, 168, 1, host};
    const uint8_t gw_bytes[] = {192, 168, 1, gateway};
    memcpy(&event.ip_info.ip.addr, ip_bytes, sizeof(ip_bytes));
    memcpy(&event.ip_info.gw.addr, gw_bytes, sizeof(gw_bytes));
    event_handler(NULL, IP_EVENT, IP_EVENT_STA_GOT_IP, &event);
}

EventGroupHandle_t xEventGroupCreate(void) { return event_allocation_failure ? NULL : &event_bits; }

EventBits_t xEventGroupSetBits(EventGroupHandle_t group, EventBits_t bits)
{
    assert(!critical_active && group == &event_bits);
    return *group |= bits;
}

EventBits_t xEventGroupClearBits(EventGroupHandle_t group, EventBits_t bits)
{
    assert(!critical_active && group == &event_bits);
    const EventBits_t old = *group;
    *group &= ~bits;
    return old;
}

EventBits_t xEventGroupWaitBits(EventGroupHandle_t group, EventBits_t bits,
    int clear_on_exit, int wait_for_all, uint32_t timeout)
{
    assert(!critical_active && group == &event_bits && bits == IPV4_READY);
    assert(!clear_on_exit && wait_for_all && timeout == portMAX_DELAY);
    if (!(*group & bits)) {
        ++waits_for_ip;
        associate();
        get_ip(2, 1);
    }
    return *group;
}

static wifi_app_snapshot_t snapshot(void)
{
    wifi_app_snapshot_t result;
    memset(&result, 0xff, sizeof(result));
    wifi_app_get_snapshot(&result);
    return result;
}

static void assert_initial(void)
{
    wifi_app_snapshot_t state = snapshot();
    assert(!state.associated && !state.connected && !state.rssi_valid);
    assert(state.rssi_dbm == 0 && state.gateway_ipv4 == 0);
    assert(state.disconnects_total == 0 && state.reconnects_total == 0);
    assert(state.connection_failures_total == 0 && state.connection_generation == 0);
    assert(state.last_disconnect_reason == 0 && state.connected_seconds == 0.0);
    assert(ap_info_calls == 0 && !wifi_app_is_connected());
    char address[16];
    wifi_app_get_ip_string(address, sizeof(address));
    assert(strcmp(address, "0.0.0.0") == 0);
    wifi_app_get_snapshot(NULL);
    wifi_app_get_ip_string(NULL, sizeof(address));
    wifi_app_get_ip_string(address, 0);
}

static void test_lifecycle(void)
{
    assert_initial();
    associate();
    wifi_app_snapshot_t state = snapshot();
    assert(state.associated && !state.connected && state.rssi_valid);
    assert(state.rssi_dbm == -64);
    now_us = 1000000;
    get_ip(2, 1);
    now_us = 4500000;
    state = snapshot();
    assert(state.connected && wifi_app_is_connected());
    assert(state.connected_seconds == 3.5 && state.reconnects_total == 0);
    const uint8_t expected_gateway[] = {192, 168, 1, 1};
    assert(memcmp(&state.gateway_ipv4, expected_gateway, sizeof(expected_gateway)) == 0);
    const uint32_t generation = state.connection_generation;
    char address[16];
    wifi_app_get_ip_string(address, sizeof(address));
    assert(strcmp(address, "192.168.1.2") == 0);
    char short_address[5];
    wifi_app_get_ip_string(short_address, sizeof(short_address));
    assert(strcmp(short_address, "192.") == 0);
    get_ip(2, 1);
    state = snapshot();
    assert(state.connection_generation == generation && state.connected_seconds == 3.5);
    disconnect(WIFI_REASON_AUTH_LEAVE);
    state = snapshot();
    assert(!state.associated && !state.connected && !state.rssi_valid);
    assert(state.disconnects_total == 1 && state.connection_failures_total == 0);
    assert(state.last_disconnect_reason == WIFI_REASON_AUTH_LEAVE);
    assert(state.connection_generation != generation && state.connected_seconds == 0.0);
    assert(state.gateway_ipv4 == 0);
    wifi_app_get_ip_string(address, sizeof(address));
    assert(strcmp(address, "0.0.0.0") == 0);
    disconnect(WIFI_REASON_NO_AP_FOUND);
    state = snapshot();
    assert(state.disconnects_total == 1 && state.connection_failures_total == 1);
    associate();
    now_us = 9000000;
    get_ip(3, 1);
    now_us = 10000000;
    state = snapshot();
    assert(state.reconnects_total == 1 && state.connected_seconds == 1.0);
    assert(connect_calls == 2);
}

static void test_lost_ip(void)
{
    associate();
    now_us = 1000000;
    get_ip(2, 1);
    const uint32_t generation = snapshot().connection_generation;
    event_handler(NULL, IP_EVENT, IP_EVENT_STA_LOST_IP, NULL);
    wifi_app_snapshot_t state = snapshot();
    assert(state.associated && !state.connected && state.rssi_valid);
    assert(state.gateway_ipv4 == 0 && state.connected_seconds == 0.0);
    assert(state.disconnects_total == 0 && state.connection_failures_total == 0);
    assert(state.connection_generation != generation && connect_calls == 0);
    now_us = 5000000;
    get_ip(2, 1);
    state = snapshot();
    assert(state.connected && state.reconnects_total == 1 && state.connected_seconds == 0.0);
}

static void test_changed_addresses(void)
{
    associate();
    now_us = 1000000;
    get_ip(2, 1);
    const uint32_t generation = snapshot().connection_generation;
    now_us = 2000000;
    get_ip(2, 254);
    wifi_app_snapshot_t state = snapshot();
    assert(state.connection_generation != generation && state.reconnects_total == 0);
    assert(state.connected_seconds == 1.0);
    const uint32_t new_generation = state.connection_generation;
    get_ip(3, 254);
    state = snapshot();
    assert(state.connection_generation != new_generation && state.reconnects_total == 0);
    assert(state.connected_seconds == 1.0);
}

static void disconnect_during_rssi(void)
{
    disconnect(WIFI_REASON_AUTH_LEAVE);
}

static void reconnect_during_rssi(void)
{
    disconnect(WIFI_REASON_AUTH_LEAVE);
    associate();
    now_us += 1000000;
    get_ip(3, 1);
}

static void test_stale_rssi(bool reconnect)
{
    associate();
    get_ip(2, 1);
    const uint32_t generation = snapshot().connection_generation;
    during_ap_info = reconnect ? reconnect_during_rssi : disconnect_during_rssi;
    wifi_app_snapshot_t state = snapshot();
    assert(!state.rssi_valid && state.rssi_dbm == 0);
    assert(state.connection_generation != generation && state.disconnects_total == 1);
    assert(state.connected == reconnect && state.associated == reconnect);
    during_ap_info = NULL;
    state = snapshot();
    assert(state.rssi_valid == reconnect);
}

static void test_rssi_unavailable(void)
{
    associate();
    get_ip(2, 1);
    ap_info_result = ESP_FAIL;
    wifi_app_snapshot_t state = snapshot();
    assert(state.connected && state.associated && !state.rssi_valid && state.rssi_dbm == 0);
    ap_info_result = ESP_OK;
    state = snapshot();
    assert(state.rssi_valid && state.rssi_dbm == -64);
}

static void test_retry_limit(void)
{
    event_handler(NULL, WIFI_EVENT, WIFI_EVENT_STA_START, NULL);
    for (unsigned index = 0; index < 15; ++index) {
        disconnect(WIFI_REASON_NO_AP_FOUND);
    }
    assert(connect_calls == 11);
    wifi_app_snapshot_t state = snapshot();
    assert(state.connection_failures_total == 15 && state.disconnects_total == 0);
    associate();
    get_ip(2, 1);
    disconnect(WIFI_REASON_AUTH_LEAVE);
    assert(connect_calls == 12);
    state = snapshot();
    assert(state.disconnects_total == 1 && state.connection_failures_total == 15);
}

static void test_wait_for_ip(void)
{
    const uint32_t first = wifi_app_wait_for_ip();
    assert(wifi_app_wait_for_ip() == first && waits_for_ip == 1);
    event_handler(NULL, IP_EVENT, IP_EVENT_STA_LOST_IP, NULL);
    const uint32_t second = wifi_app_wait_for_ip();
    assert(second != first && waits_for_ip == 2);
    disconnect(WIFI_REASON_AUTH_LEAVE);
    assert(wifi_app_wait_for_ip() != second && waits_for_ip == 3);
    assert(ap_info_calls == 0);
}

static void test_monitor_off(void)
{
    assert_initial();
    test_wait_for_ip();
    disconnect(WIFI_REASON_AUTH_LEAVE);
    disconnect(WIFI_REASON_NO_AP_FOUND);
    associate();
    get_ip(3, 1);
    now_us = 5000000;
    wifi_app_snapshot_t state = snapshot();
    assert(state.connected && state.associated && state.connection_generation != 0);
    assert(!state.rssi_valid && state.rssi_dbm == 0 && ap_info_calls == 0);
    assert(state.disconnects_total == 0 && state.connection_failures_total == 0);
    assert(state.reconnects_total == 0 && state.last_disconnect_reason == 0);
    assert(state.connected_seconds == 0.0 && timer_calls == 0);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    if (strcmp(argv[1], "event_allocation_failure") == 0) {
        event_allocation_failure = true;
        assert(wifi_app_init_sta("test-network", "test-password") == ESP_ERR_NO_MEM);
        assert(!wifi_started && registered_events == 0);
        return 0;
    }
    if (strcmp(argv[1], "power_save_failure") == 0) power_save_result = ESP_FAIL;
    assert(wifi_app_init_sta("test-network", "test-password") == ESP_OK);
    assert(registered_events == 2 && power_save_calls == 1);
    if (strcmp(argv[1], "lifecycle") == 0) test_lifecycle();
    else if (strcmp(argv[1], "lost_ip") == 0) test_lost_ip();
    else if (strcmp(argv[1], "changed_addresses") == 0) test_changed_addresses();
    else if (strcmp(argv[1], "stale_rssi_disconnect") == 0) test_stale_rssi(false);
    else if (strcmp(argv[1], "stale_rssi_reconnect") == 0) test_stale_rssi(true);
    else if (strcmp(argv[1], "rssi_unavailable") == 0) test_rssi_unavailable();
    else if (strcmp(argv[1], "retry_limit") == 0) test_retry_limit();
    else if (strcmp(argv[1], "wait_for_ip") == 0) test_wait_for_ip();
    else if (strcmp(argv[1], "power_save_failure") == 0) test_wait_for_ip();
    else if (strcmp(argv[1], "monitor_off") == 0) test_monitor_off();
    else abort();
    assert(!critical_active);
    return 0;
}
