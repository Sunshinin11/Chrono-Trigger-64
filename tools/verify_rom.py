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

EXPECTED_OVL_DSOS = [
    "ovl/kok.dso",
    "ovl/kaz.dso",
    "ovl/btl.dso",
    "ovl/menu.dso",
    "ovl/movie.dso",
    "ovl/mc_read.dso",
]

EXPECTED_ROMFS_FILES = [
    "disc/slus_013.63",
    "disc/rom.bin",
    "disc/vrambin.bin",
    "disc/bin/init00.bin",
    "disc/bin/rogo.tim",
    "disc/game1/kok.bin",
    "disc/game1/plyrchr.bin",
    "disc/game2/minigame.bin",
    "disc/game2/movie.bin",
    "disc/imai/read0.tim",
    "disc/snd/chrono.vb",
    "disc/snd/crobgm.bin",
    "disc/snd/ctse.sh",
    "disc/data/submap.pak",
    "disc/data/monster.pak",
    "kok.bin",
    "submap0.bin",
    "crobgm_s0.bin",
    "op_60s.m1v",
    "op_60s.wav64",
    "audio_proof.wav64",
    "s_016.wav64",
    "s_037.wav64",
    "s_052.wav64",
    "native/manifest.ctn",
    "native/ui_theme.ctn",
    "native/maps/map_001.ctn",
    "native/maps/map_002.ctn",
    "native/maps/map_003.ctn",
    "native/maps/map_004.ctn",
    "native/maps/map_005.ctn",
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
        return os.path.getsize(os.path.join(romfs_dir, rel))

    cat_ovl = sum(sz(r) for r in EXPECTED_OVL_DSOS)
    cat_boot = sum(sz(r) for r in (
        "disc/slus_013.63", "disc/rom.bin", "disc/vrambin.bin",
        "disc/bin/init00.bin", "disc/bin/rogo.tim",
        "disc/game1/kok.bin", "disc/game1/plyrchr.bin",
        "disc/game2/minigame.bin", "disc/game2/movie.bin",
        "disc/imai/read0.tim",
    ))
    cat_data = sz("disc/data/submap.pak") + sz("disc/data/monster.pak")
    cat_snd = sum(sz(r) for r in (
        "disc/snd/chrono.vb", "disc/snd/crobgm.bin", "disc/snd/ctse.sh",
        "crobgm_s0.bin", "audio_proof.wav64", "s_016.wav64", "s_037.wav64", "s_052.wav64",
    ))
    cat_fmv = sz("op_60s.m1v") + sz("op_60s.wav64")
    cat_proofs = sz("kok.bin") + sz("submap0.bin")
    dfs_total = cat_ovl + cat_boot + cat_data + cat_snd + cat_fmv + cat_proofs
    return {
        "files": len(required),
        "ovl": cat_ovl,
        "boot": cat_boot,
        "data": cat_data,
        "snd": cat_snd,
        "fmv": cat_fmv,
        "proofs": cat_proofs,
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
    print(f"  DFS Inventory : {inv['files']} required files verified ({inv['dfs_total'] / 1048576:.2f} MiB)")
    print(f"    - Overlays (DSO)        : {inv['ovl']:10,d} B ({inv['ovl']/1048576:5.2f} MiB)")
    print(f"    - Boot/Core/ROM.BIN     : {inv['boot']:10,d} B ({inv['boot']/1048576:5.2f} MiB)")
    print(f"    - SUBMAP+MONSTER (CTPK) : {inv['data']:10,d} B ({inv['data']/1048576:5.2f} MiB)")
    print(f"    - Sound & Proofs        : {inv['snd']:10,d} B ({inv['snd']/1048576:5.2f} MiB)")
    print(f"    - FMV Proof (OP 60s)    : {inv['fmv']:10,d} B ({inv['fmv']/1048576:5.2f} MiB)")
    print(f"    - Phase 1 Proof Copies  : {inv['proofs']:10,d} B ({inv['proofs']/1048576:5.2f} MiB)")


if __name__ == "__main__":
    main()
