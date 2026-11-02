"""Exercise air-quality UART decoding without a serial port or third-party tools."""

import importlib.util
import math
from pathlib import Path
import random
import sys
import unittest


SCRIPT = Path(__file__).resolve().parents[1] / "read_air_quality_sensor.py"
SPEC = importlib.util.spec_from_file_location("air_quality_serial_under_test", SCRIPT)
SENSOR = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = SENSOR
SPEC.loader.exec_module(SENSOR)


def make_frame(voc=321, hcho=12, eco2=789, temperature_raw=253, humidity_raw=456):
    """Build test data independently from the production decoder."""
    payload = bytearray([0x2C])
    for value in (voc, hcho, eco2, temperature_raw, humidity_raw):
        payload.extend(value.to_bytes(2, "big"))
    return bytes(payload) + bytes([(-sum(payload)) & 0xFF])


class DecodeFrameTests(unittest.TestCase):
    def test_known_literal_frame_and_raw_bytes(self):
        frame = bytes.fromhex("2c 00 01 00 02 01 90 00 fd 02 2b 16")
        reading = SENSOR.decode_frame(frame)
        self.assertEqual(reading.voc_ug_m3, 1)
        self.assertEqual(reading.hcho_ug_m3, 2)
        self.assertEqual(reading.eco2_ppm, 400)
        self.assertAlmostEqual(reading.temperature_c, 25.3)
        self.assertAlmostEqual(reading.humidity_percent, 55.5)
        self.assertEqual(bytes.fromhex(reading.raw_hex), frame)

    def test_all_measurements_use_big_endian_words(self):
        reading = SENSOR.decode_frame(make_frame(0x0102, 0x0304, 0x0506, 0x0708, 0x090A))
        self.assertEqual(reading.voc_ug_m3, 258)
        self.assertEqual(reading.hcho_ug_m3, 772)
        self.assertEqual(reading.eco2_ppm, 1286)
        self.assertAlmostEqual(reading.temperature_c, 180.0)
        self.assertAlmostEqual(reading.humidity_percent, 231.4)

    def test_unsigned_measurement_boundaries_are_not_signed(self):
        for value in (0, 0xFF, 0x100, 0x7FFF, 0x8000, 0xFFFF):
            with self.subTest(value=value):
                reading = SENSOR.decode_frame(make_frame(voc=value, hcho=value, eco2=value))
                self.assertEqual(reading.voc_ug_m3, value)
                self.assertEqual(reading.hcho_ug_m3, value)
                self.assertEqual(reading.eco2_ppm, value)

    def test_negative_temperature_uses_ones_complement(self):
        reading = SENSOR.decode_frame(make_frame(temperature_raw=0xFFF5))
        self.assertEqual(reading.temperature_c, -1.0)

    def test_temperature_boundary_values_and_negative_zero(self):
        for raw, expected in ((0x0000, 0.0), (0x0001, 0.1), (0x7FFF, 3276.7),
                              (0x8000, -3276.7), (0xFFFE, -0.1), (0xFFFF, -0.0)):
            with self.subTest(raw=hex(raw)):
                temperature = SENSOR.decode_frame(make_frame(temperature_raw=raw)).temperature_c
                self.assertAlmostEqual(temperature, expected)
                self.assertEqual(math.copysign(1, temperature), math.copysign(1, expected))

    def test_humidity_is_unsigned_tenths(self):
        for raw in (0, 1, 1000, 0x8000, 0xFFFF):
            with self.subTest(raw=raw):
                self.assertAlmostEqual(
                    SENSOR.decode_frame(make_frame(humidity_raw=raw)).humidity_percent,
                    raw / 10,
                )

    def test_marker_bytes_are_ordinary_payload(self):
        frame = make_frame(0x2CE4, 0xE42C, 0x2C2C, 0x012C, 0x02E4)
        reading = SENSOR.decode_frame(frame)
        self.assertEqual(reading.voc_ug_m3, 0x2CE4)
        self.assertEqual(reading.hcho_ug_m3, 0xE42C)
        self.assertEqual(reading.eco2_ppm, 0x2C2C)
        self.assertEqual(reading.temperature_c, 30.0)
        self.assertEqual(reading.humidity_percent, 74.0)

    def test_checksum_can_be_zero_header_or_command_byte(self):
        for checksum in (0x00, 0x2C, 0xE4, 0xFF):
            with self.subTest(checksum=checksum):
                frame = make_frame(0, 0, 0, 0, (-0x2C - checksum) & 0xFF)
                self.assertEqual(frame[-1], checksum)
                self.assertEqual(bytes.fromhex(SENSOR.decode_frame(frame).raw_hex), frame)

    def test_rejects_every_short_length_and_overlong_frames(self):
        frame = make_frame()
        for length in range(12):
            with self.subTest(length=length):
                with self.assertRaises(ValueError):
                    SENSOR.decode_frame(frame[:length])
        for extra in (b"\x00", frame):
            with self.subTest(extra_length=len(extra)):
                with self.assertRaises(ValueError):
                    SENSOR.decode_frame(frame + extra)

    def test_rejects_wrong_header_even_with_valid_checksum(self):
        for header in (0x00, 0x2B, 0x2D, 0xE4, 0xFF):
            with self.subTest(header=header):
                frame = bytearray(make_frame())
                frame[0] = header
                frame[-1] = (-sum(frame[:-1])) & 0xFF
                with self.assertRaises(ValueError):
                    SENSOR.decode_frame(bytes(frame))

    def test_rejects_corruption_in_each_payload_or_checksum_byte(self):
        for index in range(1, 12):
            with self.subTest(index=index):
                frame = bytearray(make_frame())
                frame[index] ^= 1
                with self.assertRaises(ValueError):
                    SENSOR.decode_frame(bytes(frame))


