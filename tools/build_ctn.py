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
PLYRCHR_PATH = os.path.join(ROOT_DIR, "build", "extracted", "GAME1", "PLYRCHR.BIN")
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


def snes_2bpp_tile_to_pixels(ts_bytes, tile_idx, hflip, vflip):
    """Decode one 8x8 SNES 2bpp planar tile (16 bytes) into 64 2-bit pixel indices."""
    t_off = tile_idx * 16
    if t_off + 16 > len(ts_bytes):
        return [0] * 64
    px = [0] * 64
    for py in range(8):
        sy = (7 - py) if vflip else py
        bp0 = ts_bytes[t_off + sy * 2]
        bp1 = ts_bytes[t_off + sy * 2 + 1]
        for px_i in range(8):
            sx = (7 - px_i) if hflip else px_i
            bit = 7 - sx
            px[py * 8 + px_i] = ((bp0 >> bit) & 1) | (((bp1 >> bit) & 1) << 1)
    return px


def apply_chip_anims_frame0(ts_l12, anim_chips, rom, ts_id):
    """Patch frame 0 of tileset chip animations from ROM.BIN (0x3DF290) into ts_l12."""
    if not anim_chips or ts_id >= 64:
        return
    off = struct.unpack_from("<H", rom, 0x3DF290 + ts_id * 2)[0]
    next_off = struct.unpack_from("<H", rom, 0x3DF290 + (ts_id + 1) * 2)[0]
    p = 0x3DF310 + off
    end = min(0x3DF310 + next_off, 0x3DF9CC)
    while p < end:
        fc = rom[p]
        p += 1
        if fc == 0 or fc == 0x80 or p + 2 > end:
            break
        dest_raw = struct.unpack_from("<H", rom, p)[0]
        p += 2
        dest_chip = (dest_raw - 0x2000) // 16
        p += fc
        if p + fc * 2 > end:
            break
        src_raw = struct.unpack_from("<H", rom, p)[0]
        src_chip = (src_raw - 0x6000) // 32
        p += fc * 2
        if 0 <= dest_chip and (dest_chip + 4) * 32 <= len(ts_l12) and 0 <= src_chip and (src_chip + 4) * 32 <= len(anim_chips):
            ts_l12[dest_chip * 32 : (dest_chip + 4) * 32] = anim_chips[src_chip * 32 : (src_chip + 4) * 32]


def bgr555_to_rgba5551(w, transparent=False):
    if transparent:
        return 0
    r = w & 0x1F
    g = (w >> 5) & 0x1F
    b = (w >> 10) & 0x1F
    return (r << 11) | (g << 6) | (b << 1) | 1


def build_64x64_ci4_atlas(ts_bytes, tile_base, meta_bytes, used_mids, is_2bpp=False):
    """
    Pack all unique (tile_idx, hflip, vflip) 8x8 tiles referenced by used_mids
    into 64x64 CI4 pages (8x8 grid of tiles = 64 tiles/page, 2048 bytes/page,
    N64 big-endian nibble order: even pixel in high nibble, odd in low nibble).
    """
    unique_tiles = {}
    tile_list = []
    stride = 16 if is_2bpp else 32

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
            if mid in used_mids and raw_t != 0 and t_idx >= 0 and (t_idx * stride + stride) <= len(ts_bytes):
                a_idx = get_atlas_idx(t_idx, hf, vf)
                page_id = a_idx >> 6
                slot = a_idx & 63
                # Packed u16: [page_id:5][pal:3][prio:1][slot:6][valid:1]
                n64_pal = (pal >> 2) if is_2bpp else pal
                packed = ((page_id & 0x1F) << 11) | ((n64_pal & 7) << 8) | ((prio & 1) << 7) | ((slot & 63) << 1) | 1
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
        px = snes_2bpp_tile_to_pixels(ts_bytes, t_idx, hf, vf) if is_2bpp else snes_4bpp_tile_to_pixels(ts_bytes, t_idx, hf, vf)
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


