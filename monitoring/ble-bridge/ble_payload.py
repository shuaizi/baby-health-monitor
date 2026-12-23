"""Decode ESP32-S3 Baby Health Monitor BLE payloads and format Prometheus metrics.

Pure Python standard library module shared by bridge.py and unit tests.
"""

from __future__ import annotations

from collections import deque
from dataclasses import dataclass
import math
import struct
import threading
import time
from typing import Any, Deque, Dict, List, Optional


BLE_PAYLOAD_VERSION = 1
BLE_PAYLOAD_SIZE = 18
BLE_PAYLOAD_STRUCT = struct.Struct("<BBHHHHhHhH")

# V1 doesn't carry the configured interval. Allow two periods at the firmware
# maximum (BABY_HEALTH_BLE_NOTIFY_INTERVAL_SECONDS), even on first connection.
DEFAULT_STALE_SECONDS = 2 * 60.0

BLE_FLAG_SENSOR_ONLINE = 0x01
BLE_FLAG_READING_VALID = 0x02
BLE_FLAG_LEGACY_TVOC301 = 0x04

TEMPERATURE_UNAVAILABLE = -32768
HUMIDITY_UNAVAILABLE = 65535

BLE_SERVICE_UUID = "8f9a1c20-5b7e-4d3a-9e61-2c4b7a1d0e01"
BLE_MEASUREMENT_UUID = "8f9a1c21-5b7e-4d3a-9e61-2c4b7a1d0e01"


@dataclass(frozen=True)
class DecodedMeasurement:
    version: int
    sensor_online: bool
    reading_valid: bool
    legacy_tvoc301: bool
    sequence: int
    voc_ug_m3: Optional[int] = None
    hcho_ug_m3: Optional[int] = None
    eco2_ppm: Optional[int] = None
    temperature_raw_c: Optional[float] = None
    humidity_raw_percent: Optional[float] = None
    temperature_c: Optional[float] = None
    humidity_percent: Optional[float] = None
    tvoc_ug_m3: Optional[float] = None
    ch2o_mg_m3: Optional[float] = None
    co2_ppm: Optional[float] = None

    def to_dict(self) -> Dict[str, Any]:
        return {
            "version": self.version,
            "sensor_online": self.sensor_online,
            "reading_valid": self.reading_valid,
            "legacy_tvoc301": self.legacy_tvoc301,
            "sequence": self.sequence,
            "voc_ug_m3": self.voc_ug_m3,
            "hcho_ug_m3": self.hcho_ug_m3,
            "eco2_ppm": self.eco2_ppm,
            "temperature_raw_c": self.temperature_raw_c,
            "humidity_raw_percent": self.humidity_raw_percent,
            "temperature_c": self.temperature_c,
            "humidity_percent": self.humidity_percent,
            "tvoc_ug_m3": self.tvoc_ug_m3,
            "ch2o_mg_m3": self.ch2o_mg_m3,
            "co2_ppm": self.co2_ppm,
        }


def _decode_temp(raw_centi: int) -> Optional[float]:
    if raw_centi == TEMPERATURE_UNAVAILABLE:
        return None
    return round(raw_centi / 100.0, 2)


def _decode_humidity(raw_centi: int) -> Optional[float]:
    if raw_centi == HUMIDITY_UNAVAILABLE:
        return None
    return round(raw_centi / 100.0, 2)


def decode_ble_payload(data: bytes | bytearray | memoryview) -> DecodedMeasurement:
    raw = bytes(data)
    if len(raw) != BLE_PAYLOAD_SIZE:
        raise ValueError(
            f"Expected {BLE_PAYLOAD_SIZE}-byte BLE payload, got {len(raw)} bytes"
        )
    (
        version,
        flags,
        sequence,
        f_voc,
        f_hcho,
        f_eco2,
        t_raw,
        rh_raw,
        t_comp,
        rh_comp,
    ) = BLE_PAYLOAD_STRUCT.unpack(raw)

    if version != BLE_PAYLOAD_VERSION:
        raise ValueError(f"Unsupported BLE payload version: {version}")

    sensor_online = bool(flags & BLE_FLAG_SENSOR_ONLINE)
    reading_valid = sensor_online and bool(flags & BLE_FLAG_READING_VALID)
    legacy = bool(flags & BLE_FLAG_LEGACY_TVOC301)

    if not reading_valid:
        return DecodedMeasurement(
            version=version,
            sensor_online=sensor_online,
            reading_valid=False,
            legacy_tvoc301=legacy,
            sequence=sequence,
        )

    if legacy:
        return DecodedMeasurement(
            version=version,
            sensor_online=True,
            reading_valid=True,
            legacy_tvoc301=True,
            sequence=sequence,
            tvoc_ug_m3=f_voc / 1000.0,
            ch2o_mg_m3=f_hcho / 1000.0,
            co2_ppm=f_eco2 / 1000.0,
        )

    return DecodedMeasurement(
        version=version,
        sensor_online=True,
        reading_valid=True,
        legacy_tvoc301=False,
        sequence=sequence,
        voc_ug_m3=f_voc,
        hcho_ug_m3=f_hcho,
        eco2_ppm=f_eco2,
        temperature_raw_c=_decode_temp(t_raw),
        humidity_raw_percent=_decode_humidity(rh_raw),
        temperature_c=_decode_temp(t_comp),
        humidity_percent=_decode_humidity(rh_comp),
    )


