| Supported Targets | ESP32 | ESP32-C2 | ESP32-C3 | ESP32-C5 | ESP32-C6 | ESP32-C61 | ESP32-H2 | ESP32-H21 | ESP32-H4 | ESP32-P4 | ESP32-S2 | ESP32-S3 | Linux |
| ----------------- | ----- | -------- | -------- | -------- | -------- | --------- | -------- | --------- | -------- | -------- | -------- | -------- | ----- |

# Baby Health Monitor

ESP32-S3 firmware that reads a five-in-one air-quality sensor over UART by
default, optionally displays readings on an SSD1306 OLED, and reports
measurements over **Bluetooth Low Energy (NimBLE GATT)** by default to a nearby
laptop running [`../monitoring/ble-bridge/bridge.py`](../monitoring/ble-bridge/README.md)
(live terminal output, local web dashboard, and Prometheus `/metrics` for
Grafana Alloy / Grafana Cloud). Wi-Fi HTTP `/metrics` and direct HTTPS
`remote_write` to Grafana Cloud remain available as a `menuconfig` transport
choice (`BABY_HEALTH_TRANSPORT_WIFI`), and the legacy TVOC301 UART driver
remains available as a sensor choice. The project targets ESP-IDF 6.0.2.

(See the README.md file in the upper level 'examples' directory for more information about examples.)

## How to use example

Run the commands from `esp-base` with ESP-IDF activated. A plain `idf.py build`
keeps an existing `sdkconfig` (including pre-BLE Wi-Fi configurations) and
defaults to BLE only on a fresh checkout. To use both transports, use the
separate build/config pairs below. Do not change transport in a config holding
credentials: Kconfig removes hidden values. A conflicting transport profile is
rejected before ESP-IDF rewrites the config. Back up local settings before upgrading.
Keep the same `-B` and `-D SDKCONFIG` options for menuconfig, build and flash.

### Bluetooth LE reporting to a laptop (default)

By default (`CONFIG_BABY_HEALTH_TRANSPORT_BLE=y`), the board advertises a
read-only NimBLE GATT service (`8f9a1c20-5b7e-4d3a-9e61-2c4b7a1d0e01`) as
`BabyHealth-XXXX` and sends 18-byte notifications every 5 seconds (configurable
in **Baby Health Monitor**). The BLE image does not embed Wi-Fi or Grafana
credentials. Flashing it does not erase data saved by a previous firmware in NVS.

To try BLE without touching the original Wi-Fi configuration:

```sh
idf.py -B build-ble -D SDKCONFIG=sdkconfig.ble -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.ble.defaults' build
idf.py -B build-ble -D SDKCONFIG=sdkconfig.ble -p YOUR_SERIAL_PORT flash monitor
```

On ESP32-S3, the BLE profile uses the main crystal for modem sleep. If reusing
an old BLE config, check that `CONFIG_BT_CTRL_MAIN_XTAL_PU_DURING_LIGHT_SLEEP=y`
in addition to PM and tickless idle. Enable it in `menuconfig` if needed;
otherwise the controller holds a lock that blocks automatic light sleep.
Set the sensor type and temperature offset separately for each config.

On your macOS/Linux laptop, run [`../monitoring/ble-bridge/bridge.py`](../monitoring/ble-bridge/README.md)
to view live terminal output, open the local web dashboard at
`http://127.0.0.1:9464/`, and optionally add `--cloud-push` to batch BLE
measurements every 60 seconds with SQLite-backed replay. Grafana Alloy can
still scrape `/metrics` instead. Use only one writer per job/instance.

### Local Wi-Fi configuration (optional alternative transport)

If you already have the original Wi-Fi `sdkconfig`, keep using `idf.py build`
with the original `build/` directory. For a **new**, isolated Wi-Fi profile:

```sh
idf.py -B build-wifi -D SDKCONFIG=sdkconfig.wifi -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.wifi.defaults' menuconfig
idf.py -B build-wifi -D SDKCONFIG=sdkconfig.wifi build
# When ready to program the board:
idf.py -B build-wifi -D SDKCONFIG=sdkconfig.wifi -p YOUR_SERIAL_PORT flash
```

