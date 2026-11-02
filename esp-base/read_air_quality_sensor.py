#!/usr/bin/env python3
"""Passively verify the five-in-one sensor's 12-byte UART protocol.

Protocol source: the supplied two-page 五合一协议[5字节].pdf. Despite its
filename, the document specifies 12-byte active reports at 9600 baud, 8N1.
VOC/HCHO are ug/m3, eCO2 is ppm (not an independently measured CO2 claim).
Temperature uses the document's one's-complement negative representation,
not normal signed int16; both temperature and humidity have a 0.1 scale.
This reader does not perform environmental calibration or send commands.

Install: python3 -m pip install pyserial
List:    python3 read_air_quality_sensor.py --list-ports
Read:    python3 read_air_quality_sensor.py --port /dev/cu.usbserial-110
Stream:  python3 read_air_quality_sensor.py --port PORT --samples 0 --duration 0
"""

import argparse
from dataclasses import asdict, dataclass
from datetime import datetime
import json
import math
import sys
import time


FRAME_LENGTH = 12
HEADER = b"\x2c"


@dataclass(frozen=True)
class Reading:
    voc_ug_m3: int
    hcho_ug_m3: int
    eco2_ppm: int
    temperature_c: float
    humidity_percent: float
    raw_hex: str


def decode_frame(frame: bytes) -> Reading:
    """Validate a complete frame before decoding its five big-endian fields."""
    if len(frame) != FRAME_LENGTH:
        raise ValueError("Expected a 12-byte frame")
    if frame[:1] != HEADER:
        raise ValueError("Expected header 0x2C")
    if sum(frame) & 0xFF:
        raise ValueError("Checksum mismatch")

    voc, hcho, eco2, temperature, humidity = (
        int.from_bytes(frame[start:start + 2], "big")
        for start in (1, 3, 5, 7, 9)
    )
    # Follow the supplied protocol literally: 0xFFF5 -> -10 units -> -1.0 C.
    temperature_c = (
        -((0xFFFF - temperature) / 10.0)
        if temperature & 0x8000 else temperature / 10.0
    )
    return Reading(voc, hcho, eco2, temperature_c, humidity / 10.0,
                   bytes(frame).hex(" ").upper())


class FrameParser:
    """Handle partial reads, consecutive frames, noise and checksum resync."""

    def __init__(self):
        self.buffer = bytearray()
        self.bytes_received = 0
        self.checksum_errors = 0
        self.discarded_bytes = 0
        self.frames_received = 0

    def feed(self, data: bytes) -> list[Reading]:
        self.bytes_received += len(data)
        self.buffer.extend(data)
        readings = []
        while self.buffer:
            start = self.buffer.find(HEADER)
            if start < 0:
                self.discarded_bytes += len(self.buffer)
                self.buffer.clear()
                break
            self.discarded_bytes += start
            del self.buffer[:start]
            if len(self.buffer) < FRAME_LENGTH:
                break
            frame = bytes(self.buffer[:FRAME_LENGTH])
            if sum(frame) & 0xFF:
                self.checksum_errors += 1
                self.discarded_bytes += 1
                # Advance only one byte: another 0x2C may be the real header.
                del self.buffer[0]
                continue
            readings.append(decode_frame(frame))
            self.frames_received += 1
            del self.buffer[:FRAME_LENGTH]
        return readings


def nonnegative_int(value: str) -> int:
    number = int(value)
    if number < 0:
        raise argparse.ArgumentTypeError("Must be zero or positive")
    return number


def nonnegative_float(value: str) -> float:
    number = float(value)
    if not math.isfinite(number) or number < 0:
        raise argparse.ArgumentTypeError("Must be finite and zero or positive")
    return number


