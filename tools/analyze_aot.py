#!/usr/bin/env python3
"""
Analyze MIPS R3000A AOT coverage for Chrono Trigger PSX overlays (KOK.BIN, KAZ.BIN).
Counts functions, instructions, opcodes, JALR indirect calls, COP2/GTE, unaligned loads/stores,
delay-slot hazards, self-modifying code, and calls into SLUS_013.63 PsyQ/system stubs.
"""

import struct
from collections import Counter, defaultdict

def lz16_decompress(data):
    out_size = struct.unpack_from("<I", data, 0)[0]
    out = bytearray()
    pos = 4
    while len(out) < out_size and pos + 2 <= len(data):
        ctrl = struct.unpack_from("<H", data, pos)[0]
        pos += 2
        for bit in range(8):
            if len(out) >= out_size or pos + 2 > len(data):
                break
            val = struct.unpack_from("<H", data, pos)[0]
            pos += 2
            if ctrl & (1 << bit):
                out.extend(struct.pack("<H", val))
            else:
                dist = (val >> 5) * 2
                length = ((val & 31) + 2) * 2
                for _ in range(length):
                    out.append(out[-dist] if 0 < dist <= len(out) else 0)
    return bytes(out[:out_size])

SPECIAL_NAMES = {
    0x00: "SLL", 0x02: "SRL", 0x03: "SRA", 0x04: "SLLV", 0x06: "SRLV", 0x07: "SRAV",
    0x08: "JR", 0x09: "JALR", 0x0C: "SYSCALL", 0x0D: "BREAK",
    0x10: "MFHI", 0x11: "MTHI", 0x12: "MFLO", 0x13: "MTLO",
    0x18: "MULT", 0x19: "MULTU", 0x1A: "DIV", 0x1B: "DIVU",
    0x20: "ADD", 0x21: "ADDU", 0x22: "SUB", 0x23: "SUBU",
    0x24: "AND", 0x25: "OR", 0x26: "XOR", 0x27: "NOR",
    0x2A: "SLT", 0x2B: "SLTU",
}

OP_NAMES = {
    0x01: "REGIMM", 0x02: "J", 0x03: "JAL", 0x04: "BEQ", 0x05: "BNE",
    0x06: "BLEZ", 0x07: "BGTZ", 0x08: "ADDI", 0x09: "ADDIU",
    0x0A: "SLTI", 0x0B: "SLTIU", 0x0C: "ANDI", 0x0D: "ORI", 0x0E: "XORI", 0x0F: "LUI",
    0x10: "COP0", 0x12: "COP2(GTE)",
    0x20: "LB", 0x21: "LH", 0x22: "LWL", 0x23: "LW", 0x24: "LBU", 0x25: "LHU", 0x26: "LWR",
    0x28: "SB", 0x29: "SH", 0x2A: "SWL", 0x2B: "SW", 0x2E: "SWR",
    0x32: "LWC2(GTE)", 0x3A: "SWC2(GTE)",
}

def classify_slus_stub(addr):
    if 0x80048000 <= addr < 0x8004AA00:
        return "SPU"
    if 0x8004AA00 <= addr < 0x8004B600:
        return "Kernel/C (libc/BIOS)"
    if 0x8004B600 <= addr < 0x8004C000:
        return "Pad/MemCard"
    if 0x8004C000 <= addr < 0x80051000:
        return "CD-ROM (libcd)"
    if 0x80051000 <= addr < 0x80056400:
        return "GPU (libgpu/VSync)"
    if 0x80056400 <= addr < 0x80058000:
        return "Kernel/Events/Heap"
    if 0x8003B700 <= addr < 0x80040000:
        return "Game CD/FrameSvc"
    if 0x80038000 <= addr < 0x8003B700:
        return "Game Core/SNES Bridge"
    return "Game Core/Other"

def is_branch_or_jump(insn):
    op = (insn >> 26) & 0x3F
    if op in (0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07):
        return True
    if op == 0x00 and (insn & 0x3F) in (0x08, 0x09):
        return True
    return False

