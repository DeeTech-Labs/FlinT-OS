import contextlib
import io
import json
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import check_imu_poses as imu
from companion import Companion, text


class Spark(Companion):
    """Exercise the actual SDK parsers with Companion reply payloads."""
    def __init__(self, pose=0, fail=None):
        self.serial = Mock()
        self.capabilities = 0
        self.calls = []
        self.pose = pose
        self.fail = fail
        self.reads = 0

    def request(self, method, data=b""):
        self.calls.append((method, data))
        if self.fail == (method, data[:1]):
            raise TimeoutError(method)
        if method == "hello":
            return (struct.pack("<HI", 1, imu.REVISION) + text("a" * 64) + text("flint_spark")
                    + struct.pack("<Q", imu.REQUIRED))
        if method == "sensor_catalog":
            return struct.pack("<BHBIIIIBBBBBHQQQQ", 1, 4, 48, 20, 40, 60000, 200,
                               0, 0, 0, 1, 0, 0, 0, 0, 0, 0)
        if method == "sensor_diagnostic" and data == b"\x02":
            self.reads += 1
            serial = self.pose * 20 + self.reads
            v = [0., 0., 0.]
            v[(self.pose // 2 + 1) % 3] = imu.G * (-1 if self.pose % 2 else 1)
            return struct.pack("<HBQQQQBHIB6d", 4, 48, 1, serial, 200 * serial,
                               15 * self.reads, 2, 0, 0, 0, *v, 0., 0., 0.)
        if method in ("session_close", "sensor_diagnostic"):
            return b""
        raise AssertionError(method)


class Poses(unittest.TestCase):
    def setUp(self):
        self.clients = [Spark(i) for i in range(6)]
        now = [0.]

        def advance(delay):
            now[0] += delay

        def read(client):
            advance(.1)
            return Companion.sensor_diagnostic_read(client)

        with patch.object(imu, "Companion", side_effect=self.clients), \
                patch.object(Spark, "sensor_diagnostic_read", read), \
                patch("builtins.input", return_value="") as prompt, \
                patch.object(imu.time, "monotonic", lambda: now[0]), \
                patch.object(imu.time, "sleep", side_effect=advance):
            with contextlib.redirect_stdout(io.StringIO()):
                self.report = imu.capture("mock-port")
        self.assertEqual(prompt.call_count, 6)
        self.assertAlmostEqual(now[0], 6 * (.2 + 9 * .215 + .1))

    def test_wire_and_offline(self):
        for c in self.clients:
            self.assertEqual(c.calls[2], ("sensor_diagnostic", struct.pack("<BHBII", 1, 4, 48, 200, 5000)))
            self.assertEqual(c.calls[-2:], [("sensor_diagnostic", b"\0"), ("session_close", b"")])
            c.serial.close.assert_called_once()
        (ROOT / "temp").mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=ROOT / "temp") as directory:
            path = Path(directory) / "imu.json"
            args = ["check", "capture", "--port", "mock-port", "--output", str(path)]
            with patch.object(imu, "Companion", side_effect=[Spark(i) for i in range(6)]), \
                    patch("builtins.input", return_value=""), patch.object(imu.time, "sleep"), \
                    patch.object(sys, "argv", args), contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(imu.main(), 0)
            self.assertEqual(json.loads(path.read_text()), self.report)
            with patch.object(imu, "Companion", side_effect=AssertionError), \
                    patch.object(sys, "argv", ["check", "analyze", str(path)]), \
                    contextlib.redirect_stdout(io.StringIO()) as out:
                self.assertEqual(imu.main(), 0)
            result = json.loads(out.getvalue())
        self.assertEqual(result["screen_from_sensor"], {"X": "+Y", "Y": "+Z", "Z": "+X"})
        self.assertEqual(result["poses"]["right"]["median_ms"], 200)

    def test_reject_bad_samples(self):
        for change in ({"age_ms": 200}, {"status": 1}, {"simulation": True}, {"generation": 2},
                       {"source_id": 5}, {"channels": 16}, {"sample_id": 1}, {"timestamp_ms": 200},
                       {"age_ms": -1}, {"reason": 2}, {"drops": 1}, {"timestamp_ms": True}):
            with self.subTest(change=change), patch.dict(self.report["poses"]["right"][1], change):
                with self.assertRaises(ValueError):
                    imu.analyze(self.report)
        with patch.dict(self.report, units={"acceleration": "g"}), self.assertRaises(ValueError):
            imu.analyze(self.report)

    def test_motion_and_tilt(self):
        values = self.report["poses"]["right"][0]["values"]
        for field, key, value in (("angular_velocity", "x", .2), ("acceleration", "y", 1),
                                  ("acceleration", "x", .8), ("acceleration", "x", float("nan"))):
            with patch.dict(values[field], {key: value}), self.assertRaises(ValueError):
                imu.analyze(self.report)
        for row in self.report["poses"]["right"]:
            row["values"]["acceleration"]["x"] = 2
        with self.assertRaisesRegex(ValueError, "tilted"):
            imu.analyze(self.report)

    def test_bad_placement(self):
        for other, sign, message in (("left", 1, "opposite"), ("top", 1, "reused"), ("right", -1, "mirrored")):
            report = json.loads(json.dumps(self.report))
            poses = report["poses"]
            for i, row in enumerate(poses[other]):
                row["values"]["acceleration"] = dict(x=0, y=sign * imu.G, z=0)
                if other != "left":
                    poses["bottom" if other == "top" else "left"][i]["values"]["acceleration"] = dict(
                        x=0, y=-sign * imu.G, z=0)
            with self.assertRaisesRegex(ValueError, message):
                imu.analyze(report)

    def test_skips(self):
        rows = self.report["poses"]["right"]
        for i in (9, 8, 7, 6):
            for row in rows[i:]:
                row["sample_id"] += 1
                row["timestamp_ms"] += 200
            rows[i]["drops"] = 1
            if i == 9:
                stats = imu.analyze(self.report)["poses"]["right"]
                self.assertEqual(stats["skipped"], 1)
                self.assertEqual(stats["consecutive_ms"], [200] * 8)
        with self.assertRaisesRegex(ValueError, "consecutive"):
            imu.analyze(self.report)

    def test_cleanup(self):
        for failure in (("sensor_diagnostic", b"\1"), ("sensor_diagnostic", b"\2"),
                        ("sensor_diagnostic", b"\0"), ("session_close", b"")):
            client = Spark(fail=failure)
            with patch.object(imu.time, "sleep"), self.assertRaises(TimeoutError):
                imu.capture_pose(client, {})
            self.assertEqual(client.calls[-2:], [("sensor_diagnostic", b"\0"), ("session_close", b"")])
            client.serial.close.assert_called_once()

    def test_missing_source_and_interrupted_pull(self):
        client = Spark()
        with patch.object(client, "sensor_catalog", return_value=[]), self.assertRaises(ValueError):
            imu.capture_pose(client, {})
        self.assertEqual(client.calls[-1], ("session_close", b""))
        client.serial.close.assert_called_once()
        client = Spark()
        with patch.object(imu.time, "sleep", side_effect=KeyboardInterrupt), \
                self.assertRaises(KeyboardInterrupt):
            imu.capture_pose(client, {})
        self.assertEqual(client.calls[-2:], [("sensor_diagnostic", b"\0"), ("session_close", b"")])
        client.serial.close.assert_called_once()

    def test_partial_and_replayed_report(self):
        poses = self.report["poses"]
        with patch.dict(poses, back=poses["front"]), self.assertRaisesRegex(ValueError, "repeated"):
            imu.analyze(self.report)
        with patch.dict(poses, right=poses["right"][:-1]), self.assertRaisesRegex(ValueError, "incomplete"):
            imu.analyze(self.report)
        with patch.dict(self.report["identity"], revision=0), self.assertRaisesRegex(ValueError, "firmware"):
            imu.analyze(self.report)

    def test_cached_or_truncated_payload(self):
        client = Spark()
        source = client.sensor_catalog()[0]
        source.update(timestamp_ms=180, age_ms=20)
        with patch.object(client, "sensor_catalog", return_value=[source]), \
                patch.object(imu.time, "sleep"), self.assertRaisesRegex(ValueError, "cached"):
            imu.capture_pose(client, {})
        client.serial.close.assert_called_once()
        client = Spark()
        request = client.request

        def truncate(method, data=b""):
            reply = request(method, data)
            return reply[:-1] if data == b"\2" else reply

        with patch.object(client, "request", side_effect=truncate), patch.object(imu.time, "sleep"), \
                self.assertRaisesRegex(ValueError, "truncated"):
            imu.capture_pose(client, {})
        self.assertEqual(client.calls[-2:], [("sensor_diagnostic", b"\0"), ("session_close", b"")])
        client.serial.close.assert_called_once()
