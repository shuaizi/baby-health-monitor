#!/usr/bin/env python3
"""Laptop BLE-to-Prometheus & local dashboard bridge for Baby Health Monitor.

Connects to the ESP32-S3 BLE GATT peripheral via bleak, prints live readings to
the terminal, serves a self-contained local dashboard at http://127.0.0.1:9464/,
and exposes /metrics with optional SQLite-backed direct Grafana Cloud push.
"""

from __future__ import annotations

import argparse
import asyncio
import csv
from datetime import datetime, timezone
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import logging
import math
from pathlib import Path
import signal
import sqlite3
import sys
import threading
import time
from typing import Optional

from cloud_push import CloudPush, DEFAULT_DB, Outbox, cloud_settings

from ble_payload import (
    BLE_FLAG_READING_VALID,
    BLE_FLAG_SENSOR_ONLINE,
    BLE_MEASUREMENT_UUID,
    BLE_PAYLOAD_STRUCT,
    BLE_PAYLOAD_VERSION,
    BLE_SERVICE_UUID,
    DEFAULT_STALE_SECONDS,
    BridgeState,
    DecodedMeasurement,
    format_terminal_line,
)


DASHBOARD_HTML = """<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Baby Health Monitor · BLE 本地监控</title>
<style>
  :root {
    --bg: #0f172a;
    --panel: #1e293b;
    --border: #334155;
    --text: #f1f5f9;
    --muted: #94a3b8;
    --ok: #22c55e;
    --warn: #f59e0b;
    --err: #ef4444;
    --accent: #38bdf8;
  }
  * { box-sizing: border-box; }
  body {
    margin: 0;
    padding: 24px;
    font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
    background: var(--bg);
    color: var(--text);
  }
  .container { max-width: 1120px; margin: 0 auto; }
  header {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    justify-content: space-between;
    gap: 12px;
    margin-bottom: 20px;
  }
  h1 { font-size: 1.35rem; margin: 0; font-weight: 600; }
  .meta { display: flex; flex-wrap: wrap; gap: 10px; align-items: center; font-size: 0.875rem; color: var(--muted); }
  .badge {
    display: inline-flex;
    align-items: center;
    gap: 6px;
    padding: 4px 10px;
    border-radius: 999px;
    font-weight: 600;
    font-size: 0.8rem;
    background: #1e293b;
    border: 1px solid var(--border);
  }
  .dot { width: 8px; height: 8px; border-radius: 50%; background: var(--muted); }
  .badge.ok .dot { background: var(--ok); }
  .badge.warn .dot { background: var(--warn); }
  .badge.err .dot { background: var(--err); }
  .cards {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(195px, 1fr));
    gap: 14px;
    margin-bottom: 22px;
  }
  .card {
    background: var(--panel);
    border: 1px solid var(--border);
    border-radius: 12px;
    padding: 16px;
  }
  .card .label { font-size: 0.82rem; color: var(--muted); margin-bottom: 8px; }
  .card .value { font-size: 1.85rem; font-weight: 700; letter-spacing: -0.02em; }
  .card .unit { font-size: 0.9rem; font-weight: 400; color: var(--muted); margin-left: 4px; }
  .card .sub { font-size: 0.78rem; color: var(--muted); margin-top: 6px; min-height: 1.1em; }
  .charts {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(330px, 1fr));
    gap: 14px;
  }
  .chart-card {
    background: var(--panel);
    border: 1px solid var(--border);
    border-radius: 12px;
    padding: 14px 16px;
  }
  .chart-head {
    display: flex;
    justify-content: space-between;
    font-size: 0.84rem;
    color: var(--muted);
    margin-bottom: 8px;
  }
  canvas { width: 100%; height: 150px; display: block; }
  footer {
    margin-top: 20px;
    font-size: 0.8rem;
    color: var(--muted);
    display: flex;
    justify-content: space-between;
    flex-wrap: wrap;
    gap: 8px;
  }
  a { color: var(--accent); text-decoration: none; }
  a:hover { text-decoration: underline; }
</style>
</head>
<body>
<div class="container">
  <header>
    <div>
      <h1>Baby Health Monitor · BLE 实时遥测</h1>
    </div>
    <div class="meta">
      <span id="ble-badge" class="badge"><span class="dot"></span><span id="ble-text">等待连接…</span></span>
      <span id="device-label">设备: --</span>
      <span id="age-label">数据延迟: --</span>
      <span id="pkt-label">收包: 0 / 丢包: 0</span>
    </div>
  </header>

  <section class="cards">
    <div class="card">
      <div class="label">VOC 总挥发性有机物</div>
      <div class="value"><span id="v-voc">--</span><span class="unit">µg/m³</span></div>
      <div class="sub" id="s-sensor">传感器状态: --</div>
    </div>
    <div class="card">
      <div class="label">甲醛 (HCHO)</div>
      <div class="value"><span id="v-hcho">--</span><span class="unit">µg/m³</span></div>
      <div class="sub">五合一串口原始浓度</div>
    </div>
    <div class="card">
      <div class="label">等效二氧化碳 (eCO₂)</div>
      <div class="value"><span id="v-eco2">--</span><span class="unit">ppm</span></div>
      <div class="sub">等效推算值</div>
    </div>
    <div class="card">
      <div class="label">环境温度（补偿后）</div>
      <div class="value"><span id="v-temp">--</span><span class="unit">°C</span></div>
      <div class="sub" id="s-temp-raw">模块原始: --</div>
    </div>
    <div class="card">
      <div class="label">相对湿度（补偿后）</div>
      <div class="value"><span id="v-rh">--</span><span class="unit">%</span></div>
      <div class="sub" id="s-rh-raw">模块原始: --</div>
    </div>
  </section>

  <section class="charts">
    <div class="chart-card">
      <div class="chart-head"><span>VOC / HCHO (µg/m³)</span><span id="c-gas-range">--</span></div>
      <canvas id="chart-gas" width="500" height="150"></canvas>
    </div>
    <div class="chart-card">
      <div class="chart-head"><span>eCO₂ (ppm)</span><span id="c-co2-range">--</span></div>
      <canvas id="chart-co2" width="500" height="150"></canvas>
    </div>
    <div class="chart-card">
      <div class="chart-head"><span>温度 (°C) & 湿度 (%)</span><span id="c-climate-range">--</span></div>
      <canvas id="chart-climate" width="500" height="150"></canvas>
    </div>
  </section>

  <footer>
    <span>接口: <a href="/metrics" target="_blank">/metrics (Prometheus)</a> · <a href="/api/latest" target="_blank">/api/latest (JSON)</a></span>
    <span>仅用于环境趋势观察，不构成医疗或安全告警依据</span>
  </footer>
</div>

<script>
function fmt(v, digits) {
  return (v === null || v === undefined || Number.isNaN(v)) ? "--" : Number(v).toFixed(digits);
}

function drawChart(canvasId, rangeId, history, series) {
  const canvas = document.getElementById(canvasId);
  const ctx = canvas.getContext("2d");
  const dpr = window.devicePixelRatio || 1;
  const rect = canvas.getBoundingClientRect();
  if (rect.width > 0 && (canvas.width !== Math.round(rect.width * dpr) || canvas.height !== Math.round(rect.height * dpr))) {
    canvas.width = Math.round(rect.width * dpr);
    canvas.height = Math.round(rect.height * dpr);
  }
  const W = canvas.width, H = canvas.height;
  ctx.clearRect(0, 0, W, H);

  let vals = [];
  for (const s of series) {
    for (const pt of history) {
      const v = pt[s.key];
      if (v !== null && v !== undefined && !Number.isNaN(v)) vals.push(Number(v));
    }
  }
  if (vals.length < 2) {
    document.getElementById(rangeId).textContent = "等待更多采样点…";
    ctx.fillStyle = "#64748b";
    ctx.font = `${12 * dpr}px sans-serif`;
    ctx.fillText("暂无足够历史曲线数据", 16 * dpr, H / 2);
    return;
  }
  let minV = Math.min(...vals), maxV = Math.max(...vals);
  document.getElementById(rangeId).textContent = `${minV.toFixed(1)} – ${maxV.toFixed(1)}`;
  if (maxV - minV < 1e-6) { minV -= 1; maxV += 1; }
  const padX = 10 * dpr, padY = 14 * dpr;

  ctx.strokeStyle = "#334155";
  ctx.lineWidth = 1 * dpr;
  for (let i = 0; i < 3; i++) {
    const y = padY + ((H - 2 * padY) * i) / 2;
    ctx.beginPath(); ctx.moveTo(padX, y); ctx.lineTo(W - padX, y); ctx.stroke();
  }

  for (const s of series) {
    ctx.strokeStyle = s.color;
    ctx.lineWidth = 2 * dpr;
    ctx.beginPath();
    let started = false;
    history.forEach((pt, idx) => {
      const v = pt[s.key];
      if (v === null || v === undefined || Number.isNaN(v)) { started = false; return; }
      const x = padX + ((W - 2 * padX) * idx) / Math.max(1, history.length - 1);
      const y = H - padY - ((Number(v) - minV) / (maxV - minV)) * (H - 2 * padY);
      if (!started) { ctx.moveTo(x, y); started = true; } else { ctx.lineTo(x, y); }
    });
    ctx.stroke();
  }
}

async function refresh() {
  try {
    const res = await fetch("/api/latest", { cache: "no-store" });
    const data = await res.json();
    const badge = document.getElementById("ble-badge");
    const bleText = document.getElementById("ble-text");
    if (data.connected && !data.stale) {
      badge.className = "badge ok";
      bleText.textContent = "BLE 已连接";
    } else if (data.connected) {
      badge.className = "badge warn";
      bleText.textContent = "已连接 · 等待新帧";
    } else {
      badge.className = "badge err";
      bleText.textContent = "BLE 未连接（自动重连中）";
    }
    document.getElementById("device-label").textContent = `设备: ${data.device_name || "--"}`;
    document.getElementById("age-label").textContent =
      data.sample_age_seconds === null ? "数据延迟: --" : `数据延迟: ${data.sample_age_seconds.toFixed(1)}s`;
    document.getElementById("pkt-label").textContent =
      `收包: ${data.packets_received_total} / 丢包: ${data.packets_lost_total}`;

    const m = (!data.stale && data.latest) ? data.latest : null;
    if (m && m.legacy_tvoc301) {
      document.getElementById("v-voc").textContent = fmt(m.tvoc_ug_m3, 3);
      document.getElementById("v-hcho").textContent = fmt(m.ch2o_mg_m3, 3);
      document.getElementById("v-eco2").textContent = fmt(m.co2_ppm, 3);
      document.getElementById("v-temp").textContent = "--";
      document.getElementById("v-rh").textContent = "--";
    } else {
      document.getElementById("v-voc").textContent = m && m.reading_valid ? fmt(m.voc_ug_m3, 0) : "--";
      document.getElementById("v-hcho").textContent = m && m.reading_valid ? fmt(m.hcho_ug_m3, 0) : "--";
      document.getElementById("v-eco2").textContent = m && m.reading_valid ? fmt(m.eco2_ppm, 0) : "--";
      document.getElementById("v-temp").textContent = m && m.reading_valid ? fmt(m.temperature_c, 2) : "--";
      document.getElementById("v-rh").textContent = m && m.reading_valid ? fmt(m.humidity_percent, 2) : "--";
      document.getElementById("s-temp-raw").textContent =
        m && m.reading_valid ? `模块原始: ${fmt(m.temperature_raw_c, 2)} °C` : "模块原始: --";
      document.getElementById("s-rh-raw").textContent =
        m && m.reading_valid ? `模块原始: ${fmt(m.humidity_raw_percent, 2)} %` : "模块原始: --";
    }
    document.getElementById("s-sensor").textContent =
      !m ? "传感器状态: 数据过期或未收到" : (m.sensor_online ? `传感器在线 (序号 #${m.sequence})` : "传感器串口读取错误");

    const hist = data.history || [];
    drawChart("chart-gas", "c-gas-range", hist, [
      { key: "voc_ug_m3", color: "#38bdf8" },
      { key: "hcho_ug_m3", color: "#f472b6" }
    ]);
    drawChart("chart-co2", "c-co2-range", hist, [
      { key: "eco2_ppm", color: "#a78bfa" }
    ]);
    drawChart("chart-climate", "c-climate-range", hist, [
      { key: "temperature_c", color: "#fb923c" },
      { key: "humidity_percent", color: "#34d399" }
    ]);
  } catch (err) {
    document.getElementById("ble-badge").className = "badge err";
    document.getElementById("ble-text").textContent = "本地桥接无响应";
  }
}
refresh();
setInterval(refresh, 2000);
</script>
</body>
</html>
"""