def sequence_lost_count(previous_seq: Optional[int], current_seq: int) -> int:
    """Compute lost 16-bit notification packets between consecutive receptions.

    Duplicate sequences (delta == 0, e.g. initial GATT read followed by the same
    sequence) report 0 lost. Backward jumps (> 32768, e.g. device reboot) are
    treated as a sequence reset rather than ~65k lost packets.
    """
    if previous_seq is None:
        return 0
    delta = (current_seq - previous_seq) & 0xFFFF
    if delta <= 1 or delta > 0x8000:
        return 0
    return delta - 1


def _format_prom_value(value: Optional[float | int], fixed_milli: bool = False) -> str:
    if value is None:
        return "NaN"
    if isinstance(value, float) and not math.isfinite(value):
        return "NaN"
    if fixed_milli:
        return f"{float(value):.3f}"
    if isinstance(value, int) or (isinstance(value, float) and value.is_integer()):
        return f"{int(value)}"
    return f"{value:.9g}"


class BridgeState:
    """Thread-safe telemetry store shared by BLE asyncio loop and HTTP server."""

    def __init__(
        self,
        stale_after_seconds: float = DEFAULT_STALE_SECONDS,
        history_limit: int = 360,
    ) -> None:
        if not math.isfinite(stale_after_seconds) or stale_after_seconds <= 0:
            raise ValueError("stale_after_seconds must be finite and positive")
        self._stale_after_seconds = float(stale_after_seconds)
        self._lock = threading.Lock()
        self._connected = False
        self._ever_connected = False
        self._device_name: Optional[str] = None
        self._device_address: Optional[str] = None
        self._last_measurement: Optional[DecodedMeasurement] = None
        self._last_received_monotonic: Optional[float] = None
        self._last_received_unix: Optional[float] = None
        self._last_sequence: Optional[int] = None
        self._packets_received_total = 0
        self._packets_lost_total = 0
        self._reconnects_total = 0
        self._history: Deque[Dict[str, Any]] = deque(maxlen=max(10, history_limit))

    @property
    def stale_after_seconds(self) -> float:
        return self._stale_after_seconds

    def set_connected(
        self,
        connected: bool,
        device_name: Optional[str] = None,
        device_address: Optional[str] = None,
    ) -> None:
        with self._lock:
            if not connected:
                self._connected = False
                return

            # Compare addresses first: two boards may share the same name.
            if device_address is not None:
                changed = device_address.lower() != (self._device_address or "").lower()
            else:
                changed = device_name is not None and device_name != self._device_name
            if changed:
                self._history.clear()
            if changed or device_name is not None:
                self._device_name = device_name
            if changed or device_address is not None:
                self._device_address = device_address

            if changed or not self._connected:
                if self._ever_connected:
                    self._reconnects_total += 1
                self._ever_connected = True
                self._last_measurement = None
                self._last_received_monotonic = None
                self._last_received_unix = None
                # The initial read, or first notification when the read fails,
                # establishes a new baseline without counting disconnected time.
                self._last_sequence = None
            self._connected = True

    def record_payload(
        self,
        payload: bytes | bytearray | memoryview,
        *,
        count_sequence: bool = True,
        now_monotonic: Optional[float] = None,
        now_unix: Optional[float] = None,
    ) -> DecodedMeasurement:
        measurement = decode_ble_payload(payload)
        mono = time.monotonic() if now_monotonic is None else now_monotonic
        wall = time.time() if now_unix is None else now_unix

        with self._lock:
            if count_sequence:
                self._packets_lost_total += sequence_lost_count(
                    self._last_sequence, measurement.sequence
                )
            if count_sequence or self._last_sequence is None:
                self._last_sequence = measurement.sequence

            self._packets_received_total += 1
            self._last_measurement = measurement
            self._last_received_monotonic = mono
            self._last_received_unix = wall

            if measurement.reading_valid:
                self._history.append(
                    {
                        "ts": round(wall, 3),
                        "sequence": measurement.sequence,
                        "voc_ug_m3": measurement.voc_ug_m3,
                        "hcho_ug_m3": measurement.hcho_ug_m3,
                        "eco2_ppm": measurement.eco2_ppm,
                        "temperature_c": measurement.temperature_c,
                        "humidity_percent": measurement.humidity_percent,
                        "temperature_raw_c": measurement.temperature_raw_c,
                        "humidity_raw_percent": measurement.humidity_raw_percent,
                        "tvoc_ug_m3": measurement.tvoc_ug_m3,
                        "ch2o_mg_m3": measurement.ch2o_mg_m3,
                        "co2_ppm": measurement.co2_ppm,
                    }
                )
        return measurement

    def _sample_status_locked(self, now: float) -> tuple[Optional[float], bool]:
        if self._last_received_monotonic is None:
            return None, False
        age = max(0.0, now - self._last_received_monotonic)
        return age, self._connected and age < self._stale_after_seconds

    def snapshot(self, now_monotonic: Optional[float] = None) -> Dict[str, Any]:
        mono = time.monotonic() if now_monotonic is None else now_monotonic
        with self._lock:
            age, fresh = self._sample_status_locked(mono)
            return {
                "connected": self._connected,
                "stale": not fresh,
                "stale_after_seconds": self._stale_after_seconds,
                "device_name": self._device_name,
                "device_address": self._device_address,
                "sample_age_seconds": None if age is None else round(age, 3),
                "last_updated_unix": self._last_received_unix,
                "packets_received_total": self._packets_received_total,
                "packets_lost_total": self._packets_lost_total,
                "reconnects_total": self._reconnects_total,
                "latest": None
                if self._last_measurement is None
                else self._last_measurement.to_dict(),
                "history": list(self._history),
            }

    def _metrics(self, now_monotonic: Optional[float] = None):
        """Build one snapshot for both the text exporter and remote write."""
        mono = time.monotonic() if now_monotonic is None else now_monotonic
        with self._lock:
            connected = self._connected
            m = self._last_measurement
            age, fresh = self._sample_status_locked(mono)
            packets_received = self._packets_received_total
            packets_lost = self._packets_lost_total
            reconnects = self._reconnects_total

        legacy = bool(m.legacy_tvoc301) if m is not None else False

        metrics = []

        def gauge(
            name: str,
            help_text: str,
            val: Optional[float | int],
            fixed_milli: bool = False,
        ) -> None:
            metrics.append((name, "gauge", help_text, val, fixed_milli))

        def counter(name: str, help_text: str, val: int) -> None:
            metrics.append((name, "counter", help_text, val, False))

        if legacy:
            valid = fresh and m is not None and m.reading_valid
            gauge(
                "baby_tvoc_ug_m3",
                "TVOC concentration in ug/m3",
                m.tvoc_ug_m3 if valid and m else None,
                fixed_milli=True,
            )
            gauge(
                "baby_ch2o_mg_m3",
                "Formaldehyde concentration in mg/m3",
                m.ch2o_mg_m3 if valid and m else None,
                fixed_milli=True,
            )
            gauge(
                "baby_co2_ppm",
                "Carbon dioxide concentration in ppm",
                m.co2_ppm if valid and m else None,
                fixed_milli=True,
            )
        else:
            valid = fresh and m is not None and m.reading_valid
            gauge(
                "baby_voc_ug_m3",
                "VOC concentration in ug/m3; NaN if unavailable",
                m.voc_ug_m3 if valid and m else None,
            )
            gauge(
                "baby_hcho_ug_m3",
                "Formaldehyde concentration in ug/m3; NaN if unavailable",
                m.hcho_ug_m3 if valid and m else None,
            )
            gauge(
                "baby_eco2_ppm",
                "Equivalent carbon dioxide concentration in ppm; NaN if unavailable",
                m.eco2_ppm if valid and m else None,
            )
            gauge(
                "baby_temperature_celsius",
                "Temperature in degrees Celsius after the configured board-heat offset; NaN if unavailable",
                m.temperature_c if valid and m else None,
            )
            gauge(
                "baby_humidity_percent",
                "Relative humidity in percent at the corrected temperature; NaN if unavailable",
                m.humidity_percent if valid and m else None,
            )
            gauge(
                "baby_temperature_raw_celsius",
                "Unmodified module temperature in degrees Celsius; NaN if unavailable",
                m.temperature_raw_c if valid and m else None,
            )
            gauge(
                "baby_humidity_raw_percent",
                "Unmodified module relative humidity in percent; NaN if unavailable",
                m.humidity_raw_percent if valid and m else None,
            )

        gauge(
            "baby_sensor_online",
            "Sensor online status (1=OK, 0=Error); NaN when BLE telemetry is stale",
            (1 if m.sensor_online else 0) if (fresh and m is not None) else None,
        )
        gauge(
            "baby_ble_connected",
            "BLE GATT client connected to the ESP32-S3 peripheral (1=connected, 0=disconnected)",
            1 if connected else 0,
        )
        gauge(
            "baby_ble_sample_age_seconds",
            "Seconds since the latest BLE measurement packet arrived; NaN if none",
            None if age is None else round(age, 3),
        )
        counter(
            "baby_ble_packets_received_total",
            "BLE measurement packets decoded by the bridge since startup",
            packets_received,
        )
        counter(
            "baby_ble_packets_lost_total",
            "Estimated missed BLE notifications detected from sequence gaps",
            packets_lost,
        )
        counter(
            "baby_ble_reconnects_total",
            "BLE reconnections after the initial connection",
            reconnects,
        )
        return metrics

    def metric_values(self, now_monotonic: Optional[float] = None) -> dict[str, Optional[float]]:
        return {name: val for name, _, _, val, _ in self._metrics(now_monotonic)}

    def render_prometheus_metrics(self, now_monotonic: Optional[float] = None) -> str:
        lines = []
        for name, kind, help_text, val, fixed_milli in self._metrics(now_monotonic):
            lines.append(f"# HELP {name} {help_text}")
            lines.append(f"# TYPE {name} {kind}")
            lines.append(f"{name} {_format_prom_value(val, fixed_milli=fixed_milli)}")
        return "\n".join(lines) + "\n"


