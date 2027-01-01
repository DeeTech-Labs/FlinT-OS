#!/usr/bin/env python3
"""USB Lua smoke test using temporary packages on a connected Spark."""
from contextlib import ExitStack
import argparse
import json
import re
import struct
import sys
import tempfile
import time
from pathlib import Path
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT / "platform/tools"))
from companion import Companion, DeviceError, Reader, text
from compile_ignite import compile_project


def clock_role(client):
    reader = Reader(client.request("settings_get"))
    settings = {reader.text(): reader.text() for _ in range(reader.number(2))}
    if reader.offset != len(reader.data):
        raise ValueError("Trailing settings data")
    role = settings.get("role1", "system.clock/main")
    if role.count("/") != 1 or not all(role.split("/")):
        raise ValueError("Invalid clock selection")
    return role


def verify_recovery(client, role, scripted, case):
    info = client.info()
    active = info["active"] + "/" + info["component"]
    assert active == role, (case, "wrong restored clock", active, role)
    assert clock_role(client) == role, (case, "clock selection changed")
    diagnostics = client.diagnostics()
    used, peak = diagnostics["lua_used_bytes"], diagnostics["lua_peak_bytes"]
    if scripted:
        assert 0 < used <= peak <= 32768, (case, used, peak)
    else:
        assert used == peak == 0, (case, used, peak)
    return diagnostics


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port",required=True)
    parser.add_argument("--report",type=Path,required=True)
    args = parser.parse_args()
    if not __debug__:
        raise SystemExit("Run without -O to enable the hardware test assertions")
    if args.report.exists():
        raise SystemExit("Refusing to overwrite an existing report")
    args.report.parent.mkdir(parents=True, exist_ok=True)
    client = Companion(args.port)
    client.serial.timeout = .02
    report = {}
    try:
        report["device"] = client.hello()
        previous = client.info()
        assert previous["active"] and previous["component"]
        for name in ("game","loop","memory","forbidden","parse","init-loop"):
            ident = "test.lua-" + name
            try: client.request("package_read", text(ident) + struct.pack("<I", 0))
            except DeviceError as error:
                if error.code != 7: raise
            else:
                raise SystemExit(f"Refusing to overwrite installed package {ident}")
        project = json.loads((ROOT / "platform/examples/flappy-bird/project.json").read_text())
        with tempfile.TemporaryDirectory() as directory, ExitStack() as cleanup:
            cleanup.callback(client.launch, previous["active"], previous["component"])
            # Launching a clock temporarily does not change the persisted clock role.
            role = clock_role(client)
            client.launch(*role.split("/"))
            scripted = client.diagnostics()["lua_used_bytes"] > 0
            report["clock"] = {"role": role, "scripted": scripted}
            client.launch("system.clock")
            report["baseline"] = client.diagnostics()
            root = Path(directory)
            def install(ident, source, version=1):
                project["id"],project["version"] = ident,version
                (root / "main.lua").write_text(source)
                installed = client.install(compile_project(project,root))
                cleanup.callback(client.request, "remove", text(installed))
                assert installed == ident
            install("test.lua-game",(ROOT / "platform/examples/flappy-bird/main.lua").read_text())
            # Wait for the installation overlay to close before starting the short
            # animation. Otherwise the first samples all contain the same notice.
            deadline = time.monotonic() + 4
            while not re.search(rb"(?:\d\d:\d\d|--:--)", client.request("scene")):
                if time.monotonic() > deadline:
                    raise RuntimeError("Clock did not reappear after installation")
                time.sleep(.05)
            client.launch("test.lua-game")
            scenes=[]
            for _ in range(3):
                time.sleep(.12)
                scenes.append(client.request("scene"))
            assert all(b"Score: " in scene for scene in scenes), "unexpected foreground scene"
            assert len(set(scenes)) > 1, "game scene does not advance"
            assert client.info()["active"] == "test.lua-game"
            report["game"] = client.diagnostics()
            client.launch("system.clock")
            report["warmed_clock"] = client.diagnostics()
            for _ in range(30):
                client.launch("system.clock"); client.launch("test.lua-game")
            client.launch("system.clock")
            report["after_30_switches"] = client.diagnostics()
            assert report["after_30_switches"]["lua_used_bytes"] == 0
            assert report["after_30_switches"]["internal_free_bytes"] >= report["warmed_clock"]["internal_free_bytes"] - 256
            cases = {
                "loop": "return {update=function(dt) if dt>0 then while true do end end end}",
                "memory": "return {update=function(dt) if dt>0 then local s='01234567890123456789012345678901'; for i=1,20 do s=s..s end end end}",
                "forbidden": "return {update=function(dt) if dt>0 then io.open('x') end end}",
            }
            report["recovery"]={}
            for name,source in cases.items():
                install("test.lua-"+name,source)
                client.launch("test.lua-"+name)
                time.sleep(.25)
                diagnostics = verify_recovery(client, role, scripted, name)
                expected = {"loop":15,"memory":10,"forbidden":1}[name]
                assert diagnostics["last_logic_error"] == expected, (name, diagnostics)
                report["recovery"][name]={"passed":True,"error":expected}
            for name,source in {"parse":"return "+"("*300+"1"+")"*300,
                                "init-loop":"while true do end"}.items():
                install("test.lua-"+name,source)
                try: client.launch("test.lua-"+name)
                except DeviceError as error:
                    assert error.code == {"parse":1,"init-loop":15}[name], (name,error.code)
                else: raise AssertionError(name+" unexpectedly launched")
                verify_recovery(client, role, scripted, name)
                report["recovery"][name]=True
        restored = client.info()
        assert (restored["active"], restored["component"]) == (previous["active"], previous["component"])
        assert clock_role(client) == role
        report["final"] = client.diagnostics()
        assert report["final"]["main_stack_watermark_bytes"] > 4096
        assert report["game"]["lua_peak_bytes"] <= 32768
        report["passed"] = True
        args.report.write_text(json.dumps(report,indent=2)+"\n")
        print(json.dumps(report,indent=2))
    finally:
        client.close()


if __name__ == "__main__": main()
