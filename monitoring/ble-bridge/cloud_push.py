"""Durable BLE snapshots and a single, chronological Grafana Cloud sender."""

from __future__ import annotations

import asyncio
import json
import logging
import math
import os
from pathlib import Path
import sqlite3
import time

from ble_payload import BridgeState
from remote_write import RemoteWriter


LOG = logging.getLogger("bridge.cloud")
INTERVAL = 60
BATCH_SIZE = 120
# Keep disconnected sessions separate. This is not a server-side age cutoff.
MAX_GAP_MS = 2 * INTERVAL * 1000
BASE = Path(__file__).resolve().parent
DEFAULT_DB = BASE / "data" / "metrics.sqlite3"
DEFAULT_ENV = BASE.parent / "grafana-cloud" / ".env"


def cloud_settings(env_file: Path | None = None) -> tuple[RemoteWriter, str]:
    """Read only simple KEY=VALUE entries, never shell commands or interpolation."""
    path = env_file or DEFAULT_ENV
    settings = {}
    if env_file or path.exists():
        for line in path.read_text(encoding="utf-8").splitlines():
            key, sep, value = line.strip().partition("=")
            if not sep or not key.startswith("GRAFANA_CLOUD_"):
                continue
            value = value.strip()
            if len(value) >= 2 and value[0] == value[-1] and value[0] in ("'", '"'):
                value = value[1:-1]
            settings[key.strip()] = value

    def get(key: str, default: str = "") -> str:
        key = "GRAFANA_CLOUD_" + key
        value = os.environ.get(key, settings.get(key, default))
        if not value or "REPLACE_WITH_" in value:
            raise ValueError(f"请在环境变量或本地 .env 文件配置 {key}")
        return value

    url, user = get("REMOTE_WRITE_URL"), get("METRICS_USER")
    job, instance = get("JOB", "baby-health-monitor"), get("INSTANCE", "esp32s3-01")
    writer = RemoteWriter(url, user, get("METRICS_TOKEN"), job, instance)
    # Changing a token must not orphan an existing queue.
    return writer, json.dumps([url, user, job, instance])


class Outbox:
    """Only the asyncio event loop owns SQLite. No transaction spans an HTTP call."""

    def __init__(self, path: Path, destination: str):
        path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
        path.touch(mode=0o600, exist_ok=True)
        self.db = sqlite3.connect(str(path), timeout=1)
        try:
            self.db.execute("PRAGMA journal_mode=WAL")
            self.db.execute("PRAGMA synchronous=FULL")
            with self.db:
                self.db.execute("""CREATE TABLE IF NOT EXISTS target (
                    id INTEGER PRIMARY KEY CHECK(id=1), destination TEXT NOT NULL,
                    last_ms INTEGER NOT NULL)""")
                self.db.execute("INSERT OR IGNORE INTO target VALUES(1, ?, 0)", (destination,))
                saved = self.db.execute("SELECT destination FROM target").fetchone()[0]
                if saved != destination:
                    raise ValueError("SQLite 缓存对应其他云端目标，请使用独立的 --db-path")
                self.db.execute("""CREATE TABLE IF NOT EXISTS samples (
                    ts_ms INTEGER PRIMARY KEY, metrics TEXT NOT NULL, rejected_http INTEGER)""")
                self.db.execute("""CREATE INDEX IF NOT EXISTS pending ON samples(ts_ms)
                                   WHERE rejected_http IS NULL""")
        except Exception:
            self.close()
            raise

    def close(self):
        self.db.close()

    def append(self, timestamp_ms: int, values: dict[str, float | None]):
        payload = json.dumps(values, separators=(",", ":"), allow_nan=False)
        with self.db:
            # Disambiguate near-simultaneous callbacks but don't fabricate a
            # stream of future timestamps after a large clock correction.
            cursor = self.db.execute(
                "UPDATE target SET last_ms=max(last_ms+1, ?) WHERE last_ms <= ?",
                (timestamp_ms, timestamp_ms + 1000))
            if not cursor.rowcount:
                LOG.error("系统时间倒退，已将异常时间的样本保留在本地，请检查系统时钟")
                self.db.execute("""CREATE TABLE IF NOT EXISTS clock_errors (
                    received_ms INTEGER NOT NULL, metrics TEXT NOT NULL)""")
                self.db.execute("INSERT INTO clock_errors VALUES(?,?)", (timestamp_ms, payload))
                return
            self.db.execute("INSERT INTO samples(ts_ms,metrics) SELECT last_ms, ? FROM target", (payload,))

    def batch(self, limit: int = BATCH_SIZE) -> list[tuple[int, dict[str, float]]]:
        rows = self.db.execute(
            "SELECT ts_ms, metrics FROM samples WHERE rejected_http IS NULL ORDER BY ts_ms LIMIT ?",
            (limit,),
        )
        return [(ts, {k: math.nan if v is None else v for k, v in json.loads(data).items()})
                for ts, data in rows]

    def finish(self, last_ms: int, status: int):
        with self.db:
            if 200 <= status < 300:
                self.db.execute(
                    "DELETE FROM samples WHERE ts_ms<=? AND rejected_http IS NULL", (last_ms,))
            else:
                self.db.execute(
                    "UPDATE samples SET rejected_http=? WHERE ts_ms<=? AND rejected_http IS NULL",
                    (status, last_ms))