def format_terminal_line(
    measurement: DecodedMeasurement,
    device_name: Optional[str] = None,
    timestamp: Optional[str] = None,
) -> str:
    ts = timestamp or time.strftime("%H:%M:%S")
    src = f"[{device_name}] " if device_name else ""
    if not measurement.sensor_online:
        return f"{ts} {src}seq={measurement.sequence} SENSOR OFFLINE (check UART)"
    if not measurement.reading_valid:
        return f"{ts} {src}seq={measurement.sequence} sensor online, waiting for valid frame"
    if measurement.legacy_tvoc301:
        return (
            f"{ts} {src}seq={measurement.sequence} "
            f"TVOC={measurement.tvoc_ug_m3:.3f} ug/m3  "
            f"CH2O={measurement.ch2o_mg_m3:.3f} mg/m3  "
            f"CO2={measurement.co2_ppm:.3f} ppm"
        )
    t_str = "--" if measurement.temperature_c is None else f"{measurement.temperature_c:.2f} C"
    rh_str = "--" if measurement.humidity_percent is None else f"{measurement.humidity_percent:.2f}%"
    raw_note = ""
    if (
        measurement.temperature_raw_c is not None
        and measurement.temperature_c is not None
        and abs(measurement.temperature_raw_c - measurement.temperature_c) >= 0.01
    ):
        raw_rh = (
            "--"
            if measurement.humidity_raw_percent is None
            else f"{measurement.humidity_raw_percent:.2f}%"
        )
        raw_note = f" (raw {measurement.temperature_raw_c:.2f} C / {raw_rh})"
    return (
        f"{ts} {src}seq={measurement.sequence:<5d} "
        f"VOC={measurement.voc_ug_m3} ug/m3  "
        f"HCHO={measurement.hcho_ug_m3} ug/m3  "
        f"eCO2={measurement.eco2_ppm} ppm  "
        f"T={t_str}  RH={rh_str}{raw_note}"
    )