def analyze_overlay(name, path, base_addr=0x8009FC30):
    with open(path, "rb") as f:
        raw = f.read()
    code = lz16_decompress(raw)
    # Trim trailing data after code if needed; scan all 32-bit words, but also identify code region
    # Find last JR RA (0x03E00008) to estimate code_end
    n_words = len(code) // 4
    last_jr_ra = 0
    for i in range(n_words):
        if struct.unpack_from("<I", code, i * 4)[0] == 0x03E00008:
            last_jr_ra = i + 2
    code_words = min(n_words, max(last_jr_ra, 1024))

    opcodes = Counter()
    jal_internal = set()
    jal_external = Counter()
    jalr_sites = []
    unaligned_ops = Counter()
    gte_ops = 0
    branch_in_delay = 0
    smc_suspects = 0
    prologues = set()

    for i in range(code_words):
        insn = struct.unpack_from("<I", code, i * 4)[0]
        pc = base_addr + i * 4
        op = (insn >> 26) & 0x3F
        if op == 0x00:
            fn = insn & 0x3F
            op_name = SPECIAL_NAMES.get(fn, f"SPEC_0x{fn:02X}")
            opcodes[op_name] += 1
            if fn == 0x09:
                jalr_sites.append(pc)
        else:
            op_name = OP_NAMES.get(op, f"OP_0x{op:02X}")
            opcodes[op_name] += 1
            if op == 0x03:  # JAL
                target = (pc & 0xF0000000) | ((insn & 0x03FFFFFF) << 2)
                if base_addr <= target < base_addr + code_words * 4:
                    jal_internal.add(target)
                else:
                    jal_external[target] += 1
            elif op in (0x22, 0x26, 0x2A, 0x2E):  # LWL, LWR, SWL, SWR
                unaligned_ops[op_name] += 1
            elif op in (0x12, 0x32, 0x3A):  # COP2 / GTE
                gte_ops += 1

        # Check prologue: addiu sp, sp, -N (0x27BDxxxx with bit15=1)
        if (insn & 0xFFFF8000) == 0x27BD8000:
            prologues.add(pc)

        # Check branch in delay slot
        if is_branch_or_jump(insn) and i + 1 < code_words:
            next_insn = struct.unpack_from("<I", code, (i + 1) * 4)[0]
            if is_branch_or_jump(next_insn):
                branch_in_delay += 1

    all_funcs = jal_internal | prologues
    by_cat = defaultdict(list)
    for addr, cnt in sorted(jal_external.items()):
        by_cat[classify_slus_stub(addr)].append((addr, cnt))

    print(f"=== {name} (blob0={len(code):,} B, code_region={code_words*4:,} B, {code_words:,} insns) ===")
    print(f"  Functions: {len(all_funcs)} (JAL internal targets={len(jal_internal)}, SP-frame prologues={len(prologues)})")
    print(f"  Unique opcodes: {len(opcodes)} | Top 10: {opcodes.most_common(10)}")
    print(f"  Indirect calls (JALR): {len(jalr_sites)}")
    print(f"  GTE (COP2/LWC2/SWC2) ops: {gte_ops}")
    print(f"  Unaligned load/store (LWL/LWR/SWL/SWR): {dict(unaligned_ops)}")
    print(f"  Branch-in-delay-slot hazards: {branch_in_delay}")
    print(f"  External calls into SLUS_013.63 ({len(jal_external)} unique targets):")
    for cat, items in sorted(by_cat.items()):
        tot_calls = sum(c for _, c in items)
        sample = ", ".join(f"0x{a:08X}({c})" for a, c in items[:8])
        more = f" ... +{len(items)-8}" if len(items) > 8 else ""
        print(f"    {cat:22s}: {len(items):3d} funcs, {tot_calls:4d} calls | {sample}{more}")
    print()

if __name__ == "__main__":
    analyze_overlay("KOK.BIN", r"build\extracted\GAME1\KOK.BIN")
    analyze_overlay("KAZ.BIN", r"build\extracted\GAME1\KAZ.BIN")
