"""Measure Spark IMU axes in six stationary poses or recheck a saved JSON report."""
import argparse
import json
import math
import re
import statistics
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "platform" / "tools"))
from companion import Companion, REVISION

REQUIRED = 16 | 512 | 8192  # USB, explicit session close, sensors
SOURCE, CHANNELS = 4, 0x30
INTERVAL, LEASE, COUNT = 200, 5000, 10
UNITS = {"acceleration": "m/s2", "angular_velocity": "rad/s"}
# Right-handed screen frame as viewed with the UI upright.
POSES = {"right": "RIGHT edge", "left": "LEFT edge", "top": "TOP edge",
         "bottom": "BOTTOM edge", "front": "SCREEN", "back": "BACK"}
G = 9.80665


def require(condition, message):
    if not condition:
        raise ValueError(message)


def check_identity(identity):
    require(type(identity["protocol"]) is int and type(identity["revision"]) is int
            and type(identity["capabilities"]) is int and 0 <= identity["capabilities"] < 2**64
            and identity["profile"] == "flint_spark" and re.fullmatch("[a-f0-9]{64}", identity["build"])
            and identity["protocol"] == 1 and identity["revision"] == REVISION
            and identity["capabilities"] & REQUIRED == REQUIRED, "incompatible Spark firmware")


def capture_pose(client, report):
    try:
        hello = client.hello(required=REQUIRED)
        check_identity(hello)
        require(report.setdefault("identity", hello) == hello, "firmware changed")
        source = next((s for s in client.sensor_catalog() if s["source_id"] == SOURCE), None)
        require(source and not source["simulation"] and source["coordinates"] == 1
                and source["channels"] == CHANNELS and source["stale_after_ms"] == INTERVAL
                and source["min_interval_ms"] <= INTERVAL <= source["max_interval_ms"],
                "Spark motion source unavailable")
        rows = []
        try:
            # Stop even if the start acknowledgement is lost.
            client.sensor_diagnostic_start(SOURCE, CHANNELS, INTERVAL, LEASE)
            # Outwait the old cache. Include serial read time in each pull period.
            due = time.monotonic() + INTERVAL / 1000
            for _ in range(COUNT):
                time.sleep(max(0, due - time.monotonic()))
                due = time.monotonic() + (INTERVAL + 15) / 1000
                rows.append(client.sensor_diagnostic_read())
        finally:
            client.sensor_diagnostic_stop()
        require(rows[0]["sample_id"] > source["sample_id"]
                and rows[0]["timestamp_ms"] > source["timestamp_ms"] + source["age_ms"],
                "cached sample predates this pose")
        return rows
    finally:
        try:
            if client.capabilities & 512:
                require(client.request("session_close") == b"", "session close failed")
        finally:
            client.serial.close()


def vector(row, name):
    values = row["values"][name]
    xyz = [values[axis] for axis in "xyz"]
    require(all(type(v) in (float, int) and math.isfinite(v) for v in xyz), "invalid vector")
    return xyz


