import importlib.util
import unittest
import tempfile
import os
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location(
    "select_device", ROOT / "tools/select_device.py"
)
selector = importlib.util.module_from_spec(spec)
spec.loader.exec_module(selector)

# A minimal display board keeps negative tests independent of the shipped wiring.
DISPLAY_ONLY = """
name = "Display fixture"

[modules.st7789]
rotation = 3
frequency = 80000000
pins = { mosi = 11, sclk = 12, cs = 10, dc = 4, reset = 5 }

[modules.st7789.panel]
width = 240
height = 280
gram_width = 240
gram_height = 320
offset_x = 0
offset_y = 20
madctl = 0xb8
invert = true
three_wire = true
init = [{ command = 0xb7, data = [0x35], delay_ms = 0 }]
"""


class DeviceTests(unittest.TestCase):
    def test_idf_environment_uses_script_instead_of_windows_wrapper(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            script = root / "tools" / "idf.py"
            script.parent.mkdir()
            script.write_text("# SDK entry point\n")
            with patch.dict(os.environ, {"IDF_PATH": str(root)}), \
                 patch.object(selector.shutil, "which", return_value="idf.py.exe"):
                self.assertEqual(selector.discover_idf(), (root.resolve(), script.resolve()))

    def test_s3_only(self):
        self.assertEqual(selector.DEFAULT_PROFILE, "flint_spark")
        self.assertEqual(set(selector.PROFILES), {"flint_spark"})
        self.assertTrue(all(p["idf_target"] == "esp32s3" for p in selector.PROFILES.values()))
        for name in ("flint_spark_old", "flint_spark_c3_dev", "../s3", "esp32c3"):
            with self.assertRaises(SystemExit):
                selector.resolve_device_id(name)

    def test_generated_profile_is_isolated_and_idempotent(self):
        with tempfile.TemporaryDirectory() as directory:
            build = Path(directory)
            device, profile = selector.cmd_generate("", quiet=True, build_dir=build)
            self.assertEqual(device, "flint_spark")
            self.assertEqual(profile["idf_target"], "esp32s3")
            output = build / "generated" / "board"
            text = (output / "device_config.h").read_text()
            for signal, pin in [("SCLK", 6), ("MOSI", 7), ("CS", 5), ("DC", 4), ("RST", 8)]:
                self.assertIn(f"FLINT_TFT_{signal} = {pin};", text)
            before = {p.name: p.stat().st_mtime_ns for p in output.iterdir()}
            selector.cmd_generate("", quiet=True, build_dir=build)
            self.assertEqual(before, {p.name: p.stat().st_mtime_ns for p in output.iterdir()})
            self.assertFalse((selector.MODULE_DIR / "device_config.h").exists())

    def test_separate_builds_do_not_share_generated_files(self):
        with tempfile.TemporaryDirectory() as directory:
            a, b = Path(directory) / "a", Path(directory) / "b"
            selector.cmd_generate("", quiet=True, build_dir=a)
            selector.cmd_generate("", quiet=True, build_dir=b)
            header = Path("generated/board/device_config.h")
            (a / header).write_text("local test")
            self.assertNotEqual((a / header).read_bytes(), (b / header).read_bytes())

    def test_display_only_board_excludes_optional_drivers_even_with_background(self):
        with tempfile.TemporaryDirectory() as directory:
            settings = Path(directory)
            profile = DISPLAY_ONLY + "\n[background]\nmax_services = 2\ntotal_memory_bytes = 131072\n"
            (settings / "device.toml").write_text(profile, encoding="utf-8")
            _, config, sources, requires = selector.load_device(settings)
        self.assertEqual(config["background"]["max_services"], 2)
        self.assertEqual(set(config) - {"width", "height", "background"}, {"display"})
        self.assertCountEqual(sources, ["modules/st7789/st7789.cpp", "modules/st7789/display.cpp",
                                        "input/disabled.cpp"])
        self.assertEqual(set(requires), {"esp_driver_spi", "esp_driver_gpio"})

    def test_spark_pins_and_shared_bus(self):
        _, config, sources, requires = selector.load_device(selector.CONFIG_DIR / "flint_spark")
        self.assertEqual(config["display"]["pins"],
                         {"mosi": 7, "sclk": 6, "cs": 5, "dc": 4, "reset": 8})
        self.assertEqual(config["backlight"]["pins"], {"output": 15})
        bus = {"sda": 11, "scl": 10}
        self.assertEqual(config["i2c"], bus)
        self.assertEqual(config["touch"]["pins"], {**bus, "reset": 13, "interrupt": 14})
        self.assertEqual(config["touch"]["address"], 0x15)
        for role, address, interrupt in (("imu", 0x6b, 38), ("rtc", 0x51, 39)):
            self.assertEqual(config[role]["pins"], {**bus, "interrupt": interrupt})
            self.assertEqual(config[role]["address"], address)
        self.assertEqual(config["battery"]["pins"], {"adc": 1})
        self.assertEqual(config["battery"]["divider"], [3, 1])
        self.assertEqual(config["buzzer"]["pins"], {"output": 42})
        self.assertEqual(config["power_button"]["pins"], {"hold": 41, "button": 40, "boot": 0})
        self.assertEqual(sources.count("hardware/i2c.cpp"), 1)
        self.assertEqual(sources.count("hardware/pwm.cpp"), 1)
        self.assertCountEqual(requires, ["esp_driver_spi", "esp_driver_gpio", "esp_driver_i2c",
                                         "esp_driver_ledc", "esp_adc"])

    def test_spark_generated_display_touch_and_drivers(self):
        with tempfile.TemporaryDirectory() as directory:
            build = Path(directory)
            selector.cmd_generate("flint_spark", quiet=True, build_dir=build)
            board = build / "generated" / "board"
            config = (board / "device_config.h").read_text()
            for role in ("DISPLAY", "BACKLIGHT", "TOUCH", "IMU", "RTC", "I2C", "BACKGROUND",
                         "BATTERY", "BUZZER", "POWER_BUTTON"):
                self.assertIn(f"#define FLINT_HAS_{role} 1", config)
            for role in ("BME280", "BMP280", "LIGHT"):
                self.assertIn(f"#define FLINT_HAS_{role} 0", config)
            for signal, pin in (("BACKLIGHT_OUTPUT", 15), ("BATTERY_ADC", 1), ("BUZZER_OUTPUT", 42),
                                ("POWER_BUTTON_HOLD", 41), ("POWER_BUTTON_BUTTON", 40),
                                ("POWER_BUTTON_BOOT", 0)):
                self.assertIn(f"FLINT_{signal} = {pin};", config)
            self.assertIn("FLINT_BATTERY_DIVIDER_NUMERATOR = 3;", config)
            self.assertIn("FLINT_BATTERY_DIVIDER_DENOMINATOR = 1;", config)
            display = (board / "device_display.h").read_text()
            self.assertIn('#include "modules/st7789/config.h"', display)
            self.assertIn("St7789ColumnOffset = 20;", display)
            self.assertIn("St7789RowOffset = 0;", display)
            self.assertIn(f"St7789Madctl = {0x70};", display)
            touch = (board / "device_touch.h").read_text()
            self.assertIn('#include "modules/cst816/cst816.h"', touch)
            self.assertIn('#include "input/touch_state.h"', touch)
            self.assertIn("FLINT_TOUCH_TRANSFORM{280, 240, true, false, true}", touch)
            cmake = (board / "device.cmake").read_text()
            self.assertIn('set(FLINT_DEVICE_ID "flint_spark")', cmake)
            for item in ("modules/st7789/st7789.cpp", "modules/st7789/display.cpp",
                         "modules/cst816/cst816.cpp", "modules/cst816/touch.cpp", "input/touch_state.cpp",
                         "modules/qmi8658/qmi8658.cpp", "modules/pcf85063/pcf85063.cpp",
                         "modules/pwm_backlight/pwm_backlight.cpp", "hardware/i2c.cpp", "hardware/pwm.cpp",
                         "modules/battery_adc/battery_adc.cpp", "modules/pwm_buzzer/pwm_buzzer.cpp",
                         "modules/power_button/power_button.cpp", "esp_adc", "esp_driver_spi",
                         "esp_driver_gpio", "esp_driver_i2c", "esp_driver_ledc"):
                self.assertEqual(cmake.count(f'"{item}"'), 1, item)
            for item in ("disabled.cpp", "bmp280", "bme280", "veml7700"):
                self.assertNotIn(item, cmake)

    def test_module_switch_removes_stale_headers_and_dependencies(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            settings = root / "config" / "flint_spark"
            settings.mkdir(parents=True)
            touch = """
[modules.cst816]
raw_size = [240, 280]
swap_xy = true
pins = { sda = 1, scl = 2, reset = 6, interrupt = 7 }
"""
            build = root / "build"
            with patch.object(selector, "CONFIG_DIR", root / "config"):
                (settings / "device.toml").write_text(DISPLAY_ONLY + touch, encoding="utf-8")
                selector.cmd_generate("", quiet=True, build_dir=build)
                output = build / "generated" / "board"
                cmake = (output / "device.cmake").read_text()
                self.assertIn("modules/cst816/cst816.cpp", cmake)
                self.assertIn("esp_driver_i2c", cmake)
                self.assertIn("280, 240, true, false, false", (output / "device_touch.h").read_text())
                (settings / "device.toml").write_text('name = "Headless"\n', encoding="utf-8")
                selector.cmd_generate("", quiet=True, build_dir=build)
                cmake = (output / "device.cmake").read_text()
                self.assertNotIn("st7789.cpp", cmake)
                self.assertNotIn("cst816.cpp", cmake)
                self.assertNotIn("esp_driver_i2c", cmake)
                self.assertNotIn("esp_driver_spi", cmake)
                self.assertIn("display/disabled.cpp", cmake)
                self.assertIn("#define FLINT_HAS_TOUCH 0", (output / "device_config.h").read_text())
                self.assertIn("#define FLINT_HAS_DISPLAY 0", (output / "device_config.h").read_text())
                self.assertFalse((output / "device_touch.h").exists())
                self.assertFalse((output / "device_display.h").exists())

    def test_landscape_rotation_maps_asymmetric_panel_offsets(self):
        with tempfile.TemporaryDirectory() as directory:
            settings = Path(directory)
            for rotation, madctl, column in ((1, 0x70, 8), (3, 0xb8, 32)):
                with self.subTest(rotation=rotation):
                    profile = (DISPLAY_ONLY.replace("offset_y = 20", "offset_y = 8")
                               .replace("rotation = 3", f"rotation = {rotation}")
                               .replace("0xb8", hex(madctl)))
                    (settings / "device.toml").write_text(profile, encoding="utf-8")
                    _, config, _, _ = selector.load_device(settings)
                    headers = selector.generated_headers(selector.PROFILES["flint_spark"], config)
                    self.assertIn(f"St7789ColumnOffset = {column};", headers["device_display.h"])
                    self.assertIn("St7789RowOffset = 0;", headers["device_display.h"])

    def test_invalid_device_configuration_preserves_previous_output(self):
        original = DISPLAY_ONLY
        variants = [
            (original.replace("rotation = 3", "rotaton = 3"), "rotaton"),
            (original.replace("rotation = 3", "rotation = 1"), "incompatible with rotation 1"),
            (original.replace("rotation = 3", "rotation = 0"), "rotation"),
            (original.replace("0xb8", "0x70"), "incompatible with rotation 3"),
            (original.replace("offset_y = 20", "offset_y = 41"), "outside GRAM"),
            (original.replace("cs = 10", "cs = 11"), "already assigned"),
            (original.replace("cs = 10", "cs = 22"), "unavailable"),
            (original.replace("cs = 10", "cs = true"), "integer"),
            (original.split("[modules.st7789.panel]")[0] + 'panel = "../escape"\n', "expected a table"),
            (original.replace("modules.st7789", "modules.unknown"), "unknown"),
            (original + "\n[canvas]\nwidth = 240\nheight = 280\n", "canvas"),
            (original + "\n[modules.cst816]\nraw_size = [240, 280]\npins = { sda = 1, scl = 2, reset = 6, interrupt = 7 }\n", "raw_size"),
            (original.replace("cs = 10", "cs = 19"), "GPIO19.*USB Serial/JTAG"),
            (original + "\n[modules.pcf85063]\npins = { sda = 20, scl = 2 }\n",
             "GPIO20.*USB Serial/JTAG"),
        ]
        with tempfile.TemporaryDirectory() as directory:
            config = Path(directory) / "config"
            settings = config / "flint_spark"
            settings.mkdir(parents=True)
            build = Path(directory) / "build"
            with patch.object(selector, "CONFIG_DIR", config):
                (settings / "device.toml").write_text(original, encoding="utf-8")
                selector.cmd_generate("", quiet=True, build_dir=build)
                output = build / "generated/board"
                before = {p.name: p.read_bytes() for p in output.iterdir()}
                for text, message in variants:
                    with self.subTest(message=message):
                        (settings / "device.toml").write_text(text, encoding="utf-8")
                        with self.assertRaisesRegex(ValueError, message):
                            selector.cmd_generate("", quiet=True, build_dir=build)
                        self.assertEqual(before, {p.name: p.read_bytes() for p in output.iterdir()})

    def test_discovery_ignores_drafts_and_uses_model_identity(self):
        with tempfile.TemporaryDirectory() as directory:
            config = Path(directory)
            model = config / "example"
            model.mkdir()
            (model / "device.toml").write_text('name = "Example"\n', encoding="utf-8")
            (model / "device.draft.toml").write_text('name = "Draft"\n', encoding="utf-8")
            draft = config / "draft"
            draft.mkdir()
            (draft / "device.draft.toml").write_text('name = "Draft"\n', encoding="utf-8")
            profiles = selector.discover_profiles(config)
            self.assertEqual(list(profiles), ["example"])
            self.assertEqual(profiles["example"]["name"], "Example")
            self.assertEqual(profiles["example"]["model"], "example")
            self.assertNotIn("revision", profiles["example"])
            invalid = config / "Invalid"
            invalid.mkdir()
            (invalid / "device.toml").write_text('name = "Invalid"\n', encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "lowercase identifier"):
                selector.discover_profiles(config)

    def test_inline_panel_rejects_oversized_commands(self):
        with tempfile.TemporaryDirectory() as directory:
            settings = Path(directory)
            text = DISPLAY_ONLY.replace("data = [0x35]", "data = [" + ",".join(["0"] * 15) + "]")
            (settings / "device.toml").write_text(text, encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "14 bytes"):
                selector.load_device(settings)

    def test_shared_bus_and_output_pin_conflicts_are_rejected(self):
        profile = """
name = "Shared bus fixture"
[modules.cst816]
pins = { sda = 11, scl = 10, reset = 13, interrupt = 14 }
raw_size = [240, 280]
swap_xy = true
address = 0x15
[modules.qmi8658]
pins = { sda = 11, scl = 10 }
address = 0x6b
[modules.pcf85063]
pins = { sda = 11, scl = 10 }
address = 0x51
[modules.pwm_backlight]
pins = { output = 15 }
[modules.pwm_buzzer]
pins = { output = 42 }
[modules.power_button]
pins = { hold = 41, button = 40, boot = 0 }
"""
        with tempfile.TemporaryDirectory() as directory:
            target = Path(directory) / "device.toml"
            target.write_text(profile, encoding="utf-8")
            selector.load_device(target.parent)
            for old, new, message in (("address = 0x51", "address = 0x15", "duplicate I2C address"),
                                      ("address = 0x51", "address = 0x6b", "duplicate I2C address"),
                                      ("sda = 11", "sda = 12", "one shared bus"),
                                      ("output = 42", "output = 15", "already assigned"),
                                      ("hold = 41", "hold = 42", "already assigned")):
                with self.subTest(replacement=new):
                    target.write_text(profile.replace(old, new, 1), encoding="utf-8")
                    with self.assertRaisesRegex(ValueError, message):
                        selector.load_device(target.parent)

    def test_optional_external_sensors_share_bus_and_reject_address_conflicts(self):
        spark = (selector.CONFIG_DIR / "flint_spark/device.toml").read_text(encoding="utf-8")
        enabled = spark + """
[modules.bme280]
pins = { sda = 11, scl = 10 }
address = 0x76
[modules.bmp280]
pins = { sda = 11, scl = 10 }
address = 0x77
[modules.veml7700]
pins = { sda = 11, scl = 10 }
address = 0x10
"""
        with tempfile.TemporaryDirectory() as directory:
            settings = Path(directory)
            (settings / "device.toml").write_text(enabled, encoding="utf-8")
            _, config, sources, dependencies = selector.load_device(settings)
            self.assertTrue(all(role in config for role in ("bmp280", "bme280", "light")))
            self.assertEqual(sources.count("hardware/bosch280.cpp"), 1)
            self.assertEqual(sources.count("hardware/i2c.cpp"), 1)
            self.assertIn("modules/veml7700/veml7700.cpp", sources)
            self.assertEqual(config["light"]["address"], 0x10)
            (settings / "device.toml").write_text(enabled.replace("address = 0x77", "address = 0x76"), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "duplicate I2C address"):
                selector.load_device(settings)
            (settings / "device.toml").write_text(enabled.replace("address = 0x10", "address = 0x11"), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "unsupported sensor address"):
                selector.load_device(settings)

    def test_spark_background_model_policy(self):
        _, config, sources, _ = selector.load_device(selector.CONFIG_DIR / "flint_spark")
        policy = config["background"]
        self.assertEqual((policy["max_services"], policy["total_memory_bytes"],
                          policy["foreground_reserve_bytes"]), (2, 131072, 49152))
        self.assertEqual((policy["window_ms"], policy["instructions_per_window"],
                          policy["native_calls_per_window"]), (100, 16384, 64))
        self.assertEqual((policy["quantum_instructions"], policy["quantum_native_calls"],
                          policy["wall_us_per_window"], policy["callback_wall_us"]),
                         (4096, 16, 4000, 2000))
        self.assertEqual((policy["native_wall_us"], policy["min_timer_ms"],
                          policy["min_sensor_interval_ms"], policy["min_flush_ms"],
                          policy["low_voltage_mv"]), (1000, 100, 100, 60000, 3400))
        headers = selector.generated_headers(selector.PROFILES["flint_spark"], config)
        self.assertIn("#define FLINT_HAS_BACKGROUND 1", headers["device_config.h"])
        self.assertIn(".maxServices = 2", headers["device_background.h"])
        self.assertIn(".minFlushMs = 60000", headers["device_background.h"])
        self.assertIn("BackgroundLowVoltageMv = 3400", headers["device_background.h"])
        self.assertFalse(any("service" in source for source in sources))

    def test_background_defaults_disable_runtime_without_module_tasks(self):
        with tempfile.TemporaryDirectory() as directory:
            settings = Path(directory)
            (settings / "device.toml").write_text('name = "Disabled"\n', encoding="utf-8")
            _, config, sources, requires = selector.load_device(settings)
            self.assertEqual(config["background"]["max_services"], 0)
            self.assertEqual(config["background"]["total_memory_bytes"], 0)
            headers = selector.generated_headers(selector.PROFILES["flint_spark"], config)
            self.assertIn("#define FLINT_HAS_BACKGROUND 0", headers["device_config.h"])
            self.assertIn(".maxServices = 0", headers["device_background.h"])
            self.assertEqual(sources, ["display/disabled.cpp", "input/disabled.cpp"])
            self.assertFalse(requires)
            policy = selector.load_background({"max_services": 0}, "background")
            self.assertEqual(policy["max_services"], 0)

    def test_background_policy_rejects_bounds_unknown_keys_and_inconsistent_budgets(self):
        invalid = ({"max_services": True}, {"max_services": 5}, {"max_services": -1},
                   {"max_services": 2, "total_memory_bytes": 16384},
                   {"total_memory_bytes": 1048577}, {"foreground_reserve_bytes": 0},
                   {"window_ms": 0}, {"window_ms": 1}, {"window_ms": 9}, {"wall_us_per_window": 100001},
                   {"callback_wall_us": 4001}, {"native_wall_us": 2001},
                   {"quantum_instructions": 16385}, {"quantum_native_calls": 65},
                   {"min_timer_ms": 99}, {"min_sensor_interval_ms": 99},
                   {"min_flush_ms": 59999}, {"low_voltage_mv": 0}, {"typo": 1})
        for policy in invalid:
            with self.subTest(policy=policy), self.assertRaises(ValueError):
                selector.load_background(policy, "background")

    def test_invalid_background_policy_preserves_previous_generated_output(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            settings = root / "config" / "flint_spark"
            settings.mkdir(parents=True)
            target = settings / "device.toml"
            target.write_text('name = "Test"\n[background]\nmax_services = 0\n', encoding="utf-8")
            with patch.object(selector, "CONFIG_DIR", root / "config"):
                selector.cmd_generate("", quiet=True, build_dir=root / "build")
                output = root / "build/generated/board"
                previous = {path.name: path.read_bytes() for path in output.iterdir()}
                target.write_text('name = "Test"\n[background]\nmax_services = 5\n', encoding="utf-8")
                with self.assertRaises(ValueError):
                    selector.cmd_generate("", quiet=True, build_dir=root / "build")
                self.assertEqual(previous, {path.name: path.read_bytes() for path in output.iterdir()})

    def test_target_reads_selected_configuration(self):
        with tempfile.TemporaryDirectory() as directory:
            build = Path(directory)
            (build / "sdkconfig").write_text('CONFIG_IDF_TARGET="esp32s3"\n')
            self.assertEqual(selector.current_idf_target(build / "sdkconfig"), "esp32s3")

    def test_idf_actions_use_selected_build(self):
        with tempfile.TemporaryDirectory() as directory:
            build = Path(directory)
            profile = selector.PROFILES[selector.DEFAULT_PROFILE]
            with patch.object(selector, "run_idf") as run:
                selector.cmd_idf_actions(selector.DEFAULT_PROFILE, profile,
                    do_build=True, do_flash=False, do_monitor=False, port="",
                    set_target=False, build_dir=build, sdkconfig=build / "sdkconfig")
            self.assertEqual(run.call_args.args[0],
                ["-B", str(build), f"-DSDKCONFIG={build / 'sdkconfig'}",
                 f"-DFLINT_DEVICE={selector.DEFAULT_PROFILE}", "build"])

    def test_fresh_build_does_not_set_target_or_generate_before_configure(self):
        with tempfile.TemporaryDirectory() as directory:
            build = Path(directory) / "build"
            sdkconfig = Path(directory) / "config" / "sdkconfig"
            with patch.object(selector, "ROOT", Path(directory)), \
                 patch.object(selector, "run_idf") as run, \
                 patch.object(selector, "cmd_generate") as generate, \
                 patch("sys.argv", ["select_device.py", "--build", "-B", str(build),
                                    "--sdkconfig", str(sdkconfig)]):
                self.assertEqual(selector.main(), 0)
            generate.assert_not_called()
            run.assert_called_once()
            args = run.call_args.args[0]
            self.assertNotIn("set-target", args)
            self.assertIn("-DIDF_TARGET=esp32s3", args)
            self.assertFalse(build.exists())


if __name__ == "__main__":
    unittest.main()
