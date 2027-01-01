import importlib.util
from pathlib import Path
import struct
import unittest
from unittest.mock import Mock

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("lua_smoke", ROOT / "tools/test_lua_device.py")
smoke = importlib.util.module_from_spec(spec)
spec.loader.exec_module(smoke)


class ClockRecoveryTests(unittest.TestCase):
    def client(self, selection, active, used=0, peak=0):
        client = Mock()
        settings = {"utc_offset": "180"}
        if selection is not None:
            settings["role1"] = selection
        client.request.return_value = struct.pack("<H", len(settings)) + b"".join(
            smoke.text(key) + smoke.text(value) for key, value in settings.items()
        )
        package, component = active.split("/")
        client.info.return_value = {"active": package, "component": component}
        client.diagnostics.return_value = {"lua_used_bytes": used, "lua_peak_bytes": peak}
        return client

    def test_default_and_selected_declarative_clock(self):
        for selected in (None, "flint.face.terminal/main", "mixed.package/dial"):
            expected = selected or "system.clock/main"
            client = self.client(selected, expected)
            self.assertEqual(smoke.clock_role(client), expected)
            smoke.verify_recovery(client, expected, False, "loop")
            client.request.assert_called_with("settings_get")
            client.install.assert_not_called()

    def test_scripted_clock_keeps_its_own_vm(self):
        clock = "user.faces/analog"
        client = self.client(clock, clock, 6120, 12000)
        result = smoke.verify_recovery(client, clock, True, "parse")
        self.assertEqual(result["lua_used_bytes"], 6120)

    def test_rejects_wrong_component_role_or_vm(self):
        clock = "user.faces/analog"
        for selected, active, lua, used, peak in (
            (clock, "system.clock/main", False, 0, 0),
            (clock, "user.faces/other", False, 0, 0),
            (None, clock, False, 0, 0),
            (clock, clock, True, 0, 0),
            (clock, clock, True, 120, 32769),
            (clock, clock, False, 1, 2),
        ):
            with self.subTest(active=active, selected=selected, used=used, peak=peak):
                client = self.client(selected, active, used, peak)
                with self.assertRaises(AssertionError):
                    smoke.verify_recovery(client, clock, lua, "memory")

    def test_invalid_selection_does_not_silently_use_factory(self):
        client = self.client("user.faces", "system.clock/main")
        with self.assertRaises(ValueError):
            smoke.clock_role(client)