def check_pose(rows, previous):
    require(isinstance(rows, list) and len(rows) == COUNT, "incomplete pose")
    vectors, intervals = [], []
    skipped = 0
    for index, row in enumerate(rows):
        for field in ("source_id", "channels", "status", "reason", "generation", "sample_id",
                      "timestamp_ms", "age_ms", "drops"):
            require(type(row[field]) is int and 0 <= row[field] < 2**64, f"invalid {field}")
        require(row["source_id"] == SOURCE and row["channels"] == CHANNELS
                and row["simulation"] is False and row["status"] == 2 and row["reason"] == 0
                and row["age_ms"] < INTERVAL and row["sample_id"] and row["generation"],
                "missing, simulated, stale or failed sample")
        require(row["drops"] < 2**32 and row["timestamp_ms"] > 0, "invalid sample metadata")
        if previous is not None:
            delta = row["timestamp_ms"] - previous["timestamp_ms"]
            require(row["generation"] == previous["generation"] and delta >= 20
                    and row["sample_id"] > previous["sample_id"], "reset or repeated sample")
            if index:
                require(delta + row["age_ms"] - previous["age_ms"] >= INTERVAL,
                        "inconsistent device timestamps")
                require(row["drops"] == row["sample_id"] - previous["sample_id"] - 1,
                        "inconsistent drop count")
                if not row["drops"]:
                    intervals.append(delta)
                skipped += row["drops"]
        if not index:
            require(row["drops"] == 0, "unexpected first drop count")
        previous = row
        accel = vector(row, "acceleration")
        require(abs(math.hypot(*accel) - G) <= 0.10 * G
                and math.hypot(*vector(row, "angular_velocity")) <= 0.12, "motion or wrong scale")
        vectors.append(accel)

    require(rows[-1]["timestamp_ms"] + rows[-1]["age_ms"]
            - rows[0]["timestamp_ms"] - rows[0]["age_ms"] < LEASE, "lease exceeded")
    require(len(intervals) >= 6, "too few consecutive sample pairs")
    mean = [statistics.fmean(axis) for axis in zip(*vectors)]
    require(max(math.dist(v, mean) for v in vectors) <= 0.05 * G, "unstable acceleration")
    axis = max(range(3), key=lambda i: abs(mean[i]))
    require(math.hypot(*(v for i, v in enumerate(mean) if i != axis)) <= 0.15 * G,
            "edge or face tilted")
    direction = ("+" if mean[axis] > 0 else "-") + "XYZ"[axis]
    return {"up": direction, "mean_m_s2": mean, "skipped": skipped,
            "consecutive_ms": intervals, "median_ms": statistics.median(intervals)}


def analyze(report):
    require(isinstance(report, dict) and report["format"] == "spark-imu-1"
            and report["units"] == UNITS and report["interval_ms"] == INTERVAL, "invalid report format or units")
    check_identity(report["identity"])
    poses = report["poses"]
    require(isinstance(poses, dict) and set(poses) == set(POSES), "need exactly six poses")
    previous = None
    stats = {}
    for name in POSES:
        stats[name] = check_pose(poses[name], previous)
        previous = poses[name][-1]
    mapping = {}
    for axis, positive, negative in zip("XYZ", ("right", "top", "front"), ("left", "bottom", "back")):
        a, b = stats[positive], stats[negative]
        require(math.dist(a["mean_m_s2"], [-v for v in b["mean_m_s2"]]) <= 0.12 * G,
                f"{positive} and {negative} are not opposite")
        mapping[axis] = a["up"]
    order = "".join(v[1] for v in mapping.values())
    require(len(set(order)) == 3, "reused axis")
    positive_order = order in ("XYZ", "YZX", "ZXY")
    require(positive_order == (sum(v[0] == "-" for v in mapping.values()) % 2 == 0),
            "mirrored frame: check edge labels")
    return {"screen_from_sensor": mapping, "poses": stats}


def capture(port):
    report = {"format": "spark-imu-1", "units": UNITS, "interval_ms": INTERVAL, "poses": {}}
    previous = None
    print("View the screen with the UI upright. Point each named edge or face toward the ceiling.")
    for name, label in POSES.items():
        input(f"Point {label} UP, hold still and press Enter. Keep still until the next prompt. ")
        rows = capture_pose(Companion(port), report)
        report["poses"][name] = rows
        try:
            check_pose(rows, previous)
        except ValueError as error:
            raise ValueError(f"{name}: {error}") from error
        previous = rows[-1]
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="mode", required=True)
    live = modes.add_parser("capture")
    live.add_argument("--port", required=True)
    live.add_argument("--output", type=Path, required=True)
    modes.add_parser("analyze").add_argument("report", type=Path)
    args = parser.parse_args()
    try:
        if args.mode == "capture":
            require(args.port.strip(), "specify a port")
            require(not args.output.exists(), "output already exists")
            report = capture(args.port)
            args.output.parent.mkdir(parents=True, exist_ok=True)
            with args.output.open("x", encoding="utf-8") as stream:
                json.dump(report, stream, indent=2, allow_nan=False)
                stream.write("\n")
        else:
            report = json.loads(args.report.read_text(encoding="utf-8"))
        print(json.dumps(analyze(report), indent=2))
    except (ValueError, KeyError, TypeError, IndexError, OverflowError, RuntimeError,
            EOFError, OSError, ImportError, KeyboardInterrupt) as error:
        print(f"IMU check failed: {error or type(error).__name__}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
