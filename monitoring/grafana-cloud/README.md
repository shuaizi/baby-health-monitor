# Grafana Cloud Free initialization

These files prepare ESP32-S3 metrics for Grafana Cloud. They do not install
software, start a collector, create cloud resources/tokens, or upload data.

The [BLE Python bridge](../ble-bridge/README.md) can push directly every 60
seconds with SQLite-backed replay, reading the three Grafana settings from
this directory's local `.env`. It needs neither Alloy nor an ESP32 IP address.
The Wi-Fi firmware also supports [direct push](../../esp-base/README.md#direct-push-to-grafana-cloud).
Choose only one writer per `job`/`instance`: Python, firmware or Alloy.

The optional Alloy data path is:

`ESP32 /metrics -> local Grafana Alloy -> HTTPS remote_write -> Grafana Cloud`

Grafana Cloud cannot directly reach a board's private LAN address.
Keep the board private; no router port forwarding is needed. The collector must
remain powered on, awake, and able to reach both the board and Grafana Cloud.

## 1. Use an active Free stack

Use the existing active stack and its provisioned Prometheus datasource when
possible; do not create a datasource pointing to the board's private address.
Free accounts are limited to one stack. Confirm the account remains on Free;
these instructions do not require a plan upgrade or paid integration.

The stack inspected during initialization reported **Can't Be Reactivated**
after inactivity. No stack was deleted or recreated by this setup. Deleting a
stack may lose its existing data/configuration and requires explicit approval.
Resolve that account state before trying to ingest metrics or import the
dashboard. If the stack is recreated, obtain its new connection details rather
than reusing values from the inactive instance.

## 2. Prepare local connection settings

1. For Wi-Fi scraping with Alloy only, get the board's current address from
   its serial log or your router's DHCP leases. Set it only in the local `.env`.
2. In the active stack's Prometheus connection details, copy the remote-write
   URL (ending in `/api/prom/push`) and **numeric Prometheus username**. The
   Grafana organization name and Grafana login email are not this username.
3. Create a dedicated Cloud Access Policy restricted to that stack's realm,
   granting **only `metrics:write`**, then create a token. No metrics-read,
   logs, traces, or organization-wide scope is needed for this collector.
   A Grafana service-account token is not the same credential.
4. Copy `.env.example` to `.env` locally, replace every placeholder, and restrict
   the file to your user (for example, `chmod 600 .env`). `.env` is ignored by
   Git. Do not put Wi-Fi passwords or cloud tokens in `config.alloy`, this
   README, `dashboard.json`, command history, screenshots, or Git commits.

`config.alloy` reads the four variables from the process environment. It does
not automatically load `.env`. After installing Alloy separately, an operator
can run it in the foreground from this directory as follows. These commands
are documented only; initialization does not execute them:

```sh
# Only source your own reviewed local .env file; never enable shell tracing.
set -a
. ./.env
set +a

# Read-only check of the current board endpoint before sending anything.
curl --fail --noproxy '*' --connect-timeout 3 --max-time 5 \
  "http://${ESP32_METRICS_ADDRESS}/metrics"

# This validates configuration without starting the collector.
alloy validate config.alloy

# Explicit operator action: starts scraping and uploading until stopped.
# Local Alloy UI is bound to loopback only; runtime WAL is ignored by Git.
alloy run --server.http.listen-addr=127.0.0.1:12345 \
  --storage.path=./data config.alloy
```

Do not run the collector until all placeholders have been replaced and the
destination stack is usable. Token expiry or revocation requires updating the
local environment and restarting/reloading the collector as appropriate. A
production always-on deployment should manage credentials and service startup
on its chosen host; this template does not install a background service.

Alloy scrapes once every **60 seconds** with a **5-second** timeout and retains
only `baby_*` plus the scrape-generated `up` metric. It does not collect the
Mac's system metrics, logs, or traces. Labels are fixed to
`job="baby-health-monitor", instance="esp32s3-01"`; use distinct instance
labels if more boards are added and update the dashboard selection accordingly.

## 3. Import the dashboard

In the active Grafana instance, open **Dashboards -> New -> Import**, upload
`dashboard.json` (or paste its JSON), and select that stack's cloud Prometheus
datasource when prompted. The template uses a datasource input, not a guessed
or hardcoded datasource UID. Keep the dashboard private.

The dashboard defaults to the last **6 hours**, browser timezone, and a
**30-second** refresh. Its twelve main panels prioritize the new sensor:

1. Sample age, last reported sampling status and RSSI.
2. Five-in-one VOC, HCHO and eCO₂ (whole-number display precision).
3. Corrected temperature and relative humidity, with the unmodified module readings on the same panels.
4. Gateway/internet RTT, five-minute ICMP non-response percentage and Wi-Fi
   disconnect/reconnect counters.

A **collapsed Legacy TVOC301 history** row at the bottom holds three additional
panels. Expand it and select an older time range to inspect previous readings;
the old driver is disabled by default and has no current readings in the new
mode. The legacy charts are separate, not fallback curves in the new charts.

The firmware defaults to the new **five-in-one** sensor; the old TVOC301 must
be selected explicitly in `menuconfig`. Sensor panels support both modes:

| Main panel | Five-in-one input | Separate legacy history panel |
| --- | --- | --- |
| VOC (µg/m³) | `baby_voc_ug_m3` | TVOC: `baby_tvoc_ug_m3` |
| Formaldehyde (µg/m³) | `baby_hcho_ug_m3` | HCHO: `baby_ch2o_mg_m3 * 1000` |
| Equivalent CO₂ (ppm) | `baby_eco2_ppm` | None |
| Temperature (°C) | `baby_temperature_celsius` | None |
| Relative humidity (%) | `baby_humidity_percent` | None |
| No main-panel equivalent | None | Legacy CO₂ (ppm): `baby_co2_ppm` |

eCO₂ is not treated as an independent CO₂ measurement and is never merged
into the legacy CO₂ chart. VOC and formaldehyde also stay in separate charts
by protocol, including when a time range spans a sensor change. An unused
mode's panel can show no data; this is expected. Both modes use
`baby_sensor_online`. Legacy queries retain the `online == 1` gate and require
the metric and sensor-status sample timestamps to match. All measurements in
one firmware push batch (or one Alloy scrape) share a timestamp; the match
prevents a new sensor-status sample from making an old legacy value appear
current during Prometheus's lookback period after a mode change.
All seven five-in-one values are `NaN` before the first valid reading or while
the new sensor is offline, and sensor charts are additionally gated on online
status. The same snapshot supplies `/metrics` and direct push: five-in-one
mode exports 8 sensor series, legacy mode 4. Optional network diagnostics
add 27 series in either mode.

No health-related thresholds or alerts are configured. Concentration units
follow the firmware protocol, with only the documented mg/m³-to-µg/m³
conversion for legacy formaldehyde in the dashboard. The firmware can subtract
a configured board-heat offset and recompute humidity; this dashboard does not
prove that offset was measured, and it does not validate sensor supply voltage.
It must not be used as a medical safety alarm. This repository file is an import
template; changing it does not update an existing cloud dashboard automatically.

Verify ingestion in Explore using:

```promql
baby_sensor_online{job="baby-health-monitor",instance="esp32s3-01"}

# Seconds since the latest push or scrape (not necessarily a BLE packet).
time() - timestamp(baby_sensor_online{job="baby-health-monitor",instance="esp32s3-01"})

# BLE only: age at scrape time plus time elapsed since that scrape.
baby_ble_sample_age_seconds{job="baby-health-monitor",instance="esp32s3-01"} + (time() - timestamp(baby_ble_sample_age_seconds{job="baby-health-monitor",instance="esp32s3-01"}))
```

`baby_sensor_online=1` means the sensor was readable at that sample's time;
it does not prove the board is online now. **Last reported sampling status**
shows `Sampling OK` or `Sampling error` only for status samples **less than
120 seconds old**; at 120 seconds, or without a sample, it shows
`No recent telemetry`. This is a telemetry freshness rule, not an air-quality
or medical threshold. Change the freshness window if the reporting interval
is increased beyond the default 60 seconds. The 30-second dashboard refresh
only re-runs queries; it does not trigger a new device upload.

For BLE, both status panels add the bridge's packet age to elapsed time since
the scrape. The BLE age must have the same timestamp as the status; this
prevents a previous BLE session from affecting direct uploads after switching
back to Wi-Fi. Before any BLE packet, the age is unavailable, not zero.

**Latest sample age** uses an instant query and can show `No recent telemetry`
once no sample remains within the backend's lookback window; missing values
are never converted to an age of zero. A historical absolute time range
evaluates these instant panels at that range's end, not necessarily now.
**No data is not zero**: it can mean
no successful cloud upload or no samples yet. Direct push does not produce an
`up` metric and cannot report its own power/network failure. Use sample age and
`absent_over_time(...[2m])` with a window appropriate for your upload interval.
Only Alloy creates `up` (scrape success); a sleeping/disconnected collector also
cannot report real-time status. The dashboard shows sample age, not a fabricated
live/offline value.

Network diagnostics are disabled by default to save power. RSSI, RTT,
packet loss and reconnect panels receive no new samples unless the firmware
is built with `CONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED=y`. Historical data
can still appear for older time ranges. Confirm the live `/metrics` output before
diagnosing those panels. Empty/NaN RTT is expected before a
probe, after failure, or when its result expires; zero sent packets does not
mean zero packet loss. Wi-Fi counters reset on board restart.

## Files and references

- `config.alloy`: scrape -> metric allowlist -> remote-write pipeline.
- `.env.example`: placeholders only; `.env` contains local credentials.
- `dashboard.json`: classic Grafana import JSON (schema version 39).
- `data/`: local Alloy state/WAL, ignored and not created by initialization.

Official documentation:

- [Grafana Cloud stack tiers](https://grafana.com/docs/grafana-cloud/platform/pricing-and-usage/stack-plans/)
- [Prometheus integration methods](https://grafana.com/docs/grafana-cloud/send-data/metrics/metrics-prometheus/prometheus-config-examples/integration-guide/)
- [Alloy remote_write and authentication](https://grafana.com/docs/grafana-cloud/send-data/alloy/reference/components/prometheus/prometheus.remote_write/)
- [Alloy scraping and metric filtering](https://grafana.com/docs/grafana-cloud/send-data/alloy/tutorials/send-metrics-to-prometheus/)
