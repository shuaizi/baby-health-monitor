"""Hermetic tests for BLE queue persistence, replay, and configuration."""

import asyncio
import io
import math
import os
from pathlib import Path
import sys
import tempfile
import threading
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "monitoring/ble-bridge"))
import bridge
import cloud_push
from ble_payload import BLE_PAYLOAD_STRUCT, BridgeState
from cloud_push import BATCH_SIZE, CloudPush, Outbox, cloud_settings

TS = 1790000000000
SAMPLE = {"baby_sensor_online": 1}
ENV = {
    "GRAFANA_CLOUD_REMOTE_WRITE_URL": "https://prometheus-test.grafana.net/api/prom/push",
    "GRAFANA_CLOUD_METRICS_USER": "321",
    "GRAFANA_CLOUD_METRICS_TOKEN": "fake-value-for-tests-only",
}


class CloudTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name) / "data" / "test.sqlite3"
        self.out = Outbox(self.path, "TEST")
        self.addCleanup(lambda: self.out.close())
        self.writer = Mock()
        self.writer.send.return_value = 204
        self.stop = asyncio.Event()
        self.cloud = CloudPush(self.out, self.writer)

    async def test_12_frames_1_batch_and_same_metrics_as_local(self):
        self.assertEqual(cloud_push.INTERVAL, 60)
        state = BridgeState()
        state.set_connected(True)
        for seq in range(12):
            packet = BLE_PAYLOAD_STRUCT.pack(1, 3, seq, 12, 4, 370, 2621, 2200, 2521, 2341)
            wall = TS / 1000 + seq * 5
            state.record_payload(packet, now_unix=wall, now_monotonic=seq * 5)
            self.cloud.record(state, wall, seq * 5)
        self.writer.send.assert_not_called()
        self.assertEqual(await self.cloud.flush(self.stop), 60)
        self.writer.send.assert_called_once()
        rows = self.writer.send.call_args.args[0]
        self.assertEqual([ts for ts, _ in rows], [TS + i * 5000 for i in range(12)])
        self.assertEqual(rows[-1][1], {
            line.split()[0]: float(line.split()[1])
            for line in state.render_prometheus_metrics(55).splitlines() if line.startswith("baby_")
        })
        self.assertEqual(self.out.batch(), [])

    async def test_network_failure_restart_then_ordered_replay(self):
        self.writer.send.side_effect = OSError("never log this secret")
        for i in range(8):
            self.out.append(TS + i, SAMPLE)
        with self.assertLogs("bridge.cloud") as logs:
            self.assertEqual(await self.cloud.flush(self.stop), 5)
        self.assertNotIn("secret", str(logs.output))
        self.out.close()
        self.out = Outbox(self.path, "TEST")
        writer = Mock()
        writer.send.return_value = 200
        push = CloudPush(self.out, writer)
        task = asyncio.create_task(push.run(BridgeState(), self.stop))
        try:
            for _ in range(100):
                if not self.out.batch():
                    break
                await asyncio.sleep(0.01)
            self.assertEqual(self.out.batch(), [])
            self.assertEqual(writer.send.call_args, self.writer.send.call_args)
        finally:
            self.stop.set()
            await task

    async def test_inflight_append_kept_and_does_not_block_ble(self):
        started, release = threading.Event(), threading.Event()

        def send(batch):
            started.set()
            if not release.wait(3):
                raise AssertionError("Upload blocked the BLE loop")
            return 204

        self.writer.send.side_effect = send
        self.out.append(TS, SAMPLE)
        sending = asyncio.create_task(self.cloud.flush(self.stop))
        try:
            self.assertTrue(await asyncio.to_thread(started.wait, 2))
            self.out.append(TS, SAMPLE)
        finally:
            release.set()
            await sending
        self.assertEqual(self.out.batch(), [(TS + 1, SAMPLE)])

    async def test_backoff_then_backlog_drains_oldest_first(self):
        self.out.append(TS, SAMPLE)
        self.writer.send.side_effect = [503, 429, 204, 204, 204]
        with self.assertLogs("bridge.cloud"):
            self.assertEqual(await self.cloud.flush(self.stop), 5)
            for i in range(BATCH_SIZE + 2):
                self.out.append(TS + 1 + i, SAMPLE)
            self.assertEqual(await self.cloud.flush(self.stop), 10)
        await self.cloud.flush(self.stop)
        calls = [call.args[0] for call in self.writer.send.call_args_list]
        self.assertEqual([len(batch) for batch in calls], [1, 1, 1, BATCH_SIZE, 2])
        self.assertEqual([ts for batch in calls[2:] for ts, _ in batch],
                         list(range(TS, TS + BATCH_SIZE + 3)))
        self.assertEqual(self.out.batch(), [])

    async def test_auth_pauses_without_deletion_bad_batch_is_quarantined(self):
        self.out.append(TS, SAMPLE)
        self.writer.send.side_effect = [401, 400, 204]
        with self.assertLogs("bridge.cloud"):
            await self.cloud.flush(self.stop)
            await self.cloud.flush(self.stop)
            self.writer.send.assert_called_once()
            self.assertEqual(self.out.batch(), [(TS, SAMPLE)])
            restarted = CloudPush(self.out, self.writer)
            await restarted.flush(self.stop)
        self.out.append(TS + 1, SAMPLE)
        await restarted.flush(self.stop)
        self.assertEqual(self.out.batch(), [])
        self.assertEqual(self.out.db.execute("SELECT ts_ms,rejected_http FROM samples").fetchall(),
                         [(TS, 400)])

    async def test_no_ble_heartbeat_not_a_fake_sensor_reading(self):
        state = BridgeState()
        state.set_connected(True)
        state.record_payload(BLE_PAYLOAD_STRUCT.pack(1, 3, 9, 7, 8, 400, 2310, 4030, 2200, 4200))
        state.set_connected(False)
        with patch.object(cloud_push, "INTERVAL", 0.03):
            task = asyncio.create_task(self.cloud.run(state, self.stop))
            try:
                for _ in range(100):
                    if self.writer.send.called:
                        break
                    await asyncio.sleep(0.01)
            finally:
                self.stop.set()
                await task
        values = self.writer.send.call_args.args[0][0][1]
        self.assertEqual(values["baby_ble_connected"], 0)
        self.assertTrue(math.isnan(values["baby_sensor_online"]))
        self.assertTrue(math.isnan(values["baby_temperature_celsius"]))

    def test_config_rotation_and_isolation(self):
        path = self.path.parent / "mock.env"
        path.write_text("".join(f"{key}='{value}'\n" for key, value in ENV.items()), encoding="utf8")
        with patch.dict(os.environ, {}, clear=True):
            _, target = cloud_settings(path)
            self.assertNotIn(ENV["GRAFANA_CLOUD_METRICS_TOKEN"], target)
            os.environ["GRAFANA_CLOUD_METRICS_TOKEN"] = "new-test-token"
            self.assertEqual(cloud_settings(path)[1], target)
            os.environ["GRAFANA_CLOUD_INSTANCE"] = "other"
            self.assertNotEqual(cloud_settings(path)[1], target)
        with self.assertRaises(ValueError):
            Outbox(self.path, target)

    def test_clock_rollback_keeps_bad_sample_off_wire(self):
        self.out.append(TS, SAMPLE)
        with self.assertLogs("bridge.cloud"):
            self.out.append(TS - 60000, SAMPLE)
        self.assertEqual(self.out.batch(), [(TS, SAMPLE)])
        self.assertEqual(self.out.db.execute("SELECT received_ms FROM clock_errors").fetchone(),
                         (TS - 60000,))

    async def test_shutdown_flushes_partial_minute_after_worker_stops(self):
        self.out.append(TS, SAMPLE)
        task = asyncio.create_task(self.cloud.run(BridgeState(), self.stop))
        await asyncio.sleep(0.02)
        self.stop.set()
        await task
        self.writer.send.assert_not_called()
        self.assertEqual(self.out.batch(), [(TS, SAMPLE)])
        await self.cloud.flush(self.stop, final=True)
        self.writer.send.assert_called_once_with([(TS, SAMPLE)])
        self.assertEqual(self.out.batch(), [])

    async def test_shutdown_limits_work_and_preserves_failed_batch(self):
        self.stop.set()
        for i in range(BATCH_SIZE + 1):
            self.out.append(TS + i, SAMPLE)
        await self.cloud.flush(self.stop, final=True)
        self.writer.send.assert_called_once()
        self.assertEqual(self.out.batch(), [(TS + BATCH_SIZE, SAMPLE)])
        self.writer.send.side_effect = OSError("offline")
        with self.assertLogs("bridge.cloud"):
            await self.cloud.flush(self.stop, final=True)
        self.assertEqual(self.out.batch(), [(TS + BATCH_SIZE, SAMPLE)])

    async def test_shutdown_respects_backoff_and_auth_pause(self):
        self.out.append(TS, SAMPLE)
        for status in (401, 429, 503):
            with self.subTest(status=status), self.assertLogs("bridge.cloud"):
                writer = Mock()
                writer.send.return_value = status
                push = CloudPush(self.out, writer)
                await push.flush(self.stop)
                await push.flush(self.stop, final=True)
                writer.send.assert_called_once()
                self.assertEqual(self.out.batch(), [(TS, SAMPLE)])

    async def test_replay_isolates_overnight_gap_and_drains_new_data_immediately(self):
        old = [(TS + i * 5000, SAMPLE) for i in range(12)]
        new = [(TS + 19 * 3600000 + i * 5000, SAMPLE) for i in range(3)]
        for ts, values in old + new:
            self.out.append(ts, values)
        self.writer.send.side_effect = [503, 400, 200]
        with self.assertLogs("bridge.cloud") as logs:
            self.assertEqual(await self.cloud.flush(self.stop), 5)
            self.assertEqual(await self.cloud.flush(self.stop), 60)
        self.assertEqual([c.args[0] for c in self.writer.send.call_args_list], [old, old, new])
        self.assertEqual(self.out.batch(), [])
        self.assertEqual(self.out.db.execute(
            "SELECT ts_ms, rejected_http FROM samples ORDER BY ts_ms"
        ).fetchall(), [(ts, 400) for ts, _ in old])
        self.assertIn(f"{old[0][0]}..{old[-1][0]}", str(logs.output))
        self.assertNotIn("baby_sensor_online", str(logs.output))

    def test_demo_push_and_missing_credentials_refused(self):
        with patch("sys.stderr", new_callable=io.StringIO), self.assertRaises(SystemExit):
            bridge.parse_args(["--demo", "--cloud-push"])
        with patch.dict(os.environ, {}, clear=True), patch.object(cloud_push, "DEFAULT_ENV", self.path.parent / "absent"):
            with self.assertRaises(ValueError):
                cloud_settings()
        self.assertFalse(bridge.parse_args([]).cloud_push)
