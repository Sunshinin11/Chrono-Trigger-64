#!/usr/bin/env python3
"""
Verify N64 .z64 ROM packaging (IPL3 + TOC0 + 256B-aligned ELF) AND DFS inventory
against the 60 MiB working ceiling (4 MiB untouchable reserve in 64 MiB cart).
Fails the build with exit code 1 if any check fails.
"""
import hashlib
import os
import struct
import sys

WORKING_CEILING_BYTES = 60 * 1024 * 1024  # 60 MiB
MAX_CART_BYTES = 64 * 1024 * 1024         # 64 MiB (4 MiB reserve)

EXPECTED_OVL_DSOS = []

EXPECTED_ROMFS_FILES = [
    "fmv/op.m1v",
    "fmv/op.wav64",
    "fmv/m1.m1v",
    "fmv/m2.m1v",
    "fmv/m3.m1v",
    "fmv/m4.m1v",
    "fmv/m5.m1v",
    "fmv/m6.m1v",
    "fmv/m7.m1v",
    "fmv/enosp1.m1v",
    "fmv/enosp2.m1v",
    "native/manifest.ctn",
    "native/ui_theme.ctn",
    "native/rogo.ctn",
    "native/portraits.ctn",
    "native/maps/map_001.ctn",
    "native/maps/map_002.ctn",
    "native/maps/map_003.ctn",
    "native/maps/map_004.ctn",
    "native/maps/map_005.ctn",
    "native/maps/map_496.ctn",
    "native/actors/plyrchr.ctn",
    "native/events/evt_323.ctn",
    "native/events/evt_324.ctn",
    "native/events/evt_025.ctn",
    "native/events/evt_026.ctn",
    "native/events/evt_027.ctn",
    "intro/dragon1.sprite",
    "intro/dragon2.sprite",
    "intro/dragon3.sprite",
    "intro/dragon4.sprite",
]


def verify_inventory(romfs_dir):
    if not os.path.isdir(romfs_dir):
        print(f"FAIL: romfs directory not found: {romfs_dir}")
        sys.exit(1)

    required = EXPECTED_ROMFS_FILES + EXPECTED_OVL_DSOS
    missing = []
    for rel in required:
        p = os.path.join(romfs_dir, rel)
        if not os.path.isfile(p) or os.path.getsize(p) == 0:
            missing.append(rel)
    if missing:
        print(f"FAIL: Missing or empty DFS inventory files: {missing}")
        sys.exit(1)

    def sz(rel):
        p = os.path.join(romfs_dir, rel)
        return os.path.getsize(p) if os.path.isfile(p) else 0

    def dir_sz(sub):
        d = os.path.join(romfs_dir, sub)
        if not os.path.isdir(d):
            return 0
        return sum(os.path.getsize(os.path.join(r, f)) for r, _, fs in os.walk(d) for f in fs)

    cat_maps = dir_sz("native/maps")
    cat_evts = dir_sz("native/events")
    cat_acts = dir_sz("native/actors")
    cat_ui   = sz("native/manifest.ctn") + sz("native/ui_theme.ctn") + sz("native/rogo.ctn")
    cat_fmv  = dir_sz("fmv")
    cat_intro = dir_sz("intro")
    dfs_total = dir_sz("")
    return {
        "files": len(required),
        "maps": cat_maps,
        "evts": cat_evts,
        "acts": cat_acts,
        "ui": cat_ui,
        "fmv": cat_fmv,
        "intro": cat_intro,
        "dfs_total": dfs_total,
    }


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else "ct64.z64"
    romfs_dir = sys.argv[2] if len(sys.argv) > 2 else "build/romfs"
    with open(path, "rb") as f:
        data = f.read()

    size = len(data)
    if size < 0x101000:
        print(f"FAIL: ROM too small ({size} bytes)")
        sys.exit(1)
    if size % 256 != 0:
        print(f"FAIL: ROM size {size} is not 256-byte aligned")
        sys.exit(1)
    if size > WORKING_CEILING_BYTES:
        print(f"FAIL: ROM size {size} exceeds 60 MiB working ceiling ({WORKING_CEILING_BYTES:,} B)")
        sys.exit(1)

    if data[0:4] != b"\x80\x37\x12\x40":
        print(f"FAIL: Bad N64 PI header magic: {data[0:4].hex(' ')}")
        sys.exit(1)

    toc_off = data.find(b"TOC0")
    if toc_off < 0:
        print("FAIL: TOC0 not found in ROM (n64tool --toc missing?)")
        sys.exit(1)

    toc_elf_off, toc_elf_sz = struct.unpack_from(">II", data, toc_off + 0x10)
    if toc_elf_off % 256 != 0:
        print(f"FAIL: TOC0 ELF offset 0x{toc_elf_off:X} is NOT 256-byte aligned!")
        sys.exit(1)

    if data[toc_elf_off : toc_elf_off + 4] != b"\x7fELF":
        print(f"FAIL: ELF magic (7F 45 4C 46) not found at TOC0 declared offset 0x{toc_elf_off:X}")
        sys.exit(1)

    inv = verify_inventory(romfs_dir)
    sha256 = hashlib.sha256(data).hexdigest()
    reserve = MAX_CART_BYTES - size

    print(f"[VERIFY_ROM] OK: {path}")
    print(f"  Size          : {size:,} bytes ({size / 1048576:.2f} MiB / 60.00 MiB ceiling, {reserve / 1048576:.2f} MiB free in 64 MiB)")
    print(f"  SHA-256       : {sha256}")
    print(f"  TOC0 offset   : 0x{toc_off:X}")
    print(f"  TOC0 ELF decl : 0x{toc_elf_off:X} (size {toc_elf_sz:,} B, 256B aligned: True, magic 7F454C46 verified)")
    print(f"  DFS Inventory : {inv['files']} core files verified (total romfs {inv['dfs_total'] / 1048576:.2f} MiB)")
    print(f"    - Native Maps (486)     : {inv['maps']:10,d} B ({inv['maps']/1048576:5.2f} MiB)")
    print(f"    - Native Events (503)   : {inv['evts']:10,d} B ({inv['evts']/1048576:5.2f} MiB)")
    print(f"    - Native Actors (174)   : {inv['acts']:10,d} B ({inv['acts']/1048576:5.2f} MiB)")
    print(f"    - Native UI/Manifest    : {inv['ui']:10,d} B ({inv['ui']/1048576:5.2f} MiB)")
    print(f"    - FMV (OP)              : {inv['fmv']:10,d} B ({inv['fmv']/1048576:5.2f} MiB)")
    print(f"    - Intro Logo            : {inv['intro']:10,d} B ({inv['intro']/1048576:5.2f} MiB)")


if __name__ == "__main__":
    main()