def decode_d9_layers(d9):
    """
    Decode d9 chunk per CTViewer SceneMapHeader + read_scene_map_tile_props:
      - 6-byte header:
          d9[0]: w1/h1 in low nibble, w2/h2 in high nibble
          d9[1]: w3/h3 in low nibble, bit 7 (0x80) = has_l3
      - L1[w1*h1], L2[w2*h2], optional L3[w3*h3] starting at offset 6
      - RLE 3-byte props stream starting after last layer:
          (b0, b1, b2) [+ count byte if b0 & 0x80; count==0 -> 256]
          b0 & 0x01: L1 +256, b0 & 0x02: L2 +256, (b0 >> 2) & 0x1F: collision shape
          b2 & 0x80: solid/NPC flag, b2 & 0x03: Z-plane
    """
    b0, b1 = d9[0], d9[1]
    w1 = (((b0 >> 0) & 3) + 1) * 16
    h1 = (((b0 >> 2) & 3) + 1) * 16
    w2 = (((b0 >> 4) & 3) + 1) * 16
    h2 = (((b0 >> 6) & 3) + 1) * 16
    w3 = (((b1 >> 0) & 3) + 1) * 16
    h3 = (((b1 >> 2) & 3) + 1) * 16
    has_l3 = (b1 & 0x80) != 0

    off = 6
    raw_l1 = d9[off : off + w1 * h1]
    off += w1 * h1
    raw_l2 = d9[off : off + w2 * h2]
    off += w2 * h2
    raw_l3 = d9[off : off + w3 * h3] if has_l3 else b""
    if has_l3:
        off += w3 * h3

    sw = max(w1, w2)
    sh = max(h1, h2)
    plane_sz = sw * sh
    p = off
    attrs = bytearray()
    cols = bytearray()
    while p + 3 <= len(d9) and len(attrs) < plane_sz:
        pb0, pb1, pb2 = d9[p], d9[p + 1], d9[p + 2]
        p += 3
        if pb0 & 0x80:
            if p < len(d9):
                cnt = d9[p] or 256
                p += 1
            else:
                cnt = 1
        else:
            cnt = 1
        at = pb0 & 0x7F
        # bit 7 (0x80): solid collision, bit 6 (0x40): bot_above_all (pb2&0x40), bit 5 (0x20): top_above_all (pb1&0x40)
        col_val = (pb2 & 0xDF) | (0x80 if ((pb0 >> 2) & 0x1F) != 0 else 0) | (0x20 if (pb1 & 0x40) else 0)
        attrs.extend([at] * cnt)
        cols.extend([col_val] * cnt)
    while len(attrs) < plane_sz:
        attrs.append(0x04)
        cols.append(0x81)
    return (w1, h1, raw_l1), (w2, h2, raw_l2), (w3, h3, raw_l3), sw, sh, attrs[:plane_sz], cols[:plane_sz]


