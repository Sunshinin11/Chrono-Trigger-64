#!/usr/bin/env python3
"""
Native C Translator for Chrono Trigger PSX (SLUS_013.63 + KOK.BIN) -> N64.
Generates direct native C functions operating on g_ct (zero psx_ram, zero psx_vram,
zero PSX_TICK_INSN, zero psx_dispatch_call, zero DSO).
Output goes to build/generated/ (gitignored).
"""

import argparse
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(__file__))
from mips2c import KNOWN_SLUS_STUBS, OVERRIDDEN_SLUS_FUNCS, discover_functions, lz16_decompress, s16

# SNES bridge functions in SLUS that are inlined at call sites for 60 fps
INLINED_SNES_HELPERS = {
    0x8003A610: "ct_wr16(r[4], (uint16_t)(ct_rd8(r[5]) | (ct_rd8(r[5] + 1) << 8)));",
    0x8003A6A4: "ct_wr8(r[5], (uint8_t)r[4]); ct_wr8(r[5] + 1, (uint8_t)(r[4] >> 8));",
    0x8003A730: "{ uint16_t _v = (uint16_t)((ct_rd8(r[4]) | (ct_rd8(r[4] + 1) << 8)) + 1); ct_wr8(r[4], (uint8_t)_v); ct_wr8(r[4] + 1, (uint8_t)(_v >> 8)); }",
    0x8003A778: "ct_snes_sec();",
    0x8003A794: "ct_snes_clc();",
    0x8003B150: "ct_snes_cmp8((uint8_t)ct_rd8(r[4]), (uint8_t)r[5]);",
}

NATIVE_HAL_TARGETS = set(KNOWN_SLUS_STUBS.keys()) | OVERRIDDEN_SLUS_FUNCS | {
    0x80051614, 0x80053030, 0x80055DAC, 0x80055E6C, 0x80055EAC,
    0x80055EEC, 0x80055F0C, 0x80055FDC, 0x8005600C, 0x8005607C,
    0x800560BC, 0x800561DC, 0x80053E54, 0x800557E4, 0x800558D0,
    # PSX SPU / AKAO audio driver (replaced by N64 mixer in Audio phase)
    0x80040ED4, 0x8003FD90, 0x800410B4,
    # Boot mode 255/253 (MOVIE/STAFF) & ROGO splash -> redirect to KOK field for 60fps proof
    0x80036714, 0x80036460, 0x80039238,
}


