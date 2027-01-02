import hashlib
import io
import struct
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from runpy import run_path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
tool = run_path(str(ROOT / "tools/check_flash_headroom.py"))


def table(first=0x10000, second=0x20000, factory=0x10000):
    rows = [
        (0, 0x10, 0x10000, first, b"ota_0"),
        (0, 0x11, 0x30000, second, b"ota_1"),
        (1, 0x83, 0x50000, factory, b"factory"),
    ]
    entries = b"".join(struct.pack("<HBBII16sI", 0x50aa, *row, 0) for row in rows)
    digest = hashlib.md5(entries, usedforsecurity=False).digest()
    return (entries + b"\xeb\xeb" + b"\xff" * 14 + digest).ljust(3072, b"\xff")


def firmware(size):
    header = bytearray(24)
    header[0], header[1], header[12], header[23] = 0xe9, 1, 9, 1
    payload = bytes(size - 32 - 32 - 16)
    body = header + struct.pack("<II", 0x42000020, len(payload)) + payload + bytes(15) + b"\xef"
    return body + hashlib.sha256(body).digest()


def factory(erased=4):
    image = bytearray(4096 * 16)
    image[4:16] = bytes.fromhex("f00ffff7") + b"littlefs"
    struct.pack_into("<III", image, 20, 0x20001, 4096, 16)
    image[4096:4096 + 32] = image[:32]
    image[len(image) - erased * 4096:] = b"\xff" * (erased * 4096)
    return image


class HeadroomTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.build = Path(temp.name)
        self.table = self.build / "partition_table/partition-table.bin"
        self.table.parent.mkdir()
        self.table.write_bytes(table())
        self.app = self.build / "flint_os.bin"
        self.app.write_bytes(firmware(0x8000))
        self.factory = self.build / "factory.bin"
        self.factory.write_bytes(factory())

    def check(self, expected):
        out, err = io.StringIO(), io.StringIO()
        with patch("sys.argv", ["check", str(self.build)]), redirect_stdout(out), redirect_stderr(err):
            self.assertEqual(tool["main"](), expected, err.getvalue())
        return out.getvalue(), err.getvalue()

    def test_unequal_slots_and_padded_factory(self):
        output, errors = self.check(0)
        self.assertIn("ota_0: 65536 bytes, free 32768 bytes (50.00%)", output)
        self.assertIn("ota_1: 131072 bytes, free 98304 bytes (75.00%)", output)
        self.assertIn("4/16 fully erased blocks (25.00%)", output)
        self.assertIn("16384 erased bytes, filesystem free space unknown", output)
        self.assertEqual(errors, "")

    def test_exact_fit_and_overflow_in_each_slot(self):
        self.app.write_bytes(firmware(0x10000))
        output, errors = self.check(0)
        self.assertIn("free 0 bytes (0.00%)", output)
        self.assertIn("WARNING: ota_0", errors)
        self.app.write_bytes(firmware(0x10010))
        for index, sizes in enumerate(((0x10000, 0x20000), (0x20000, 0x10000))):
            self.table.write_bytes(table(*sizes))
            output, errors = self.check(1)
            self.assertIn(f"ota_{index} overflow by 16 bytes", errors)
            self.assertIn("ota_0:", output)
            self.assertIn("ota_1:", output)

    def test_warning_boundary(self):
        self.table.write_bytes(table(0x10000, 0x14000))
        for delta in (-16, 0, 16):
            self.app.write_bytes(firmware(0x12000 + delta))
            self.assertEqual("WARNING: ota_1" in self.check(1)[1], delta >= 0)
        self.app.write_bytes(firmware(0x8000))
        self.factory.write_bytes(factory(1))
        self.assertIn("WARNING: factory", self.check(0)[1])

    def test_missing_partition_and_wrong_subtype(self):
        for mutation in ((32 + 12, b"other"), (32 + 3, b"\x10")):
            entries = bytearray(table()[:96])
            offset, value = mutation
            entries[offset:offset + len(value)] = value
            digest = hashlib.md5(entries, usedforsecurity=False).digest()
            self.table.write_bytes((entries + b"\xeb\xeb" + b"\xff" * 14 + digest).ljust(3072, b"\xff"))
            self.assertIn("ota_1", self.check(1)[1])

    def test_bad_table(self):
        raw = table()
        for invalid in (raw[:-1], raw[:6] + b"!" + raw[7:], raw[:-1] + b"\0",
                        table(0x30000), table(0), table(0x10001)):
            self.table.write_bytes(invalid)
            self.assertIn("ERROR:", self.check(1)[1])

    def test_missing_and_corrupt_artifacts(self):
        for path in (self.table, self.app, self.factory):
            raw = path.read_bytes()
            path.unlink()
            self.check(1)
            path.write_bytes(b"")
            self.check(1)
            path.write_bytes(raw)
        raw = self.app.read_bytes()
        for invalid in (raw[:-1], raw + b"\0", b"\0" + raw[1:], raw[:40] + b"x" + raw[41:]):
            self.app.write_bytes(invalid)
            self.check(1)
        damaged = raw[:-33] + b"\x00"
        self.app.write_bytes(damaged + hashlib.sha256(damaged).digest())
        self.assertIn("firmware checksum", self.check(1)[1])
        self.app.write_bytes(raw)
        image = factory()
        for invalid in (image[:-1], image + b"\xff", bytes(len(image)), image[:28] + bytes(4) + image[32:]):
            self.factory.write_bytes(invalid)
            self.assertIn("factory:", self.check(1)[1])


if __name__ == "__main__":
    unittest.main()