class FrameParserTests(unittest.TestCase):
    def assert_frames(self, readings, frames):
        self.assertEqual([bytes.fromhex(reading.raw_hex) for reading in readings], frames)

    def test_initial_state_and_empty_feed(self):
        parser = SENSOR.FrameParser()
        self.assertIsInstance(parser.buffer, bytearray)
        self.assertEqual(parser.feed(b""), [])
        self.assertEqual(parser.buffer, b"")
        self.assertEqual(parser.bytes_received, 0)
        self.assertEqual(parser.frames_received, 0)
        self.assertEqual(parser.checksum_errors, 0)
        self.assertEqual(parser.discarded_bytes, 0)

    def test_single_frame_updates_counters(self):
        frame = make_frame()
        parser = SENSOR.FrameParser()
        self.assert_frames(parser.feed(frame), [frame])
        self.assertEqual(parser.bytes_received, 12)
        self.assertEqual(parser.frames_received, 1)
        self.assertEqual(parser.checksum_errors, 0)
        self.assertEqual(parser.discarded_bytes, 0)
        self.assertEqual(parser.buffer, b"")

    def test_every_two_chunk_split(self):
        frame = make_frame()
        for split in range(1, len(frame)):
            with self.subTest(split=split):
                parser = SENSOR.FrameParser()
                self.assertEqual(parser.feed(frame[:split]), [])
                self.assertEqual(parser.buffer, frame[:split])
                self.assertEqual(parser.feed(b""), [])
                self.assert_frames(parser.feed(frame[split:]), [frame])
                self.assertEqual(parser.bytes_received, 12)
                self.assertEqual(parser.frames_received, 1)
                self.assertEqual(parser.discarded_bytes, 0)
                self.assertEqual(parser.buffer, b"")

    def test_byte_at_a_time(self):
        frame = make_frame()
        parser = SENSOR.FrameParser()
        for value in frame[:-1]:
            self.assertEqual(parser.feed(bytes([value])), [])
        self.assert_frames(parser.feed(frame[-1:]), [frame])
        self.assertEqual(parser.frames_received, 1)

    def test_concatenated_frames_preserve_order(self):
        frames = [make_frame(voc=value) for value in (0, 1, 0x2CE4, 0xFFFF)]
        parser = SENSOR.FrameParser()
        self.assert_frames(parser.feed(b"".join(frames)), frames)
        self.assertEqual(parser.bytes_received, 48)
        self.assertEqual(parser.frames_received, 4)
        self.assertEqual(parser.checksum_errors, 0)
        self.assertEqual(parser.discarded_bytes, 0)

    def test_full_frames_followed_by_partial_frame(self):
        first, second = make_frame(voc=1), make_frame(voc=2)
        parser = SENSOR.FrameParser()
        self.assert_frames(parser.feed(first + second[:7]), [first])
        self.assertEqual(parser.buffer, second[:7])
        self.assert_frames(parser.feed(second[7:]), [second])
        self.assertEqual(parser.buffer, b"")
        self.assertEqual(parser.frames_received, 2)

    def test_noise_before_between_and_after_frames(self):
        first, second = make_frame(voc=1), make_frame(voc=2)
        noise = b"\x00\xff\xe4\x0d\x0a"
        stream = noise + first + noise + second + noise
        parser = SENSOR.FrameParser()
        self.assert_frames(parser.feed(stream), [first, second])
        self.assertEqual(parser.bytes_received, len(stream))
        self.assertEqual(parser.discarded_bytes, 3 * len(noise))
        self.assertEqual(parser.checksum_errors, 0)
        self.assertEqual(parser.buffer, b"")

    def test_bad_checksum_followed_by_good_frame_recovers(self):
        corrupt = bytearray(make_frame(0, 0, 0, 0, 0))
        corrupt[-1] ^= 1
        good = make_frame()
        parser = SENSOR.FrameParser()
        self.assert_frames(parser.feed(bytes(corrupt) + good), [good])
        self.assertEqual(parser.bytes_received, 24)
        self.assertEqual(parser.frames_received, 1)
        self.assertEqual(parser.checksum_errors, 1)
        self.assertEqual(parser.discarded_bytes, 12)
        self.assertEqual(parser.buffer, b"")

    def test_truncated_bad_frame_does_not_consume_following_good_frame(self):
        prefix = b"\x2c\x01\x01\x01\x01\x01"
        good = make_frame()
        self.assertNotEqual(sum((prefix + good)[:12]) & 0xFF, 0)
        parser = SENSOR.FrameParser()
        self.assertEqual(parser.feed(prefix), [])
        self.assert_frames(parser.feed(good), [good])
        self.assertEqual(parser.checksum_errors, 1)
        self.assertEqual(parser.discarded_bytes, len(prefix))
        self.assertEqual(parser.buffer, b"")

    def test_payload_and_checksum_markers_do_not_split_valid_frames(self):
        frames = [make_frame(0x2CE4, 0xE42C, 0x2C2C, 0x012C, 0x02E4)]
        for checksum in (0x2C, 0xE4):
            frames.append(make_frame(0, 0, 0, 0, (-0x2C - checksum) & 0xFF))
        parser = SENSOR.FrameParser()
        self.assert_frames(parser.feed(b"".join(frames)), frames)
        self.assertEqual(parser.checksum_errors, 0)
        self.assertEqual(parser.discarded_bytes, 0)

    def test_fixed_seed_random_chunking_noise_and_bad_frames(self):
        random_source = random.Random(20261013)
        frames = []
        stream = bytearray()
        discarded = 0
        corrupt_count = 0
        noise_values = [value for value in range(256) if value != 0x2C]
        for index in range(60):
            noise = bytes(random_source.choice(noise_values)
                          for _ in range(random_source.randrange(6)))
            stream.extend(noise)
            discarded += len(noise)
            if index % 7 == 0:
                corrupt = bytearray(make_frame(0, 0, 0, 0, 0))
                corrupt[-1] ^= 1
                stream.extend(corrupt)
                discarded += len(corrupt)
                corrupt_count += 1
            frame = make_frame(*(random_source.randrange(0x10000) for _ in range(5)))
            frames.append(frame)
            stream.extend(frame)

        parser = SENSOR.FrameParser()
        readings = []
        offset = 0
        while offset < len(stream):
            size = random_source.randrange(1, 24)
            readings.extend(parser.feed(bytes(stream[offset:offset + size])))
            self.assertLessEqual(len(parser.buffer), 11)
            offset += size
        self.assert_frames(readings, frames)
        self.assertEqual(parser.bytes_received, len(stream))
        self.assertEqual(parser.frames_received, len(frames))
        self.assertEqual(parser.checksum_errors, corrupt_count)
        self.assertEqual(parser.discarded_bytes, discarded)
        self.assertEqual(parser.buffer, b"")

    def test_long_noise_without_header_does_not_accumulate(self):
        parser = SENSOR.FrameParser()
        noise = b"\xe4\x00\xff\x01" * 1024
        for _ in range(8):
            self.assertEqual(parser.feed(noise), [])
            self.assertEqual(parser.buffer, b"")
        self.assertEqual(parser.bytes_received, 8 * len(noise))
        self.assertEqual(parser.discarded_bytes, 8 * len(noise))
        self.assertEqual(parser.checksum_errors, 0)

    def test_repeated_false_headers_keep_buffer_bounded_and_recover(self):
        parser = SENSOR.FrameParser()
        noise = b"\x2c" * 4096
        for _ in range(8):
            self.assertEqual(parser.feed(noise), [])
            self.assertLessEqual(len(parser.buffer), 11)
        good = make_frame(0, 0, 0, 0, 0)
        self.assert_frames(parser.feed(good), [good])
        self.assertEqual(parser.buffer, b"")
        self.assertEqual(parser.bytes_received, 8 * len(noise) + len(good))
        self.assertEqual(parser.frames_received, 1)
        self.assertEqual(parser.discarded_bytes, 8 * len(noise))
        self.assertGreater(parser.checksum_errors, 0)


if __name__ == "__main__":
    unittest.main()
