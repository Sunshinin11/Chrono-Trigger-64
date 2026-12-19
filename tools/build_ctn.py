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
FONT8_PATH = os.path.join(ROOT_DIR, "build", "extracted", "IMAI", "FONT8.TIM")
KOKBIN_PATH = os.path.join(ROOT_DIR, "build", "extracted", "GAME1", "KOK.BIN")
ROMBIN_PATH = os.path.join(ROOT_DIR, "build", "extracted", "ROM.BIN")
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


def ct_lz_auto(src, off):
    csz = struct.unpack_from("<H", src, off)[0]
    after = off + 2 + csz
    if after < len(src) and (src[after] & 0xC0):
        return ct_lz_11_5(src, off)
    return ct_lz_12_4(src, off)


def psx_lz16_unpack(src):
    out_sz = struct.unpack_from("<I", src, 0)[0]
    dst = bytearray()
    ip = 4
    while len(dst) < out_sz and ip + 2 <= len(src):
        ctrl = struct.unpack_from("<H", src, ip)[0]
        ip += 2
        for b in range(8):
            if len(dst) >= out_sz or ip + 2 > len(src):
                break
            v = struct.unpack_from("<H", src, ip)[0]
            ip += 2
            if ctrl & (1 << b):
                dst.append(v & 0xFF)
                if len(dst) < out_sz:
                    dst.append(v >> 8)
            else:
                dist = (v >> 5) * 2
                ln = ((v & 31) + 2) * 2
                for _ in range(ln):
                    if len(dst) >= out_sz:
                        break
                    dst.append(dst[-dist] if 0 < dist <= len(dst) else 0)
    return bytes(dst)


def load_kok_text_tables(kok_path):
    with open(kok_path, "rb") as f:
        kok = psx_lz16_unpack(f.read())

    def load_tab(off, n):
        res = []
        for k in range(n):
            p = struct.unpack_from("<I", kok, off + k * 4)[0] - 0x8009FC00
            if 0 <= p < len(kok):
                end = kok.find(0, p)
                res.append(kok[p:end])
            else:
                res.append(b"")
        return res

    subs_1b = load_tab(0x072760, 82)
    tab_offs = [0x0730FC, 0x073D58, 0x074A24, 0x075708, 0x076404, 0x0771B4, 0x077EC0, 0x078B8C]
    tabs_2b = {0xE0 + i: load_tab(off, 255) for i, off in enumerate(tab_offs)}
    return subs_1b, tabs_2b


_PSX_CMAP = {
    0xBE: "!", 0xBF: "?", 0xC0: "/", 0xC1: ":", 0xC2: '"', 0xC3: "'",
    0xC4: "-", 0xC5: ".", 0xC6: ",", 0xC7: "...", 0xC8: "(", 0xC9: ")",
    0xD2: "-", 0xD8: " ",
}


def decode_psx_string(rom, off, subs_1b, tabs_2b):
    def dec_raw(bs, is_sub=False):
        out = []
        i = 0
        while i < len(bs):
            v = bs[i]
            i += 1
            if v == 0:
                break
            elif v in (1, 2):
                i += 1
            elif v == 3:
                if i >= len(bs):
                    break
                d = bs[i]
                i += 1
                if d == 0:
                    break
                if i < len(bs):
                    i += 1
            elif 0x21 <= v <= 0x72:
                tok = dec_raw(subs_1b[v - 0x21], True)
                if out and out[-1] not in (" ", "\n", "\f", '"', "'", "(", "-"):
                    out.append(" ")
                out.append(tok)
            elif 0xE0 <= v <= 0xE7:
                if i >= len(bs):
                    break
                k = bs[i]
                i += 1
                tok = dec_raw(tabs_2b[v][k], True)
                if out and out[-1] not in (" ", "\n", "\f", '"', "'", "(", "-"):
                    out.append(" ")
                out.append(tok)
            elif 0x80 <= v <= 0x99:
                if out and out[-1] not in (" ", "\n", "\f", '"', "'", "(", "-") and not is_sub:
                    # keep words joined inside normal text; space only if previous was dict token
                    pass
                out.append(chr(0x41 + v - 0x80))
            elif 0x9A <= v <= 0xB3:
                out.append(chr(0x61 + v - 0x9A))
            elif 0xB4 <= v <= 0xBD:
                out.append(chr(0x30 + v - 0xB4))
            elif v in _PSX_CMAP:
                out.append(_PSX_CMAP[v])
            elif v == 0x12:
                i += 1
            elif v == 0x13:
                out.append("Crono")
            elif v == 0x14:
                out.append("Marle")
            elif v == 0x15:
                out.append("Lucca")
            elif v == 0x16:
                out.append("Robo")
            elif v == 0x17:
                out.append("Frog")
            elif v == 0x18:
                out.append("Ayla")
            elif v == 0x19:
                out.append("Magus")
            elif v in (5, 6, 7, 8, 0xF1):
                out.append("\n")
            elif v in (9, 10, 11, 12):
                out.append("\f")
        return "".join(out)

    # Better spacing: insert space after dict token if next char is alnum
    def dec_clean(bs):
        parts = []
        i = 0
        prev_was_dict = False
        while i < len(bs):
            v = bs[i]
            i += 1
            if v == 0:
                break
            elif v in (1, 2):
                i += 1
            elif v == 3:
                if i >= len(bs):
                    break
                d = bs[i]
                i += 1
                if d == 0:
                    break
                if i < len(bs):
                    i += 1
            elif 0x21 <= v <= 0x72:
                w = dec_raw(subs_1b[v - 0x21], True)
                if prev_was_dict and w and w[0] not in ",.!?:;'\"-\n\f)":
                    parts.append(" ")
                parts.append(w)
                prev_was_dict = True
            elif 0xE0 <= v <= 0xE7:
                if i >= len(bs):
                    break
                k = bs[i]
                i += 1
                w = dec_raw(tabs_2b[v][k], True)
                if prev_was_dict and w and w[0] not in ",.!?:;'\"-\n\f)":
                    parts.append(" ")
                parts.append(w)
                prev_was_dict = True
            else:
                if v in (5, 6, 7, 8, 0xF1):
                    parts.append("\n")
                    prev_was_dict = False
                elif v in (9, 10, 11, 12):
                    parts.append("\f")
                    prev_was_dict = False
                elif v == 0x12:
                    i += 1
                    prev_was_dict = False
                elif v in (0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19):
                    names = {0x13: "Crono", 0x14: "Marle", 0x15: "Lucca", 0x16: "Robo", 0x17: "Frog", 0x18: "Ayla", 0x19: "Magus"}
                    if prev_was_dict:
                        parts.append(" ")
                    parts.append(names[v])
                    prev_was_dict = True
                else:
                    ch = ""
                    if 0x80 <= v <= 0x99:
                        ch = chr(0x41 + v - 0x80)
                    elif 0x9A <= v <= 0xB3:
                        ch = chr(0x61 + v - 0x9A)
                    elif 0xB4 <= v <= 0xBD:
                        ch = chr(0x30 + v - 0xB4)
                    elif v in _PSX_CMAP:
                        ch = _PSX_CMAP[v]
                    if prev_was_dict and ch and ch not in " ,.!?:;'\"-)":
                        parts.append(" ")
                    parts.append(ch)
                    prev_was_dict = False
        return "".join(parts)

    return dec_clean(rom[off : off + 512])


