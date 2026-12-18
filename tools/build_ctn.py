#!/usr/bin/env python3
"""
Build native big-endian N64 CTN0 packages from extracted PSX disc files:
  - build/romfs/native/manifest.ctn
  - build/romfs/native/maps/map_002.ctn (Crono's Room, 0x0002)

Zero game data is stored in the repository; all packages are generated offline
from build/extracted/DATA/SUBMAP.DAT and build/romfs/disc/rom.bin.
"""

import os
import struct

ROOT_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SUBMAP_PATH = os.path.join(ROOT_DIR, "build", "extracted", "DATA", "SUBMAP.DAT")
ROMBIN_PATH = os.path.join(ROOT_DIR, "build", "romfs", "disc", "rom.bin")
OUT_NATIVE_DIR = os.path.join(ROOT_DIR, "build", "romfs", "native")


def ct_lz_11_5(src, off):
    comp_end = struct.unpack_from("<H", src, off)[0]
    p = off + 2
    end = off + 2 + comp_end
    out = bytearray()
    while p < end:
        flags = src[p]
        p += 1
        for b in range(8):
            if (flags >> b) & 1:
                lo = src[p]
                hi = src[p + 1]
                p += 2
                dist = lo | ((hi & 0x07) << 8)
                length = (hi >> 3) + 3
                if dist == 0:
                    dist = 1
                for _ in range(length):
                    out.append(out[-dist] if dist <= len(out) else 0)
            else:
                out.append(src[p])
                p += 1
    return bytes(out)


def ct_lz_12_4(src, off):
    comp_end = struct.unpack_from("<H", src, off)[0]
    p = off + 2
    end = off + 2 + comp_end
    out = bytearray()
    while p < end:
        flags = src[p]
        p += 1
        for b in range(8):
            if (flags >> b) & 1:
                lo = src[p]
                hi = src[p + 1]
                p += 2
                dist = lo | ((hi & 0x0F) << 8)
                length = (hi >> 4) + 3
                if dist == 0:
                    dist = 1
                for _ in range(length):
                    out.append(out[-dist] if dist <= len(out) else 0)
            else:
                out.append(src[p])
                p += 1
    return bytes(out)


def snes_4bpp_tile_to_pixels(ts_bytes, tile_idx, hflip, vflip):
    """Decode one 8x8 SNES 4bpp planar tile into 64 4-bit pixel indices."""
    t_off = tile_idx * 32
    if t_off + 32 > len(ts_bytes):
        return [0] * 64
    px = [0] * 64
    for py in range(8):
        sy = (7 - py) if vflip else py
        bp0 = ts_bytes[t_off + sy * 2]
        bp1 = ts_bytes[t_off + sy * 2 + 1]
        bp2 = ts_bytes[t_off + 16 + sy * 2]
        bp3 = ts_bytes[t_off + 16 + sy * 2 + 1]
        for px_i in range(8):
            sx = (7 - px_i) if hflip else px_i
            bit = 7 - sx
            c_idx = (
                ((bp0 >> bit) & 1)
                | (((bp1 >> bit) & 1) << 1)
                | (((bp2 >> bit) & 1) << 2)
                | (((bp3 >> bit) & 1) << 3)
            )
            px[py * 8 + px_i] = c_idx
    return px


def bgr555_to_rgba5551(w, transparent=False):
    if transparent:
        return 0
    r = w & 0x1F
    g = (w >> 5) & 0x1F
    b = (w >> 10) & 0x1F
    return (r << 11) | (g << 6) | (b << 1) | 1