def main(argv=None) -> int:
    cli = argparse.ArgumentParser(description=__doc__,
                                  formatter_class=argparse.RawDescriptionHelpFormatter)
    cli.add_argument("--port", help="Serial device; choose explicitly using --list-ports")
    cli.add_argument("--list-ports", action="store_true", help="List serial devices and exit")
    cli.add_argument("--samples", type=nonnegative_int, default=10,
                     help="Stop after this many valid frames (default: 10; 0: unlimited)")
    cli.add_argument("--duration", type=nonnegative_float, default=30.0,
                     help="Maximum read time in seconds (default: 30; 0: unlimited)")
    cli.add_argument("--json", action="store_true", help="Print JSON lines instead of text")
    cli.add_argument("--raw", action="store_true", help="Also show every raw RX chunk on stderr")
    args = cli.parse_args(argv)
    if not args.list_ports and not args.port:
        cli.error("--port is required; use --list-ports to find the USB adapter")
    try:
        import serial
        from serial.tools import list_ports
    except ImportError:
        print("Missing pyserial. Install with: python3 -m pip install pyserial", file=sys.stderr)
        return 2

    if args.list_ports:
        ports = list(list_ports.comports())
        for port in sorted(ports, key=lambda item: item.device):
            print(f"{port.device}\t{port.description}\t{port.hwid}")
        if not ports:
            print("No serial devices found.")
        return 0

    parser = FrameParser()
    emitted = 0
    started = None
    connection = None
    try:
        # Configure before open; do not deliberately toggle modem lines or write TX.
        # Some USB adapters/drivers may still briefly change line levels on open.
        connection = serial.Serial(port=None, baudrate=9600, bytesize=serial.EIGHTBITS,
                                   parity=serial.PARITY_NONE, stopbits=serial.STOPBITS_ONE,
                                   timeout=0.25, xonxoff=False, rtscts=False, dsrdtr=False)
        connection.dtr = False
        connection.rts = False
        if sys.platform != "win32":
            connection.exclusive = True
        connection.port = args.port
        connection.open()
        started = time.monotonic()
        deadline = started + args.duration if args.duration else math.inf
        print(f"Reading {args.port}: 9600 8N1, passive RX, no commands sent.", file=sys.stderr)
        while not args.samples or emitted < args.samples:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                break
            connection.timeout = min(0.25, remaining)
            chunk = connection.read(min(256, max(1, connection.in_waiting)))
            if args.raw and chunk:
                print(f"RX {chunk.hex(' ').upper()}", file=sys.stderr, flush=True)
            for reading in parser.feed(chunk):
                timestamp = datetime.now().astimezone().isoformat(timespec="milliseconds")
                emitted += 1
                if args.json:
                    print(json.dumps({"timestamp": timestamp, **asdict(reading)}), flush=True)
                else:
                    print(f"{timestamp} #{emitted} VOC={reading.voc_ug_m3} ug/m3  "
                          f"HCHO={reading.hcho_ug_m3} ug/m3  eCO2={reading.eco2_ppm} ppm  "
                          f"T={reading.temperature_c:.1f} C  RH={reading.humidity_percent:.1f}%  "
                          f"checksum=OK  [{reading.raw_hex}]", flush=True)
                if args.samples and emitted >= args.samples:
                    break
    except KeyboardInterrupt:
        print("Read interrupted by user.", file=sys.stderr)
        return 130
    except (serial.SerialException, OSError) as exc:
        print(f"Serial error: {exc}", file=sys.stderr)
        return 2
    finally:
        if connection is not None:
            connection.close()
        if started is not None:
            elapsed = time.monotonic() - started
            print(f"Summary: {elapsed:.1f}s, RX={parser.bytes_received} bytes, "
                  f"valid={parser.frames_received}, displayed={emitted}, "
                  f"bad_checksum_candidates={parser.checksum_errors}, "
                  f"discarded={parser.discarded_bytes}, pending={len(parser.buffer)} bytes.",
                  file=sys.stderr)

    if emitted == 0:
        if parser.bytes_received == 0:
            print("No bytes received. Check power, shared GND, sensor TX -> adapter RX, "
                  "and the selected port. Supply voltage is not specified in the protocol PDF.",
                  file=sys.stderr)
        else:
            print("Bytes received but no valid 12-byte frames. Use --raw and check UART "
                  "voltage levels, wiring, baud rate and sensor protocol version.", file=sys.stderr)
        return 1
    if args.samples and emitted < args.samples:
        print("Time limit reached before the requested sample count; some frames were verified.",
              file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