In **Baby Health Monitor**, set **Wi-Fi SSID (2.4 GHz)** and **Wi-Fi password**.
The SSID and password are read through `CONFIG_BABY_HEALTH_WIFI_SSID` and
`CONFIG_BABY_HEALTH_WIFI_PASSWORD`; there are no network credentials in C source.
An empty SSID skips Wi-Fi and the HTTP server, but sensor and display processing
continue. An empty password is supported for an open network.

Only public defaults belong in source control. Local `sdkconfig`,
`sdkconfig.ble`, `sdkconfig.wifi`, their `.old` backups and all three
build directories above are Git-ignored.

**Credential safety:** `sdkconfig` and firmware binaries still contain the
credentials in plaintext; ignoring files prevents Git disclosure, not device
extraction. Do not share your local configuration or firmware. Running
`idf.py save-defconfig` after entering credentials can copy them into
`sdkconfig.defaults`: reset both Wi-Fi values to empty before committing that
file. The same warning applies to the cloud token below. After `idf.py fullclean`
the local `sdkconfig` is retained, but operations
that recreate/reset it require checking or entering credentials again.

### Low-power Wi-Fi operation

The ESP32-S3 stays associated using `WIFI_PS_MIN_MODEM`. With
`CONFIG_PM_ENABLE=y` and `CONFIG_FREERTOS_USE_TICKLESS_IDLE=y`, the application
configures dynamic frequency scaling (40–160 MHz with the current defaults)
and automatic light sleep. The local HTTP endpoint stays available. The cloud
task waits for an IP event and sleeps between uploads. HTTP connections can
be reused without periodic TCP keepalive probes.

UART1 uses the crystal clock on ESP32-S3. While waiting for a complete frame
the task blocks light sleep, since waking on a UART byte can lose that byte.
After two valid five-in-one frames, the task allows idle time up to 800 ms
after each frame, reserving 200 ms before the next expected report and
subtracting display/processing time. A timeout resets this estimate. When
the RX lock cannot be created, only frequency scaling is enabled.

Existing `sdkconfig` values override defaults. When upgrading, enable the two
options above, disable `CONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED` and set
`CONFIG_BABY_HEALTH_CLOUD_INTERVAL_SECONDS=60` if using direct push. After
flashing, check the DFS / light-sleep startup log, UART frame cadence and
cloud acceptance messages. Use the COM bridge for logging; native USB can
disconnect during sleep. Compare average current across several upload cycles
with the same sensor, screen, power source and Wi-Fi conditions.

### UART air-quality sensor

In `idf.py menuconfig` -> **Baby Health Monitor -> UART air-quality sensor**,
select one driver:

- **Five-in-one** (`CONFIG_BABY_HEALTH_SENSOR_FIVE_IN_ONE=y`): the default for
  the new module described by the supplied five-in-one protocol. It reports
  VOC, HCHO, eCO₂, temperature and relative humidity.
- **TVOC301** (`CONFIG_BABY_HEALTH_SENSOR_TVOC301=y`): opt-in support for the
  previous module and its existing 9-byte protocol. It is not initialized in
  five-in-one mode. The two drivers do not run together on the same UART.

Existing local `sdkconfig` values take precedence over defaults. Check the
selection with `menuconfig`, then rebuild and flash; do not remove your local
Wi-Fi/cloud configuration to switch sensors.

Both selections use the original wiring and **UART1, 9600 baud, 8N1**:

| ESP32-S3 | Sensor connection |
| --- | --- |
| GPIO18 (UART RX) | Sensor TX |
| GPIO17 (UART TX) | Sensor RX, if connected |
| GND | GND |

The new module pushes readings automatically. Its driver only receives bytes;
it does not transmit requests or configuration commands. GPIO17 is retained in
the UART configuration for the existing wiring, but the new protocol does not
require ESP32 TX to sensor RX for sampling.