def translate_insn_native(insn, pc):
    op = (insn >> 26) & 0x3F
    rs = (insn >> 21) & 0x1F
    rt = (insn >> 16) & 0x1F
    rd = (insn >> 11) & 0x1F
    sh = (insn >> 6) & 0x1F
    fn = insn & 0x3F
    imm = insn & 0xFFFF
    simm = s16(imm)

    def R(x):
        return "0U" if x == 0 else f"r[{x}]"

    def W(x, expr):
        if x == 0:
            return ""
        return f"r[{x}] = ({expr});"

    if insn == 0:
        return "/* nop */", None

    if op == 0x00:
        if fn == 0x00: return W(rd, f"{R(rt)} << {sh}"), None
        if fn == 0x02: return W(rd, f"{R(rt)} >> {sh}"), None
        if fn == 0x03: return W(rd, f"(uint32_t)((int32_t){R(rt)} >> {sh})"), None
        if fn == 0x04: return W(rd, f"{R(rt)} << ({R(rs)} & 31U)"), None
        if fn == 0x06: return W(rd, f"{R(rt)} >> ({R(rs)} & 31U)"), None
        if fn == 0x07: return W(rd, f"(uint32_t)((int32_t){R(rt)} >> ({R(rs)} & 31U))"), None
        if fn == 0x08:
            if rs == 31:
                return ("RET",), ("RET",)
            return ("JR", rs), ("JR", rs)
        if fn == 0x09:
            return ("JALR", rs, rd), ("JALR", rs, rd)
        if fn == 0x0C: return "/* syscall */", None
        if fn == 0x0D: return "/* break */", None
        if fn == 0x10: return W(rd, "g_ct_regs.hi"), None
        if fn == 0x11: return f"g_ct_regs.hi = {R(rs)};", None
        if fn == 0x12: return W(rd, "g_ct_regs.lo"), None
        if fn == 0x13: return f"g_ct_regs.lo = {R(rs)};", None
        if fn == 0x18:
            return f"{{ int64_t _p = (int64_t)(int32_t){R(rs)} * (int64_t)(int32_t){R(rt)}; g_ct_regs.lo = (uint32_t)_p; g_ct_regs.hi = (uint32_t)((uint64_t)_p >> 32); }}", None
        if fn == 0x19:
            return f"{{ uint64_t _p = (uint64_t){R(rs)} * (uint64_t){R(rt)}; g_ct_regs.lo = (uint32_t)_p; g_ct_regs.hi = (uint32_t)(_p >> 32); }}", None
        if fn == 0x1A:
            return f"{{ int32_t _d = (int32_t){R(rt)}; if (_d) {{ g_ct_regs.lo = (uint32_t)((int32_t){R(rs)} / _d); g_ct_regs.hi = (uint32_t)((int32_t){R(rs)} % _d); }} }}", None
        if fn == 0x1B:
            return f"{{ uint32_t _d = {R(rt)}; if (_d) {{ g_ct_regs.lo = {R(rs)} / _d; g_ct_regs.hi = {R(rs)} % _d; }} }}", None
        if fn in (0x20, 0x21): return W(rd, f"{R(rs)} + {R(rt)}"), None
        if fn in (0x22, 0x23): return W(rd, f"{R(rs)} - {R(rt)}"), None
        if fn == 0x24: return W(rd, f"{R(rs)} & {R(rt)}"), None
        if fn == 0x25: return W(rd, f"{R(rs)} | {R(rt)}"), None
        if fn == 0x26: return W(rd, f"{R(rs)} ^ {R(rt)}"), None
        if fn == 0x27: return W(rd, f"~({R(rs)} | {R(rt)})"), None
        if fn == 0x2A: return W(rd, f"((int32_t){R(rs)} < (int32_t){R(rt)}) ? 1U : 0U"), None
        if fn == 0x2B: return W(rd, f"({R(rs)} < {R(rt)}) ? 1U : 0U"), None
        return f"/* unhandled SPECIAL 0x{fn:02X} @ 0x{pc:08X} */", None

    if op == 0x01:
        cond = {
            0x00: f"(int32_t){R(rs)} < 0",
            0x01: f"(int32_t){R(rs)} >= 0",
            0x10: f"(int32_t){R(rs)} < 0",
            0x11: f"(int32_t){R(rs)} >= 0",
        }.get(rt)
        if cond is None:
            return f"/* unhandled REGIMM 0x{rt:02X} @ 0x{pc:08X} */", None
        tgt = pc + 4 + simm * 4
        return ("BR", cond, tgt, rt in (0x10, 0x11)), ("BR",)

    if op == 0x02:
        tgt = (pc & 0xF0000000) | ((insn & 0x03FFFFFF) << 2)
        return ("J", tgt), ("J",)
    if op == 0x03:
        tgt = (pc & 0xF0000000) | ((insn & 0x03FFFFFF) << 2)
        return ("JAL", tgt), ("JAL",)
    if op == 0x04: return ("BR", f"{R(rs)} == {R(rt)}", pc + 4 + simm * 4, False), ("BR",)
    if op == 0x05: return ("BR", f"{R(rs)} != {R(rt)}", pc + 4 + simm * 4, False), ("BR",)
    if op == 0x06: return ("BR", f"(int32_t){R(rs)} <= 0", pc + 4 + simm * 4, False), ("BR",)
    if op == 0x07: return ("BR", f"(int32_t){R(rs)} > 0", pc + 4 + simm * 4, False), ("BR",)

    if op in (0x08, 0x09): return W(rt, f"{R(rs)} + {simm}"), None
    if op == 0x0A: return W(rt, f"((int32_t){R(rs)} < {simm}) ? 1U : 0U"), None
    if op == 0x0B: return W(rt, f"({R(rs)} < (uint32_t){simm}) ? 1U : 0U"), None
    if op == 0x0C: return W(rt, f"{R(rs)} & 0x{imm:04X}U"), None
    if op == 0x0D: return W(rt, f"{R(rs)} | 0x{imm:04X}U"), None
    if op == 0x0E: return W(rt, f"{R(rs)} ^ 0x{imm:04X}U"), None
    if op == 0x0F: return W(rt, f"0x{imm:04X}0000U"), None

    if op == 0x20: return W(rt, f"(uint32_t)(int32_t)(int8_t)ct_rd8({R(rs)} + {simm})"), None
    if op == 0x21: return W(rt, f"(uint32_t)(int32_t)(int16_t)ct_rd16({R(rs)} + {simm})"), None
    if op == 0x22: return W(rt, f"ct_lwl({R(rt)}, {R(rs)} + {simm})"), None
    if op == 0x23: return W(rt, f"ct_rd32({R(rs)} + {simm})"), None
    if op == 0x24: return W(rt, f"ct_rd8({R(rs)} + {simm})"), None
    if op == 0x25: return W(rt, f"ct_rd16({R(rs)} + {simm})"), None
    if op == 0x26: return W(rt, f"ct_lwr({R(rt)}, {R(rs)} + {simm})"), None
    if op == 0x28: return f"ct_wr8({R(rs)} + {simm}, (uint8_t){R(rt)});", None
    if op == 0x29: return f"ct_wr16({R(rs)} + {simm}, (uint16_t){R(rt)});", None
    if op == 0x2A: return f"ct_swl({R(rs)} + {simm}, {R(rt)});", None
    if op == 0x2B: return f"ct_wr32({R(rs)} + {simm}, {R(rt)});", None
    if op == 0x2E: return f"ct_swr({R(rs)} + {simm}, {R(rt)});", None

    return f"/* unhandled OP 0x{op:02X} @ 0x{pc:08X} */", None