class CsvRecorder:
    """Append decoded BLE measurements to a local CSV file."""

    HEADERS = [
        "iso_timestamp",
        "device_name",
        "sequence",
        "sensor_online",
        "reading_valid",
        "voc_ug_m3",
        "hcho_ug_m3",
        "eco2_ppm",
        "temperature_c",
        "humidity_percent",
        "temperature_raw_c",
        "humidity_raw_percent",
    ]

    def __init__(self, path: Path) -> None:
        self._path = path
        self._lock = threading.Lock()
        self._path.parent.mkdir(parents=True, exist_ok=True)
        if not self._path.exists() or self._path.stat().st_size == 0:
            with self._path.open("w", newline="", encoding="utf-8") as fp:
                csv.writer(fp).writerow(self.HEADERS)

    def write(self, measurement: DecodedMeasurement, device_name: Optional[str]) -> None:
        row = [
            datetime.now(timezone.utc).astimezone().isoformat(timespec="seconds"),
            device_name or "",
            measurement.sequence,
            int(measurement.sensor_online),
            int(measurement.reading_valid),
            measurement.voc_ug_m3 if measurement.voc_ug_m3 is not None else "",
            measurement.hcho_ug_m3 if measurement.hcho_ug_m3 is not None else "",
            measurement.eco2_ppm if measurement.eco2_ppm is not None else "",
            measurement.temperature_c if measurement.temperature_c is not None else "",
            measurement.humidity_percent if measurement.humidity_percent is not None else "",
            measurement.temperature_raw_c if measurement.temperature_raw_c is not None else "",
            measurement.humidity_raw_percent if measurement.humidity_raw_percent is not None else "",
        ]
        with self._lock, self._path.open("a", newline="", encoding="utf-8") as fp:
            csv.writer(fp).writerow(row)


