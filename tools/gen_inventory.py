#!/usr/bin/env python3
"""
Generate complete PSX function inventory across SLUS_013.63 and all overlays,
plus the KOK.BIN Field Loop call tree starting from 0x800ADD64.
Output: docs/PORT_FUNCTION_INVENTORY.md
"""

import os
import re
import struct
import sys
from collections import Counter, deque

sys.path.insert(0, os.path.dirname(__file__))
from mips2c import KNOWN_SLUS_STUBS, discover_functions, lz16_decompress


def load_slus_core():
    path = "build/extracted/SLUS_013.63"
    with open(path, "rb") as f:
        raw = f.read()
    # PSX-EXE header is 0x800 bytes; text_start = 0x80034500
    # SLUS game core + PsyQ sits at 0x80034500..end
    return raw[0x800:], 0x80034500


def load_overlay(path):
    with open(path, "rb") as f:
        raw = f.read()
    if len(raw) >= 4:
        out_size = struct.unpack_from("<I", raw, 0)[0]
        # LZ16 overlay: header u32 is the decompressed size and decoding must reproduce it
        # exactly. Tiny headers (< 64 KiB) are code words of raw overlays, not sizes.
        if 0x10000 <= out_size < 0x400000:
            try:
                dec = lz16_decompress(raw)
                if len(dec) == out_size:
                    return dec, True
            except Exception:
                pass
    return raw, False


def analyze_binary(name, code, base_addr, extra_seeds=None):
    funcs, c_start, c_end = discover_functions(code, base_addr, extra_seeds=extra_seeds)
    # Build per-function call list & instruction count
    func_info = {}
    ext_calls = Counter()
    for addr, end_addr in sorted(funcs):
        n_insns = (end_addr - addr) // 4
        calls = []
        exts = []
        for pc in range(addr, end_addr, 4):
            off = pc - base_addr
            if off < 0 or off + 4 > len(code):
                continue
            insn = struct.unpack_from("<I", code, off)[0]
            op = (insn >> 26) & 0x3F
            if op == 0x03:  # JAL
                tgt = (pc & 0xF0000000) | ((insn & 0x03FFFFFF) << 2)
                if c_start <= tgt < c_end:
                    if tgt not in calls:
                        calls.append(tgt)
                else:
                    if tgt not in exts:
                        exts.append(tgt)
                    ext_calls[tgt] += 1
        func_info[addr] = {
            "insns": n_insns,
            "calls": calls,
            "exts": exts,
        }
    return {
        "name": name,
        "base": base_addr,
        "c_start": c_start,
        "c_end": c_end,
        "funcs": func_info,
        "ext_calls": ext_calls,
        "total_insns": sum(f["insns"] for f in func_info.values()),
    }


