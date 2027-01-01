import json
import unittest
from pathlib import Path
from runpy import run_path
from unittest.mock import Mock, call

ROOT = Path(__file__).resolve().parents[2]
run = run_path(str(ROOT / "tools/check_usb_sessions.py"))["run"]
IDENTITY = dict(profile="flint_spark", build="a" * 64, revision=0x20261115,
                protocol=1, capabilities=577)


class UsbSessions(unittest.TestCase):
    def setUp(self):
        self.clients = []

    def open(self, port):
        client = Mock(capabilities=577)
        self.clients.append(client)
        client.hello.return_value = IDENTITY.copy()
        client.info.return_value = dict(IDENTITY, active="private-app")
        client.diagnostics.return_value = dict(
            diagnostics_truncated=1, requests=100 + 4 * len(self.clients),
            loop_count=150 + len(self.clients), private="secret")
        client.request.return_value = b""
        return client

    def test_all_sessions(self):
        report = run("private-port", self.open)
        self.assertTrue(report["passed"])
        self.assertEqual(report["completed"], 100)
        self.assertEqual(report["acknowledged"], 100)
        self.assertEqual(len(self.clients), 100)
        for client in self.clients:
            self.assertEqual(client.method_calls, [
                call.hello(required=577), call.info(), call.diagnostics(),
                call.request("session_close"), call.serial.close()])
        self.assertNotIn("private", json.dumps(report))
        self.assertNotIn("secret", json.dumps(report))
        self.assertNotIn("usb_tx_errors", report["sessions"][0]["counters"])
        self.assertGreaterEqual(report["seconds"], 0)

    def test_failed_close(self):
        for outcome in (TimeoutError("private-port"), RuntimeError("secret"), b"extra"):
            with self.subTest(outcome=outcome):
                client = self.open("")
                client.request.side_effect = [outcome]
                report = run("", lambda port: client)
                self.assertFalse(report["passed"])
                self.assertEqual(report["acknowledged"], 0)
                client.request.assert_called_once_with("session_close")
                client.serial.close.assert_called_once_with()
                self.assertNotIn("private", json.dumps(report))
                self.assertNotIn("secret", json.dumps(report))

    def test_reset_and_missing_fields(self):
        for change in ({"requests": 3}, {"loop_count": 1}, {"requests": 105},
                       {"diagnostics_truncated": 0}, {"usb_tx_errors": 1},
                       {"usb_rx_bytes": -1}, {"requests": None}):
            with self.subTest(change=change):
                first, second = self.open(""), self.open("")
                first.diagnostics.return_value.update(usb_tx_errors=0)
                second.diagnostics.return_value.update(change)
                report = run("", Mock(side_effect=[first, second]))
                self.assertFalse(report["passed"])
                self.assertEqual(report["completed"], 1)
                second.serial.close.assert_called_once_with()

    def test_truncated_without_reset_indicators(self):
        client = self.open("")
        client.diagnostics.return_value = {"diagnostics_truncated": 1}
        report = run("", lambda port: client)
        self.assertFalse(report["passed"])
        self.assertEqual(report["sessions"][0]["counters"], {})
        self.assertEqual(report["acknowledged"], 1)

    def test_open_failure(self):
        report = run("private-port", Mock(side_effect=OSError("private-port")))
        self.assertFalse(report["passed"])
        self.assertEqual(report["opened"], 0)
        self.assertNotIn("private-port", json.dumps(report))

    def test_identity_changes(self):
        for key, value in (("build", "b" * 64), ("profile", "wrong"), ("revision", 2)):
            with self.subTest(key=key):
                first, second = self.open(""), self.open("")
                second.hello.return_value[key] = value
                second.info.return_value[key] = value
                report = run("", Mock(side_effect=[first, second]))
                self.assertEqual(report["completed"], 1)
                second.request.assert_called_once_with("session_close")

    def test_probe_and_cleanup_failures(self):
        client = self.open("")
        client.info.return_value["build"] = "b" * 64
        client.serial.close.side_effect = OSError("private-port")
        report = run("", lambda port: client)
        self.assertFalse(report["passed"])
        self.assertEqual(report["acknowledged"], 1)
        failures = report["sessions"][0]["failures"]
        self.assertEqual([item["stage"] for item in failures], ["info", "serial.close"])

    def test_hello_rejection(self):
        client = self.open("")
        client.hello.side_effect = ValueError("incompatible revision")
        client.capabilities = 0
        report = run("", lambda port: client)
        self.assertFalse(report["passed"])
        client.request.assert_not_called()
        client.serial.close.assert_called_once_with()


if __name__ == "__main__":
    unittest.main()