**Power and logic levels are different requirements.** The supplied protocol
does not specify the module's rated supply voltage: use the manufacturer's
power/current requirements, not an assumed 3.3 V or 5 V rating. Successful
readings at 3.3 V are not proof of rated operation or measurement accuracy.
Ensure the sensor's UART output is compatible with ESP32-S3's 3.3 V GPIO logic;
use appropriate level shifting if needed. Do not connect a 5 V TX output
directly to an ESP32-S3 GPIO.

Five-in-one frames are 12 bytes, begin with `0x2C`, and are accepted only when
the sum of all bytes modulo 256 is zero. The five fields are unsigned,
big-endian 16-bit words at byte offsets 1, 3, 5, 7 and 9. Temperature and
humidity have a 0.1-unit scale; a temperature word with bit 15 set uses the
protocol's **one's-complement** negative magnitude (`0xFFFF - raw`), not
two's-complement signed-integer conversion. HCHO is already in µg/m³ and is not
divided by 1000 unless intentionally converting it to mg/m³.

| Default five-in-one metric | Unit / meaning |
| --- | --- |
| `baby_voc_ug_m3` | VOC, µg/m³ |
| `baby_hcho_ug_m3` | Formaldehyde (HCHO), µg/m³ |
| `baby_eco2_ppm` | Equivalent CO₂ (eCO₂), ppm; do not treat as an independent CO₂ measurement |
| `baby_temperature_celsius` | Temperature after subtracting the configured board-heat offset, °C. The default offset is 0, so this matches the module until measured |
| `baby_humidity_percent` | Relative humidity recomputed at the corrected temperature when the offset is non-zero; otherwise the module value |
| `baby_temperature_raw_celsius` | Unmodified module temperature, °C |
| `baby_humidity_raw_percent` | Unmodified module relative humidity, % |
| `baby_sensor_online` | Selected sensor has a usable reading (0 or 1) |

Before the first valid frame and while the new sensor is offline, all seven
measurements are `NaN`, not zero or retained stale values. OLED output shows
all five measurements on its four lines, with temperature and humidity sharing
the final line. The display remains optional.

The legacy selection continues to export `baby_tvoc_ug_m3`,
`baby_ch2o_mg_m3` and `baby_co2_ppm` with their existing units and behavior;
these are not emitted by the new selection. Both modes share
`baby_sensor_online`. New and old metric names
are deliberately distinct: the new eCO₂ output must not be silently renamed
to the old CO₂ metric. Local `/metrics` and direct cloud push use the same
selected sensor snapshot. The protocol warns that PCB/system heating affects
temperature and humidity. In `menuconfig`, **Board-heat temperature over-read
to subtract** takes hundredths of a degree (`150` subtracts 1.50 °C). Measure
that value against a reference thermometer in the final enclosure at the normal
Wi-Fi and sensor load; zero leaves both readings unchanged. A non-zero offset
recomputes relative humidity for the same absolute humidity and limits it to
0–100%. OLED, the serial log and the two main metrics use the corrected pair.
No medical accuracy is implied.

### Optional Wi-Fi stability and network probes

These diagnostics are **off by default**. The firmware skips RSSI collection,
link statistics and the ICMP task. Neither `/metrics` nor cloud push includes
`baby_wifi_*` or `baby_network_*`. Connection management and NTP still work.

The `/metrics` endpoint separates three signals instead of treating one public
ping as a complete Wi-Fi or Internet health check:

| Layer | Measurements | What it tells you |
| --- | --- | --- |
| Wi-Fi station | Association, IPv4 status, RSSI, disconnect/reconnect counters, last reason, connected duration | Local radio/link and address state |
| Current IPv4 gateway | ICMP success, RTT and packet counters | Reachability through Wi-Fi to the router |
| Configurable IPv4 target | The same ICMP measurements; default `114.114.114.114` | Reachability to that target through the upstream path |