def emit_native_module(name, code, base_addr, out_c, out_h, all_known_funcs, extra_seeds=None):
    funcs, c_start, c_end = discover_functions(code, base_addr, extra_seeds=extra_seeds)
    func_set = {s for s, _ in funcs}

    cross_seeds = set(extra_seeds or [])
    for f_start, f_end in funcs:
        for i in range((f_start - base_addr) // 4, (f_end - base_addr) // 4):
            insn = struct.unpack_from("<I", code, i * 4)[0]
            pc = base_addr + i * 4
            op = (insn >> 26) & 0x3F
            tgt = None
            if op in (0x01, 0x04, 0x05, 0x06, 0x07):
                tgt = pc + 4 + s16(insn & 0xFFFF) * 4
            elif op == 0x02:
                tgt = (pc & 0xF0000000) | ((insn & 0x03FFFFFF) << 2)
            if tgt is not None and c_start <= tgt < c_end and not (f_start <= tgt < f_end) and tgt not in func_set:
                cross_seeds.add(tgt)
    if cross_seeds - set(extra_seeds or []):
        funcs, c_start, c_end = discover_functions(code, base_addr, extra_seeds=cross_seeds)
        func_set = {s for s, _ in funcs}

    rdata_ptrs = set()
    for off in range(0, max(0, c_start - base_addr), 4):
        w = struct.unpack_from("<I", code, off)[0]
        if c_start <= w < c_end and (w & 3) == 0:
            rdata_ptrs.add(w)

    def call_expr(tgt):
        if tgt in INLINED_SNES_HELPERS:
            return INLINED_SNES_HELPERS[tgt]
        if tgt in NATIVE_HAL_TARGETS:
            return f"ct_native_call(0x{tgt:08X}U);"
        if tgt in func_set:
            return f"{name}_fn_{tgt:08X}();"
        if tgt in all_known_funcs:
            mod = all_known_funcs[tgt]
            return f"{mod}_fn_{tgt:08X}();"
        return f"ct_native_call(0x{tgt:08X}U);"

    lines_h = [
        f"#ifndef NATIVE_{name.upper()}_H",
        f"#define NATIVE_{name.upper()}_H",
        '#include "hal/hal_native_rt.h"',
        "",
    ]
    for f_start, _ in funcs:
        lines_h.append(f"void {name}_fn_{f_start:08X}(void);")
    lines_h.append("#endif")

    lines_c = [
        f"/* Auto-generated native C from {name.upper()} (zero psx_ram/psx_vram/DSO) */",
        f'#include "{os.path.basename(out_h)}"',
        '#include "slus_native.h"' if name != "slus" else '#include "kok_native.h"',
        "",
    ]

    for f_start, f_end in funcs:
        lines_c.append(f"/* {name.upper()} 0x{f_start:08X} */")
        lines_c.append(f"void {name}_fn_{f_start:08X}(void) {{")
        lines_c.append("    uint32_t * const r = g_ct_regs.r;")
        lines_c.append("    r[0] = 0;")

        labels = {p for p in rdata_ptrs if f_start <= p < f_end}
        i_s = (f_start - base_addr) // 4
        i_e = (f_end - base_addr) // 4
        for i in range(i_s, i_e):
            insn = struct.unpack_from("<I", code, i * 4)[0]
            pc = base_addr + i * 4
            op = (insn >> 26) & 0x3F
            if op in (0x01, 0x04, 0x05, 0x06, 0x07):
                tgt = pc + 4 + s16(insn & 0xFFFF) * 4
                if f_start <= tgt < f_end:
                    labels.add(tgt)
            elif op == 0x02:
                tgt = (pc & 0xF0000000) | ((insn & 0x03FFFFFF) << 2)
                if f_start <= tgt < f_end:
                    labels.add(tgt)

        i = i_s
        while i < i_e:
            pc = base_addr + i * 4
            if pc in labels:
                lines_c.append(f"L_{pc:08X}:;")
            insn = struct.unpack_from("<I", code, i * 4)[0]
            stmt, ctrl = translate_insn_native(insn, pc)

            if ctrl is None:
                if stmt:
                    lines_c.append(f"    {stmt}")
                i += 1
                continue

            ds_pc = pc + 4
            ds_stmt = "/* end */"
            if i + 1 < i_e:
                ds_insn = struct.unpack_from("<I", code, (i + 1) * 4)[0]
                ds_raw, ds_ctrl = translate_insn_native(ds_insn, ds_pc)
                ds_stmt = ds_raw if ds_ctrl is None else f"/* ds branch hazard @ 0x{ds_pc:08X} */"

            kind = stmt[0]
            if kind == "RET":
                lines_c.append(f"    {ds_stmt}")
                lines_c.append("    return;")
            elif kind == "JR":
                rs = stmt[1]
                sw_cases = sorted(p for p in rdata_ptrs if f_start <= p < f_end)
                if sw_cases:
                    cases_str = " ".join(f"case 0x{p:08X}U: goto L_{p:08X};" for p in sw_cases)
                    lines_c.append(f"    {{ uint32_t _tgt = r[{rs}]; {ds_stmt} switch (_tgt) {{ {cases_str} default: ct_native_call(_tgt); return; }} }}")
                else:
                    lines_c.append(f"    {{ uint32_t _tgt = r[{rs}]; {ds_stmt} ct_native_call(_tgt); return; }}")
            elif kind == "JALR":
                rs, rd = stmt[1], stmt[2]
                lines_c.append(f"    {{ uint32_t _tgt = r[{rs}]; r[{rd}] = 0x{pc+8:08X}U; {ds_stmt} ct_native_call(_tgt); }}")
            elif kind == "J":
                tgt = stmt[1]
                lines_c.append(f"    {ds_stmt}")
                if f_start <= tgt < f_end:
                    lines_c.append(f"    goto L_{tgt:08X};")
                else:
                    lines_c.append(f"    {call_expr(tgt)} return;")
            elif kind == "JAL":
                tgt = stmt[1]
                lines_c.append(f"    r[31] = 0x{pc+8:08X}U;")
                lines_c.append(f"    {ds_stmt}")
                if tgt == 0x8004AAEC:
                    lines_c.append("    { ct_jmpbuf_t *_jb = ct_get_jmpbuf(r[4]); _jb->saved = g_ct_regs; int _jr = setjmp(_jb->jb); if (_jr != 0) { g_ct_regs = _jb->saved; } r[2] = (uint32_t)_jr; }")
                else:
                    lines_c.append(f"    {call_expr(tgt)}")
            elif kind == "BR":
                cond, tgt, link = stmt[1], stmt[2], stmt[3]
                if link:
                    lines_c.append(f"    r[31] = 0x{pc+8:08X}U;")
                lines_c.append(f"    {{ int _taken = ({cond}); {ds_stmt} if (_taken) {{")
                if f_start <= tgt < f_end:
                    lines_c.append(f"        goto L_{tgt:08X};")
                else:
                    lines_c.append(f"        {call_expr(tgt)} return;")
                lines_c.append("    } }")
            i += 1 if (ds_pc in labels) else 2

        if i >= i_e and f_end in func_set:
            lines_c.append(f"    {name}_fn_{f_end:08X}();")
        lines_c.append("}\n")

    def write_if_changed(path, text):
        if os.path.exists(path):
            with open(path, "r", encoding="utf-8") as rf:
                if rf.read() == text:
                    return
        with open(path, "w", encoding="utf-8") as wf:
            wf.write(text)

    os.makedirs(os.path.dirname(out_c), exist_ok=True)
    write_if_changed(out_h, "\n".join(lines_h))

    if name == "kok":
        # Split KOK into 8 parallel compilation units so make -j8 compiles in ~5s
        hdr_lines = lines_c[:4]
        fn_blocks = "\n".join(lines_c[4:]).split("/* KOK ")
        fn_blocks = ["/* KOK " + b for b in fn_blocks if b.strip()]
        chunk = (len(fn_blocks) + 7) // 8
        for k in range(8):
            part_path = out_c.replace(".c", f"_{k}.c")
            part_blocks = fn_blocks[k * chunk : (k + 1) * chunk]
            write_if_changed(part_path, "\n".join(hdr_lines) + "\n" + "\n".join(part_blocks))
    else:
        write_if_changed(out_c, "\n".join(lines_c))
    return funcs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=r"build\generated")
    args = ap.parse_args()

    with open(r"build\extracted\SLUS_013.63", "rb") as f:
        slus_core = f.read()[0x800 : 0x800 + 0x13B00]
    with open(r"build\extracted\GAME1\KOK.BIN", "rb") as f:
        kok_code = lz16_decompress(f.read())

    # Collect seeds
    slus_seeds = {0x80035E98, 0x80035F54, 0x800363B8}
    kok_seeds = {0x8010D894, 0x800BEA34}
    for i in range(len(slus_core) // 4):
        insn = struct.unpack_from("<I", slus_core, i * 4)[0]
        if ((insn >> 26) & 0x3F) in (0x02, 0x03):
            pc = 0x80034500 + i * 4
            tgt = (pc & 0xF0000000) | ((insn & 0x03FFFFFF) << 2)
            if 0x8009FC00 <= tgt <= 0x80120000:
                kok_seeds.add(tgt)
    for i in range(len(kok_code) // 4):
        insn = struct.unpack_from("<I", kok_code, i * 4)[0]
        if ((insn >> 26) & 0x3F) in (0x02, 0x03):
            pc = 0x8009FC00 + i * 4
            tgt = (pc & 0xF0000000) | ((insn & 0x03FFFFFF) << 2)
            if 0x80035E90 <= tgt < 0x80048000:
                slus_seeds.add(tgt)

    slus_funcs_list, _, _ = discover_functions(slus_core, 0x80034500, extra_seeds=slus_seeds)
    kok_funcs_list, _, _ = discover_functions(kok_code, 0x8009FC00, extra_seeds=kok_seeds)

    all_known = {}
    for s, _ in slus_funcs_list:
        all_known[s] = "slus"
    for s, _ in kok_funcs_list:
        all_known[s] = "kok"

    slus_funcs = emit_native_module(
        "slus", slus_core, 0x80034500,
        os.path.join(args.out, "slus_native.c"),
        os.path.join(args.out, "slus_native.h"),
        all_known, extra_seeds=slus_seeds,
    )
    kok_funcs = emit_native_module(
        "kok", kok_code, 0x8009FC00,
        os.path.join(args.out, "kok_native.c"),
        os.path.join(args.out, "kok_native.h"),
        all_known, extra_seeds=kok_seeds,
    )

    # Emit indirect dispatch switch (replaces hash table for JALR)
    disp_lines = [
        "/* Auto-generated indirect JALR dispatch for native SLUS+KOK */",
        '#include "slus_native.h"',
        '#include "kok_native.h"',
        "",
        "void ct_indirect_dispatch(uint32_t addr) {",
        "    switch (addr) {",
    ]
    for s, _ in slus_funcs:
        if s not in NATIVE_HAL_TARGETS and s not in INLINED_SNES_HELPERS:
            disp_lines.append(f"        case 0x{s:08X}U: slus_fn_{s:08X}(); return;")
    for s, _ in kok_funcs:
        disp_lines.append(f"        case 0x{s:08X}U: kok_fn_{s:08X}(); return;")
    disp_lines += [
        "        default: ct_unresolved_call(addr); return;",
        "    }",
        "}",
    ]
    with open(os.path.join(args.out, "ct_indirect_dispatch.c"), "w", encoding="utf-8") as f:
        f.write("\n".join(disp_lines) + "\n")

    print(f"Generated native C: SLUS={len(slus_funcs)} funcs, KOK={len(kok_funcs)} funcs")


if __name__ == "__main__":
    main()