def dispatch_http_get(state: BridgeState, raw_path: str) -> tuple[HTTPStatus, str, bytes]:
    """Pure HTTP GET router used by ThreadingHTTPServer and hermetic unit tests."""
    path = raw_path.split("?", 1)[0]
    if path in ("/", "/index.html"):
        return HTTPStatus.OK, "text/html; charset=utf-8", DASHBOARD_HTML.encode("utf-8")
    if path == "/api/latest":
        payload = json.dumps(state.snapshot(), ensure_ascii=False).encode("utf-8")
        return HTTPStatus.OK, "application/json; charset=utf-8", payload
    if path == "/metrics":
        metrics = state.render_prometheus_metrics().encode("utf-8")
        return (
            HTTPStatus.OK,
            "text/plain; version=0.0.4; charset=utf-8",
            metrics,
        )
    return HTTPStatus.NOT_FOUND, "text/plain; charset=utf-8", b"Not Found\n"


def make_http_handler(state: BridgeState) -> type[BaseHTTPRequestHandler]:
    class BridgeRequestHandler(BaseHTTPRequestHandler):
        def do_GET(self) -> None:  # noqa: N802
            status, content_type, body = dispatch_http_get(state, self.path)
            self._send(status, content_type, body)

        def _send(self, status: HTTPStatus, content_type: str, body: bytes) -> None:
            self.send_response(status)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, fmt: str, *args: object) -> None:
            # Keep terminal output focused on live sensor readings.
            return

    return BridgeRequestHandler


