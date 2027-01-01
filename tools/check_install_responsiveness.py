"""Hardware-only USB installation responsiveness check.

Installs/updates a temporary namespaced package, exercises integrity failure,
resume and rollback, measures info latency while Lua runs, restores the prior app and removes the test
package. Requires pyserial and the Python dependencies of the pinned SDK tools.
The selected device is modified: save work and close Flare first. JSON contains
build identity and diagnostics, never raw Flash/NVS/bond keys.
"""
import argparse
import hashlib
import json
import re
import struct
import sys
import tempfile
import time
import zlib
from itertools import pairwise
from pathlib import Path


def monitor_commit(send, frames, methods, active_logic_count, result):
    """Measure replies up to the commit acknowledgment and drain outstanding probes."""
    commit = send('install_commit')
    info_id = send('info')
    diagnostics_id = None
    deadline = time.monotonic() + 45
    t = time.monotonic()
    committed = False
    logic_counts = []
    info_sent = t
    latencies = []
    while time.monotonic() < deadline and not committed:
        for reply, method, ident, payload in frames():
            if not reply:
                continue
            assert payload[:2] == b'\x00\x00', (method, int.from_bytes(payload[:2], 'little'))
            if ident == commit:
                assert method == methods['install_commit']
                committed = True
            elif ident == info_id:
                assert method == methods['info']
                if not committed:
                    latencies.append(time.monotonic() - info_sent)
                info_id = None
                if not diagnostics_id and not committed:
                    diagnostics_id = send('diagnostics')
            elif ident == diagnostics_id:
                assert method == methods['diagnostics']
                # The same read can contain replies after install_commit.
                sample = None if committed else active_logic_count(payload[2:])
                if sample is not None:
                    logic_counts.append(sample)
                diagnostics_id = None
        if not committed and info_id is None:
            info_sent = time.monotonic()
            info_id = send('info')
    result['commit_seconds'] = time.monotonic() - t
    result['info_during_commit'] = len(latencies)
    result['max_info_latency_seconds'] = max(latencies, default=None)
    result['info_latency_seconds'] = latencies
    result['logic_counts_during_commit'] = logic_counts
    result['lua_advanced_during_commit'] = False
    if not committed:
        raise RuntimeError('Timed out waiting for install_commit')
    settle = time.monotonic() + 2
    while (info_id or diagnostics_id) and time.monotonic() < settle:
        for reply, method, ident, payload in frames():
            if ident == info_id:
                info_id = None
            if ident == diagnostics_id:
                diagnostics_id = None
    assert not info_id and not diagnostics_id
    # A pre-commit dispatch may already be reflected in the first active sample.
    # Compare only ordered samples from the active operation itself.
    if len(logic_counts) < 2:
        raise RuntimeError(
            f'Inconclusive: need at least two active logic_count samples, got {len(logic_counts)}')
    if any(current < previous for previous, current in pairwise(logic_counts)):
        raise RuntimeError('Inconclusive: logic_count decreased during active install_commit')
    if logic_counts[-1] == logic_counts[0]:
        raise RuntimeError('No logic_count increase observed during active install_commit')
    result['lua_advanced_during_commit'] = True
    assert latencies, 'No info reply during install_commit'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port', required=True, help='USB serial port, e.g. COM3 or /dev/ttyACM0')
    parser.add_argument('--output', required=True, help='new JSON result file')
    args = parser.parse_args()
    SDK = Path(__file__).resolve().parents[1] / 'platform'
    sys.path.insert(0, str(SDK / 'tools'))
    from companion import Companion, DeviceError, Reader, text, METHODS
    from compile_ignite import compile_project
    from build_package import build, TYPES
    temporary = tempfile.TemporaryDirectory(prefix='flint-install-check-')
    fixture = Path(temporary.name)
    (fixture / 'main.lua').write_text("local n=0; ignite.schedule(100); return {update=function() n=n+1; ignite.value('count',n); ignite.value('status','Running') end}", encoding='utf-8')
    project = json.loads((SDK / 'examples/counter/project.json').read_text(encoding='utf-8'))
    project.update(id='test.flint.installcheck', publisher='codex', name='Hardware test counter')
    small = compile_project(project, fixture)
    project['version'] = 2
    data = compile_project(project, fixture)
    names = {v: k for k, v in TYPES.items()}
    sections = []
    for i in range(struct.unpack_from('<I', data, 20)[0]):
        ident, kind, _, offset, size, _, _ = struct.unpack_from('<IHHIIII', data, 64 + i * 24)
        sections.append((ident, names[kind], data[offset:offset + size]))
    sections.append((10000, 'resource', bytes(range(256)) * 2800))
    bulk = build(sections)
    (fixture / 'counter-v1.ignit').write_bytes(small)
    (fixture / 'counter-v2.ignit').write_bytes(bulk)
    result = {}
    c = None
    previous = None
    installed = False
    out = Path(args.output)
    if out.exists():
        raise SystemExit('Choose a new --output file; refusing to replace an existing result')
    out.parent.mkdir(parents=True, exist_ok=True)

    def save():
        out.write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding='utf-8')

    def connect():
        c = Companion(args.port)
        c.serial.timeout = 0.01
        c.hello()
        assert c.capabilities & 896 == 896, "Firmware lacks Lua/Demand/session_close capabilities"
        return c

    def catalog():
        items = []
        while True:
            r = Reader(c.request('packages', struct.pack('<I', len(items))))
            total = r.number()
            count = r.number(2)
            for _ in range(count):
                item = {
                    'id': r.text(), 'name': r.text(), 'publisher': r.text(),
                    'version': r.number(), 'factory': r.number(1),
                }
                item['components'] = [
                    (r.text(), r.number(2), r.number(1)) for _ in range(r.number(2))
                ]
                items.append(item)
            assert r.offset == len(r.data) and len(items) <= total
            if len(items) == total:
                return items
            assert count, 'catalog pagination made no progress'

    def send(method, data=b''):
        c.sequence = c.sequence + 1 & 4294967295 or 1
        wire = struct.pack('<4sBBHII', b'FLCP', 1, 0, METHODS[method], c.sequence, len(data)) + data
        c.serial.write(wire + struct.pack('<I', zlib.crc32(wire)))
        return c.sequence

    def frames():
        c.buffer.extend(c.serial.read(4096))
        result = []
        while len(c.buffer) >= 20:
            assert c.buffer[:4] == b'FLCP', 'unexpected nonbinary bytes in application channel'
            _, version, reply, method, ident, size = struct.unpack_from('<4sBBHII', c.buffer)
            assert version == 1 and size <= 4096
            if len(c.buffer) < size + 20:
                break
            wire = bytes(c.buffer[:size + 20])
            del c.buffer[:size + 20]
            assert zlib.crc32(wire[:-4]) == int.from_bytes(wire[-4:], 'little')
            result.append((reply, method, ident, wire[16:-4]))
        return result

    def count():
        # Operations covers the foreground until the completion notice closes.
        deadline = time.monotonic() + 4
        while time.monotonic() < deadline:
            match = re.search(rb'Count: (\d+)', c.request('scene'))
            if match:
                return int(match[1])
            time.sleep(0.1)
        raise RuntimeError('Test counter did not become visible after the operation')

    def expect_error(method, payload, code):
        try:
            c.request(method, payload)
        except DeviceError as error:
            if error.code == code:
                return
            raise
        raise RuntimeError(f'{method}: expected device error {code}')

    def check_corruption():
        header = struct.pack('<I', len(small)) + text(hashlib.sha256(small).hexdigest())
        assert Reader(c.request('install_begin', header)).number() == 0
        damaged = bytearray(small)
        damaged[-1] ^= 1
        for offset in range(0, len(damaged), 1024):
            part = damaged[offset:offset + 1024]
            response = c.request('install_chunk', struct.pack('<I', offset) + part)
            assert Reader(response).number() == offset + len(part)
        expect_error('install_commit', b'', 12)  # integrity_failed
        assert Reader(c.request('install_begin', header)).number() == 0
        result['corrupt_retry_from_zero'] = True

    def active_logic_count(payload):
        reader = Reader(payload)
        values = {}
        for _ in range(reader.number(2)):
            key, value = reader.text(), reader.text()
            values[key] = value
        assert reader.offset == len(reader.data)
        return int(values['logic_count']) if values['install_active'] == '1' else None

    if not __debug__:
        raise SystemExit('Run without -O to enable the hardware test assertions')
    try:
        c = connect()
        previous = c.info()
        result['before'] = c.diagnostics()
        assert previous['active'] and previous['component'], 'Launch an application before testing so it can be restored'
        assert not any((p['id'] == 'test.flint.installcheck' for p in catalog())), 'test namespace already exists'
        check_corruption()
        assert c.install(small) == 'test.flint.installcheck'
        installed = True
        c.launch('test.flint.installcheck')
        result['counter_before'] = count()
        generation = c.info()['generation']
        expect_error('rollback', text('test.flint.installcheck'), 7)  # source_unavailable
        assert c.info()['generation'] == generation
        result['unavailable_rollback_kept_instance'] = True
        c.subscribe()
        result['small_package_bytes'] = len(small)
        result['large_package_bytes'] = len(bulk)
        r = Reader(c.request('install_begin', struct.pack('<I', len(bulk)) + text(hashlib.sha256(bulk).hexdigest())))
        offset = r.number()
        t = time.monotonic()
        while offset < len(bulk):
            chunk = bulk[offset:offset + 4092]
            r = Reader(c.request('install_chunk', struct.pack('<I', offset) + chunk))
            offset = r.number()
        result['upload_seconds'] = time.monotonic() - t
        save()
        commit = send('install_commit')
        close = send('session_close')
        deadline = time.monotonic() + 10
        closed = False
        while time.monotonic() < deadline and (not closed):
            for reply, method, ident, payload in frames():
                if reply and ident == close:
                    assert method == METHODS['session_close'] and payload[:2] == b'\x00\x00'
                    closed = True
        assert closed
        c.serial.close()
        c = connect()
        assert c.info()['active'] == 'test.flint.installcheck'
        assert next((p for p in catalog() if p['id'] == 'test.flint.installcheck'))['version'] == 1
        result['cancel_before_publish'] = True
        r = Reader(c.request('install_begin', struct.pack('<I', len(bulk)) + text(hashlib.sha256(bulk).hexdigest())))
        assert r.number() == len(bulk)
        result['resume_full_upload'] = True
        # The scene here belongs to Operations. Sample actual foreground Lua
        # dispatches, bounded to replies received during an active commit.
        result['logic_count_before_commit'] = c.diagnostics()['logic_count']
        monitor_commit(send, frames, METHODS, active_logic_count, result)
        result['after'] = c.diagnostics()
        result['after_info'] = c.info()
        result['counter_after'] = count()
        assert next((p for p in catalog() if p['id'] == 'test.flint.installcheck'))['version'] == 2
        c.request('rollback', text('test.flint.installcheck'), timeout=45)
        assert next(p for p in catalog() if p['id'] == 'test.flint.installcheck')['version'] == 1
        assert c.info()['active'] == 'test.flint.installcheck'
        result['counter_after_rollback'] = count()
        result['restored_version'] = 1
        result['passed'] = True
        save()
    except Exception as e:
        result['passed'] = False
        result['error'] = repr(e)
        save()
        print('FAILED', repr(e))
        raise
    finally:
        cleanup_errors = []
        if c:
            try:
                if previous and previous.get('active'):
                    try:
                        c.launch(previous['active'], previous['component'])
                    except Exception as error:
                        cleanup_errors.append('restore: ' + repr(error))
                if installed:
                    try:
                        c.request('remove', text('test.flint.installcheck'))
                        result['test_package_removed'] = True
                    except Exception as error:
                        cleanup_errors.append('remove test.flint.installcheck: ' + repr(error))
                try:
                    result['cleanup'] = c.diagnostics()
                except Exception as error:
                    cleanup_errors.append('diagnostics: ' + repr(error))
                if cleanup_errors:
                    result['cleanup_errors'] = cleanup_errors
                    result['passed'] = False
                save()
            finally:
                c.close()
        temporary.cleanup()
        if cleanup_errors:
            raise RuntimeError('Hardware cleanup failed; inspect the JSON result: ' + str(out))
    print(json.dumps(result, ensure_ascii=False, indent=2))


if __name__ == '__main__':
    main()