When enabled, an independent background task sends **one 32-byte-payload ICMP echo
per target every 10 seconds**, with a **1-second reply timeout**. Gateway and
external probes run independently. Targets are bound to the Wi-Fi interface;
the gateway is obtained from its current IPv4 configuration, not hardcoded.
Neither HTTP scrapes nor sensor sampling wait for ping replies. No probes are
sent while the station has no IPv4 address. Probing adds radio activity and
power use; it is not a bandwidth/speed test.

In `idf.py menuconfig` -> **Baby Health Monitor**, configure:

- `CONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED`: opt in to both Wi-Fi metrics
  and active ICMP probing.
- `CONFIG_BABY_HEALTH_NETWORK_PROBE_IPV4`: an IPv4 literal; leave empty for
  gateway-only monitoring. Invalid/non-unicast targets prevent the probe task
  from starting and are logged; the HTTP and sensor services still run.
- `CONFIG_BABY_HEALTH_NETWORK_PROBE_INTERVAL_SECONDS`: 5–3600 seconds (default 10).
- `CONFIG_BABY_HEALTH_NETWORK_PROBE_TIMEOUT_MS`: 100–3000 ms (default 1000).

Rebuild and flash to apply configuration changes. No hostname resolution is
performed by these probes: pinging a DNS server's IP does **not** test DNS.

New Prometheus metrics (all counters reset on device restart):

| Metric | Meaning |
| --- | --- |
| `baby_wifi_associated` / `baby_wifi_connected` | Associated with an AP / has an IPv4 address (0 or 1) |
| `baby_wifi_rssi_dbm` | AP signal strength; `NaN` if unavailable |
| `baby_wifi_disconnects_total` | Lost an established association; failed initial connections are not counted here |
| `baby_wifi_reconnects_total` | Restored IPv4 after a previous connection; first connection is excluded |
| `baby_wifi_connection_failures_total` | Connection failures before association |
| `baby_wifi_last_disconnect_reason` | Last ESP-IDF Wi-Fi reason code, or zero if none |
| `baby_wifi_connected_seconds` | Duration of the current continuous IPv4 connection |
| `baby_network_monitor_enabled` | Probe task successfully started (0 or 1) |
| `baby_network_probe_configured` | The target address is currently available and probing is enabled |
| `baby_network_probe_in_flight` | A probe is in progress |
| `baby_network_probe_valid` | A completed result exists for this connection and is still fresh |
| `baby_network_probe_success` | The latest valid probe received a reply |
| `baby_network_probe_rtt_seconds` | Latest valid successful round trip, in seconds; otherwise `NaN` |
| `baby_network_probe_result_age_seconds` | Age of the current connection's last result; `NaN` if unavailable |
| `baby_network_probe_attempts_total` / `baby_network_probe_replies_total` | Successfully sent ICMP requests / received replies |
| `baby_network_probe_errors_total` | Local setup, send or profile errors, separate from unanswered packets |

Every `baby_network_probe_*` family has exactly two fixed target labels:
`target="gateway"` and `target="internet"`. No SSID/password, dynamic IP or
disconnect-reason labels are exported. Results expire after two probe intervals
plus one timeout (21 seconds with defaults); reconnecting or changing the
gateway invalidates old results immediately on the next snapshot. A pending
probe may leave the previous fresh result visible until it completes. Use
`valid` with `success` to distinguish a failed probe from missing/stale data.

Example PromQL:

```promql
# RTT in milliseconds (gateway and external target shown separately).
baby_network_probe_rtt_seconds * 1000

# ICMP non-response percentage over five minutes, based on actually sent packets.
# With no sent packets the result is NaN, not a fabricated 0% loss.
100 * (1 - rate(baby_network_probe_replies_total[5m])
           / rate(baby_network_probe_attempts_total[5m]))

# Established Wi-Fi disconnections over the last hour.
increase(baby_wifi_disconnects_total[1h])
```

Interpretation and limits:

- Weak/unstable RSSI together with increasing disconnects points toward the
  local Wi-Fi link. RSSI alone is not a throughput or interference measurement.
