import importlib.util
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("check_spark_wifi", ROOT / "tools/check_spark_wifi.py")
wifi = importlib.util.module_from_spec(spec)
spec.loader.exec_module(wifi)


class SparkWifiTests(unittest.TestCase):
    driver = {"esp_wifi_init", "esp_wifi_start", "esp_wifi_scan_start", "esp_wifi_connect",
              "ppTask", "cnx_sta_connect_cmd"}

    def test_ble_shared_radio_rom_addresses_and_data_are_allowed(self):
        symbols = wifi.code_symbols("""app_main T 42000000 a
esp_wifi_bt_power_domain_on T 4037d5d8 85
esp_wifi_power_domain_off T 4205615c 58
wifi_bt_common_module_enable T 403762a4 3c
wifi_get_macaddr A 40005ab4
ieee80211_output_pending_eb A 40005a84
coex_schm_ble_mesh_config_wifi_scan V 3c099adc a
wifi_config d 3fc9b854 12
""")
        wifi.check_firmware(symbols, self.driver)

    def test_rejects_linked_driver_code_including_remote_and_local_functions(self):
        for name, kind in [("esp_wifi_init", "T"), ("esp_wifi_start", "T"),
                           ("esp_wifi_scan_start", "T"), ("esp_wifi_connect", "T"),
                           ("esp_wifi_remote_init", "W"), ("wifi_remote_start", "T"),
                           ("wifi_driver_start", "t"), ("ppTask", "T")]:
            with self.subTest(name=name):
                symbols = wifi.code_symbols(f"app_main T 42000000 a\n{name} {kind} 4200000a 1")
                with self.assertRaisesRegex(ValueError, name):
                    wifi.check_firmware(symbols, self.driver)

    def test_rejects_stripped_application_and_missing_driver_exports(self):
        with self.assertRaisesRegex(ValueError, "app_main"):
            wifi.check_firmware(set(), self.driver)
        with self.assertRaisesRegex(ValueError, "esp_wifi_start"):
            wifi.check_firmware({"app_main"}, self.driver - {"esp_wifi_start"})
