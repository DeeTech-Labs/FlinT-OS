"""Check 100 USB Companion sessions on Spark with read-only probes."""
import argparse
import json
import re
import sys
import time
from pathlib import Path

CYCLES = 100
SESSION_CLOSE = 512
REQUIRED = 1 | 64 | SESSION_CLOSE  # Declarative, USB, session_close
COUNTERS = ("requests", "loop_count", "request_errors", "usb_rx_bytes", "usb_tx_bytes",
            "usb_tx_errors", "usb_disconnects", "usb_sof_glitches", "usb_session_wakes")


class CheckError(ValueError):
    pass


def check_identity(hello, info, report):
    build = hello["build"]
    if hello["profile"] != "flint_spark" or not re.fullmatch(r"[0-9a-f]{64}", build):
        raise CheckError("invalid Spark profile or build")
    if (info["profile"], info["build"]) != (hello["profile"], build):
        raise CheckError("info identity mismatch")
    identity = {key: hello[key] for key in ("profile", "build", "protocol", "revision", "capabilities")}
    if report.setdefault("identity", identity) != identity:
        raise CheckError("firmware identity changed")


def check_counters(values, previous, sample):
    truncated = values["diagnostics_truncated"]
    if type(truncated) is not int or truncated not in (0, 1):
        raise CheckError("invalid truncation flag")
    sample["diagnostics_truncated"] = truncated
    counters = sample["counters"] = {}
    for key in COUNTERS:
        if key not in values:
            if not truncated:
                raise CheckError(f"missing {key}")
            continue
        value = values[key]
        if type(value) is not int or not 0 <= value < 2**64:
            raise CheckError(f"invalid {key}")
        counters[key] = value
    if "requests" not in counters and "loop_count" not in counters:
        raise CheckError("inconclusive: missing reset indicators")
    # Each pair of consecutive diagnostics spans close, hello, info and diagnostics.
    for key, value in counters.items():
        if key in previous:
            if value < previous[key] or (key == "requests" and value < previous[key] + 4):
                raise CheckError(f"possible reset: {key}")
            if key in ("request_errors", "usb_tx_errors") and value > previous[key]:
                raise CheckError(f"error counter increased: {key}")
        previous[key] = value


def session(port, companion, report, sample, previous, *, observe=None):
    stage = "open"
    client = None
    try:
        client = companion(port)
        report["opened"] += 1
        stage = "hello"
        hello = client.hello(required=REQUIRED)
        if hello["capabilities"] & REQUIRED != REQUIRED:
            raise CheckError("missing required capabilities")
        stage = "info"
        check_identity(hello, client.info(), report)
        stage = "diagnostics"
        values = client.diagnostics()
        check_counters(values, previous, sample)
        if observe is not None:
            observe(values, sample)
    except Exception as error:
        record_failure(sample, stage, error)
    finally:
        if client is not None:
            finish(client, report, sample)


def record_failure(sample, stage, error):
    # Transport messages may include the port or arbitrary device data.
    failure = {"stage": stage, "type": type(error).__name__}
    if isinstance(error, CheckError):
        failure["reason"] = str(error)
    sample.setdefault("failures", []).append(failure)


def finish(client, report, sample):
    try:
        # Companion.close() suppresses failures and would send a second request.
        if client.capabilities & SESSION_CLOSE:
            if client.request("session_close") != b"":
                raise CheckError("unexpected close payload")
            report["acknowledged"] += 1
    except Exception as error:
        record_failure(sample, "session_close", error)
    finally:
        try:
            client.serial.close()
        except Exception as error:
            record_failure(sample, "serial.close", error)


def run(port, companion):
    report = {"target": CYCLES, "opened": 0, "acknowledged": 0, "completed": 0, "sessions": []}
    previous = {}
    start = time.monotonic()
    for cycle in range(1, CYCLES + 1):
        sample = {"cycle": cycle}
        report["sessions"].append(sample)
        started = time.monotonic()
        session(port, companion, report, sample, previous)
        sample["seconds"] = time.monotonic() - started
        if "failures" in sample:
            break
        report["completed"] += 1
    report["seconds"] = time.monotonic() - start
    report["passed"] = report["completed"] == report["acknowledged"] == CYCLES
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True, help="explicit Spark USB serial port")
    parser.add_argument("--output", required=True, type=Path, help="new JSON report path")
    args = parser.parse_args()
    if not args.port.strip():
        parser.error("empty port")
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "platform" / "tools"))
    from companion import Companion

    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("x", encoding="utf-8") as out:
        report = run(args.port, Companion)
        json.dump(report, out, indent=2)
        out.write("\n")
    print(f"{report['completed']}/{CYCLES} sessions completed")
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