def pack_npc_actor(npc_id, rom):
    """Build CTA0 actor package for an NPC/PC sprite from ROM.BIN."""
    ptrs = struct.unpack_from("<7H", rom, 0x24FFE0)

    def get_3b(tab_off, idx):
        o = 0x240000 + tab_off + idx * 3
        lo, hi, bank = rom[o], rom[o + 1], rom[o + 2]
        return ((bank - 0xC0) << 16) | (hi << 8) | lo if bank >= 0xC0 else 0

    bmp_i, asm_i, pal_i, anim_i, sz_fl = rom[0x24F000 + npc_id * 5 : 0x24F000 + npc_id * 5 + 5]
    bmp_addr = get_3b(ptrs[0], bmp_i)
    asm_addr = get_3b(ptrs[1], asm_i)
    pal_addr = 0x240000 + struct.unpack_from("<H", rom, 0x240000 + ptrs[4] + pal_i * 2)[0]

    ts = ct_lz_auto(rom, bmp_addr) if bmp_addr else b""
    # Assembly frame size depends on size_flags & 3 (tiles_per_frame * 10 bytes)
    groups_per_frame, tiles_per_group = [(1, 4), (1, 8), (3, 4), (3, 8)][sz_fl & 3]
    frame_bytes = groups_per_frame * tiles_per_group * 10
    # Estimate assembly span up to next entry or max 128 frames
    max_asm_frames = min(128, (len(rom) - asm_addr) // max(1, frame_bytes))

    # Palette (12 colors -> 16-entry RGBA5551)
    ws = struct.unpack_from("<12H", rom, pal_addr)
    pal_buf = bytearray(struct.pack(">H", 0))
    for w in ws:
        pal_buf.extend(struct.pack(">H", bgr555_to_rgba5551(w, False)))
    for c16 in (0xCE7F, 0x8C63, 0xFFE9):
        pal_buf.extend(struct.pack(">H", c16))

    # Try to read S0, S1, N0, N1, W0, W1, E0, E1 from sprite_anim_frame_entries
    # Facing order in CT: 0=Up(N), 1=Down(S), 2=Left(W), 3=Right(E)
    anim_ptr0 = 0x240000 + struct.unpack_from("<H", rom, 0x240000 + ptrs[2] + anim_i * 2)[0]
    anim_ptr1 = 0x240000 + struct.unpack_from("<H", rom, 0x240000 + ptrs[2] + (anim_i + 1) * 2)[0]
    data_per_facing = max(4, (anim_ptr1 - anim_ptr0) // 4) if anim_ptr1 > anim_ptr0 else 4
    s0 = rom[anim_ptr0 + data_per_facing * 1] if anim_ptr0 + data_per_facing * 1 < len(rom) else 0
    s1 = rom[anim_ptr0 + data_per_facing * 1 + 1] if s0 + 1 < max_asm_frames else s0
    n0 = rom[anim_ptr0 + data_per_facing * 0] if anim_ptr0 < len(rom) else 0
    n1 = rom[anim_ptr0 + data_per_facing * 0 + 1] if n0 + 1 < max_asm_frames else n0
    w0 = rom[anim_ptr0 + data_per_facing * 2] if anim_ptr0 + data_per_facing * 2 < len(rom) else 0
    w1 = rom[anim_ptr0 + data_per_facing * 2 + 1] if w0 + 1 < max_asm_frames else w0
    e0 = rom[anim_ptr0 + data_per_facing * 3] if anim_ptr0 + data_per_facing * 3 < len(rom) else w0
    e1 = rom[anim_ptr0 + data_per_facing * 3 + 1] if anim_ptr0 + data_per_facing * 3 + 1 < len(rom) else w1

    def clamp_f(fi):
        return fi if fi < max_asm_frames else 0

    frame_specs = [
        (clamp_f(s0), 0), (clamp_f(s1), 0),
        (clamp_f(n0), 0), (clamp_f(n1), 0),
        (clamp_f(w0), 0), (clamp_f(w1), 0),
        (clamp_f(e0), 0), (clamp_f(e1), 0),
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
        f = rom[asm_addr + f_idx * frame_bytes : asm_addr + f_idx * frame_bytes + frame_bytes]
        quads = []
        # Parse first group (16-bit tiles + 8-bit offsets)
        n_t = tiles_per_group
        words = struct.unpack_from(f"<{n_t * 4}H", f, 0)
        offs = struct.unpack_from(f"<{n_t * 2}b", f, n_t * 8)
        for col in range(n_t - 1, -1, -1):
            dx, dy = offs[col * 2], offs[col * 2 + 1]
            t_words = [words[col * 2], words[col * 2 + 1], words[col * 2 + n_t * 2], words[col * 2 + n_t * 2 + 1]]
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
                if len(quads) < 16:
                    quads.append((ox, oy, a_idx & 63, (a_idx >> 6) | is_top))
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
    # Read original animation durations from ROM.BIN 0x24FFE0 ptrs[3]
    dur_ptr = 0x240000 + struct.unpack_from("<H", rom, 0x240000 + ptrs[3] + anim_i * 2)[0]
    d0 = rom[dur_ptr] if dur_ptr < len(rom) and rom[dur_ptr] > 0 else 8
    d1 = rom[dur_ptr + 1] if dur_ptr + 1 < len(rom) and rom[dur_ptr + 1] > 0 else d0
    delays_bytes = bytes([d0, d1, d0, d1, d0, d1, d0, d1, 0, 0, 0, 0])
    hdr = struct.pack(">4sHBBIII12s", b"CTA0", 1, len(frame_specs), n_pages, off_pal, off_atlas, off_frames, delays_bytes)
    return hdr + body


_FIXED_OP_LEN = {
    0x00: 0, 0x01: 0, 0x02: 2, 0x03: 2, 0x04: 2, 0x05: 2, 0x06: 2, 0x07: 2,
    0x08: 1, 0x09: 1, 0x0A: 1, 0x0B: 1, 0x0C: 1, 0x0D: 1, 0x0E: 1, 0x0F: 0,
    0x10: 1, 0x11: 1, 0x12: 4, 0x13: 5, 0x14: 4, 0x15: 4, 0x16: 4, 0x17: 0,
    0x18: 2, 0x19: 1, 0x1A: 2, 0x1B: 0, 0x1C: 1, 0x1D: 0, 0x1E: 1, 0x1F: 1,
    0x20: 2, 0x21: 2, 0x22: 2, 0x23: 2, 0x24: 1, 0x25: 1, 0x26: 1, 0x27: 2,
    0x28: 2, 0x29: 1, 0x2A: 0, 0x2B: 0, 0x2C: 2, 0x2D: 2, 0x2F: 2,
    0x30: 2, 0x31: 2, 0x32: 0, 0x33: 1, 0x34: 2, 0x35: 2, 0x36: 2, 0x37: 2,
    0x38: 2, 0x39: 2, 0x3A: 2, 0x3B: 2, 0x3C: 2, 0x3D: 2, 0x3E: 2, 0x3F: 2,
    0x40: 2, 0x41: 2, 0x42: 2, 0x43: 2, 0x44: 2, 0x45: 2, 0x46: 2, 0x47: 0,
    0x48: 2, 0x49: 2, 0x4A: 2, 0x4B: 2, 0x4C: 3, 0x4D: 3, 0x4E: 3, 0x4F: 2,
    0x50: 2, 0x51: 2, 0x52: 2, 0x53: 3, 0x54: 3, 0x55: 3, 0x56: 2, 0x57: 1,
    0x58: 2, 0x59: 2, 0x5A: 2, 0x5B: 2, 0x5C: 1, 0x5D: 2, 0x5E: 2, 0x5F: 2,
    0x60: 2, 0x61: 2, 0x62: 1, 0x63: 2, 0x64: 2, 0x65: 2, 0x66: 2, 0x67: 2,
    0x68: 1, 0x69: 2, 0x6A: 1, 0x6B: 2, 0x6C: 1, 0x6D: 1, 0x6E: 2, 0x6F: 2,
    0x70: 2, 0x71: 2, 0x72: 2, 0x73: 2, 0x74: 2, 0x75: 2, 0x76: 2, 0x77: 2,
    0x78: 2, 0x7A: 2, 0x7B: 2, 0x7C: 1, 0x7D: 1, 0x7E: 1, 0x7F: 1,
    0x80: 1, 0x81: 1, 0x82: 1, 0x83: 1, 0x84: 1, 0x87: 1,
    0x89: 1, 0x8A: 1, 0x8B: 2, 0x8C: 2, 0x8D: 2, 0x8E: 1, 0x8F: 1,
    0x90: 1, 0x91: 1, 0x92: 2, 0x94: 2, 0x95: 2, 0x96: 2, 0x97: 2,
    0x98: 2, 0x99: 2, 0x9A: 2, 0x9C: 2, 0x9D: 2, 0x9E: 2, 0x9F: 2,
    0xA0: 2, 0xA1: 2, 0xA6: 1, 0xA7: 1, 0xA8: 1, 0xA9: 1,
    0xAA: 1, 0xAB: 1, 0xAC: 1, 0xAD: 1, 0xAE: 0, 0xAF: 0,
    0xB0: 0, 0xB1: 0, 0xB2: 0, 0xB3: 1, 0xB4: 1, 0xB5: 1, 0xB6: 1, 0xB7: 1,
    0xB8: 3, 0xB9: 0, 0xBA: 0, 0xBB: 1, 0xBC: 0, 0xBD: 0,
    0xC0: 2, 0xC1: 1, 0xC2: 1, 0xC3: 2, 0xC4: 2, 0xC7: 1, 0xC8: 2, 0xC9: 2,
    0xCA: 1, 0xCB: 1, 0xCC: 2, 0xCD: 1, 0xCE: 1, 0xCF: 2,
    0xD0: 1, 0xD1: 1, 0xD2: 2, 0xD3: 1, 0xD4: 1, 0xD5: 1, 0xD6: 1, 0xD7: 1,
    0xD8: 2, 0xD9: 2, 0xDA: 2,
    0xDC: 5, 0xDD: 4, 0xDE: 4, 0xDF: 4, 0xE0: 4, 0xE1: 4, 0xE2: 0, 0xE3: 1,
    0xE4: 7, 0xE5: 7, 0xE6: 4, 0xE7: 2, 0xE8: 1, 0xEA: 1, 0xEB: 2, 0xEC: 2,
    0xED: 0, 0xEE: 0, 0xF0: 1, 0xF2: 0, 0xF3: 0, 0xF4: 1,
    0xF8: 2, 0xF9: 2, 0xFA: 2, 0xFE: 17,
}


def scene_op_len(sdata, p):
    op = sdata[p]
    if op in _FIXED_OP_LEN:
        return 1 + _FIXED_OP_LEN[op]
    if p + 1 >= len(sdata):
        return None
    if op == 0x2E:
        m = sdata[p + 1]
        if m & 0x40:
            return 6
        if m & 0x80:
            return 4 + sdata[p + 3]
        return 2
    if op == 0x88:
        c = sdata[p + 1]
        if c == 0:
            return 2
        if c in (0x20, 0x30):
            return 4
        if 0x40 <= c < 0x60:
            return 5
        if 0x80 <= c < 0x90:
            return 3 + sdata[p + 2]
        return 2
    if op == 0xF1:
        return 2 if sdata[p + 1] == 0 else 3
    if op == 0xFF:
        m = sdata[p + 1]
        return 5 if m in (0x90, 0x97) else 2
    return None


def pack_scene_events(scr_id, rom, kok_tables):
    """Pack CTE0 event package for scene script scr_id. Returns (pkg_bytes, npc_ids_set)."""
    subs_1b, tabs_2b = kok_tables
    lo, hi, bank = rom[0x36A000 + scr_id * 3], rom[0x36A000 + scr_id * 3 + 1], rom[0x36A000 + scr_id * 3 + 2]
    addr = ((bank - 0xC0) << 16) | (hi << 8) | lo
    raw = ct_lz_auto(rom, addr)
    n_act = raw[0]
    hdr_sz = n_act * 32
    sdata = raw[1 + hdr_sz:]

    actors_be = bytearray()
    for a in range(n_act):
        for k in range(16):
            val = struct.unpack_from("<H", raw, 1 + a * 32 + k * 2)[0]
            rel = (val - hdr_sz) if val >= hdr_sz else 0xFFFF
            actors_be.extend(struct.pack(">H", rel & 0xFFFF))

    # Scan script for 0xB8 TextSetTable, 0xBB/0xC0..0xC4/0xC8 max string index, and 0x82 NPC IDs
    text_table_addr = None
    max_str_idx = -1
    npc_ids = set()
    p = 0
    while p < len(sdata):
        op = sdata[p]
        ln = scene_op_len(sdata, p)
        if ln is None or p + ln > len(sdata):
            break
        if op == 0xB8:
            t_lo, t_hi, t_bk = sdata[p + 1], sdata[p + 2], sdata[p + 3]
            if t_bk >= 0xC0:
                text_table_addr = ((t_bk - 0xC0) << 16) | (t_hi << 8) | t_lo
        elif op in (0xBB, 0xC0, 0xC1, 0xC2, 0xC3, 0xC4):
            max_str_idx = max(max_str_idx, sdata[p + 1])
        elif op == 0x82:
            npc_ids.add(sdata[p + 1])
        p += ln

    strings_buf = bytearray()
    str_offs_be = bytearray()
    n_strings = (max_str_idx + 1) if (text_table_addr is not None and max_str_idx >= 0) else 0
    bank_base = (text_table_addr & 0xFF0000) if text_table_addr is not None else 0
    for idx in range(n_strings):
        ptr = struct.unpack_from("<H", rom, text_table_addr + idx * 2)[0]
        txt = decode_psx_string(rom, bank_base + ptr, subs_1b, tabs_2b)
        str_offs_be.extend(struct.pack(">I", len(strings_buf)))
        strings_buf.extend(txt.encode("ascii", errors="replace") + b"\x00")

    hdr_size = 32
    body = bytearray()
    off_actors = hdr_size + len(body)
    body.extend(actors_be)
    align16(body)
    off_script = hdr_size + len(body)
    body.extend(sdata)
    align16(body)
    off_str_offs = hdr_size + len(body)
    body.extend(str_offs_be)
    align16(body)
    off_strings = hdr_size + len(body)
    body.extend(strings_buf)
    align16(body)

    hdr = struct.pack(
        ">4sHHHHIIIII",
        b"CTE0",
        1,
        n_act,
        n_strings,
        0,
        len(sdata),
        off_actors,
        off_script,
        off_str_offs,
        off_strings,
    )
    assert len(hdr) == hdr_size
    return hdr + body, npc_ids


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
    cols = []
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
        shape = (pb0 >> 2) & 0x1F
        # u16 col_val: [11:10]=z_plane [9]=ignore_z [8]=inverted [7]=npc_col [6]=bot_above [5]=top_above [4:0]=shape(0..30)
        col_val = (
            shape
            | (0x0020 if (pb1 & 0x40) else 0)
            | (0x0040 if (pb2 & 0x40) else 0)
            | (0x0080 if (pb2 & 0x80) else 0)
            | (0x0100 if (pb2 & 0x08) else 0)
            | (0x0200 if (pb2 & 0x04) else 0)
            | ((pb2 & 0x03) << 10)
        )
        attrs.extend([at] * cnt)
        cols.extend([col_val] * cnt)
    while len(attrs) < plane_sz:
        attrs.append(0x04)
        cols.append(0x0001)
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
    col_raw16 = [0] * (vw * vh)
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
            col_raw16[ty * vw + tx] = cb
            if v3:
                used_l3.add(v3)

    l1 = b"".join(struct.pack(">H", v) for v in l1_raw16)
    l2 = b"".join(struct.pack(">H", v) for v in l2_raw16)
    col_buf = b"".join(struct.pack(">H", v) for v in col_raw16)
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
        dest_map = dest_lo | (dest_hf << 8)
        ex_w = (ex_sf & 0x7F) + 1 if not (ex_sf & 0x80) else 1
        ex_h = (ex_sf & 0x7F) + 1 if (ex_sf & 0x80) else 1
        ex_xl = max(0, ex_x - x_start)
        ex_yl = max(0, ex_y - y_start)
        exits_buf.extend(struct.pack(">BBBBHBB", ex_xl, ex_yl, ex_w, ex_h, dest_map, dest_x, dest_y))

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
        3,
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
        x_start,
        y_start,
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

    # Crono animation durations from ROM.BIN 0x24FFE0 ptrs[3] (sprite_index=0)
    ptrs24 = struct.unpack_from("<7H", rom, 0x24FFE0)
    dur_ptr0 = 0x240000 + struct.unpack_from("<H", rom, 0x240000 + ptrs24[3])[0]
    # Walk anim = anim 1 (+4 bytes in duration table): read exact walk delay ticks
    d_idle = rom[dur_ptr0] if dur_ptr0 < len(rom) and rom[dur_ptr0] > 0 else 10
    d_walk = rom[dur_ptr0 + 4] if dur_ptr0 + 4 < len(rom) and rom[dur_ptr0 + 4] > 0 else 6
    delays_bytes = bytes([d_idle, d_walk, d_idle, d_walk, d_idle, d_walk, d_idle, d_walk, 0, 0, 0, 0])

    hdr = struct.pack(
        ">4sHBBIII12s",
        b"CTA0",
        1,
        len(frame_specs),
        n_pages,
        off_pal,
        off_atlas,
        off_frames,
        delays_bytes,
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


def pack_ui_theme(rom, font8_path):
    """
    Build CTU0 v1 native UI theme + original FONT8.TIM font package:
      - Window tiles from ROM.BIN 0x3F9E10 (20 8x8 4bpp tiles -> 64x24 CI4, 32 B/row)
      - Window palette from ROM.BIN 0x3FB210 (8 RGBA5551) + Font colors (slots 8..12)
      - Cursor/indicator from ROM.BIN 0x3F9CF0 (4 8x8 4bpp tiles -> 16x16 CI4, 8 B/row)
      - FONT8.TIM (120x108 12x12 grid, 90 glyphs) -> 128x108 CI4 (64 B/row) + VWF widths[96]
    """
    # Palette: slots 0..7 from 0x3FB210, slots 8..12 for FONT8 (0/white/shadow/gray/gold)
    pal_buf = bytearray(struct.pack(">H", 0))
    for i in range(1, 8):
        w = struct.unpack_from("<H", rom, 0x3FB210 + i * 2)[0]
        pal_buf.extend(struct.pack(">H", bgr555_to_rgba5551(w, False)))
    # Font colors in slots 8..12: 8=transp, 9=white, 10=dark shadow, 11=light gray, 12=gold
    for c16 in (0x0000, 0xFFFF, 0x294B, 0xBDF7, 0xFFE9):
        pal_buf.extend(struct.pack(">H", c16))
    for _ in range(3):
        pal_buf.extend(struct.pack(">H", 0x0000))

    # Window 64x24 CI4 (8x3 tiles, 20 tiles from 0x3F9E10, tile 2 = repeat interior)
    wts = rom[0x3F9E10 : 0x3F9E10 + 0x280]
    win_atlas = bytearray(24 * 32)
    for ti in range(20):
        px = snes_4bpp_tile_to_pixels(wts, ti, 0, 0)
        gx, gy = ti % 8, ti // 8
        for y in range(8):
            row = (gy * 8 + y) * 32 + gx * 4
            for x in range(0, 8, 2):
                win_atlas[row + (x >> 1)] = ((px[y * 8 + x] & 0x7) << 4) | (px[y * 8 + x + 1] & 0x7)

    # Cursor 16x16 CI4 (4 tiles from 0x3F9CF0)
    cts = rom[0x3F9CF0 : 0x3F9CF0 + 0x100]
    cur_atlas = bytearray(16 * 8)
    for ti in range(4):
        px = snes_4bpp_tile_to_pixels(cts, ti, 0, 0)
        gx, gy = ti & 1, ti >> 1
        for y in range(8):
            row = (gy * 8 + y) * 8 + gx * 4
            for x in range(0, 8, 2):
                cur_atlas[row + (x >> 1)] = ((px[y * 8 + x] & 0x7) << 4) | (px[y * 8 + x + 1] & 0x7)

    # FONT8.TIM (120x108 -> 128x108 CI4, indices 0->0, 1->9, 2->10, 3->11)
    with open(font8_path, "rb") as f:
        fd = f.read()
    _, fflags = struct.unpack_from("<II", fd, 0)
    fp = 8
    if (fflags >> 3) & 1:
        fp += struct.unpack_from("<I", fd, fp)[0]
    _, _, _, fiw, fih = struct.unpack_from("<IHHHH", fd, fp)
    fp += 12
    fw, fh = fiw * 2, fih  # 120 x 108
    font_atlas = bytearray(108 * 64)  # 128px wide = 64 bytes/row
    idx_map = {0: 0, 1: 9, 2: 10, 3: 11}
    for y in range(min(fh, 108)):
        for x in range(0, min(fw, 120), 2):
            v0 = idx_map.get(fd[fp + y * fw + x], 9)
            v1 = idx_map.get(fd[fp + y * fw + x + 1], 9)
            font_atlas[y * 64 + (x >> 1)] = (v0 << 4) | v1

    # Compute exact VWF widths for ASCII 32..127 from FONT8.TIM glyph order:
    # A-Z(0..25), a-z(26..51), 0-9(52..61), ! ? / : " ' - . , ...(62..71) ; # + ( ) % ~ * @ (72..80) = (82)
    glyph_chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789!?/:\"'-. ,;#()+%~*@"
    # Exact order from proof_FONT8_bright.png:
    # Row 6: 8 9 ! ? / : " ' - .
    # Row 7: , ... ; # + ( ) % ~ *
    # Row 8: @ ♪ = ×
    glyph_map = {}
    for i, ch in enumerate("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789!?/:\"'-. ,"):
        pass
    order = (
        "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
        "abcdefghijklmnopqrstuvwxyz"
        "0123456789"
        "!?/:\"'-. ,"
        "\x01;#()+%~*"
        "@\x02=x"
    )
    # Fix exact row 7: [70]=',', [71]='...', [72]=';', [73]='#', [74]='+', [75]='(', [76]=')', [77]='%', [78]='~', [79]='*'
    order_list = list(
        "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
        "abcdefghijklmnopqrstuvwxyz"
        "0123456789"
        "!?/:\"'-."
    ) + [",", "\x01", ";", "#", "+", "(", ")", "%", "~", "*", "@", "\x02", "=", "\x03"]
    for gi, ch in enumerate(order_list):
        if len(ch) == 1 and ord(ch) >= 33:
            glyph_map[ord(ch)] = gi

    widths = bytearray([4] * 96)
    gidx_tbl = bytearray([0xFF] * 96)
    for code in range(32, 128):
        if code == 32:
            widths[0] = 4
            continue
        gi = glyph_map.get(code, 0xFF)
        gidx_tbl[code - 32] = gi
        if gi != 0xFF:
            gx, gy = (gi % 10) * 12, (gi // 10) * 12
            max_x = 0
            for y in range(12):
                for x in range(12):
                    if fd[fp + (gy + y) * fw + (gx + x)] != 0:
                        if x > max_x:
                            max_x = x
            widths[code - 32] = min(11, max_x + 2)

    hdr_size = 32
    body = bytearray()
    off_pal = hdr_size + len(body)
    body.extend(pal_buf)
    align16(body)
    off_win = hdr_size + len(body)
    body.extend(win_atlas)
    align16(body)
    off_cur = hdr_size + len(body)
    body.extend(cur_atlas)
    align16(body)
    off_font = hdr_size + len(body)
    body.extend(font_atlas)
    align16(body)
    off_widths = hdr_size + len(body)
    body.extend(widths)
    body.extend(gidx_tbl)
    align16(body)

    hdr = struct.pack(">4sHHIIIIII", b"CTU0", 1, 0, off_pal, off_win, off_cur, off_font, off_widths, 0)
    assert len(hdr) == hdr_size
    return hdr + body


def pack_rogo(rogo_path):
    """Pack BIN/ROGO.TIM (320x240 8bpp) into CTR0 v1 (big-endian RGBA5551 pal + CI8 pixels)."""
    with open(rogo_path, "rb") as f:
        d = f.read()
    _, fl = struct.unpack_from("<II", d, 0)
    off = 8
    pal_buf = bytearray()
    if (fl >> 3) & 1:
        cs = struct.unpack_from("<I", d, off)[0]
        nc = min(256, (cs - 12) // 2)
        for i in range(nc):
            w = struct.unpack_from("<H", d, off + 12 + i * 2)[0]
            pal_buf.extend(struct.pack(">H", bgr555_to_rgba5551(w, True)))
        while len(pal_buf) < 512:
            pal_buf.extend(b"\x00\x00")
        off += cs
    _, _, _, dw, dh = struct.unpack_from("<IHHHH", d, off)
    off += 12
    w, h = dw * 2, dh
    pix = d[off : off + w * h]
    hdr_size = 16
    off_pal = hdr_size
    off_pix = hdr_size + len(pal_buf)
    hdr = struct.pack(">4sHHHHII", b"CTR0", 1, w, h, 0, off_pal, off_pix)
    return hdr + pal_buf + pix


def pack_portraits(f8win_path):
    """Pack 7 party portraits (24x24 CI4 + 16-color RGBA5551 pal each) from IMAI/F8_WIN.TIM into CTP0 v1."""
    with open(f8win_path, "rb") as f:
        d = f.read()
    off = 8
    cs = struct.unpack_from("<I", d, off)[0]
    pal_buf = bytearray()
    for p_idx in range(7):
        clut_idx = 18 + p_idx
        for c in range(16):
            w = struct.unpack_from("<H", d, off + 12 + clut_idx * 32 + c * 2)[0]
            pal_buf.extend(struct.pack(">H", bgr555_to_rgba5551(w, c != 0)))
    img_off = off + cs + 12
    pix_buf = bytearray()
    for p_idx in range(7):
        px0 = p_idx * 24
        py0 = 136
        for y in range(24):
            row_off = img_off + (py0 + y) * 128 + (px0 >> 1)
            for x in range(0, 24, 2):
                b = d[row_off + (x >> 1)]
                c0 = b & 0x0F
                c1 = (b >> 4) & 0x0F
                pix_buf.append((c0 << 4) | c1)
    hdr_size = 16
    off_pal = hdr_size
    off_pix = hdr_size + len(pal_buf)
    hdr = struct.pack(">4sHHII", b"CTP0", 1, 7, off_pal, off_pix)
    return hdr + pal_buf + pix_buf


def pack_world_map(world_idx, rom):
    """Pack World Map (world 0..7) into standard CTM0 v3 (map_id=496+world_idx, 96x64 metatiles)."""
    def e3(tbl, idx):
        a, b, c = rom[tbl + idx * 3 : tbl + idx * 3 + 3]
        return ((c & 0x3F) << 16) | (b << 8) | a

    whdr = rom[0x6FD10 + world_idx * 23 : 0x6FD10 + (world_idx + 1) * 23]
    chips12 = list(whdr[0:8])
    pal_idx = whdr[10]
    asm12 = whdr[16]
    midx = whdr[17]
    mprops = whdr[18]
    ex_idx = whdr[21]

    ts_l12 = bytearray(0x10000)
    for slot, cs in enumerate(chips12):
        if cs == 0x80 or cs >= 42:
            continue
        cbytes = ct_lz_auto(rom, e3(0x6FE20, cs))
        n = min(len(cbytes), 0x2000)
        ts_l12[slot * 0x2000 : slot * 0x2000 + n] = cbytes[:n]

    meta_l12 = bytearray(ct_lz_auto(rom, e3(0x6FF00, asm12)))
    if len(meta_l12) < 512 * 8:
        meta_l12.extend(b"\x00" * (512 * 8 - len(meta_l12)))

    mdata = bytearray(ct_lz_auto(rom, e3(0x6FF20, midx)))
    vw, vh = 96, 64
    need = vw * vh * 2
    if len(mdata) < need:
        mdata.extend(b"\x00" * (need - len(mdata)))

    l1_raw16 = [mdata[i] for i in range(vw * vh)]
    l2_raw16 = [256 + mdata[vw * vh + i] for i in range(vw * vh)]

    props_raw = bytearray(ct_lz_auto(rom, e3(0x6FF80, mprops)))
    if len(props_raw) < 0x200:
        props_raw.extend(b"\x00" * (0x200 - len(props_raw)))

    col_raw16 = [0] * (vw * vh)
    for i in range(vw * vh):
        t2 = l2_raw16[i] - 256
        b0 = props_raw[t2 * 2]
        b1 = props_raw[t2 * 2 + 1]
        # BLOCK_WALK is bit 1 (0x02) per 8x8 nibble
        c0 = ((b0 >> 4) & 2) != 0
        c1 = ((b0 & 0xF) & 2) != 0
        c2 = ((b1 >> 4) & 2) != 0
        c3 = ((b1 & 0xF) & 2) != 0
        if c0 and c1 and c2 and c3:
            col_raw16[i] = 1
        elif c0 or c1 or c2 or c3:
            col_raw16[i] = 1

    used_set = sorted(set(l1_raw16) | set(l2_raw16))
    remap = {m: idx + 1 for idx, m in enumerate(used_set)}
    l1_r = [remap[v] for v in l1_raw16]
    l2_r = [remap[v] for v in l2_raw16]
    remapped_meta = bytearray(8)
    for m in used_set:
        remapped_meta.extend(meta_l12[m * 8 : m * 8 + 8])
    used_idx = set(range(1, len(used_set) + 1))

    pages_l12, n_pages_l12, quads_l12, n_meta_l12 = build_64x64_ci4_atlas(
        bytes(ts_l12), 0, bytes(remapped_meta), used_idx, is_2bpp=False
    )

    pal_raw = ct_lz_auto(rom, e3(0x6FEA0, pal_idx))
    pal_buf = bytearray()
    for p_idx in range(8):
        pal_buf.extend(struct.pack(">H", 0))
        for c in range(1, 16):
            w = struct.unpack_from("<H", pal_raw, (p_idx * 16 + c) * 2)[0]
            pal_buf.extend(struct.pack(">H", bgr555_to_rgba5551(w, False)))

    edata = ct_lz_auto(rom, e3(0x6FFC0, ex_idx))
    ecnt = edata[0]
    exits_buf = bytearray()
    for i in range(ecnt):
        ex_x, ex_y, _name, slo, shi, sx, sy = edata[1 + i * 7 : 1 + (i + 1) * 7]
        if (ex_x & 0x80) == 0:
            continue
        wx = ex_x & 0x7F
        wy = ex_y & 0x3F
        if wx >= vw or wy >= vh:
            continue
        dest_map = slo | (shi << 8)
        if (dest_map & 0x1FF) >= 496:
            continue
        exits_buf.extend(struct.pack(">BBBBHBB", wx, wy, 1, 1, dest_map, sx, sy))

    l1 = b"".join(struct.pack(">H", v) for v in l1_r)
    l2 = b"".join(struct.pack(">H", v) for v in l2_r)
    col_buf = b"".join(struct.pack(">H", v) for v in col_raw16)

    hdr_size = 64
    body = bytearray()
    off_pal = hdr_size + len(body); body.extend(pal_buf); align16(body)
    off_atlas_l12 = hdr_size + len(body); body.extend(pages_l12); align16(body)
    off_atlas_l3 = hdr_size + len(body)
    off_quads_l12 = hdr_size + len(body); body.extend(quads_l12); align16(body)
    off_quads_l3 = hdr_size + len(body)
    off_l1 = hdr_size + len(body); body.extend(l1); align16(body)
    off_l2 = hdr_size + len(body); body.extend(l2); align16(body)
    off_l3 = hdr_size + len(body)
    off_col = hdr_size + len(body); body.extend(col_buf); align16(body)
    off_exits = hdr_size + len(body); body.extend(exits_buf); align16(body)

    n_exits = len(exits_buf) // 8
    map_id = 496 + world_idx
    hdr = struct.pack(
        ">4sHHBBBBHHHHIIIIIIIIIIBBBB",
        b"CTM0", 3, map_id, vw, vh, n_pages_l12, 0,
        n_meta_l12, 0, n_exits, 0,
        off_pal, off_atlas_l12, off_atlas_l3, off_quads_l12, off_quads_l3,
        off_l1, off_l2, off_l3, off_col, off_exits,
        0, 0, vw - 1, vh - 1,
    )
    assert len(hdr) == hdr_size
    return hdr + body


def main():
    if not os.path.isfile(SUBMAP_PATH) or not os.path.isfile(ROMBIN_PATH):
        raise FileNotFoundError("Missing extracted SUBMAP.DAT or rom.bin; run build_romfs.py first.")
    with open(SUBMAP_PATH, "rb") as f:
        submap_raw = f.read()
    with open(ROMBIN_PATH, "rb") as f:
        rom = f.read()

    maps_dir = os.path.join(OUT_NATIVE_DIR, "maps")
    actors_dir = os.path.join(OUT_NATIVE_DIR, "actors")
    events_dir = os.path.join(OUT_NATIVE_DIR, "events")
    os.makedirs(maps_dir, exist_ok=True)
    os.makedirs(actors_dir, exist_ok=True)
    os.makedirs(events_dir, exist_ok=True)

    manifest = build_manifest(rom)
    manifest_path = os.path.join(OUT_NATIVE_DIR, "manifest.ctn")
    with open(manifest_path, "wb") as f:
        f.write(manifest)

    map_count = 0
    map_bytes = 0
    for mid in range(496):
        try:
            pkg = pack_map_package(mid, submap_raw, rom)
            map_count += 1
            map_bytes += len(pkg)
            with open(os.path.join(maps_dir, f"map_{mid:03d}.ctn"), "wb") as f:
                f.write(pkg)
        except Exception:
            pass
    for widx in range(8):
        try:
            w_pkg = pack_world_map(widx, rom)
            map_count += 1
            map_bytes += len(w_pkg)
            with open(os.path.join(maps_dir, f"map_{496 + widx:03d}.ctn"), "wb") as f:
                f.write(w_pkg)
        except Exception:
            pass

    rogo_path = os.path.join(ROOT_DIR, "build", "extracted", "BIN", "ROGO.TIM")
    rogo_pkg = pack_rogo(rogo_path)
    with open(os.path.join(OUT_NATIVE_DIR, "rogo.ctn"), "wb") as f:
        f.write(rogo_pkg)

    with open(PLYRCHR_PATH, "rb") as f:
        plyr_raw = f.read()
    plyrchr = pack_plyrchr_actor(plyr_raw, rom)
    with open(os.path.join(actors_dir, "plyrchr.ctn"), "wb") as f:
        f.write(plyrchr)

    kok_tables = load_kok_text_tables(KOKBIN_PATH)
    all_npcs = set()
    evt_count = 0
    evt_bytes = 0
    for scr_id in range(513):
        try:
            evt_pkg, npcs = pack_scene_events(scr_id, rom, kok_tables)
            all_npcs.update(npcs)
            evt_count += 1
            evt_bytes += len(evt_pkg)
            with open(os.path.join(events_dir, f"evt_{scr_id:03d}.ctn"), "wb") as f:
                f.write(evt_pkg)
        except Exception:
            pass

    npc_count = 0
    npc_bytes = 0
    for npc_id in sorted(all_npcs):
        if npc_id < 7:
            continue
        try:
            npc_pkg = pack_npc_actor(npc_id, rom)
            npc_count += 1
            npc_bytes += len(npc_pkg)
            with open(os.path.join(actors_dir, f"npc_{npc_id:03d}.ctn"), "wb") as f:
                f.write(npc_pkg)
        except Exception:
            pass

    ui_pkg = pack_ui_theme(rom, FONT8_PATH)
    with open(os.path.join(OUT_NATIVE_DIR, "ui_theme.ctn"), "wb") as f:
        f.write(ui_pkg)

    f8win_path = os.path.join(ROOT_DIR, "build", "extracted", "IMAI", "F8_WIN.TIM")
    port_pkg = pack_portraits(f8win_path)
    with open(os.path.join(OUT_NATIVE_DIR, "portraits.ctn"), "wb") as f:
        f.write(port_pkg)

    print(
        f"[CTN0] manifest={len(manifest):,d} B | ui={len(ui_pkg):,d} B | "
        f"maps={map_count} ({map_bytes/1048576:.2f} MiB) | "
        f"events={evt_count} ({evt_bytes/1048576:.2f} MiB) | "
        f"npcs={npc_count} ({npc_bytes/1048576:.2f} MiB) | plyrchr={len(plyrchr):,d} B"
    )


if __name__ == "__main__":
    main()