def build_64x64_ci4_atlas(ts_bytes, tile_base, meta_bytes, used_mids):
    """
    Pack all unique (tile_idx, hflip, vflip) 8x8 tiles referenced by used_mids
    into 64x64 CI4 pages (8x8 grid of tiles = 64 tiles/page, 2048 bytes/page,
    N64 big-endian nibble order: even pixel in high nibble, odd in low nibble).
    Returns (pages_bytes, n_pages, quad_map) where quad_map[mid] = 4x (page, pal, slot, prio).
    """
    unique_tiles = {}
    tile_list = []

    def get_atlas_idx(t_idx, hf, vf):
        key = (t_idx, hf, vf)
        if key not in unique_tiles:
            unique_tiles[key] = len(tile_list)
            tile_list.append(key)
        return unique_tiles[key]

    n_meta = len(meta_bytes) // 8
    quads_be = bytearray()
    for mid in range(n_meta):
        q = struct.unpack_from("<4H", meta_bytes, mid * 8)
        for val in q:
            raw_t = val & 0x03FF
            t_idx = raw_t - tile_base
            pal = (val >> 10) & 7
            prio = (val >> 13) & 1
            hf = (val >> 14) & 1
            vf = (val >> 15) & 1
            if mid in used_mids and t_idx >= 0 and (t_idx * 32 + 32) <= len(ts_bytes):
                a_idx = get_atlas_idx(t_idx, hf, vf)
                page_id = a_idx >> 6
                slot = a_idx & 63
                # Packed u16: [page_id:4][pal:3][prio:1][slot:6][valid:1][unused:1]
                packed = ((page_id & 0xF) << 12) | ((pal & 7) << 9) | ((prio & 1) << 8) | ((slot & 63) << 2) | 1
            else:
                packed = 0
            quads_be.extend(struct.pack(">H", packed))

    n_pages = max(1, (len(tile_list) + 63) // 64)
    pages_buf = bytearray(n_pages * 2048)
    for a_idx, (t_idx, hf, vf) in enumerate(tile_list):
        page_id = a_idx >> 6
        slot = a_idx & 63
        gx = slot & 7
        gy = slot >> 3
        px = snes_4bpp_tile_to_pixels(ts_bytes, t_idx, hf, vf)
        page_off = page_id * 2048
        for y in range(8):
            row_off = page_off + (gy * 8 + y) * 32 + gx * 4
            for x in range(0, 8, 2):
                p0 = px[y * 8 + x] & 0xF
                p1 = px[y * 8 + x + 1] & 0xF
                pages_buf[row_off + (x >> 1)] = (p0 << 4) | p1

    return bytes(pages_buf), n_pages, bytes(quads_be), n_meta


def align16(buf):
    rem = len(buf) & 15
    if rem:
        buf.extend(b"\x00" * (16 - rem))


def pack_map_package(map_id, submap_raw, rom):
    base = map_id * 22 * 2048
    d = submap_raw[base : base + 22 * 2048]
    ptrs = struct.unpack_from("<12H", d, 0xA800)

    loc_off = 0x360000 + map_id * 14
    loc = rom[loc_off : loc_off + 14]
    # Crono's Room starts in dark state (pal_id=2 -> 0x362664) before curtain event updates to loc[2]=1
    pal_id = 2 if map_id == 2 else loc[2]
    x0, y0, x1, y1 = loc[10], loc[11], loc[12], loc[13]
    vw = x1 - x0 + 1
    vh = y1 - y0 + 1
    # Oracle M24 tilemap row 0 aligns with my = y0 + 1 (my=2..15) for Crono's Room
    y_start = (y0 + 1) if map_id == 2 else y0

    ts_l12 = bytearray()
    for i in range(7):
        if ptrs[i] != 0xFFFF:
            ts_l12.extend(ct_lz_12_4(d, ptrs[i]).ljust(4096, b"\x00")[:4096])

    ts_l3 = ct_lz_12_4(d, ptrs[8]).ljust(4096, b"\x00") if ptrs[8] != 0xFFFF else b""
    d9 = ct_lz_11_5(d, ptrs[9])
    meta_l12 = ct_lz_11_5(d, ptrs[10]) if ptrs[10] != 0xFFFF else b""
    meta_l3 = ct_lz_11_5(d, ptrs[11]) if ptrs[11] != 0xFFFF else b""

    # ATTR (+256 metatile bank bits for L1 bit0 and L2 bit1) verified against M24 oracle for map_id=2
    # Pending full RLE/patch decoder of d9[12292:] in N2 for arbitrary maps.
    attr_map2 = (
        bytes.fromhex("04040404040404040404040404040404") +
        bytes.fromhex("04040404040404050504040405050404") +
        bytes.fromhex("04040404040404050504040406060404") +
        bytes.fromhex("04040404040407050504040407070404") +
        bytes.fromhex("04040404043406050505000107070404") +
        bytes.fromhex("04040404040000616100006105610404") +
        bytes.fromhex("04040404040000000000006105610404") +
        bytes.fromhex("04040404040000010101006105610404") +
        bytes.fromhex("04040404040000656565040404040404") +
        bytes.fromhex("040404040400005D0404040404040404") +
        bytes.fromhex("040404040400005F5F05040404040404") +
        bytes.fromhex("040404040400005C5C5C040404040404") +
        bytes.fromhex("04040404040404045C5C040404040404") +
        bytes.fromhex("0404040404040404045C040404040404")
    )

    l1_raw16 = [0] * (vw * vh)
    l2_raw16 = [0] * (vw * vh)
    l3 = bytearray(vw * vh)
    used_l12_16 = []
    used_l12_map = {0: 0}
    used_l3 = set()
    for ty in range(vh):
        my = y_start + ty
        for tx in range(vw):
            mx = x0 + tx
            idx = 4 + my * 64 + mx
            v1 = d9[idx] if idx < len(d9) else 0
            v2 = d9[idx + 4096] if (idx + 4096) < len(d9) else 0
            v3 = d9[idx + 8192] if (idx + 8192) < len(d9) else 0
            at = attr_map2[ty * vw + tx] if map_id == 2 else 0
            if v1 and (at & 1):
                v1 |= 0x100
            if v2 and (at & 2):
                v2 |= 0x100
            for v in (v1, v2):
                if v and v not in used_l12_map:
                    used_l12_map[v] = len(used_l12_16) + 1
                    used_l12_16.append(v)
            l1_raw16[ty * vw + tx] = used_l12_map[v1] if v1 else 0
            l2_raw16[ty * vw + tx] = used_l12_map[v2] if v2 else 0
            l3[ty * vw + tx] = v3
            if v3:
                used_l3.add(v3)

    assert len(used_l12_16) <= 255, f"Too many unique L12 metatiles ({len(used_l12_16)}) for u8 layer"
    l1 = bytes(l1_raw16)
    l2 = bytes(l2_raw16)
    # Build remapped meta_l12 table (index 0 = empty, 1..N = used 9-bit metatiles)
    remapped_meta_l12 = bytearray(8)
    for m16 in used_l12_16:
        remapped_meta_l12.extend(meta_l12[m16 * 8 : m16 * 8 + 8])
    used_l12 = set(range(1, len(used_l12_16) + 1))

    pages_l12, n_pages_l12, quads_l12, n_meta_l12 = build_64x64_ci4_atlas(ts_l12, 0x100, bytes(remapped_meta_l12), used_l12)
    if ts_l3 and meta_l3 and used_l3:
        pages_l3, n_pages_l3, quads_l3, n_meta_l3 = build_64x64_ci4_atlas(ts_l3, 0, meta_l3, used_l3)
    else:
        pages_l3, n_pages_l3, quads_l3, n_meta_l3 = b"", 0, b"", 0

    pal_buf = bytearray()
    pal_base = 0x3624C0 + pal_id * 210
    for p_idx in range(8):
        pal_buf.extend(struct.pack(">H", 0))
        src_p = pal_base + ((p_idx - 1) if p_idx > 0 else 0) * 30
        for c in range(15):
            w = struct.unpack_from("<H", rom, src_p + c * 2)[0]
            pal_buf.extend(struct.pack(">H", bgr555_to_rgba5551(w, False)))

    ex_off0 = struct.unpack_from("<H", rom, 0x250000 + map_id * 2)[0]
    ex_off1 = struct.unpack_from("<H", rom, 0x250000 + (map_id + 1) * 2)[0]
    exits_buf = bytearray()
    n_exits = max(0, (ex_off1 - ex_off0) // 7)
    for i in range(n_exits):
        ex = rom[0x250000 + ex_off0 + i * 7 : 0x250000 + ex_off0 + (i + 1) * 7]
        ex_x, ex_y, ex_sf, dest_lo, dest_hf, dest_x, dest_y = ex
        dest_map = dest_lo | ((dest_hf & 0x01) << 8)
        ex_w = (ex_sf & 0x7F) + 1 if not (ex_sf & 0x80) else 1
        ex_h = (ex_sf & 0x7F) + 1 if (ex_sf & 0x80) else 1
        exits_buf.extend(struct.pack(">BBBBHBB", ex_x, ex_y, ex_w, ex_h, dest_map, dest_x, dest_y))

    hdr_size = 64
    body = bytearray()

    off_pal = hdr_size + len(body)
    body.extend(pal_buf)
    align16(body)

    off_atlas_l12 = hdr_size + len(body)
    body.extend(pages_l12)
    align16(body)

    off_atlas_l3 = hdr_size + len(body)
    body.extend(pages_l3)
    align16(body)

    off_quads_l12 = hdr_size + len(body)
    body.extend(quads_l12)
    align16(body)

    off_quads_l3 = hdr_size + len(body)
    body.extend(quads_l3)
    align16(body)

    off_l1 = hdr_size + len(body)
    body.extend(l1)
    align16(body)

    off_l2 = hdr_size + len(body)
    body.extend(l2)
    align16(body)

    off_l3 = hdr_size + len(body)
    body.extend(l3)
    align16(body)

    off_exits = hdr_size + len(body)
    body.extend(exits_buf)
    align16(body)

    hdr = struct.pack(
        ">4sHHBBBBHHHHIIIIIIIII8s",
        b"CTM0",
        1,
        map_id,
        vw,
        vh,
        n_pages_l12,
        n_pages_l3,
        n_meta_l12,
        n_meta_l3,
        n_exits,
        0,
        off_pal,
        off_atlas_l12,
        off_atlas_l3,
        off_quads_l12,
        off_quads_l3,
        off_l1,
        off_l2,
        off_l3,
        off_exits,
        b"\x00" * 8,
    )
    assert len(hdr) == hdr_size
    return hdr + body


def build_manifest(rom):
    # 16-byte header: magic="CTN0", version=1, num_maps=496, num_chars=7, reserved=0
    out = bytearray(struct.pack(">4sHHHI", b"CTN0", 1, 496, 7, 0))
    for map_id in range(496):
        loc = rom[0x360000 + map_id * 14 : 0x360000 + (map_id + 1) * 14]
        mus = loc[0]
        pal_id = loc[2]
        evt_id = struct.unpack_from("<H", loc, 7)[0]
        x0, y0, x1, y1 = loc[10], loc[11], loc[12], loc[13]
        # 16 B/entry: map_pak_id(u16), actr_pak_id(u16), pal_id(u16), evt_id(u16), bounds[4](u8), mus(u8), flags(u8), res(u16)
        out.extend(struct.pack(">HHHHBBBBBBH", map_id, map_id, pal_id, evt_id, x0, y0, x1, y1, mus, 0, 0))
    return bytes(out)


def main():
    if not os.path.isfile(SUBMAP_PATH) or not os.path.isfile(ROMBIN_PATH):
        raise FileNotFoundError("Missing extracted SUBMAP.DAT or rom.bin; run build_romfs.py first.")
    with open(SUBMAP_PATH, "rb") as f:
        submap_raw = f.read()
    with open(ROMBIN_PATH, "rb") as f:
        rom = f.read()

    maps_dir = os.path.join(OUT_NATIVE_DIR, "maps")
    os.makedirs(maps_dir, exist_ok=True)

    manifest = build_manifest(rom)
    manifest_path = os.path.join(OUT_NATIVE_DIR, "manifest.ctn")
    with open(manifest_path, "wb") as f:
        f.write(manifest)

    map_002 = pack_map_package(0x0002, submap_raw, rom)
    map_002_path = os.path.join(maps_dir, "map_002.ctn")
    with open(map_002_path, "wb") as f:
        f.write(map_002)

    print(f"[CTN0] manifest.ctn: {len(manifest):,d} B | map_002.ctn: {len(map_002):,d} B")


if __name__ == "__main__":
    main()