def main():
    slus_code, slus_base = load_slus_core()
    # Collect seeds from SLUS -> overlay and overlay -> SLUS
    slus_ovl_seeds = set()
    for i in range(len(slus_code) // 4):
        insn = struct.unpack_from("<I", slus_code, i * 4)[0]
        if ((insn >> 26) & 0x3F) == 0x03:
            pc = slus_base + i * 4
            tgt = (pc & 0xF0000000) | ((insn & 0x03FFFFFF) << 2)
            if 0x8009FC00 <= tgt < 0x80180000:
                slus_ovl_seeds.add(tgt)

    overlays = [
        ("KOK.BIN", "build/extracted/GAME1/KOK.BIN", "Field engine, maps, actors, event VM"),
        ("KAZ.BIN", "build/extracted/GAME1/KAZ.BIN", "World map (overworld)"),
        ("BTL.BIN", "build/extracted/GAME1/BTL.BIN", "ATB battle engine"),
        ("MENU.BIN", "build/extracted/GAME1/MENU.BIN", "Pause, items, equip, techs, status, config"),
        ("MINIGAME.BIN", "build/extracted/GAME2/MINIGAME.BIN", "Title screen, New Game/Continue, naming"),
        ("MOVIE.BIN", "build/extracted/GAME2/MOVIE.BIN", "FMV STR player"),
        ("MC_READ.BIN", "build/extracted/GAME2/MC_READ.BIN", "Memory Card load UI"),
        ("MC_WRITE.BIN", "build/extracted/GAME2/MC_WRITE.BIN", "Memory Card save UI"),
        ("MC_SYSTM.BIN", "build/extracted/GAME2/MC_SYSTM.BIN", "Memory Card system check/format"),
        ("K_NEW3.BIN", "build/extracted/GAME1/K_NEW3.BIN", "UNIDENTIFIED: not LZ16, header u32 0x7FFF1065, no code discovered (role unverified)"),
        ("OMAKE.BIN", "build/extracted/GAME2/OMAKE.BIN", "Extras (Theater, Art, Music, Dojo, Bestiary, etc.)"),
        ("STAFF.BIN", "build/extracted/GAME2/STAFF.BIN", "End credits / Staff roll"),
        ("SYSDEMO.BIN", "build/extracted/GAME2/SYSDEMO.BIN", "Attract / system demo"),
        ("WARP.BIN", "build/extracted/GAME2/WARP.BIN", "Time warp / gate sequence"),
    ]

    ovl_slus_seeds = set()
    ovl_codes = []
    for name, path, role in overlays:
        code, is_lz = load_overlay(path)
        ovl_codes.append((name, path, role, code, is_lz))
        for i in range(len(code) // 4):
            insn = struct.unpack_from("<I", code, i * 4)[0]
            if ((insn >> 26) & 0x3F) == 0x03:
                pc = 0x8009FC00 + i * 4
                tgt = (pc & 0xF0000000) | ((insn & 0x03FFFFFF) << 2)
                if 0x80035E90 <= tgt < 0x80060000:
                    ovl_slus_seeds.add(tgt)

    slus_info = analyze_binary("SLUS_013.63", slus_code, slus_base, extra_seeds=ovl_slus_seeds)
    ovl_infos = []
    for name, path, role, code, is_lz in ovl_codes:
        inf = analyze_binary(name, code, 0x8009FC00, extra_seeds=slus_ovl_seeds)
        inf["role"] = role
        inf["lz16"] = is_lz
        inf["raw_size"] = os.path.getsize(path)
        inf["dec_size"] = len(code)
        ovl_infos.append(inf)

    # Trace KOK call tree from real entries (0x8010D894 init, 0x800BEA34 main field entry)
    kok = next(i for i in ovl_infos if i["name"] == "KOK.BIN")
    entry = 0x800BEA34
    bfs_order = []
    visited = {entry}
    q = deque([(entry, 0)])
    while q:
        u, d = q.popleft()
        bfs_order.append((u, d))
        f = kok["funcs"].get(u)
        if not f:
            continue
        for v in f["calls"]:
            if v not in visited:
                visited.add(v)
                q.append((v, d + 1))

    # Build markdown report
    lines = [
        "# Chrono Trigger PSX -> N64 Native Port: Function Inventory",
        "",
        "Generated from `SLUS_013.63` and all 14 overlays in `build/extracted/`.",
        "Every function in the native port must map 1:1 to a PSX address below (with `/* MODULE 0x800xxxxx */`).",
        "",
        "## 1. Module Summary",
        "",
        "| Module | Format | Base..End | Functions | Instructions | Role |",
        "|---|---|---|---:|---:|---|",
        f"| `SLUS_013.63` | PSX-EXE | `0x{slus_info['c_start']:08X}..0x{slus_info['c_end']:08X}` | {len(slus_info['funcs'])} | {slus_info['total_insns']:,} | Core kernel, SNES bridge, CD/GPU/SPU/Pad wrappers, main loop |",
    ]
    total_funcs = len(slus_info["funcs"])
    total_insns = slus_info["total_insns"]
    for inf in ovl_infos:
        fmt = "LZ16" if inf["lz16"] else "Raw"
        lines.append(
            f"| `{inf['name']}` | {fmt} ({inf['dec_size']//1024} KiB) | `0x{inf['c_start']:08X}..0x{inf['c_end']:08X}` | {len(inf['funcs'])} | {inf['total_insns']:,} | {inf['role']} |"
        )
        total_funcs += len(inf["funcs"])
        total_insns += inf["total_insns"]
    lines.append(f"| **TOTAL** | — | — | **{total_funcs}** | **{total_insns:,}** | Full game |")
    lines.append("")

    # KOK Reachability & Call Tree
    lines += [
        f"## 2. `KOK.BIN` Field Engine Entry & Reachability (`0x{entry:08X}`)",
        "",
        f"- **Init entry** (called from `SLUS L_8003640C` at `slus_aot.c:489`): `0x8010D894`",
        f"- **Main field entry** (called from `SLUS L_8003640C` at `slus_aot.c:507`): `0x{entry:08X}`",
        f"- **Reachable functions via direct JAL from `0x{entry:08X}`**: {len(bfs_order)} / {len(kok['funcs'])} (rest are JALR/table callbacks such as event opcodes & actor/state handlers).",
        "",
        "### Top-Level Call Tree (Depth 0..3 from `0x800ADD64`)",
        "",
        "| Depth | Address | Insns | Direct KOK Calls | External SLUS/HAL Calls |",
        "|---:|---|---:|---|---|",
    ]
    for u, d in bfs_order:
        if d > 3:
            continue
        f = kok["funcs"].get(u, {"insns": 0, "calls": [], "exts": []})
        c_str = ", ".join(f"`0x{c:08X}`" for c in f["calls"][:6])
        if len(f["calls"]) > 6:
            c_str += f" (+{len(f['calls'])-6})"
        e_names = []
        for e in f["exts"][:5]:
            if e in KNOWN_SLUS_STUBS:
                e_names.append(f"`{KNOWN_SLUS_STUBS[e][1]}`")
            else:
                e_names.append(f"`0x{e:08X}`")
        if len(f["exts"]) > 5:
            e_names.append(f"+{len(f['exts'])-5}")
        lines.append(f"| {d} | `0x{u:08X}` | {f['insns']} | {c_str or '—'} | {', '.join(e_names) or '—'} |")

    lines += [
        "",
        "## 3. External `SLUS` / PsyQ Functions Called by `KOK.BIN`",
        "",
        "| Address | Call Sites | Category / Name | Native N64 HAL / Port Target |",
        "|---|---:|---|---|",
    ]
    for addr, cnt in kok["ext_calls"].most_common():
        if addr in KNOWN_SLUS_STUBS:
            cat, nm = KNOWN_SLUS_STUBS[addr]
            label = f"{cat}: `{nm}`"
        elif addr < 0x80048000:
            label = "SLUS Game Core / SNES Bridge"
        elif 0x80048000 <= addr < 0x8004AA00:
            label = "SPU (`libspu`)"
        elif 0x8004AA00 <= addr < 0x8004B600:
            label = "Kernel / C (`libc`)"
        elif 0x8004B600 <= addr < 0x8004C000:
            label = "Pad / MemCard"
        elif 0x8004C000 <= addr < 0x80051000:
            label = "CD-ROM (`libcd`)"
        elif 0x80051000 <= addr < 0x80056400:
            label = "GPU (`libgpu`/`libgte`)"
        else:
            label = "Kernel / Events / Heap"
        lines.append(f"| `0x{addr:08X}` | {cnt} | {label} | — |")

    os.makedirs("docs", exist_ok=True)
    out_path = "docs/PORT_FUNCTION_INVENTORY.md"
    with open(out_path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    print(f"Wrote {out_path}: {total_funcs} functions, {total_insns:,} insns across 15 modules.")


if __name__ == "__main__":
    main()
