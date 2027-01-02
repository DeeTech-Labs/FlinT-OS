"""Report Spark OTA headroom and erased LittleFS blocks from an ESP-IDF build."""
import argparse
import hashlib
import operator
import struct
import sys
from functools import reduce
from pathlib import Path

WARN_PERCENT = 10
ENTRY = struct.Struct("<HBBII16sI")
TARGETS = {"ota_0": (0, 0x10), "ota_1": (0, 0x11), "factory": (1, 0x83)}


def partitions(table: bytes) -> dict[str, int]:
    # ESP-IDF writes 32-byte entries, an MD5 record and erased padding.
    if len(table) != 0xC00:
        raise ValueError("invalid partition table length")
    sizes = {}
    ranges = []
    for pos in range(0, len(table), ENTRY.size):
        record = table[pos:pos + ENTRY.size]
        if record.startswith(b"\xeb\xeb"):
            digest = hashlib.md5(table[:pos], usedforsecurity=False).digest()
            if record != b"\xeb\xeb" + b"\xff" * 14 + digest or any(
                    byte != 0xff for byte in table[pos + ENTRY.size:]):
                raise ValueError("invalid partition table checksum or padding")
            break
        magic, kind, subtype, offset, size, label, _ = ENTRY.unpack(record)
        name = label.rstrip(b"\0").decode("ascii")
        if (magic != 0x50AA or not name or "\0" in name or name in sizes or not size
                or not offset or offset % (0x10000 if kind == 0 else 4096)
                or size % 4096 or offset + size > 2**32):
            raise ValueError(f"invalid partition entry at byte {pos}")
        if any(offset < end and start < offset + size for start, end in ranges):
            raise ValueError(f"overlapping partition: {name}")
        ranges.append((offset, offset + size))
        if name in TARGETS and (kind, subtype) != TARGETS[name]:
            raise ValueError(f"unexpected type or subtype: {name}")
        sizes[name] = size
    else:
        raise ValueError("missing partition table checksum")
    for name in TARGETS:
        if name not in sizes:
            raise ValueError(f"missing partition: {name}")
    return sizes


def firmware_size(image: bytes) -> int:
    # Spark uses an unsigned ESP32-S3 image with the appended SHA-256 digest.
    if (len(image) < 24 or image[0] != 0xe9 or not 1 <= image[1] <= 16
            or image[12:14] != b"\x09\0" or image[23] != 1):
        raise ValueError("invalid ESP32-S3 firmware header")
    pos = 24
    checksum = 0xef
    for _ in range(image[1]):
        if pos + 8 > len(image):
            raise ValueError("truncated firmware segment header")
        size = struct.unpack_from("<I", image, pos + 4)[0]
        pos += 8
        if size % 4 or pos + size > len(image):
            raise ValueError("invalid firmware segment length")
        checksum = reduce(operator.xor, memoryview(image)[pos:pos + size], checksum)
        pos += size
    # The checksum byte ends the last 16-byte unit, followed by the digest.
    end = (pos + 16) // 16 * 16
    if len(image) != end + 32 or hashlib.sha256(image[:end]).digest() != image[end:]:
        raise ValueError("invalid firmware length or SHA-256 digest")
    if image[end - 1] != checksum or any(image[pos:end - 1]):
        raise ValueError("invalid firmware checksum or padding")
    return len(image)


def factory_blocks(image: bytes, size: int) -> tuple[int, int]:
    if len(image) != size:
        raise ValueError(f"factory: image {len(image)} bytes, partition {size} bytes")
    # Read the LittleFS v2 superblock geometry from the first metadata block.
    # Erased blocks are a physical indicator, not a filesystem allocation map.
    if image[4:16] != bytes.fromhex("f00ffff7") + b"littlefs":
        raise ValueError("factory: missing LittleFS signature")
    version, block_size, count = struct.unpack_from("<III", image, 20)
    if (version >> 16 != 2 or block_size < 128 or block_size & (block_size - 1)
            or count < 2 or block_size * count != size):
        raise ValueError("factory: invalid LittleFS geometry")
    if image[block_size + 4:block_size + 32] != image[4:32]:
        raise ValueError("factory: inconsistent LittleFS superblocks")
    erased = b"\xff" * block_size
    return sum(image[i:i + block_size] == erased for i in range(0, size, block_size)), count


def check(build: Path) -> bool:
    sizes = partitions((build / "partition_table/partition-table.bin").read_bytes())
    firmware = firmware_size((build / "flint_os.bin").read_bytes())
    print(f"flint_os.bin: {firmware} bytes")
    fits = True
    for name in ("ota_0", "ota_1"):
        size = sizes[name]
        free = size - firmware
        print(f"{name}: {size} bytes, free {free} bytes ({free / size:.2%})")
        if free < 0:
            print(f"ERROR: {name} overflow by {-free} bytes", file=sys.stderr)
            fits = False
        elif free * 100 <= size * WARN_PERCENT:
            print(f"WARNING: {name} firmware headroom <= {WARN_PERCENT}%", file=sys.stderr)
    image = (build / "factory.bin").read_bytes()
    erased, count = factory_blocks(image, sizes["factory"])
    print(f"factory: image {len(image)} bytes, partition {sizes['factory']} bytes")
    block_size = len(image) // count
    print(f"LittleFS block size: {block_size} bytes")
    print(f"LittleFS: {erased}/{count} fully erased blocks ({erased / count:.2%}); "
          f"{erased * block_size} erased bytes, filesystem free space unknown")
    if erased * 100 <= count * WARN_PERCENT:
        print(f"WARNING: factory erased blocks <= {WARN_PERCENT}%", file=sys.stderr)
    return fits


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, help="ESP-IDF build directory")
    args = parser.parse_args()
    try:
        return 0 if check(args.build) else 1
    except (OSError, ValueError) as error:
        print(f"ERROR: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