- Gateway success with external failure points toward the upstream path **or
  that particular target/its ICMP policy**. Routers and public endpoints may
  filter or deprioritize ICMP even while TCP/HTTP works.
- These probes never restart Wi-Fi or reboot the device. The existing Wi-Fi
  policy still stops after 10 consecutive reconnect attempts; this change
  observes that state, it does not alter the recovery policy.
- When the board disconnects, Prometheus cannot scrape its local counters or
  `connected=0` in real time. Monitor Prometheus's own `up` metric as well;
  counters are visible after connectivity returns, unless the board reboots.
- For application availability, add independent DNS resolution and TCP/HTTPS
  checks against a service you control (for example with an external
  [Prometheus blackbox exporter](https://github.com/prometheus/blackbox_exporter)).
  They answer different questions and are intentionally not implied by ping.

Implementation follows ESP-IDF's
[ICMP echo API](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/protocols/icmp_echo.html)
and [Prometheus metric naming conventions](https://prometheus.io/docs/practices/naming/).

### Direct push to Grafana Cloud

The board can act as a small, best-effort remote_write sender:

`sensor snapshot -> protobuf -> raw Snappy -> HTTPS -> Grafana Cloud`

By default this sends **8 series** in five-in-one mode (7 readings and sensor
status) or **4 series** for TVOC301, using the same snapshot as `/metrics`.
Opting into network diagnostics adds 27 series to either mode.
It is not a POST of the `/metrics` text and does not require Pushgateway, Alloy,
port forwarding, or a permanently awake Mac.

In `idf.py menuconfig` -> **Baby Health Monitor**, enable
**Push metrics directly to Grafana Cloud over HTTPS**, then configure:

Also select **Partition Table -> Single factory app (large), no OTA**
(`CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE=y`). The enabled HTTPS build exceeds
the old 1 MiB app partition. This built-in layout provides 1500 KiB for the app
and still fits the configured 2 MiB flash; NVS/PHY/app start offsets are unchanged.
After changing the layout, use a full `idf.py flash` (including partition table),
not `app-flash`. No erase-all is needed for this specific layout transition.
If you use a custom/OTA layout instead, ensure its app slots are large enough
and review that layout separately before flashing.

| Option | Initial value / meaning |
| --- | --- |
| `CONFIG_BABY_HEALTH_CLOUD_URL` | `https://prometheus-prod-18-prod-ap-southeast-0.grafana.net/api/prom/push` |
| `CONFIG_BABY_HEALTH_CLOUD_USERNAME` | `773082` (numeric Prometheus instance ID) |
| `CONFIG_BABY_HEALTH_CLOUD_TOKEN` | Empty; enter your Cloud Access Policy token locally |
| `CONFIG_BABY_HEALTH_CLOUD_JOB` | `baby-health-monitor` |
| `CONFIG_BABY_HEALTH_CLOUD_INSTANCE` | `esp32s3-01`; unique and stable per board |
| `CONFIG_BABY_HEALTH_CLOUD_INTERVAL_SECONDS` | 60 seconds after a successful request; configurable 15–3600 |
| `CONFIG_BABY_HEALTH_CLOUD_TIMEOUT_MS` | 10000 ms network timeout |
| `CONFIG_BABY_HEALTH_CLOUD_NTP_SERVER` | `ntp.aliyun.com`; change if your network requires another NTP server |

The URL/username defaults come from the supplied Grafana connection details;
verify them in the current stack's **Prometheus / Send Metrics** settings.
`/api/prom` is the **query** URL, not the write URL. A recreated stack may have
different values. An inactive/deleted stack cannot be fixed by firmware.

Use a **Cloud Access Policy token scoped only to this stack with
`metrics:write`**, not your Grafana login password, a read-only datasource
credential, or a Grafana service-account token. Keep it out of chat, source,
screenshots, and shell command arguments. `menuconfig` stores it in the local,
Git-ignored `sdkconfig`; it is compiled into the firmware and is **not encrypted
secret storage**. Do not publish the firmware/build directory. Token rotation
requires updating local configuration, rebuilding, and flashing. Do not run
`save-defconfig` with a real token unless it is removed before committing.

The feature defaults to **off**. Enabled with an empty token is also a no-op:
no upload task, HTTPS connection, or NTP client is created. To activate after
configuration, rebuild and flash using the normal commands above. No token
has been bundled in this repository.

For a **new** configuration only, the optional public profile
`sdkconfig.cloud.defaults` enables push and the larger app partition:

```sh
idf.py -B build-wifi -D SDKCONFIG=sdkconfig.wifi -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.cloud.defaults' menuconfig
```

Existing `sdkconfig` settings take precedence over defaults; use the two
menuconfig selections above to upgrade without losing your local Wi-Fi settings.

Behavior and limits:

- A separate task waits for IPv4 and the first successful SNTP sync before
  sending. DNS, UDP/123 and outbound TCP/443 must work. Unix-millisecond
  timestamps are used, and new batches wait if the clock moves backwards.
- HTTPS validates the CA chain and server hostname using ESP-IDF's certificate
  bundle. Plain HTTP, non-Grafana hosts, query URLs and redirects are rejected.
  Authentication/request-header DEBUG logging is disabled, and the sender
  stops if another component re-enables those logs. Never enable TLS byte dumps.
- Network errors, HTTP 429 and 5xx retry the **same batch and timestamp**, with
  exponential backoff of 5 seconds up to 5 minutes plus up to 1 second jitter.
  Other HTTP failures (including 401/403 and redirects) stop the upload task:
  correct the configuration/permissions and restart. Sensor sampling and local
  metrics continue. Response bodies and credentials are never logged by this
  module.
- Only one batch is buffered in RAM, expiring after 5 minutes. During an outage
  new samples are not queued; expired/power-lost data is lost. There is no WAL,
  flash buffering, historical replay, or exactly-once guarantee. For durable
  outage buffering use the optional local Alloy setup instead.
- The encoder has an 8 KiB bounded buffer; the task stack is 8 KiB, plus the
  HTTP/TLS allocations. Snappy uses a valid literal-only block: it saves code
  and dependencies, **not bandwidth**. TLS, DNS and radio activity add power
  consumption; longer intervals reduce activity.
- Existing Wi-Fi recovery still stops after 10 failed retries. Cloud HTTP
  retries do not change that policy or restart Wi-Fi.
- Remote_write values are float64 (counters above 2^53 lose integer precision,
  as with normal Prometheus storage). The text endpoint preserves uint64 output.
- Do **not** simultaneously upload from Alloy and firmware using the same
  `job`/`instance`: two writers can cause duplicate/out-of-order samples.

Successful serial output includes `Cloud metrics accepted: HTTP 204` (another
2xx is also valid). Without a write token, cloud ingestion cannot be verified.
Use Grafana Explore to inspect:

```promql
baby_sensor_online{job="baby-health-monitor",instance="esp32s3-01"}

# Age of the latest received sample, in seconds. Direct push does NOT create up.
time() - timestamp(baby_sensor_online{job="baby-health-monitor",instance="esp32s3-01"})

# Absence for two minutes (use an appropriate window for your reporting interval).
absent_over_time(baby_sensor_online{job="baby-health-monitor",instance="esp32s3-01"}[2m])
```

A board cannot report its own power loss or disconnected state to the cloud.
Treat missing/stale data as unavailable, not as `0` or healthy. The importable
[dashboard](../monitoring/grafana-cloud/dashboard.json) uses sample age, so it
works with both direct push and the optional Alloy path. It supports the new
five-in-one metrics and clearly separates eCO₂ from legacy CO₂; this is not a
medical alarm system.

Protocol references: [Grafana Prometheus ingestion](https://grafana.com/docs/grafana-cloud/send-data/metrics/metrics-prometheus/),
[Prometheus remote_write v1](https://prometheus.io/docs/specs/prw/remote_write_spec/),
[Snappy block format](https://github.com/google/snappy/blob/main/format_description.txt).

### Optional SSD1306 display

The OLED is optional. By default, startup probes the configured I2C address
(`0x3C`, SDA GPIO8, SCL GPIO9) with a 100 ms timeout before sending any display
commands. An ACK only indicates a device at that address; it does not identify
the controller model.

- If no device responds or initialization fails, display output is disabled
  for that boot and I2C resource cleanup is attempted. A cleanup failure is
  logged without re-enabling display output. The selected sensor's sampling,
  LED status, Wi-Fi and the Prometheus `/metrics` endpoint continue normally.
- If an update fails after startup, further rendering and display writes are
  disabled rather than repeatedly retrying on every sample.
- Reconnect the display and restart the board to enable it again; hot-plug
  auto-recovery is not implemented.

To disable the display explicitly, run `idf.py menuconfig`, open **Baby Health
Monitor**, and turn off **Enable SSD1306 display (auto-detect on startup)**
(`CONFIG_BABY_HEALTH_DISPLAY_ENABLED`). This also skips I2C initialization and
the startup probe. Rebuild and flash to apply a configuration change.
For an existing build directory created before this option was added, run
`idf.py reconfigure` once so the new configuration option is discovered.

Select the instructions depending on Espressif chip installed on your development board:

- [ESP32 Getting Started Guide](https://docs.espressif.com/projects/esp-idf/en/stable/get-started/index.html)
- [ESP32-S2 Getting Started Guide](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s2/get-started/index.html)


## Example folder contents

The project **esp-base** starts in [hello_world_main.c](main/hello_world_main.c).
The other files under [main](main) implement the sensor, display, Wi-Fi and
Prometheus endpoint.

ESP-IDF projects are built using CMake. The project build configuration is contained in `CMakeLists.txt` files that provide set of directives and instructions describing the project's source files and targets (executable, library, or both).

Below is short explanation of remaining files in the project folder.

```
├── CMakeLists.txt
├── sdkconfig.defaults         Public, credential-free project configuration
├── sdkconfig.cloud.defaults   Optional direct-push / larger app-partition defaults
├── pytest_hello_world.py      Python script used for automated testing
├── main
│   ├── CMakeLists.txt
│   ├── Kconfig.projbuild
│   ├── hello_world_main.c
│   └── ...                    Peripheral and network modules
├── tests                      Host regression tests with mocked hardware
└── README.md                  This is the file you are currently reading
```

For more information on structure and contents of ESP-IDF projects, please refer to Section [Build System](https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-guides/build-system.html) of the ESP-IDF Programming Guide.

## Host regression tests

From the repository root, run:

```sh
python3 -m unittest discover -s esp-base/tests -p 'test_*.py' -v
```

These tests compile the production drivers, startup helpers, Wi-Fi event state,
ICMP monitor, HTTP metrics handler and cloud-push task with mocked hardware/ESP-IDF interfaces.
They cover power configuration, UART sleep locks, frame timing, display
detection and cleanup, network startup, probe success and
failure, stale results after reconnect, NTP/clock gating, credential safety,
HTTP error classification/retries, and the Prometheus wire format. Independent
Python decoders check raw Snappy and protobuf against the text-exported series
(8 or 4 by default; 35 or 31 with diagnostics). Sensor tests also check frame
validation, fragmented input, recovery from invalid bytes and temperature
decoding, without needing a connected sensor.
Only Python's
standard library and a host C compiler (`cc`, or the `CC` environment variable)
are required. They do not verify physical wiring or replace a hardware test.

## Troubleshooting

* Program upload failure

    * Hardware connection is not correct: run `idf.py -p PORT monitor`, and reboot your board to see if there are any output logs.
    * The baud rate for downloading is too high: lower your baud rate in the `menuconfig` menu, and try again.

## Technical support and feedback

Please use the following feedback channels:

* For technical queries, go to the [esp32.com](https://esp32.com/) forum
* For a feature request or bug report, create a [GitHub issue](https://github.com/espressif/esp-idf/issues)

We will get back to you as soon as possible.
