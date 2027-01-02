"""Observe Spark over USB for 72 hours or run a one-minute activity and memory check."""
import argparse
import json
import sys
import time
from pathlib import Path

from check_usb_sessions import CheckError, session

HOURS_72 = 72 * 3600
MEMORY = tuple(f"{pool}_{metric}_bytes" for pool in ("internal", "psram")
               for metric in ("free", "largest", "minimum"))
ERRORS = ("request_errors", "usb_tx_errors", "usb_disconnects")
ACTIVITY = (
    "display_frames", "display_errors", "display_recoveries", "display_pixels",
    "logic_count", "lua_used_bytes", "lua_peak_bytes", "ble_wakes",
    "touch_coalesced", "touch_overflows", "touch_max_us",
    "hardware_worker_loops", "hardware_worker_notifications", "hardware_worker_timed_wakes",
    "hardware_worker_missed_deadlines", "hardware_i2c_transfers", "hardware_i2c_errors",
    "usb_rx_wakes", "usb_tx_wakes", "usb_read_empty_wakes",
)
# Only these firmware literals may enter the report as text.
STATES = {
    "display_state": {"unavailable", "off", "unlit", "recovery", "dim", "on"},
    "ble_state": {
        "disabled", "starting", "host_starting", "synced", "advertising", "connected", "stopping",
        "advertisement_fields_failed", "scan_response_failed", "advertising_start_failed",
        "address_failed", "address_selection_failed", "nvs_failed", "queue_failed",
        "initialization_failed", "gatt_failed", "deinitialization_failed", "stop_failed",
        "worker_failed", "memory_failed",
    },
}


def elapsed_clock():
    # On Linux CLOCK_MONOTONIC pauses while the host sleeps. Include that gap.
    if hasattr(time, "CLOCK_BOOTTIME"):
        return time.clock_gettime(time.CLOCK_BOOTTIME)
    return time.monotonic()


def unsigned_metric(values, key):
    value = values[key]
    if type(value) is not int or not 0 <= value < 2**64:
        raise CheckError(f"invalid {key}")
    return value


def observe(values, sample):
    memory = sample["memory"] = {}
    for key in MEMORY:
        if key not in values:
            if not sample["diagnostics_truncated"]:
                raise CheckError(f"missing {key}")
            continue
        memory[key] = unsigned_metric(values, key)
    if "internal_free_bytes" not in memory:
        raise CheckError("inconclusive: missing internal heap sample")


def observe_quick(values, sample):
    observe(values, sample)
    activity = {key: unsigned_metric(values, key) for key in ACTIVITY if key in values}
    for key, allowed in STATES.items():
        if key in values:
            value = values[key]
            if type(value) is not str or value not in allowed:
                raise CheckError(f"invalid {key}")
            activity[key] = value
    sample["activity"] = activity


def update_trends(trends, memory):
    for key, value in memory.items():
        stats = trends.setdefault(key, {"samples": 0, "first": value, "min": value, "max": value})
        stats["samples"] += 1
        stats["min"] = min(stats["min"], value)
        stats["max"] = max(stats["max"], value)
        stats["last"] = value
        stats["change"] = value - stats["first"]


def run(port, companion, output, *, quick=False, clock=elapsed_clock, sleep=time.sleep):
    duration, interval = (60, 10) if quick else (HOURS_72, 300)
    tolerance = interval / 10
    target = duration // interval + 1
    report = {"opened": 0, "acknowledged": 0, "completed": 0, "memory": {},
              "missing_errors": dict.fromkeys(ERRORS, 0), "missed": 0}
    previous = {}
    observer = observe_quick if quick else observe

    def write(record):
        output.write(json.dumps(record, allow_nan=False) + "\n")
        output.flush()

    write({"type": "start", "mode": "quick" if quick else "72h", "duration_seconds": duration,
           "interval_seconds": interval, "tolerance_seconds": tolerance, "target": target})
    start = clock()
    anchor = start
    last = 0
    try:
        for index in range(target):
            due = index * interval
            now = clock()
            while now < anchor + due:
                sleep(anchor + due - now)
                now = clock()
            elapsed = now - anchor
            if elapsed > due + tolerance or elapsed - last > interval + tolerance:
                report["missed"] = 1 + int(max(0, elapsed - due - tolerance) // interval)
                report["failure"] = "sampling gap"
                break
            sample = {"type": "sample", "index": index, "elapsed_seconds": now - start}
            disconnects = previous.get("usb_disconnects")
            session(port, companion, report, sample, previous, observe=observer)
            finished = clock()
            sample["seconds"] = finished - now
            if disconnects is not None and previous["usb_disconnects"] > disconnects:
                sample.setdefault("failures", []).append(
                    {"stage": "diagnostics", "reason": "USB disconnect counter increased"})
            # The final probe must start at least one full duration after the
            # first probe completed, even if opening the port was slow.
            if index == 0:
                anchor = finished
                elapsed = 0
            if sample["seconds"] > interval + tolerance:
                sample.setdefault("failures", []).append({"stage": "sampling", "reason": "slow probe"})
            if "failures" in sample:
                report["failure"] = "probe failed"
                write(sample)
                break
            last = elapsed
            update_trends(report["memory"], sample["memory"])
            for key in ERRORS:
                if key not in sample["counters"]:
                    report["missing_errors"][key] += 1
            report["completed"] += 1
            write(sample)
    except KeyboardInterrupt:
        report["failure"] = "interrupted"
    report["seconds"] = clock() - start
    report["span_seconds"] = last
    report["complete"] = (report["completed"] == report["acknowledged"] == target
                          and last >= duration and "failure" not in report)
    report["observed_72h"] = report["complete"] and not quick
    report["error_coverage_complete"] = (report["complete"]
                                         and not any(report["missing_errors"].values()))
    write({"type": "summary", **report})
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True, help="explicit Spark USB serial port")
    parser.add_argument("--output", required=True, type=Path, help="new JSON Lines report path")
    parser.add_argument("--quick", action="store_true", help="60 seconds, no 72-hour result")
    args = parser.parse_args()
    if not args.port.strip():
        parser.error("empty port")
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "platform" / "tools"))
    from companion import Companion

    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("x", encoding="utf-8") as output:
        report = run(args.port, Companion, output, quick=args.quick)
    print(f"{report['completed']} samples, {report['seconds']:.1f} seconds, "
          f"72h observed: {report['observed_72h']}")
    return 0 if report["complete"] else 1


if __name__ == "__main__":
    sys.exit(main())
