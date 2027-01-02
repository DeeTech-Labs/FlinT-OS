import io
import json
import sys
import unittest
from pathlib import Path
from unittest.mock import Mock, call, patch

ROOT = Path(__file__).resolve().parents[2]
with patch.object(sys, "path", [str(ROOT / "tools"), *sys.path]):
    import check_spark_endurance as tool


class EnduranceTests(unittest.TestCase):
    def setUp(self):
        self.now = 1000
        self.clients = []
        self.output = io.StringIO()
        self.extra_delay = 0
        self.change = lambda index, client: None

    def wait(self, seconds):
        self.assertTrue(self.clients[-1].serial.close.called)
        self.now += seconds + self.extra_delay

    def open(self, port):
        client = Mock(capabilities=577)
        index = len(self.clients)
        self.clients.append(client)
        identity = dict(profile="flint_spark", build="a" * 64, revision=0x20261115,
                        protocol=1, capabilities=577)
        client.hello.return_value = identity
        client.info.return_value = dict(identity, active="private-app")
        client.request.return_value = b""
        client.diagnostics.return_value = dict(
            diagnostics_truncated=1, requests=100 + 4 * index, loop_count=200 + index,
            request_errors=0, usb_disconnects=3, internal_free_bytes=40000 - index, psram_free_bytes=60000,
            secret="private-data")
        self.change(index, client)
        return client

    def observe(self, quick=True):
        report = tool.run("private-port", self.open, self.output, quick=quick,
                          clock=lambda: self.now, sleep=self.wait)
        self.records = [json.loads(line) for line in self.output.getvalue().splitlines()]
        self.assertEqual(self.records[-1], {"type": "summary", **report})
        self.assertNotIn("private", self.output.getvalue())
        return report

    def test_full_schedule_and_memory(self):
        self.change = lambda i, c: c.diagnostics.return_value.update(display_state="on")
        report = self.observe(quick=False)
        self.assertTrue(all("activity" not in row for row in self.records))
        self.assertTrue(report["observed_72h"])
        self.assertEqual(report["seconds"], 259200)
        self.assertEqual(report["completed"], 865)
        self.assertEqual(report["acknowledged"], 865)
        self.assertEqual(report["missing_errors"]["usb_tx_errors"], 865)
        self.assertEqual(report["memory"]["internal_free_bytes"],
                         dict(samples=865, first=40000, last=39136, min=39136, max=40000,
                              change=-864))
        self.assertNotIn("psram_minimum_bytes", report["memory"])
        for client in self.clients:
            self.assertEqual(client.method_calls, [
                call.hello(required=577), call.info(), call.diagnostics(),
                call.request("session_close"), call.serial.close()])

    def test_quick_is_not_72_hours(self):
        report = self.observe()
        self.assertTrue(report["complete"])
        self.assertFalse(report["observed_72h"])
        self.assertEqual(report["completed"], 7)
        self.assertEqual(report["seconds"], 60)

    def test_quick_activity(self):
        idle = dict(display_state="off", display_frames=101, ble_state="advertising",
                    lua_used_bytes=0, touch_overflows=0, hardware_worker_loops=664,
                    core_wait_timeouts=0)

        def change(index, client):
            values = client.diagnostics.return_value
            values.update(serial_number="private-serial", logic_package="private-package",
                          usb_read_empty_wakes=91)
            if index == 0:
                values.update(idle)
            elif index == 1:
                values.update(display_state="on", display_frames=102, ble_state="connected")
        self.change = change
        self.assertTrue(self.observe()["complete"])
        self.assertEqual(self.records[1]["activity"], idle)
        self.assertEqual(self.records[2]["activity"],
                         dict(display_state="on", display_frames=102, ble_state="connected"))
        self.assertEqual(self.records[3]["activity"], {})
        self.assertEqual(self.records[3]["diagnostics_truncated"], 1)
        self.assertTrue(all(c.diagnostics.call_count == 1 for c in self.clients))

    def test_invalid_activity_is_rejected_and_redacted(self):
        for key, value in (("display_state", "private-text"), ("ble_state", "private-name"),
                           ("ble_state", 0), ("display_frames", True), ("touch_max_us", -1),
                           ("lua_peak_bytes", "0"), ("logic_count", 2**64),
                           ("core_wait_timeouts", False)):
            with self.subTest(key=key, value=value):
                self.setUp()
                self.change = lambda i, c: c.diagnostics.return_value.update({key: value})
                report = self.observe()
                self.assertFalse(report["complete"])
                self.assertEqual(report["acknowledged"], 1)
                self.assertEqual(self.records[1]["failures"][0]["reason"], f"invalid {key}")

    def test_duration_excludes_first_probe(self):
        def delay(index, client):
            if index == 0:
                self.now += 3
        self.change = delay
        report = self.observe()
        self.assertTrue(report["complete"])
        self.assertEqual(report["seconds"], 63)
        self.assertEqual(report["span_seconds"], 60)
        self.assertEqual(self.records[-2]["elapsed_seconds"], 63)

    def test_gap_stops_without_catchup(self):
        self.extra_delay = 21
        report = self.observe()
        self.assertEqual(report["missed"], 3)
        self.assertEqual(report["completed"], 1)
        self.assertFalse(report["complete"])

    def test_suspend_counts_toward_the_sampling_gap(self):
        # The host's ordinary monotonic clock stops during this simulated sleep.
        suspended = 0

        def wait(seconds):
            nonlocal suspended
            self.assertEqual(suspended, 0, "a second wait would hide the sampling gap")
            self.wait(seconds)
            suspended += 600

        with patch.object(tool, "time") as host:
            host.monotonic.side_effect = lambda: self.now
            host.clock_gettime.side_effect = lambda clock_id: self.now + suspended
            report = tool.run("private-port", self.open, self.output, sleep=wait)
            host.clock_gettime.assert_called_with(host.CLOCK_BOOTTIME)
        self.assertEqual(report["failure"], "sampling gap")
        self.assertEqual(report["completed"], 1)
        self.assertFalse(report["observed_72h"])

    def test_slow_probe_and_interruption(self):
        def slow(index, client):
            self.now += 12
        self.change = slow
        self.assertFalse(self.observe()["complete"])
        self.assertEqual(self.records[1]["failures"][0]["stage"], "sampling")
        self.setUp()
        self.wait = Mock(side_effect=KeyboardInterrupt)
        self.assertEqual(self.observe()["failure"], "interrupted")

    def test_disconnect_during_gap_in_counter_coverage(self):
        def interrupted(index, client):
            values = client.diagnostics.return_value
            if index == 1:
                del values["usb_disconnects"]
            elif index >= 2:
                values["usb_disconnects"] += 1
        self.change = interrupted
        report = self.observe()
        self.assertEqual(report["completed"], 2)
        self.assertEqual(report["missing_errors"]["usb_disconnects"], 1)
        self.assertFalse(report["complete"])
        self.assertTrue(self.clients[-1].serial.close.called)

    def test_rejected_samples(self):
        for change in ({"requests": 1}, {"loop_count": 0}, {"request_errors": 1},
                       {"internal_free_bytes": -1}, {"internal_free_bytes": "bad"},
                       {"diagnostics_truncated": 0}):
            with self.subTest(change=change):
                self.setUp()
                self.change = lambda i, c: c.diagnostics.return_value.update(change) if i else None
                report = self.observe()
                self.assertEqual(report["completed"], 1)
                self.assertFalse(report["complete"])
                self.assertTrue(self.clients[-1].serial.close.called)

    def test_missing_memory_is_inconclusive(self):
        def missing(index, client):
            del client.diagnostics.return_value["internal_free_bytes"]
        self.change = missing
        report = self.observe()
        self.assertFalse(report["complete"])
        self.assertEqual(report["completed"], 0)
        self.assertEqual(report["acknowledged"], 1)
        self.assertIn("inconclusive", self.records[1]["failures"][0]["reason"])

    def test_optional_counters_and_memory_gaps(self):
        def partial(index, client):
            values = client.diagnostics.return_value
            if index == 1:
                del values["psram_free_bytes"]
            values["usb_tx_errors"] = 0
        self.change = partial
        report = self.observe()
        self.assertEqual(report["memory"]["psram_free_bytes"]["samples"], 6)
        self.assertTrue(report["error_coverage_complete"])
        self.assertNotIn("psram_free_bytes", self.records[2]["memory"])

    def test_identity_and_timeout(self):
        def changed(index, client):
            if index:
                client.hello.return_value["build"] = client.info.return_value["build"] = "b" * 64
        self.change = changed
        self.assertFalse(self.observe()["complete"])
        self.assertEqual(self.records[-2]["failures"][0]["stage"], "info")
        self.setUp()
        self.change = lambda i, c: setattr(c.request, "side_effect", TimeoutError("private-port"))
        report = self.observe()
        self.assertEqual(report["acknowledged"], 0)
        self.assertFalse(report["complete"])
        self.assertTrue(self.clients[-1].serial.close.called)


if __name__ == "__main__":
    unittest.main()