def pack_map_package(map_id, submap_raw, rom):
    base = map_id * 22 * 2048
    d = submap_raw[base : base + 22 * 2048]
    ptrs = struct.unpack_from("<12H", d, 0xA800)

    loc_off = 0x360000 + map_id * 14
    loc = rom[loc_off : loc_off + 14]
    ts_id = loc[1]
    pal_id = loc[3]
    sx0, sy0, sx1, sy1 = loc[10], loc[11], loc[12], loc[13]

    # Slots 0..5 at fixed 4096B offsets; slot 6 = animated chips patched at frame 0
    ts_l12 = bytearray(6 * 4096)
    for i in range(6):
        if ptrs[i] != 0xFFFF:
            chunk = ct_lz_12_4(d, ptrs[i])
            n = min(len(chunk), 4096)
            ts_l12[i * 4096 : i * 4096 + n] = chunk[:n]
    anim_chips = ct_lz_12_4(d, ptrs[6]) if ptrs[6] != 0xFFFF else b""
    apply_chip_anims_frame0(ts_l12, anim_chips, rom, ts_id)

    ts_l3 = ct_lz_12_4(d, ptrs[8]) if ptrs[8] != 0xFFFF else b""
    d9 = ct_lz_11_5(d, ptrs[9])
    meta_l12 = ct_lz_11_5(d, ptrs[10]) if ptrs[10] != 0xFFFF else b""
    meta_l3 = ct_lz_11_5(d, ptrs[11]) if ptrs[11] != 0xFFFF else b""

    (w1, h1, raw_l1), (w2, h2, raw_l2), (w3, h3, raw_l3), sw, sh, raw_attr, raw_col = decode_d9_layers(d9)

    # Crop to scroll_mask only if scroll_mask fits cleanly inside map bounds without wrap;
    # otherwise store full sw x sh map so wrapping/scrolling works identically to CTViewer.
    if sx0 != 0x80 and sx1 >= sx0 and sy1 >= sy0 and sx1 < sw and sy1 < sh and w1 == sw and w2 == sw and h1 == sh and h2 == sh:
        x_start, y_start = sx0, sy0
        vw, vh = sx1 - sx0 + 1, sy1 - sy0 + 1
    else:
        x_start, y_start = 0, 0
        vw, vh = sw, sh

    l1_raw16 = [0] * (vw * vh)
    l2_raw16 = [0] * (vw * vh)
    l3 = bytearray(vw * vh)
    col_buf = bytearray(vw * vh)
    used_l12_16 = []
    used_l12_map = {0: 0}
    used_l3 = set()
    n_m12_max = len(meta_l12) // 8
    for ty in range(vh):
        my = y_start + ty
        for tx in range(vw):
            mx = x_start + tx
            p_idx = (my % sh) * sw + (mx % sw)
            at = raw_attr[p_idx]
            cb = raw_col[p_idx]
            v1 = raw_l1[(my % h1) * w1 + (mx % w1)]
            v2 = raw_l2[(my % h2) * w2 + (mx % w2)]
            v3 = raw_l3[(my % h3) * w3 + (mx % w3)] if raw_l3 else 0
            if at & 1:
                v1 |= 0x100
            if at & 2:
                v2 |= 0x100
            if v1 >= n_m12_max:
                v1 = 0
            if v2 >= n_m12_max:
                v2 = 0
            for v in (v1, v2):
                if v and v not in used_l12_map:
                    used_l12_map[v] = len(used_l12_16) + 1
                    used_l12_16.append(v)
            l1_raw16[ty * vw + tx] = used_l12_map[v1] if v1 else 0
            l2_raw16[ty * vw + tx] = used_l12_map[v2] if v2 else 0
            l3[ty * vw + tx] = v3
            col_buf[ty * vw + tx] = cb
            if v3:
                used_l3.add(v3)

    l1 = b"".join(struct.pack(">H", v) for v in l1_raw16)
    l2 = b"".join(struct.pack(">H", v) for v in l2_raw16)
    remapped_meta_l12 = bytearray(8)
    for m16 in used_l12_16:
        remapped_meta_l12.extend(meta_l12[m16 * 8 : m16 * 8 + 8])
    used_l12 = set(range(1, len(used_l12_16) + 1))

    pages_l12, n_pages_l12, quads_l12, n_meta_l12 = build_64x64_ci4_atlas(ts_l12, 0x100, bytes(remapped_meta_l12), used_l12, is_2bpp=False)
    if ts_l3 and meta_l3 and used_l3:
        pages_l3, n_pages_l3, quads_l3, n_meta_l3 = build_64x64_ci4_atlas(ts_l3, 0, meta_l3, used_l3, is_2bpp=True)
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

    off_col = hdr_size + len(body)
    body.extend(col_buf)
    align16(body)

    hdr = struct.pack(
        ">4sHHBBBBHHHHIIIIIIIIIIBBBB",
        b"CTM0",
        2,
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
        off_col,
        sx0,
        sy0,
        sx1,
        sy1,
    )
    assert len(hdr) == hdr_size
    return hdr + body