class CloudPush:
    """Persist on reception. Only the HTTPS operation runs off the event loop."""

    def __init__(self, outbox: Outbox, writer: RemoteWriter):
        self.outbox = outbox
        self.writer = writer
        self._replay = bool(outbox.batch(1))
        self._retry_size = BATCH_SIZE
        self._failures = 0
        self._paused = False

    def record(self, state: BridgeState, wall: float, mono: float):
        try:
            self.outbox.append(int(wall * 1000), state.metric_values(mono))
        except sqlite3.Error:
            LOG.exception("SQLite 缓存写入失败，本帧未保存；请检查可用空间和权限")

    async def flush(self, stop: asyncio.Event, *, final: bool = False) -> int:
        """Drain in order. On shutdown, try one batch without bypassing backoff."""
        if final and self._failures:
            return INTERVAL
        while not self._paused and (final or not stop.is_set()):
            batch = self.outbox.batch(self._retry_size)
            if not batch:
                break
            # A 400 can quarantine a whole request, even if only its oldest
            # points were rejected. Never bundle a long gap into that request.
            more = self._failures > 0 or len(batch) == BATCH_SIZE
            for i in range(1, len(batch)):
                if batch[i][0] - batch[i - 1][0] > MAX_GAP_MS:
                    batch = batch[:i]
                    more = True
                    break
            try:
                status = await asyncio.to_thread(self.writer.send, batch)
            except OSError:
                status = 0
            if status in (0, 429) or 500 <= status < 600:
                self._retry_size = len(batch)
                self._failures += 1
                delay = min(300, 5 * 2 ** min(self._failures - 1, 6))
                LOG.warning("云端写入失败 (%s)，保留缓存，%ds 后重试",
                            f"HTTP {status}" if status else "网络异常", delay)
                return delay
            if not (200 <= status < 300 or status in (400, 422)):
                self._paused = True
                LOG.error("云端返回 HTTP %d，保留缓存并暂停发送；检查地址和权限后重启", status)
                break

            self.outbox.finish(batch[-1][0], status)
            self._failures = 0
            self._retry_size = BATCH_SIZE
            if status in (400, 422):
                LOG.error("HTTP %d，SQLite 隔离 %d 条，时间戳 %d..%d ms，最旧样本距今 %.0f 秒；"
                          "请在 Grafana Cloud Usage Insights 核对写入错误",
                          status, len(batch), batch[0][0], batch[-1][0],
                          time.time() - batch[0][0] / 1000)
            else:
                LOG.info("Grafana Cloud 已接受 %d 条快照 (HTTP %d)", len(batch), status)
            if final or not more:
                break
        return INTERVAL

    async def run(self, state: BridgeState, stop: asyncio.Event):
        # Replay a previous session immediately, otherwise wait for the first
        # minute. Do not push a stale cached reading as a new sample.
        loop = asyncio.get_running_loop()
        tick = loop.time() + INTERVAL
        send_at = loop.time() if self._replay else tick
        while not stop.is_set():
            try:
                await asyncio.wait_for(stop.wait(), timeout=max(0, min(tick, send_at) - loop.time()))
                return
            except asyncio.TimeoutError:
                pass
            if loop.time() >= tick:
                if state.metric_values()["baby_sensor_online"] is None:
                    self.record(state, time.time(), time.monotonic())
                tick += INTERVAL
                if tick <= loop.time():
                    tick = loop.time() + INTERVAL
            if loop.time() >= send_at:
                try:
                    delay = await self.flush(stop)
                except sqlite3.Error:
                    LOG.exception("读取或确认 SQLite 队列失败，将重试")
                    delay = INTERVAL
                send_at = loop.time() + delay if self._failures else tick