def start_http_server(host: str, port: int, state: BridgeState) -> ThreadingHTTPServer:
    server = ThreadingHTTPServer((host, port), make_http_handler(state))
    server.daemon_threads = True
    thread = threading.Thread(target=server.serve_forever, name="ble-http", daemon=True)
    thread.start()
    return server


def _matches_target(
    device_name: Optional[str],
    device_address: str,
    service_uuids: list[str],
    *,
    target_device: Optional[str],
    name_prefix: str,
    pinned_address: Optional[str] = None,
) -> bool:
    if BLE_SERVICE_UUID not in {u.lower() for u in service_uuids}:
        return False
    if pinned_address:
        return device_address.lower() == pinned_address.lower()
    if target_device:
        needle = target_device.lower()
        return (
            device_address.lower() == needle
            or (device_name is not None and device_name.lower() == needle)
        )
    return not name_prefix or (device_name is not None and device_name.startswith(name_prefix))


async def run_ble_loop(
    state: BridgeState,
    stop_event: asyncio.Event,
    *,
    name_prefix: str,
    target_device: Optional[str],
    scan_timeout: float,
    csv_recorder: Optional[CsvRecorder],
    cloud: Optional[CloudPush] = None,
) -> None:
    try:
        from bleak import BleakClient, BleakScanner
    except ImportError as exc:
        print(
            "缺少 bleak 蓝牙依赖，请先执行:\n"
            "  pip3 install -r monitoring/ble-bridge/requirements.txt",
            file=sys.stderr,
        )
        raise SystemExit(2) from exc

    backoff = 1.0
    pinned_address = None
    while not stop_event.is_set():
        try:
            selector = pinned_address or target_device or f"名称前缀 '{name_prefix}'"
            print(
                f"正在扫描 BLE 设备 (服务 UUID={BLE_SERVICE_UUID}，目标 {selector})…",
                flush=True,
            )
            discovered = await BleakScanner.discover(timeout=scan_timeout, return_adv=True)
            matches = []
            for dev, adv in discovered.values():
                candidate_name = adv.local_name or dev.name
                if _matches_target(
                    candidate_name,
                    dev.address,
                    list(adv.service_uuids or []),
                    target_device=target_device,
                    name_prefix=name_prefix,
                    pinned_address=pinned_address,
                ):
                    matches.append((dev, candidate_name or dev.address))

            if len(matches) != 1:
                if matches:
                    options = ", ".join(f"{name} ({dev.address})" for dev, name in matches)
                    print(f"发现多个匹配设备，请用 --device 指定唯一设备：{options}", file=sys.stderr)
                await _sleep_or_stop(stop_event, backoff)
                backoff = min(backoff * 2.0, 15.0)
                continue

            chosen, chosen_name = matches[0]
            disconnected_event = asyncio.Event()

            def _on_disconnect(_client: object) -> None:
                state.set_connected(False)
                disconnected_event.set()

            print(f"正在连接 {chosen_name} ({chosen.address})…", flush=True)
            async with BleakClient(chosen, disconnected_callback=_on_disconnect) as client:
                # All boards share a service UUID and the same Prometheus target.
                # Reconnect only to this address, even if another board appears first.
                pinned_address = chosen.address
                backoff = 1.0
                state.set_connected(True, device_name=chosen_name, device_address=chosen.address)
                print(f"已连接 {chosen_name}，正在读取当前测量值并订阅 Notify…", flush=True)

                def _handle_frame(raw: bytes | bytearray, *, count_sequence: bool) -> None:
                    wall, mono = time.time(), time.monotonic()
                    try:
                        m = state.record_payload(raw, count_sequence=count_sequence,
                                                 now_unix=wall, now_monotonic=mono)
                    except ValueError as err:
                        print(f"忽略无效 BLE 数据包: {err}", file=sys.stderr, flush=True)
                        return
                    if cloud is not None:
                        cloud.record(state, wall, mono)
                    print(format_terminal_line(m, device_name=chosen_name), flush=True)
                    if csv_recorder is not None:
                        csv_recorder.write(m, chosen_name)

                try:
                    initial = await client.read_gatt_char(BLE_MEASUREMENT_UUID)
                    if initial:
                        _handle_frame(initial, count_sequence=False)
                except Exception as err:  # noqa: BLE001
                    print(f"初始读取跳过 ({err})，继续订阅通知", file=sys.stderr)

                def _on_notify(_sender: object, data: bytearray) -> None:
                    _handle_frame(data, count_sequence=True)

                await client.start_notify(BLE_MEASUREMENT_UUID, _on_notify)

                wait_stop = asyncio.create_task(stop_event.wait())
                wait_disc = asyncio.create_task(disconnected_event.wait())
                done, pending = await asyncio.wait(
                    {wait_stop, wait_disc}, return_when=asyncio.FIRST_COMPLETED
                )
                for task in pending:
                    task.cancel()
                if wait_disc in done and not stop_event.is_set():
                    print(f"{chosen_name} 蓝牙连接已断开，准备重连…", flush=True)
                else:
                    try:
                        await client.stop_notify(BLE_MEASUREMENT_UUID)
                    except Exception:  # noqa: BLE001
                        pass
        except asyncio.CancelledError:
            break
        except Exception as err:  # noqa: BLE001
            state.set_connected(False)
            print(f"BLE 连接异常: {err}（{backoff:.0f}s 后重试）", file=sys.stderr, flush=True)
            await _sleep_or_stop(stop_event, backoff)
            backoff = min(backoff * 2.0, 15.0)

    state.set_connected(False)


