# BLE Laptop Bridge (`monitoring/ble-bridge`)

在 macOS / Linux 笔记本上通过低功耗蓝牙（BLE）接收 ESP32-S3 空气质量测量数据，提供：

1. **终端实时打印**（每次收到 BLE Notify 输出一行）
2. **本地无依赖实时网页**（默认 `http://127.0.0.1:9464/`，含数值卡片与近期曲线）
3. **Prometheus `/metrics` 接口**（默认 `http://127.0.0.1:9464/metrics`，保留原有指标名和可选 Alloy 采集）
4. **直接推送 Grafana Cloud**（`--cloud-push`，每 60 秒批量发送，SQLite 断网缓存与补传，无需 Alloy）

---

## 1. 编译与烧录 BLE 固件

在 `esp-base/` 目录下激活 ESP-IDF 6.0.2 环境：

```sh
cd esp-base
# 使用独立配置，不删除、不切换原 Wi-Fi 的 sdkconfig。
idf.py -B build-ble -D SDKCONFIG=sdkconfig.ble -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.ble.defaults' build
idf.py -B build-ble -D SDKCONFIG=sdkconfig.ble -p YOUR_SERIAL_PORT flash monitor
```

启动成功后串口会打印类似日志：

```text
I (...) BLE_REPORT: Advertising as BabyHealth-A1B2 (service 8f9a1c20-5b7e-4d3a-9e61-2c4b7a1d0e01, notify every 5s)
```

BLE 镜像不嵌入 Wi-Fi 密码或 Grafana Cloud Token；普通烧录不会清除原 Wi-Fi 固件写入的 NVS。独立配置不会复制原来的温湿度补偿量，请按需在 `idf.py -B build-ble -D SDKCONFIG=sdkconfig.ble menuconfig` 设置。旧 BLE 配置需确认 `CONFIG_BT_CTRL_MAIN_XTAL_PU_DURING_LIGHT_SLEEP=y`。

---

## 2. 在笔记本上启动蓝牙桥接程序

以下命令从仓库根目录运行。安装唯一的 Python 依赖 `bleak`（建议在虚拟环境中安装）：

```sh
python3 -m venv monitoring/ble-bridge/.venv
source monitoring/ble-bridge/.venv/bin/activate
pip install -r monitoring/ble-bridge/requirements.txt
```

启动桥接服务：

```sh
python3 monitoring/ble-bridge/bridge.py
```

- **选择设备**：默认同时匹配服务 UUID 和名称前缀 `BabyHealth`，可用 `--name-prefix Nursery` 自定义。多个候选时不会任选一台。用 `--device BabyHealth-A1B2` 或扫描输出中的地址（macOS 为 CoreBluetooth UUID）精确指定，仍会检查服务 UUID。首次连接后按地址重连；更换设备请重启桥接并单独配置 Alloy 实例标签。
- **macOS 蓝牙权限**：首次运行时系统会弹窗请求蓝牙权限；若未弹窗或扫描报错，请前往 **系统设置 → 隐私与安全性 → 蓝牙**，勾选你正在使用的终端或 IDE（如 Terminal / iTerm / VS Code / Antigravity）。
- **本地网页**：浏览器打开 <http://127.0.0.1:9464/> 查看实时卡片与趋势曲线。
- **Prometheus 指标**：`curl http://127.0.0.1:9464/metrics`。
- **保存 CSV 日志（可选）**：
  ```sh
  python3 monitoring/ble-bridge/bridge.py --csv monitoring/ble-bridge/session.csv
  ```
- **无硬件演示模式（可选）**：用 `--demo` 验证网页，不能同时启用直推。不要让正式 Alloy 抓取此演示端口：
  ```sh
  python3 monitoring/ble-bridge/bridge.py --demo
  ```

---

## 3. 上报到 Grafana Cloud

### Python 直接推送（推荐）

