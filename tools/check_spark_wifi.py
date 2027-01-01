"""Reject executable Wi-Fi driver code in the linked Spark application."""

import argparse
from pathlib import Path
import subprocess
import sys

SHARED_RADIO = {
    "esp_wifi_bt_power_domain_on", "esp_wifi_bt_power_domain_off",
    "esp_wifi_power_domain_on", "esp_wifi_power_domain_off",
    "wifi_bt_common_module_enable", "wifi_bt_common_module_disable",
}
DRIVER_PREFIXES = ("esp_wifi_", "wifi_", "esp_hosted_wifi_", "ieee80211_", "esp_netif_wifi_",
                   "esp_netif_attach_wifi", "esp_netif_create_default_wifi")


def code_symbols(output: str) -> set[str]:
    # GNU nm -P: name, type, value, optional size. Absolute ROM symbols, data
    # and per-object headings in archives do not describe linked executable code.
    symbols = set()
    for line in output.splitlines():
        fields = line.split()
        if len(fields) >= 3 and fields[1] in {"T", "t", "W", "w", "i"}:
            symbols.add(fields[0])
    return symbols


def read_symbols(nm: str, files: list[Path], *, exports: bool = False) -> set[str]:
    command = [nm, "--defined-only", "--format=posix"]
    if exports:
        command.append("--extern-only")
    result = subprocess.run([*command, *files], capture_output=True, text=True)
    if result.returncode:
        raise ValueError(f"nm failed: {result.stderr.strip()}")
    return code_symbols(result.stdout)


def check_firmware(firmware: set[str], driver: set[str]) -> None:
    if "app_main" not in firmware:
        raise ValueError("Expected an unstripped ESP-IDF application ELF with app_main")
    required = {"esp_wifi_init", "esp_wifi_start", "esp_wifi_scan_start", "esp_wifi_connect"}
    if not required <= driver:
        raise ValueError(f"Incomplete Wi-Fi archive symbols: missing {sorted(required - driver)}")

    # Use actual driver exports, including packet processing and 802.11 internals.
    # A remote implementation may come from a separate component. The shared
    # radio power functions used by BLE are not Wi-Fi driver entry points.
    forbidden = firmware & driver
    forbidden.update(name for name in firmware - SHARED_RADIO if name.startswith(DRIVER_PREFIXES))
    if forbidden:
        names = ", ".join(sorted(forbidden)[:12])
        raise ValueError(f"Wi-Fi driver symbols in Spark ELF ({len(forbidden)}): {names}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--nm", required=True)
    parser.add_argument("--elf", type=Path, required=True)
    parser.add_argument("--component", type=Path, required=True)
    parser.add_argument("--libraries", type=Path, required=True)
    args = parser.parse_args()
    try:
        archives = [args.component, *sorted(args.libraries.glob("*.a"))]
        firmware = read_symbols(args.nm, [args.elf])
        driver = read_symbols(args.nm, archives, exports=True)
        check_firmware(firmware, driver)
    except (ValueError, OSError) as error:
        print(f"Spark Wi-Fi check failed: {error}", file=sys.stderr)
        return 1
    print(f"Spark ELF verified: no Wi-Fi driver symbols ({len(driver)} exports checked)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
