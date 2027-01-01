[Русский оригинал](../../ru/development/testing.md)

# Change validation

Use the SDK pinned in `platform/` with contract `0x20261115` and profile `flint_spark`. [Integration status](sdk-integration.md).


Run from the repository root in a configured C++/Python environment. OS host tests and the pinned SDK use separate build directories.

```sh
python3 -m unittest discover -s tests/tooling -v
python3 tools/check_docs.py
cmake -S tests/host -B build/host -DCMAKE_BUILD_TYPE=Debug
cmake --build build/host --parallel 2 --config Debug
ctest --test-dir build/host --output-on-failure -C Debug
cmake -S platform -B platform/build/docs-sdk -DCMAKE_BUILD_TYPE=Debug
cmake --build platform/build/docs-sdk --parallel 2 --config Debug
ctest --test-dir platform/build/docs-sdk --output-on-failure -C Debug
```

Firmware: [build](../getting-started/building.md). Host tests do not validate physical USB/BLE, display, sleep, wakeup or Flash. Run `tools/test_lua_device.py` and `tools/check_install_responsiveness.py` separately; they modify test packages on the connected board.

## Installation and rollback over USB

Close Flare and serial monitors. Start from a working watch face, with no other pending transfer.
Choose a new result filename and use the serial port for your board.

```sh
python tools/check_install_responsiveness.py --port /dev/ttyACM0 --output temp/install-report.json
```

The check reserves `test.flint.installcheck` and stops if that ID is already installed. It rejects
a damaged upload, retries from byte zero, interrupts verification, reconnects, resumes and
rolls back version 2 to version 1. During publication the Operations screen covers the counter.
It restores the prior application and removes its own package at the end. Check the JSON for
cleanup errors if the cable is disconnected during a run.

To confirm foreground Lua execution, the check needs at least two `logic_count` samples
with `install_active=1` before the `install_commit` reply. The count must increase
between the first and last samples. The pre-commit count is for reference only.
Too few samples or a decreasing count cause an `Inconclusive` error. An unchanged
count produces a separate failure. Both outcomes preserve the samples and the reason
in the JSON report. Insufficient data alone does not establish an application hang.