1. 使用现有 `monitoring/grafana-cloud/.env`，若不存在，从 [配置模板](../grafana-cloud/.env.example) 创建并限制为当前用户可读写。仅需以下三项，不需要 ESP32 的 IP 地址：
   - `GRAFANA_CLOUD_REMOTE_WRITE_URL`：当前 Grafana Cloud Metrics 的 HTTPS 写入地址，格式为 `https://<host>.grafana.net/api/prom/push`。
   - `GRAFANA_CLOUD_METRICS_USER`：Prometheus 数字用户名。
   - `GRAFANA_CLOUD_METRICS_TOKEN`：当前栈的 `metrics:write` Token，不能用登录密码。请勿写入源码、命令行或提交 Git。
2. 同一组标签只允许一个写入者。先停止对该实例的 Alloy 抓取或 Wi-Fi 直推，再启动：

   ```sh
   chmod 600 monitoring/grafana-cloud/.env
   python3 monitoring/ble-bridge/bridge.py --device BabyHealth-A1B2 --cloud-push
   ```

   将示例名 `BabyHealth-A1B2` 替换为扫描到的设备名。默认 `job=baby-health-monitor`、`instance=esp32s3-01`，可通过 `GRAFANA_CLOUD_JOB`、`GRAFANA_CLOUD_INSTANCE` 修改。支持 `--env-file PATH`，文件只解析一行一个 `KEY=VALUE` 和单/双引号，不执行 shell；进程环境变量优先。未指定 `--cloud-push` 时不读取凭据、不写 SQLite、不上传。
3. 在终端查看 HTTP 成功或重试日志。Grafana Explore 可查 `baby_temperature_celsius{job="baby-health-monitor",instance="esp32s3-01"}`。该模式没有 Alloy 的 `up` 指标。

**缓存与补传：**

- 每次有效解码（包含传感器报错帧）立即写入 SQLite，时间戳是 Mac 接收时的 Unix 毫秒。每 **60 秒**通过 HTTPS Prometheus Remote Write v1 发送，默认 5 秒通知约 12 条/分钟，保留所有点而非一分钟均值。与 Alloy 每分钟抓一次最新值相比，云端样本数会增加。
- 默认队列为 `monitoring/ble-bridge/data/metrics.sqlite3`，支持 `--db-path PATH`。按时间由旧到新、每批最多 120 条；相邻快照间隔超过 2 分钟时拆批，避免隔夜数据和新数据一起被拒。仅 HTTP 2xx 后删除已确认的记录；不是永久存档，如需长期历史可同时启用 `--csv`。Token 可更换，但更换目标、用户或标签需另用数据库；同一数据库只运行一个发送进程。
- 正常退出（Ctrl+C / SIGTERM）时，停止采集并等待正在发送的请求完成，再尝试发送最多一批剩余数据；退避或暂停期间不额外请求。未发的记录保留，下次启动优先补传。强制退出、断电或系统休眠无法保证最后一批发出。
- 断网、超时、429 或 5xx 时按 5、10、20 秒等退避，最长 300 秒。401/403 等配置错误暂停发送但继续缓存，修正后重启。HTTP 400/422 的批次保留在本地并标记拒绝，不无限重试；过旧的样本可能被云端拒绝。时钟大幅倒退时异常帧留在 `clock_errors`。缓存不自动丢弃，长时间断网或拒绝写入时请留意磁盘空间。
- BLE 断开或数据过期时按分钟上报不可用状态，不用旧数据填补空档。电脑休眠、关机或蓝牙断开期间未收到的传感器帧无法补传。直推需要 Mac 能直接访问目标 HTTPS 地址。

