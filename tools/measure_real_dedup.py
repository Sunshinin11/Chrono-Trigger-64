#!/usr/bin/env python3
"""
Measure REAL deduplicated + compressed sizes of SUBMAP.DAT, MONSTER.DAT, and MAP_TIM.BIN
(converting MAP_TIM.BIN to CI4/CI8 RDP-ready textures) directly from the local disc image.
"""
import hashlib
import os
import struct
import zlib

BIN_PATH = r"ROM\Final Fantasy Chronicles - Chrono Trigger (USA) (Rev 1).bin"
SECTOR_RAW = 2352
USER_OFFSET = 24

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
    root_rec = pvd[156:156+34]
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
                if next_sec >= size: break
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
                if flags & 2: walk_dir(ext_lba, ext_size, fp)
                else: files[fp] = (ext_lba, ext_size)
            pos += rec_len
    walk_dir(root_lba, root_size)
    return files

def build_dedup_records(raw, rec_sect, nrec):
    rec_bytes = rec_sect * 2048
    seen = {}
    blob = bytearray()
    per_rec_z = 0
    for r in range(nrec):
        rec = raw[r*rec_bytes : (r+1)*rec_bytes].rstrip(b"\x00")
        h = hashlib.sha256(rec).digest()
        if h not in seen:
            seen[h] = len(blob)
            blob.extend(rec)
            per_rec_z += len(zlib.compress(rec, 9))
    solid_z = len(zlib.compress(bytes(blob), 9))
    return len(seen), len(blob), per_rec_z, solid_z

def main():
    with open(BIN_PATH, "rb") as f:
        files = parse_iso9660(f)

        for path, rec_sect, nrec in [("/DATA/SUBMAP.DAT", 22, 496), ("/DATA/MONSTER.DAT", 23, 496)]:
            lba, size = files[path]
            raw = read_sectors_2048(f, lba, (size + 2047) // 2048)[:size]
            uniq, dedup_len, per_rec_z, solid_z = build_dedup_records(raw, rec_sect, nrec)
            print(f"{path:18s}: uniq={uniq:3d}/{nrec} | dedup_raw={dedup_len:10,d} B ({dedup_len/1048576:5.2f} MiB) | per_rec_zlib9={per_rec_z:9,d} B ({per_rec_z/1048576:5.2f} MiB) | solid_zlib9={solid_z:9,d} B ({solid_z/1048576:5.2f} MiB)")

        # MAP_TIM.BIN real CI4/CI8 + CLUT per-TIM zlib9 vs solid zlib9
        lba_m, size_m = files["/IMAI/MAP_TIM.BIN"]
        raw_m = read_sectors_2048(f, lba_m, (size_m + 2047) // 2048)[:size_m]
        n_banks = struct.unpack_from("<I", raw_m, 0)[0]
        bank_offs = [struct.unpack_from("<I", raw_m, 4 + i*4)[0] for i in range(n_banks)]
        seen_tim = set()
        per_tim_z = 0
        solid_blob = bytearray()
        for bo in bank_offs:
            ns = struct.unpack_from("<I", raw_m, bo)[0]
            for si in range(ns):
                rel = struct.unpack_from("<I", raw_m, bo + 4 + si*4)[0]
                pos = bo + rel
                if pos + 20 > len(raw_m): continue
                magic, flags = struct.unpack_from("<II", raw_m, pos)
                if magic != 0x10 or flags != 0x09: continue
                clut_len = struct.unpack_from("<I", raw_m, pos + 8)[0]
                clut_data = raw_m[pos + 12 : pos + 8 + clut_len]
                px_off = pos + 8 + clut_len
                px_len = struct.unpack_from("<I", raw_m, px_off)[0]
                px_data = raw_m[px_off + 12 : px_off + px_len]
                h = hashlib.sha256(px_data).digest()
                if h not in seen_tim:
                    seen_tim.add(h)
                    # Convert to CI4 if <= 16 unique indices, else CI8 + CLUT
                    if len(set(px_data)) <= 16:
                        ci_px = bytes((px_data[i] & 0xF) | ((px_data[i+1] & 0xF) << 4) for i in range(0, len(px_data)-1, 2))
                    else:
                        ci_px = px_data
                    entry = clut_data + ci_px
                    per_tim_z += len(zlib.compress(entry, 9))
                    solid_blob.extend(entry)
        solid_tim_z = len(zlib.compress(bytes(solid_blob), 9))
        print(f"{'/IMAI/MAP_TIM.BIN':18s}: uniq={len(seen_tim):3d}/385 | dedup_raw={len(solid_blob):10,d} B ({len(solid_blob)/1048576:5.2f} MiB) | per_tim_zlib9={per_tim_z:9,d} B ({per_tim_z/1048576:5.2f} MiB) | solid_zlib9={solid_tim_z:9,d} B ({solid_tim_z/1048576:5.2f} MiB)")

if __name__ == "__main__":
    main()