async def run_demo_loop(
    state: BridgeState,
    stop_event: asyncio.Event,
    *,
    interval: float,
    csv_recorder: Optional[CsvRecorder],
) -> None:
    """Generate synthetic 18-byte frames locally to preview UI & Alloy without hardware."""
    device_name = "BabyHealth-DEMO"
    state.set_connected(True, device_name=device_name, device_address="demo-local")
    seq = 1
    step = 0
    while not stop_event.is_set():
        voc = 22 + int(8 * math.sin(step / 5.0))
        hcho = 6 + int(2 * math.cos(step / 7.0))
        eco2 = 460 + int(45 * math.sin(step / 6.0))
        t_raw = int(round((25.8 + 0.4 * math.sin(step / 10.0)) * 100))
        rh_raw = int(round((48.0 + 2.0 * math.cos(step / 9.0)) * 100))
        t_comp = t_raw - 120
        rh_comp = min(10000, int(round(rh_raw * 1.07)))
        frame = BLE_PAYLOAD_STRUCT.pack(
            BLE_PAYLOAD_VERSION,
            BLE_FLAG_SENSOR_ONLINE | BLE_FLAG_READING_VALID,
            seq & 0xFFFF,
            voc,
            hcho,
            eco2,
            t_raw,
            rh_raw,
            t_comp,
            rh_comp,
        )
        m = state.record_payload(frame, count_sequence=True)
        print(format_terminal_line(m, device_name=device_name), flush=True)
        if csv_recorder is not None:
            csv_recorder.write(m, device_name)
        seq = (seq + 1) & 0xFFFF
        step += 1
        await _sleep_or_stop(stop_event, interval)
    state.set_connected(False)


