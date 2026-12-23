"""Prometheus Remote Write v1 for the bridge, matching esp-base/main/remote_write.c."""

from __future__ import annotations

import base64
from contextlib import closing
import http.client
import math
import re
import struct


_DNS_LABEL = r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?"
_ENDPOINT = re.compile(rf"https://((?:{_DNS_LABEL}\.)+grafana\.net)/api/prom/push")
_LABEL = re.compile(r"[A-Za-z0-9_.:-]{1,63}")
_METRIC = re.compile(r"[A-Za-z_:][A-Za-z0-9_:]{0,126}")


def _varint(value: int) -> bytes:
    out = bytearray()
    while value >= 128:
        out.append((value & 127) | 128)
        value >>= 7
    out.append(value)
    return bytes(out)


def _field(number: int, data: bytes) -> bytes:
    """Length-delimited protobuf field (only field numbers 1 and 2 here)."""
    return bytes([(number << 3) | 2]) + _varint(len(data)) + data


def _label(key: str, value: str) -> bytes:
    return _field(1, _field(1, key.encode()) + _field(2, value.encode()))


def _snappy_literal(payload: bytes) -> bytes:
    """A raw Snappy block with one literal, not a Snappy framed stream."""
    size = len(payload)
    if not 0 < size < 2**32:
        raise ValueError("Invalid remote write payload size")
    last = size - 1
    if size <= 60:
        tag = bytes([last << 2])
    else:
        width = (last.bit_length() + 7) // 8
        tag = bytes([(59 + width) << 2]) + last.to_bytes(width, "little")
    return _varint(size) + tag + payload


def _validate_labels(job: str, instance: str) -> None:
    if not _LABEL.fullmatch(job) or not _LABEL.fullmatch(instance):
        raise ValueError("Invalid remote write job or instance label")


def encode_write(samples: list[tuple[int, dict[str, float]]], job: str, instance: str) -> bytes:
    """Group chronological snapshots into one TimeSeries per metric."""
    _validate_labels(job, instance)
    series: dict[str, bytearray] = {}
    previous = 0
    for timestamp_ms, values in samples:
        if type(timestamp_ms) is not int or not previous < timestamp_ms < 2**63:
            raise ValueError("Expected increasing positive millisecond timestamps")
        if not values:
            raise ValueError("Empty metric snapshot")
        previous = timestamp_ms
        timestamp = b"\x10" + _varint(timestamp_ms)
        for name, value in values.items():
            if name not in series:
                if not _METRIC.fullmatch(name):
                    raise ValueError("Invalid remote write metric name")
                series[name] = bytearray()
            # Sample.value is a little-endian double. Unavailable readings use
            # ordinary quiet NaN, not Prometheus's special stale-series marker.
            number = value if math.isfinite(value) else math.nan
            series[name] += _field(2, b"\x09" + struct.pack("<d", number) + timestamp)

    # Remote Write requires labels in lexical order: __name__, instance, job.
    labels = _label("instance", instance) + _label("job", job)
    payload = b"".join(
        _field(1, _label("__name__", name) + labels + points)
        for name, points in sorted(series.items())
    )
    return _snappy_literal(payload)


class RemoteWriter:
    """Single-attempt HTTPS sender. The persistent queue owns retry policy."""

    def __init__(self, url: str, username: str, token: str, job: str, instance: str):
        endpoint = _ENDPOINT.fullmatch(url) if len(url) <= 255 else None
        if not endpoint:
            raise ValueError("Expected https://<host>.grafana.net/api/prom/push")
        if not re.fullmatch(r"[0-9]{1,32}", username) or not re.fullmatch(r"[!-~]{1,1024}", token):
            raise ValueError("Invalid Grafana Cloud username or token")
        _validate_labels(job, instance)
        self._host = endpoint.group(1)
        self._job = job
        self._instance = instance
        basic = base64.b64encode(f"{username}:{token}".encode("ascii")).decode("ascii")
        self._authorization = "Basic " + basic

    def send(self, samples: list[tuple[int, dict[str, float]]]) -> int:
        body = encode_write(samples, self._job, self._instance)
        headers = {
            "Authorization": self._authorization,
            "Content-Type": "application/x-protobuf",
            "Content-Encoding": "snappy",
            "X-Prometheus-Remote-Write-Version": "0.1.0",
            "User-Agent": "baby-health-ble-bridge/1.0",
        }
        try:
            # HTTPSConnection uses verified TLS by default and never follows
            # redirects. Never log the request headers or server response body.
            with closing(http.client.HTTPSConnection(self._host, timeout=10)) as conn:
                conn.set_debuglevel(0)
                conn.request("POST", "/api/prom/push", body=body, headers=headers)
                with conn.getresponse() as response:
                    return response.status
        except (OSError, http.client.HTTPException):
            raise OSError("Grafana Cloud HTTPS request failed") from None
