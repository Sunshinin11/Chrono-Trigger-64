#!/usr/bin/env python3
"""
Local disc extractor for Chrono Trigger PSX (Final Fantasy Chronicles, SLUS-01363 USA Rev 1).
Reads the user's local .bin/.cue disc image and extracts/deduplicates assets into build/extracted/.
No copyrighted game data is ever stored in the repository.
"""

import argparse
import hashlib
import os
import struct
import zlib

SECTOR_RAW = 2352
USER_OFFSET = 24

EXPECTED_TRACK01_SIZE = 547484448

def read_sector_2048(f, lba):
    f.seek(lba * SECTOR_RAW + USER_OFFSET)
    return f.read(2048)

def read_sectors_2048(f, lba, count):
    out = bytearray()
    for i in range(count):
        out.extend(read_sector_2048(f, lba + i))
    return bytes(out)

def parse_iso9660(f):
    pvd = read_sector_2048(f, 16)
    if pvd[1:6] != b"CD001":
        raise ValueError(f"Invalid ISO9660 PVD magic: {pvd[1:6]!r}")
    root_rec = pvd[156:156 + 34]
    root_lba = struct.unpack_from("<I", root_rec, 2)[0]
    root_size = struct.unpack_from("<I", root_rec, 10)[0]
    files = {}

    def walk_dir(lba, size, prefix=""):
        nsect = (size + 2047) // 2048
        data = read_sectors_2048(f, lba, nsect)
        pos = 0
        while pos < size:
            rec_len = data[pos]
            if rec_len == 0:
                next_sec = ((pos // 2048) + 1) * 2048
                if next_sec >= size:
                    break
                pos = next_sec
                continue
            ext_lba = struct.unpack_from("<I", data, pos + 2)[0]
            ext_size = struct.unpack_from("<I", data, pos + 10)[0]
            flags = data[pos + 25]
            name_len = data[pos + 32]
            name = data[pos + 33 : pos + 33 + name_len].decode("ascii", errors="replace")
            if name not in ("\x00", "\x01"):
                clean = name.split(";")[0]
                fp = f"{prefix}/{clean}" if prefix else f"/{clean}"
                if flags & 2:
                    walk_dir(ext_lba, ext_size, fp)
                else:
                    files[fp] = (ext_lba, ext_size)
            pos += rec_len

    walk_dir(root_lba, root_size)
    return files

def extract_file(f, files, iso_path, out_path):
    lba, size = files[iso_path]
    nsect = (size + 2047) // 2048
    data = read_sectors_2048(f, lba, nsect)[:size]
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "wb") as out:
        out.write(data)
    return len(data)

def extract_raw_str(f, files, iso_path, out_path, max_sectors=None):
    lba, size = files[iso_path]
    nsect = (size + 2047) // 2048
    if max_sectors is not None:
        nsect = min(nsect, max_sectors)
    f.seek(lba * SECTOR_RAW)
    raw = f.read(nsect * SECTOR_RAW)
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "wb") as out:
        out.write(raw)
    return len(raw)

def main():
    ap = argparse.ArgumentParser(description="Extract Chrono Trigger PSX (SLUS-01363) assets locally.")
    ap.add_argument("--bin", default=r"ROM\Final Fantasy Chronicles - Chrono Trigger (USA) (Rev 1).bin",
                    help="Path to Track 01 .bin disc image")
    ap.add_argument("--out", default=r"build\extracted", help="Output directory for extracted assets")
    args = ap.parse_args()

    if not os.path.isfile(args.bin):
        raise FileNotFoundError(f"Disc image not found: {args.bin}")

    bin_size = os.path.getsize(args.bin)
    if bin_size != EXPECTED_TRACK01_SIZE:
        print(f"WARNING: Expected Track 01 size {EXPECTED_TRACK01_SIZE}, got {bin_size}")

    os.makedirs(args.out, exist_ok=True)
    with open(args.bin, "rb") as f:
        files = parse_iso9660(f)
        print(f"Parsed ISO9660: {len(files)} files")

        # Extract all non-STR files (BIN, GAME1, GAME2, SND, IMAI, DATA, ROM.BIN, VRAMBIN.BIN)
        # so cd_load never encounters missing files.
        skip_ext = (".STR",)
        for p in sorted(files):
            if any(p.upper().endswith(ext) for ext in skip_ext):
                continue
            rel = p.lstrip("/")
            sz = extract_file(f, files, p, os.path.join(args.out, rel))
            if not p.startswith("/IMAI/") or p.endswith("FONT8.TIM") or p.endswith("8X8E.TIM"):
                print(f"  Extracted {p:24s} -> {sz:10,d} B")
        print(f"  Extracted all {len([p for p in files if not p.upper().endswith('.STR')])} non-STR files.")

        # Extract all 10 unique /MOVIE/*.STR files in full (no 60s cut)
        unique_movies = (
            "/MOVIE/OP.STR",
            "/MOVIE/M1.STR", "/MOVIE/M2.STR", "/MOVIE/M3.STR", "/MOVIE/M4.STR",
            "/MOVIE/M5.STR", "/MOVIE/M6.STR", "/MOVIE/M7.STR",
            "/MOVIE/ENOSP1.STR", "/MOVIE/ENOSP2.STR",
        )
        for mp in unique_movies:
            if mp in files:
                out_p = os.path.join(args.out, "MOVIE", os.path.basename(mp))
                msz = extract_raw_str(f, files, mp, out_p, max_sectors=None)
                print(f"  Extracted {mp:24s} -> {msz:10,d} B")

        # Extract SUBMAP[0] (22 sectors) for Phase 1/Spike KOK field proof
        lba_sm, _ = files["/DATA/SUBMAP.DAT"]
        sm0 = read_sectors_2048(f, lba_sm, 22).rstrip(b"\x00")
        sm0_out = os.path.join(args.out, "DATA", "submap0.bin")
        os.makedirs(os.path.dirname(sm0_out), exist_ok=True)
        with open(sm0_out, "wb") as out:
            out.write(sm0)
        print(f"  Extracted /DATA/SUBMAP[0]    -> {len(sm0):8,d} B")

if __name__ == "__main__":
    main()