async def _sleep_or_stop(stop_event: asyncio.Event, seconds: float) -> None:
    try:
        await asyncio.wait_for(stop_event.wait(), timeout=seconds)
    except asyncio.TimeoutError:
        pass


def parse_args(argv: Optional[list[str]] = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="ESP32-S3 Baby Health Monitor BLE 接收桥接与 Prometheus 导出服务"
    )
    parser.add_argument(
        "--host",
        default="127.0.0.1",
        help="本地 HTTP 监听地址（默认 127.0.0.1；若需局域网其他机器抓取可改为 0.0.0.0）",
    )
    parser.add_argument("--port", type=int, default=9464, help="本地 HTTP 端口（默认 9464）")
    parser.add_argument(
        "--name-prefix",
        default="BabyHealth",
        help="广播名称前缀过滤（默认 BabyHealth）",
    )
    parser.add_argument(
        "--device",
        default=None,
        help="指定精确的广播名、蓝牙地址或 CoreBluetooth UUID，替代名称前缀过滤",
    )
    parser.add_argument(
        "--scan-timeout",
        type=float,
        default=5.0,
        help="单次 BLE 扫描时长（秒，默认 5.0）",
    )
    parser.add_argument(
        "--stale-seconds",
        type=float,
        default=DEFAULT_STALE_SECONDS,
        help=f"连续无新包的过期时间（默认 {DEFAULT_STALE_SECONDS:g} 秒，建议至少为通知周期的 2 倍；断连立即过期）",
    )
    parser.add_argument(
        "--history-points",
        type=int,
        default=360,
        help="本地网页保留的历史采样点数（默认 360）",
    )
    parser.add_argument(
        "--csv",
        type=Path,
        default=None,
        help="可选：将每次收到的测量数据追加保存到指定 CSV 文件",
    )
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument(
        "--demo",
        action="store_true",
        help="演示模式：不访问蓝牙，生成模拟 18 字节帧以测试网页与 Grafana Alloy 链路",
    )
    mode.add_argument("--cloud-push", action="store_true",
                      help="启用 SQLite 缓存，每 60 秒直接批量上报 Grafana Cloud")
    parser.add_argument("--env-file", type=Path,
                        help="本地 Grafana 配置文件（默认 monitoring/grafana-cloud/.env，环境变量优先）")
    parser.add_argument("--db-path", type=Path, default=DEFAULT_DB,
                        help="直推缓存路径（默认 monitoring/ble-bridge/data/metrics.sqlite3）")
    return parser.parse_args(argv)


