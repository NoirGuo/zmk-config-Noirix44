#!/usr/bin/env python3
"""Validate and package the Noirix44 left-half dual image (selector + slot A + slot B).

The output UF2 starts at the selector entry (0x26000) and contains, in order:
selector code + descriptor table, slot A image, slot B image. Bootloader,
NVS and the mode journal are NOT included.
"""
from pathlib import Path
import json
import re
import struct
import sys
import zlib

ROOT = Path(__file__).resolve().parent
LAYOUT = {
    k: int(v, 16)
    for k, v in re.findall(
        r"^#define NOIRIX44_(\w+) (0x[0-9a-fA-F]+)u?$",
        (ROOT.parent / "src" / "noirix44_dual.h").read_text(),
        re.M,
    )
}
FAMILY = 0xADA52840


def vector(data, base):
    if len(data) < 8:
        raise ValueError("Short image")
    sp, pc = struct.unpack_from("<II", data)
    if not (0x20000000 < sp <= 0x20040000 and sp % 8 == 0 and pc & 1 and base <= pc & ~1 < base + len(data)):
        raise ValueError(f"Invalid vector at {base:x}")


def read_uf2(path, start, limit):
    raw = Path(path).read_bytes()
    blocks = {}
    numbers = set()
    if not raw or len(raw) % 512:
        raise ValueError(f"{path}: bad UF2 size")
    total = len(raw) // 512
    for i in range(total):
        block = raw[i * 512:(i + 1) * 512]
        a, b, flags, addr, size, n, count, family = struct.unpack_from("<8I", block)
        if (a, b) != (0x0A324655, 0x9E5D5157) or struct.unpack_from("<I", block, 508)[0] != 0x0AB16F30:
            raise ValueError(f"{path}: UF2 magic")
        if flags != 0x2000 or family != FAMILY or size != 256 or count != total:
            raise ValueError(f"{path}: UF2 header")
        if n in numbers or addr in blocks or not 0 <= n < total:
            raise ValueError(f"{path}: duplicate block")
        if addr < start or addr + size > limit or addr % 256:
            raise ValueError(f"{path}: UF2 outside image slot [{start:x},{limit:x})")
        blocks[addr] = block[32:32 + size]
        numbers.add(n)
    data = bytearray()
    for addr, payload in sorted(blocks.items()):
        if addr != start + len(data):
            raise ValueError(f"{path}: non-contiguous image")
        data.extend(payload)
    vector(data, start)
    return bytes(data)


def emit(path, start, data):
    data = data + bytes([255]) * ((-len(data)) % 256)
    count = len(data) // 256
    with Path(path).open("wb") as f:
        for i in range(count):
            f.write(struct.pack("<8I", 0x0A324655, 0x9E5D5157, 0x2000, start + i * 256, 256, i, count, FAMILY))
            f.write(data[i * 256:(i + 1) * 256])
            f.write(bytes(220))
            f.write(struct.pack("<I", 0x0AB16F30))


def package(selector, a_path, b_path, out):
    a_start = LAYOUT["SLOT_A_START"]
    a_limit = LAYOUT["SLOT_A_LIMIT"]
    b_start = LAYOUT["SLOT_B_START"]
    b_limit = LAYOUT["SLOT_B_LIMIT"]
    start = LAYOUT["SELECTOR_START"]
    meta = LAYOUT["SELECTOR_META"]

    a = read_uf2(a_path, a_start, a_limit)
    b = read_uf2(b_path, b_start, b_limit)
    boot = Path(selector).read_bytes()
    if not 8 <= len(boot) <= meta - start:
        raise ValueError("Selector overlaps descriptor table")
    vector(boot, start)

    data = bytearray([255]) * (b_start - start + len(b))
    data[:len(boot)] = boot

    descriptors = []
    table = struct.pack("<4I", LAYOUT["META_MAGIC"], 1, 2, 0)
    for mode, image, base in [(0, a, a_start), (1, b, b_start)]:
        data[base - start:base - start + len(image)] = image
        crc = zlib.crc32(image)
        table += struct.pack("<4I", mode, base, len(image), crc)
        descriptors.append({"mode": mode, "start": hex(base), "size": len(image), "crc32": hex(crc)})
    data[meta - start:meta - start + len(table)] = table

    emit(out, start, data)
    read_uf2(out, start, b_limit)
    Path(out).with_suffix(".json").write_text(
        json.dumps(
            {
                "images": descriptors,
                "default": "dongle",
                "settings_included": False,
                "bootloader_included": False,
            },
            indent=2,
        )
    )
    for d in descriptors:
        print(f"slot mode {d['mode']}: base {d['start']} size {d['size']} crc32 {d['crc32']}")


if __name__ == "__main__":
    if len(sys.argv) != 5:
        sys.exit(f"usage: {sys.argv[0]} <selector.bin> <slot_a.uf2> <slot_b.uf2> <out.uf2>")
    package(*sys.argv[1:5])