def pack_plyrchr_actor(plyr_raw, rom):
    """
    Build CTA0 actor package for Crono from PLYRCHR.BIN + ROM.BIN 0x240000 palette.
    Tile bank starts at 0x3000 (immediately after the 0x3000-byte OAM frame table).
    8 frames from ROM.BIN 0x242600 anim 0/1: S(0,4), N(3,22), W(1,11), E(2,17).
    """
    ts = plyr_raw[0x3000:0xC000]
    ws = struct.unpack_from("<12H", rom, 0x240000)
    pal_buf = bytearray(struct.pack(">H", 0))
    for w in ws:
        pal_buf.extend(struct.pack(">H", bgr555_to_rgba5551(w, False)))
    # Colors 13..15: light silver, mid silver, gold highlight
    for c16 in (0xCE7F, 0x8C63, 0xFFE9):
        pal_buf.extend(struct.pack(">H", c16))

    frame_specs = [
        (0, 0), (4, 0),   # S0 (idle), S1 (walk)
        (3, 0), (22, 0),  # N0 (idle), N1 (walk)
        (1, 0), (11, 0),  # W0 (idle), W1 (walk)
        (2, 0), (17, 0),  # E0 (idle), E1 (walk)
    ]

    unique_tiles = {}
    tile_list = []

    def get_slot(t_idx, hf, vf):
        key = (t_idx, hf, vf)
        if key not in unique_tiles:
            unique_tiles[key] = len(tile_list)
            tile_list.append(key)
        return unique_tiles[key]

    frames_buf = bytearray()
    for f_idx, flip_x in frame_specs:
        f = plyr_raw[f_idx * 40 : f_idx * 40 + 40]
        words = struct.unpack_from("<16H", f, 0)
        offs = struct.unpack_from("<8b", f, 32)
        quads = []
        # CTViewer render_sprite draws chips in reverse order (col 3 -> 0) so head layers over body
        for col in range(3, -1, -1):
            dx, dy = offs[col * 2], offs[col * 2 + 1]
            t_words = [words[col * 2], words[col * 2 + 1], words[col * 2 + 8], words[col * 2 + 9]]
            for qi in range(3, -1, -1):
                w = t_words[qi]
                t_idx = w & 0x3FF
                if t_idx == 0 or t_idx * 32 + 32 > len(ts):
                    continue
                hf = ((w >> 14) & 1) ^ flip_x
                vf = (w >> 15) & 1
                a_idx = get_slot(t_idx, hf, vf)
                qx = (1 - (qi & 1)) if flip_x else (qi & 1)
                qy = qi >> 1
                ox = ((-dx - 16) if flip_x else dx) + qx * 8
                oy = dy + qy * 8
                is_top = 0x80 if dy < -24 else 0
                quads.append((ox, oy, a_idx & 63, (a_idx >> 6) | is_top))
        assert len(quads) <= 16
        frames_buf.extend(struct.pack(">B3s", len(quads), b"\x00\x00\x00"))
        for ox, oy, slot, pg in quads:
            frames_buf.extend(struct.pack(">bbBB", ox, oy, slot, pg))
        for _ in range(16 - len(quads)):
            frames_buf.extend(b"\x00\x00\x00\x00")

    n_pages = max(1, (len(tile_list) + 63) // 64)
    pages_buf = bytearray(n_pages * 2048)
    for a_idx, (t_idx, hf, vf) in enumerate(tile_list):
        page_id = a_idx >> 6
        slot = a_idx & 63
        gx, gy = slot & 7, slot >> 3
        px = snes_4bpp_tile_to_pixels(ts, t_idx, hf, vf)
        page_off = page_id * 2048
        for y in range(8):
            row_off = page_off + (gy * 8 + y) * 32 + gx * 4
            for x in range(0, 8, 2):
                pages_buf[row_off + (x >> 1)] = ((px[y * 8 + x] & 0xF) << 4) | (px[y * 8 + x + 1] & 0xF)

    hdr_size = 32
    body = bytearray()
    off_pal = hdr_size + len(body)
    body.extend(pal_buf)
    align16(body)
    off_atlas = hdr_size + len(body)
    body.extend(pages_buf)
    align16(body)
    off_frames = hdr_size + len(body)
    body.extend(frames_buf)
    align16(body)

    hdr = struct.pack(
        ">4sHBBIII12s",
        b"CTA0",
        1,
        len(frame_specs),
        n_pages,
        off_pal,
        off_atlas,
        off_frames,
        b"\x00" * 12,
    )
    assert len(hdr) == hdr_size
    return hdr + body


def build_manifest(rom):
    # 16-byte header: magic="CTN0", version=1, num_maps=496, num_chars=7, reserved=0
    out = bytearray(struct.pack(">4sHHHI", b"CTN0", 1, 496, 7, 0))
    for map_id in range(496):
        loc = rom[0x360000 + map_id * 14 : 0x360000 + (map_id + 1) * 14]
        mus = loc[0]
        pal_id = loc[3]
        evt_id = struct.unpack_from("<H", loc, 8)[0]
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
    actors_dir = os.path.join(OUT_NATIVE_DIR, "actors")
    os.makedirs(maps_dir, exist_ok=True)
    os.makedirs(actors_dir, exist_ok=True)

    manifest = build_manifest(rom)
    manifest_path = os.path.join(OUT_NATIVE_DIR, "manifest.ctn")
    with open(manifest_path, "wb") as f:
        f.write(manifest)

    map_002 = pack_map_package(0x0002, submap_raw, rom)
    with open(os.path.join(maps_dir, "map_002.ctn"), "wb") as f:
        f.write(map_002)

    map_005 = pack_map_package(0x0005, submap_raw, rom)
    with open(os.path.join(maps_dir, "map_005.ctn"), "wb") as f:
        f.write(map_005)

    with open(PLYRCHR_PATH, "rb") as f:
        plyr_raw = f.read()
    plyrchr = pack_plyrchr_actor(plyr_raw, rom)
    with open(os.path.join(actors_dir, "plyrchr.ctn"), "wb") as f:
        f.write(plyrchr)

    print(
        f"[CTN0] manifest={len(manifest):,d} B | map_002={len(map_002):,d} B | "
        f"map_005={len(map_005):,d} B | plyrchr={len(plyrchr):,d} B"
    )


if __name__ == "__main__":
    main()