def main(argv: Optional[list[str]] = None) -> int:
    args = parse_args(argv)
    state = BridgeState(
        stale_after_seconds=args.stale_seconds,
        history_limit=args.history_points,
    )
    if args.cloud_push:
        logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
        try:
            writer, destination = cloud_settings(args.env_file)
        except (OSError, ValueError) as error:
            print(f"Grafana 配置错误：{error}", file=sys.stderr)
            return 2
    csv_recorder = CsvRecorder(args.csv) if args.csv else None
    server = start_http_server(args.host, args.port, state)
    actual_host, actual_port = server.server_address[:2]
    print(
        f"本地面板已启动: http://{actual_host}:{actual_port}/  "
        f"(Prometheus: http://{actual_host}:{actual_port}/metrics)",
        flush=True,
    )

    async def _runner() -> None:
        stop_event = asyncio.Event()
        loop = asyncio.get_running_loop()
        for sig in (signal.SIGINT, signal.SIGTERM):
            try:
                loop.add_signal_handler(sig, stop_event.set)
            except NotImplementedError:
                pass
        if args.demo:
            await run_demo_loop(state, stop_event, interval=2.0, csv_recorder=csv_recorder)
        else:
            cloud = None
            if args.cloud_push:
                outbox = Outbox(args.db_path, destination)
                cloud = CloudPush(outbox, writer)
                print("Grafana Cloud 直推已启用：60 秒批量上报，SQLite 缓存已打开", flush=True)
                worker = asyncio.create_task(cloud.run(state, stop_event))
                # A crashed sender must not leave a healthy-looking local-only service.
                worker.add_done_callback(lambda _: stop_event.set())
            try:
                await run_ble_loop(
                    state,
                    stop_event,
                    name_prefix=args.name_prefix,
                    target_device=args.device,
                    scan_timeout=args.scan_timeout,
                    csv_recorder=csv_recorder,
                    cloud=cloud,
                )
            finally:
                if cloud is not None:
                    stop_event.set()
                    try:
                        await worker
                        # No more BLE callbacks or background requests: send
                        # the partial minute before the Mac goes offline.
                        await cloud.flush(stop_event, final=True)
                    finally:
                        outbox.close()

    try:
        asyncio.run(_runner())
    except KeyboardInterrupt:
        pass
    except (OSError, ValueError, sqlite3.Error) as error:
        print(f"桥接启动或缓存错误：{error}", file=sys.stderr)
        return 2
    finally:
        server.shutdown()
        server.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