排查 HTTP 400：按 Bridge 日志的**请求时间**在 Grafana Explore 的 `grafanacloud-…-usage-insights` 数据源查询 `{instance_type="metrics"} |= "err-mimir-"`，对照日志里的原始毫秒时间戳。若为 `err-mimir-sample-timestamp-too-old`，该样本已超出服务端接收窗口；本地拆批阈值不是云端时限。被拒批次可能已有部分样本入库，保留原时间戳，不自动重发或改成当前时间。参见 [Grafana 写入故障排查](https://grafana.com/docs/grafana-cloud/send-data/metrics/troubleshoot/)。

查看本地队列（不包含 Token）：

```sh
sqlite3 -readonly monitoring/ble-bridge/data/metrics.sqlite3 \
  "SELECT coalesce(rejected_http, 'pending'), count(*) FROM samples GROUP BY rejected_http;"
```

### 指标

桥接程序导出的传感器指标名（`baby_voc_ug_m3`、`baby_hcho_ug_m3`、`baby_eco2_ppm`、`baby_temperature_celsius`、`baby_humidity_percent`、`baby_sensor_online` 等）与固件保持完全一致，并额外提供 BLE 链路诊断指标：

| 指标 | 含义 |
| --- | --- |
| `baby_ble_connected` | 笔记本当前是否已连接 ESP32-S3 BLE 外设（`1` / `0`） |
| `baby_ble_sample_age_seconds` | 距离最近一次收到 BLE 数据包的秒数 |
| `baby_ble_packets_received_total` | 桥接程序启动以来解码的数据包总数 |
| `baby_ble_packets_lost_total` | 根据 16 位序号跳变统计的 BLE 丢包累计数 |
| `baby_ble_reconnects_total` | 初次连接成功后的断线重连次数 |

BLE 断开、重连尚未收到新帧，或连续 `--stale-seconds` 未收到包时，环境指标及 `baby_sensor_online` 均导出为 `NaN`。协议 v1 不含通知周期，默认阈值为 120 秒（固件最大 60 秒的两倍）。若固件固定为 5 秒通知，可显式设置 `--stale-seconds 30`。不要把过期时间设得比通知周期还短。

### 使用 Docker 启动 Grafana Alloy

1. 确认 `monitoring/grafana-cloud/.env` 已填写 Grafana Cloud 的 `GRAFANA_CLOUD_REMOTE_WRITE_URL`、`GRAFANA_CLOUD_METRICS_USER` 和 `GRAFANA_CLOUD_METRICS_TOKEN`（只写权限 `metrics:write`）。
2. 为了让 Docker 容器通过 `host.docker.internal:9464` 访问宿主机上的桥接程序，启动 `bridge.py` 时监听 `0.0.0.0`（或 Docker 网桥地址）：
   ```sh
   python3 monitoring/ble-bridge/bridge.py --host 0.0.0.0
   ```
3. 启动 Alloy 容器：
   ```sh
   docker compose -f monitoring/ble-bridge/docker-compose.alloy.yml up -d
   docker logs -f baby-health-ble-alloy
   ```
4. 打开 Grafana Cloud Explore 或已导入的 [`monitoring/grafana-cloud/dashboard.json`](../grafana-cloud/dashboard.json)，查询：
   ```promql
   baby_sensor_online{job="baby-health-monitor",instance="esp32s3-01"}
   baby_ble_connected{job="baby-health-monitor",instance="esp32s3-01"}
   ```

> **如果使用 Homebrew 原生运行 Alloy**（不走 Docker），`bridge.py` 保持默认的 `--host 127.0.0.1` 即可，在 `monitoring/grafana-cloud/.env` 中将 `ESP32_METRICS_ADDRESS` 设为 `127.0.0.1:9464`。

---

## 4. BLE GATT 协议说明（v1，18 字节小端）

- **Service UUID**: `8f9a1c20-5b7e-4d3a-9e61-2c4b7a1d0e01`
- **Measurement Characteristic UUID**: `8f9a1c21-5b7e-4d3a-9e61-2c4b7a1d0e01` (`Read | Notify`，只读无写入接口)

| 字节偏移 | 类型 | 说明 |
| --- | --- | --- |
| 0 | `u8` | 协议版本 = `1` |
| 1 | `u8` | 标志位：`bit0` 传感器在线，`bit1` 读数有效，`bit2` 旧版 TVOC301 模式 |
| 2..3 | `u16` | Notify 递增序号（回绕） |
| 4..5 | `u16` | VOC (`µg/m³`) |
| 6..7 | `u16` | 甲醛 HCHO (`µg/m³`) |
| 8..9 | `u16` | 等效二氧化碳 eCO₂ (`ppm`) |
| 10..11 | `i16` | 模块原始温度 `×100 °C`（`-32768` 表示不可用） |
| 12..13 | `u16` | 模块原始相对湿度 `×100 %`（`65535` 表示不可用） |
| 14..15 | `i16` | 补偿后温度 `×100 °C`（`-32768` 表示不可用） |
| 16..17 | `u16` | 补偿后相对湿度 `×100 %`（`65535` 表示不可用） |
