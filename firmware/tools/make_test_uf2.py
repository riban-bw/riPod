#!/usr/bin/env python3
"""Test UF2 files for the firmware-update tests (sim/run_tests.sh).

  make_test_uf2.py <out_dir>

writes good.uf2 (riPod 9.9.9, with an RP2350-E10 "absolute" block first, a
gap in its addresses and its identity string split across two blocks),
base.uf2 (riPod 1.0.0, smaller), rp2040.uf2, not_ripod.uf2 and
truncated.uf2, and prints the CRC-32 of the flash contents good.uf2 and
base.uf2 should produce (gaps read as 0xFF)."""
import os, random, struct, sys, zlib

FLASH = 0x10000000
RP2350_ARM_S, RP2040, ABSOLUTE = 0xE48BFF59, 0xE48BFF56, 0xE48BFF57


def block(addr, data, no, total, family, flags=0x2000):
    head = struct.pack("<8I", 0x0A324655, 0x9E5D5157, flags, addr, 256, no, total, family)
    return head + data.ljust(476, b"\0") + struct.pack("<I", 0x0AB16F30)


def uf2(pages, family, e10=True):
    out = [block(0x10FFFF00, b"\xef" * 256, 0, 2, ABSOLUTE, 0xA000)] if e10 else []
    for i, (addr, data) in enumerate(pages):
        out.append(block(addr, data, i, len(pages), family))
    return b"".join(out)


def image(with_id, version=b"9.9.9", seed=1, size=48 * 1024):
    rnd = random.Random(seed)
    img = bytearray(rnd.getrandbits(8) for _ in range(size))
    if with_id:
        ident = b"riPod-fw-id:" + version + b"\0"
        at = 20 * 256 - 7                    # straddles blocks 19 and 20
        img[at:at + len(ident)] = ident
    img[-1] = 0x42                           # doesn't end in 0xFF
    pages = [(FLASH + o, bytes(img[o:o + 256])) for o in range(0, len(img), 256)]
    gap = range(16 * 1024, 20 * 1024 - 1024)  # a 3 KB hole, not touching the id
    pages = [p for p in pages if p[0] - FLASH not in gap]
    flash = bytearray(img)
    for o in gap:
        flash[o] = 0xFF
    return pages, bytes(flash)


out = sys.argv[1]
os.makedirs(out, exist_ok=True)
pages, flash = image(True)
open(f"{out}/good.uf2", "wb").write(uf2(pages, RP2350_ARM_S))
open(f"{out}/rp2040.uf2", "wb").write(uf2(pages, RP2040, e10=False))
open(f"{out}/not_ripod.uf2", "wb").write(uf2(image(False)[0], RP2350_ARM_S))
open(f"{out}/truncated.uf2", "wb").write(uf2(pages, RP2350_ARM_S)[:-100])
bpages, bflash = image(True, b"1.0.0", 2, 36 * 1024)
open(f"{out}/base.uf2", "wb").write(uf2(bpages, RP2350_ARM_S))
print(f"{zlib.crc32(flash):08x} {zlib.crc32(bflash):08x}")
