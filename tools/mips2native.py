#!/usr/bin/env python3
"""
Native C Translator for Chrono Trigger PSX (SLUS_013.63 + KOK.BIN) -> N64.
Generates direct native C functions operating on g_ct (zero psx_ram, zero psx_vram,
zero PSX_TICK_INSN, zero psx_dispatch_call, zero DSO).
Output goes to build/generated/ (gitignored).
"""

import argparse
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(__file__))
from mips2c import KNOWN_SLUS_STUBS, OVERRIDDEN_SLUS_FUNCS, discover_functions, lz16_decompress, s16

# No call-site inlining: the lifted SNES-bridge helpers also leave results in v0/v1 that
# callers may read, so inlining them is only valid after a per-helper equivalence proof.
INLINED_SNES_HELPERS = {}

# Overlay modules generated natively: (name, disc file, LZ16?, number of C parts, enum id)
OVERLAYS = [
    ("kok",      "build/extracted/GAME1/KOK.BIN",      True,  8, "CT_OVL_KOK"),
    ("minigame", "build/extracted/GAME2/MINIGAME.BIN", True,  4, "CT_OVL_MINIGAME"),
    ("movie",    "build/extracted/GAME2/MOVIE.BIN",    False, 1, "CT_OVL_MOVIE"),
    ("mc_read",  "build/extracted/GAME2/MC_READ.BIN",  False, 1, "CT_OVL_MC_READ"),
    ("mc_write", "build/extracted/GAME2/MC_WRITE.BIN", False, 1, "CT_OVL_MC_WRITE"),
    ("mc_systm", "build/extracted/GAME2/MC_SYSTM.BIN", False, 1, "CT_OVL_MC_SYSTM"),
    ("menu",     "build/extracted/GAME1/MENU.BIN",     True,  8, "CT_OVL_MENU"),
    ("kaz",      "build/extracted/GAME1/KAZ.BIN",      True,  8, "CT_OVL_KAZ"),
    ("warp",     "build/extracted/GAME2/WARP.BIN",     False, 2, "CT_OVL_WARP"),
    ("omake",    "build/extracted/GAME2/OMAKE.BIN",    False, 2, "CT_OVL_OMAKE"),
    ("staff",    "build/extracted/GAME2/STAFF.BIN",    False, 2, "CT_OVL_STAFF"),
    ("sysdemo",  "build/extracted/GAME2/SYSDEMO.BIN",  False, 1, "CT_OVL_SYSDEMO"),
    ("btl",      "build/extracted/GAME1/BTL.BIN",      True,  8, "CT_OVL_BTL"),
]
# Every overlay on disc is scanned for JAL targets into SLUS, so the SLUS function set is complete.
SCAN_OVERLAYS = [
    ("build/extracted/GAME1/KOK.BIN", True), ("build/extracted/GAME1/KAZ.BIN", True),
    ("build/extracted/GAME1/BTL.BIN", True), ("build/extracted/GAME1/MENU.BIN", True),
    ("build/extracted/GAME2/MINIGAME.BIN", True), ("build/extracted/GAME2/MOVIE.BIN", False),
    ("build/extracted/GAME2/MC_READ.BIN", False),
    ("build/extracted/GAME2/MC_WRITE.BIN", False),
    ("build/extracted/GAME2/MC_SYSTM.BIN", False),
    ("build/extracted/GAME2/WARP.BIN", False), ("build/extracted/GAME2/OMAKE.BIN", False),
    ("build/extracted/GAME2/STAFF.BIN", False), ("build/extracted/GAME2/SYSDEMO.BIN", False),
]

# Hardware/BIOS layer replaced by hal_psyq.c: everything above the lifted game core
# (0x80047F30 and up = PsyQ libgpu/libcd/libspu/libpad/libc/BIOS) plus the CD/frame
# functions the oracle runtime overrides. Lifted game code (0x80035E90..0x80047F2F) is never
# a HAL target: it is called directly.
HAL_RANGE_START = 0x8004AADC   # libspu inteira (0x80047F30..0x8004AAD8) e codigo do jogo, compilado nativamente; a partir daqui: BIOS/libc/CD/GPU
HAL_OVERRIDES = {0x8003B7E0, 0x8003B7E8, 0x8003BB6C, 0x8003BB74}
# Funcoes do SLUS acima de HAL_RANGE_START que sao so calculo (sem hardware, sem BIOS): traduzidas pelo gerador em vez de
# virarem servico do HAL. Faixas dentro do miolo (0x80034500..0x8004B4FF) e enderecos soltos alem dele.
LIFT_RANGES = [(0x8004B45C, 0x8004B4CC)]            # memmove (libc)
LIFT_EXTRA = {
    0x8004E65C,  # CdPosToInt (BCD mm:ss:ff -> setor)
    0x80050C4C,  # CdIntToPos (setor -> BCD mm:ss:ff)
    0x80051910,  # chamada por ponteiro de funcao da tabela de callbacks (libapi)
    0x80052668, 0x80052984,   # libc: formatacao (printf-like) e lista de primitivos
    0x80053E54, 0x80053ED4, 0x8005439C, 0x80054434, 0x800544CC,   # libgpu: montagem de pacotes de rect/ponto
    0x8005603C, 0x800560FC, 0x8005614C,   # libgpu: SetPolyF3 / SetLineF2 / pacote de mover area
    0x800571BC, 0x80057310, 0x8005788C,   # libgte/libc: raiz quadrada, contagem de bits, divisao com tabela (ratan2)
    0x8005743C, 0x80057AEC,               # libgte: raiz quadrada inteira e contagem de zeros (so usam LZCS/LZCR do GTE)
}
SLUS_CORE_END = 0x8004B500   # fim do miolo do SLUS que o gerador sempre traduz inteiro


def _lifted(a):
    return a in LIFT_EXTRA or any(lo <= a < hi for lo, hi in LIFT_RANGES)


class _HalSet:
    def __contains__(self, a):
        return (a >= HAL_RANGE_START and not _lifted(a)) or a in HAL_OVERRIDES


NATIVE_HAL_TARGETS = _HalSet()
OVL_RELOAD_FUNCS = {0x80039C28}   # entrada de batalha: carrega BTL.BIN, roda a batalha e recarrega KOK.BIN
# servicos PsyQ com funcao direta (sem despacho por endereco): addr -> nome em hal_native_rt.c
DIRECT_PSYQ = {}
try:
    for _l in open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'psyq_direct.txt')):
        _a, _n = _l.split()
        DIRECT_PSYQ[int(_a, 16)] = _n
except OSError:
    pass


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

    if op == 0x12 and rs == 0 and rd == 31:   # MFC2 $31: LZCR (so a contagem de zeros do GTE e usada pelas libs de raiz quadrada)
        return W(rt, "ct_gte_lzcr(g_ct_gte_lzcs)"), None
    if op == 0x12 and rs == 4 and rd == 30:   # MTC2 $30: LZCS
        return f"g_ct_gte_lzcs = {R(rt)};", None
    return f"/* unhandled OP 0x{op:02X} @ 0x{pc:08X} */", None



_ACC_RE = re.compile(r'ct_(rd|wr)(8|16|32)\(r\[(\d+)\] \+ (-?\d+)U?\b')
_ASG_RE = re.compile(r'r\[(\d+)\] = (.*?);')
PROVEN_STATS = [0, 0]
_PIDX = 0
_HOT = None
def _hot_funcs():
    global _HOT
    if _HOT is None:
        _HOT = set()
        _p = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'promote_hot.txt')
        if os.path.exists(_p):
            _HOT = {l.strip() for l in open(_p) if l.strip() and not l.startswith('#')}
    return _HOT
PROMOTE_LOOPS_ONLY = True
_R_RE = re.compile(r'\br\[(\d+)\]')
_CALL_MARK = ("_fn_", "ct_native_call", "ct_unresolved", "setjmp", "ct_longjmp", "ct_get_jmpbuf", "ct_psyq_", "ct_loop_tick", "ct_dev_", "ct_akao", "ct_rom_trace", "ct_cmp_trace", "ct_endclamp")
def promote_regs(fn_lines):
    """Registros do MIPS viram variaveis locais (qN) dentro da funcao: com o arquivo de registradores em memoria global, toda
    escrita de byte/meia-palavra pode aliasar r[] e o compilador recarrega/regrava a cada instrucao. Antes de qualquer chamada
    (e de qualquer return) os locais sao gravados em g_ct_regs.r e depois da chamada sao relidos; a semantica e a mesma.
    Funcoes com setjmp/longjmp ficam como estao."""
    if os.environ.get("CT_NOPROMOTE"): return fn_lines
    global _PIDX
    _PIDX += 1
    _lo, _hi = (int(x) for x in os.environ.get("CT_PROMOTE_RANGE", "0,99999999").split(","))
    if not (_lo <= _PIDX < _hi): return fn_lines
    body = "\n".join(fn_lines)
    if "setjmp" in body or "ct_longjmp" in body or "g_ct_regs = " in body: return fn_lines
    _hm = re.search(r'void (\w+_fn_[0-9A-Fa-f]{8})\(void\)', body)
    if not _hm or _hm.group(1) not in _hot_funcs(): return fn_lines
    used = sorted({int(m.group(1)) for m in _R_RE.finditer(body)} - {0})
    if not used: return fn_lines
    spill = " ".join(f"r[{k}] = q{k};" for k in used)
    reload_ = " ".join(f"q{k} = r[{k}];" for k in used)
    def loc(s):
        s = re.sub(r'\br\[0\]', '0U', s)
        return _R_RE.sub(lambda m: f"q{m.group(1)}", s)
    out = []
    seen = False
    for _i, ln in enumerate(fn_lines):
        s = ln.strip()
        if not seen and s != "uint32_t * const r = g_ct_regs.r;":
            out.append(ln); continue
        if s == "uint32_t * const r = g_ct_regs.r;": seen = True
        if s == "uint32_t * const r = g_ct_regs.r;":
            out.append(ln)
            out.append("    uint32_t " + ", ".join(f"q{k} = r[{k}]" for k in used) + ";")
            continue
        if s == "r[0] = 0;":
            out.append(ln); continue
        if s.startswith("void ") or s.startswith("/*") or s.startswith("#"):
            out.append(ln); continue
        if (s == "}") and _i == len(fn_lines) - 1:
            out.append("    " + spill); out.append(ln); continue
        if s == "return;" or s.startswith("return; /*"):
            out.append("    { " + spill + " return; }"); continue
        if any(m in ln for m in _CALL_MARK):
            # modo memoria: a linha original usa r[]; gravar antes, reler depois (e antes de qualquer goto da propria linha)
            l2 = re.sub(r'goto (\w+);', lambda m: "{ " + reload_ + " goto " + m.group(1) + "; }", ln)
            out.append("    { " + spill + " " + l2.strip() + " " + reload_ + " }")
            continue
        out.append(loc(ln))
    return out

_SP_ACC_RD = re.compile(r'\bct_rd(8|16|32)\(r\[29\] \+ (-?\d+)\)')
_SP_ACC_WR = re.compile(r'\bct_wr(8|16|32)\(r\[29\] \+ (-?\d+), ')
_SP_SET = re.compile(r'r\[29\] = \(([^;]*)\);')
_SP_ADJ = re.compile(r'^r\[29\] \+ (-?\d+)$')
# modulos em que as duas otimizacoes de acesso a RAM valem (todos; env CT_SHARED_MODS/CT_SPFAST_MODS restringem para testes A/B)
SHARED_MODS = set(os.environ.get('CT_SHARED_MODS', 'slus,kok,minigame,movie,mc_read,mc_write,mc_systm,menu,kaz,warp,omake,staff,sysdemo').split(','))
SPFAST_MODS = set(os.environ.get('CT_SPFAST_MODS', 'slus,kok,minigame,movie,mc_read,mc_write,mc_systm,menu,kaz,warp,omake,staff,sysdemo').split(','))
SP_FAST_STATS = [0, 0, 0]   # funcoes convertidas, acessos convertidos, funcoes recusadas
def sp_fast(fn_lines, mod, f_start):
    """Acessos sp+K (a pilha do codigo do PSX: ~65% dos acessos a RAM do campo) viram ponteiro+K: o quadro de pilha da funcao e
    resolvido uma vez na entrada (ct_sp_base: RAM ou scratchpad) e cada acesso e uma instrucao. sp so pode mudar por 'addiu sp,sp,N'
    e o deslocamento acumulado em cada instrucao precisa ser o mesmo por todos os caminhos; senao a funcao fica como esta."""
    if os.environ.get("CT_NOSPFAST") or mod not in SPFAST_MODS: return fn_lines
    if mod == "slus" and f_start == 0x80046754: return fn_lines
    n = len(fn_lines)
    body = "\n".join(fn_lines)
    for bad in ("setjmp", "ct_longjmp", "g_ct_regs = ", "switch (_tgt)", "ct_get_jmpbuf"):
        if bad in body: return fn_lines
    # primeira linha 'r[0] = 0;' (entrada)
    try: ent = next(i for i, l in enumerate(fn_lines) if l.strip() == "r[0] = 0;")
    except StopIteration: return fn_lines
    delta = [0] * n; has_acc = [False] * n
    lab = {}
    for i, l in enumerate(fn_lines):
        t = l.strip()
        if t.startswith("L_") and t.endswith(":;"): lab[t[:-2]] = i
        d = 0
        for m in _SP_SET.finditer(l):
            ma = _SP_ADJ.match(m.group(1).strip())
            if not ma: SP_FAST_STATS[2] += 1; return fn_lines
            d += int(ma.group(1))
        delta[i] = d
        if _SP_ACC_RD.search(l) or _SP_ACC_WR.search(l):
            has_acc[i] = True
            if d: SP_FAST_STATS[2] += 1; return fn_lines
    # fim de cada "{ int _taken ... if (_taken) {" : a linha '} }' que o fecha
    succ = [None] * n
    close_of = {}
    for i, l in enumerate(fn_lines):
        t = l.strip()
        if t.startswith("{ int _taken") and t.endswith("{"):
            j = i + 1
            while j < n and fn_lines[j].strip() != "} }": j += 1
            if j >= n: return fn_lines
            close_of[i] = j
    for i, l in enumerate(fn_lines):
        t = l.strip()
        if i in close_of:
            succ[i] = [i + 1, close_of[i] + 1]
        elif t.startswith("goto L_") and t.endswith(";") and t.count(";") == 1:
            if t[5:-1] not in lab: return fn_lines
            succ[i] = [lab[t[5:-1]]]
        elif t == "return;" or t.endswith("return;") or t.endswith("return; }"):
            succ[i] = []
        else:
            succ[i] = [i + 1] if i + 1 < n else []
    A = [None] * n
    A[ent] = 0
    work = [ent]
    while work:
        i = work.pop()
        out = A[i] + delta[i]
        for j in succ[i]:
            if j >= n: continue
            if A[j] is None: A[j] = out; work.append(j)
            elif A[j] != out: SP_FAST_STATS[2] += 1; return fn_lines
    lo, hi, cnt = 0, 0, 0
    new = list(fn_lines)
    for i, l in enumerate(fn_lines):
        if not has_acc[i]: continue
        if A[i] is None: continue    # codigo morto (nao alcancavel)
        a = A[i]
        def rd(m):
            nonlocal lo, hi, cnt
            w = int(m.group(1)) // 8; k = a + int(m.group(2))
            if (k % w) != 0: return m.group(0)
            kk = k ^ (3 if w == 1 else 2 if w == 2 else 0)
            lo = min(lo, k); hi = max(hi, k + w); cnt += 1
            return f"CT_SPR{m.group(1)}(spp, {kk})"
        def wr(m):
            nonlocal lo, hi, cnt
            w = int(m.group(1)) // 8; k = a + int(m.group(2))
            if (k % w) != 0: return m.group(0)
            kk = k ^ (3 if w == 1 else 2 if w == 2 else 0)
            lo = min(lo, k); hi = max(hi, k + w); cnt += 1
            return f"CT_SPW{m.group(1)}(spp, {kk}, "
        l2 = _SP_ACC_RD.sub(rd, l)
        l2 = _SP_ACC_WR.sub(wr, l2)
        new[i] = l2
    if cnt < 3:
        SP_FAST_STATS[2] += 1; return fn_lines
    SP_FAST_STATS[0] += 1; SP_FAST_STATS[1] += cnt
    new.insert(ent + 1, f"    uint8_t * const spp = ct_sp_base(r[29], {lo}, {hi}, 0x{f_start:08X}U);")
    return new

def prove_ram_accesses(fn_lines):
    """Troca ct_rdN/ct_wrN por variantes sem a checagem CT_ISRAM apenas quando o endereco e uma constante provada na mesma
    sequencia linear (lui/ori/addiu sobre constante, sem rotulo nem chamada no meio) e cai inteiro em RAM 0x80000000..0x801FFFFF.
    Nunca toca scratchpad/IO nem enderecos que dependem de valor lido ou de sp."""
    if os.environ.get("CT_NOPROVE"):
        return list(fn_lines), 0, 0
    st = {}
    out = []
    n_ok = n_all = 0
    for ln in fn_lines:
        s = ln.strip()
        if s.startswith("L_") and s.endswith(":;"):
            st = {}
        def rep(m):
            nonlocal n_ok, n_all
            n_all += 1
            b = int(m.group(3))
            if b not in st:
                return m.group(0)
            a = (st[b] + int(m.group(4))) & 0xFFFFFFFF
            w = int(m.group(2)) // 8
            if a >= 0x80000000 and a + w - 1 <= 0x801FFFFF:
                n_ok += 1
                return f"ct_{m.group(1)}{m.group(2)}u(r[{b}] + {m.group(4)}"
            return m.group(0)
        ln2 = _ACC_RE.sub(rep, ln)
        out.append(ln2)
        if ("_fn_" in ln or "ct_native_call" in ln or "setjmp" in ln or "ct_longjmp" in ln):
            st = {}
            continue
        for am in _ASG_RE.finditer(ln):
            d = int(am.group(1)); rhs = am.group(2).strip()
            while rhs.startswith("(") and rhs.endswith(")") and rhs.count("(") == rhs.count(")"):
                rhs = rhs[1:-1].strip()
            v = None
            m = re.fullmatch(r'0x([0-9A-Fa-f]+)U', rhs)
            if m: v = int(m.group(1), 16)
            else:
                m = re.fullmatch(r'r\[(\d+)\] \| 0x([0-9A-Fa-f]+)U', rhs)
                if m and int(m.group(1)) in st: v = st[int(m.group(1))] | int(m.group(2), 16)
                else:
                    m = re.fullmatch(r'r\[(\d+)\] \+ (-?\d+)U?', rhs)
                    if m and int(m.group(1)) in st: v = (st[int(m.group(1))] + int(m.group(2))) & 0xFFFFFFFF
                    else:
                        m = re.fullmatch(r'r\[(\d+)\]', rhs)
                        if m and int(m.group(1)) in st: v = st[int(m.group(1))]
            if v is None: st.pop(d, None)
            else: st[d] = v
    return out, n_ok, n_all

def emit_native_module(name, code, base_addr, out_c, out_h, all_known_funcs, extra_seeds=None, parts=1, keep=None):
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

    # Entradas de tabelas de salto que caem numa funcao sem nenhum 'jr' indireto so podem ser alvo de outra funcao:
    # viram funcoes proprias (senao o salto cai em ct_native_call e fica UNRESOLVED).
    def _has_indirect_jr(fs, fe):
        for k in range((fs - base_addr) // 4, (fe - base_addr) // 4):
            w = struct.unpack_from("<I", code, k * 4)[0]
            if (w >> 26) == 0 and (w & 0x3F) == 0x08 and ((w >> 21) & 31) != 31:
                return True
        return False
    jr_cache = {}
    tbl_seeds = set()
    for p_ in sorted(rdata_ptrs):
        if p_ in func_set:
            continue
        for fs, fe in funcs:
            if fs <= p_ < fe:
                if fs not in jr_cache:
                    jr_cache[fs] = _has_indirect_jr(fs, fe)
                if not jr_cache[fs]:
                    tbl_seeds.add(p_)
                break
    if tbl_seeds:
        funcs, c_start, c_end = discover_functions(code, base_addr, extra_seeds=cross_seeds | tbl_seeds)
        func_set = {s for s, _ in funcs}
    if keep is not None:   # SLUS: alem do miolo so entram as funcoes de LIFT_EXTRA (o resto das libs e servico do HAL)
        funcs = [f for f in funcs if keep(f[0])]
        func_set = {s for s, _ in funcs}

    def call_expr(tgt):
        if tgt in INLINED_SNES_HELPERS:
            return INLINED_SNES_HELPERS[tgt]
        if tgt in DIRECT_PSYQ and tgt in NATIVE_HAL_TARGETS:
            return f"{DIRECT_PSYQ[tgt]}();"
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
        ("#define CT_ACC_SHARED 1" if name in SHARED_MODS else ""),
        '#include "hal/hal_native_rt.h"',
        '#include "hal/hal_psyq_direct.h"',
        '#include "hal/hal_mcard.h"',
        "",
    ]
    for f_start, _ in funcs:
        lines_h.append(f"void {name}_fn_{f_start:08X}(void);")
    if name == "slus":
        lines_h.append("void slus_akao_tick_body(void);")
    lines_h.append("#endif")

    lines_c = [
        f"/* Auto-generated native C from {name.upper()} (zero psx_ram/psx_vram/DSO) */",
        f'#include "{os.path.basename(out_h)}"',
        '#include "slus_native.h"' if name != "slus" else "",
        "#include <libdragon.h>",
        "",
    ]

    for f_start, f_end in funcs:
        _fs_idx = len(lines_c)
        lines_c.append(f"/* {name.upper()} 0x{f_start:08X} */")
        if name == "slus" and f_start == 0x80046754:
            # tick do sequenciador AKAO: o corpo roda na cadencia de tempo real (CT_AKAO_HZ), nao na do quadro do jogo
            lines_c.append("void slus_fn_80046754(void) {")
            lines_c.append("    for (uint32_t n = ct_akao_ticks_due(); n; n--) slus_akao_tick_body();")
            lines_c.append("}\n")
            lines_c.append(f"void slus_akao_tick_body(void) {{")
        else:
            lines_c.append(f"void {name}_fn_{f_start:08X}(void) {{")
        lines_c.append("    uint32_t * const r = g_ct_regs.r;")
        lines_c.append("    r[0] = 0;")
        if name == "slus" and f_start == 0x8003B1A0:
            lines_c.append("#ifdef CT_DEV_ENDCLAMP   /* so diagnostico: NAO e comportamento do original (a causa do estouro do KAZ era o blob 2 do KAZ.BIN perdido: endereco KUSEG) */\n    ct_endclamp(r[4], r[5]);\n#endif\n#ifdef CT_DIAG_CMP\n    ct_cmp_trace(r[4], r[5]);\n#endif")
        if name == "slus" and f_start == 0x800369F0:
            lines_c.append("#ifdef CT_DIAG_CMP\n    ct_rom_trace(r[4], r[5], r[6], r[7], ct_rd32(r[29] + 16U), r[31]);\n#endif")
        lines_c.append("#ifdef CT_DIAG_FNPROF")
        lines_c.append(f"    ct_prof_guard_t _pg __attribute__((cleanup(ct_prof_leave))) = ct_prof_enter(0x{f_start:08X}U);")
        lines_c.append("#endif")
        if name == "slus" and f_start in (0x8003F34C, 0x80041BF8, 0x80045BB8, 0x8004189C, 0x800446AC, 0x8003E9EC, 0x80042478, 0x80045D44):
            lines_c.append("#ifdef CT_DIAG_SPU")
            lines_c.append(f'    {{ static int n; if (n++ < 6) debugf("[FN] {f_start:08X} a0=%08lX a1=%08lX a2=%08lX ra=%08lX\\n", (unsigned long)r[4], (unsigned long)r[5], (unsigned long)r[6], (unsigned long)r[31]); }}')
            lines_c.append("#endif")
        if name == "slus" and f_start == 0x80046754:
            lines_c.append("#ifdef CT_AUDIO_OFF")
            lines_c.append("    return; /* tick do sequenciador AKAO: audio so na fase 4 */")
            lines_c.append("#endif")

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
                if pc == 0x80036280:
                    # Cabeça do despachante de modos do SLUS. Entrada direta de desenvolvimento no campo.
                    lines_c.append("#ifdef CT_BOOT_FIELD")
                    lines_c.append("    ct_dev_enter_field();")
                    lines_c.append("#endif")
                    lines_c.append("#ifdef CT_DIAG_MODE")
                    lines_c.append("    ct_dev_log_mode();")
                    lines_c.append("#endif")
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
                if f_start in OVL_RELOAD_FUNCS:
                    # esta funcao do SLUS troca o overlay em execucao (carrega BTL, roda a batalha, recarrega KOK) e devolve o controle a um
                    # quadro de host DENTRO do overlay antigo: o overlay recarregado precisa estar de volta (no mesmo endereco) ANTES do retorno
                    lines_c.append("    ct_ovl_swap_if_pending();")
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
                    if tgt <= pc:
                        lines_c.append(f"#ifdef CT_DIAG_LOOP\n    ct_loop_tick(0x{pc:08X}U);\n#endif")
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
                    if tgt <= pc:
                        lines_c.append(f"#ifdef CT_DIAG_LOOP\n        ct_loop_tick(0x{pc:08X}U);\n#endif")
                    lines_c.append(f"        goto L_{tgt:08X};")
                else:
                    lines_c.append(f"        {call_expr(tgt)} return;")
                lines_c.append("    } }")
            i += 1 if (ds_pc in labels) else 2

        if i >= i_e and f_end in func_set:
            lines_c.append(f"    {name}_fn_{f_end:08X}();")
        lines_c.append("}\n")
        _new, _ok, _all = prove_ram_accesses(lines_c[_fs_idx:])
        _new = sp_fast(_new, name, f_start)
        lines_c[_fs_idx:] = promote_regs(_new)
        PROVEN_STATS[0] += _ok; PROVEN_STATS[1] += _all

    def write_if_changed(path, text):
        if os.path.exists(path):
            with open(path, "r", encoding="utf-8") as rf:
                if rf.read() == text:
                    return
        with open(path, "w", encoding="utf-8") as wf:
            wf.write(text)

    os.makedirs(os.path.dirname(out_c), exist_ok=True)
    write_if_changed(out_h, "\n".join(lines_h))

    if parts > 1:
        # Split into parallel compilation units
        hdr_lines = lines_c[:4]
        tag = f"/* {name.upper()} "
        fn_blocks = "\n".join(lines_c[4:]).split(tag)
        fn_blocks = [tag + b for b in fn_blocks if b.strip()]
        chunk = (len(fn_blocks) + parts - 1) // parts
        for k in range(parts):
            part_path = out_c.replace(".c", f"_{k}.c")
            part_blocks = fn_blocks[k * chunk : (k + 1) * chunk]
            write_if_changed(part_path, "\n".join(hdr_lines) + "\n" + "\n".join(part_blocks))
    else:
        write_if_changed(out_c, "\n".join(lines_c))
    return funcs


def _load(path, lz):
    with open(path, "rb") as f:
        raw = f.read()
    return lz16_decompress(raw) if lz else raw


def _scan_jal(code, base):
    out = set()
    for i in range(len(code) // 4):
        insn = struct.unpack_from("<I", code, i * 4)[0]
        if ((insn >> 26) & 0x3F) in (0x02, 0x03):
            pc = base + i * 4
            out.add((pc & 0xF0000000) | ((insn & 0x03FFFFFF) << 2))
    return out


def _write_if_changed(path, text):
    if os.path.exists(path):
        with open(path, "r", encoding="utf-8") as rf:
            if rf.read() == text:
                return
    with open(path, "w", encoding="utf-8") as wf:
        wf.write(text)


# Alvos de salto que caem no meio de uma funcao (descobertos via [UNRESOLVED] em execucao)
MANUAL_SEEDS = {"menu": {0x800C23E8}}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default="build/generated")
    args = ap.parse_args()

    with open("build/extracted/SLUS_013.63", "rb") as f:
        slus_core = f.read()[0x800:]   # SLUS inteiro: o miolo e traduzido todo, as libs so em LIFT_EXTRA

    # Seeds: SLUS -> overlay entry points, and every overlay -> SLUS target
    ovl_seeds = {t for t in _scan_jal(slus_core, 0x80034500) if 0x8009FC00 <= t <= 0x80120000}
    slus_seeds = {0x80035E98, 0x80035F54} | LIFT_EXTRA | {a for lo, hi in LIFT_RANGES for a in (lo,)}
    for path, lz in SCAN_OVERLAYS:
        for t in _scan_jal(_load(path, lz), 0x8009FC00):
            if 0x80035E90 <= t < HAL_RANGE_START:
                slus_seeds.add(t)

    slus_funcs_list, _, _ = discover_functions(slus_core, 0x80034500, extra_seeds=slus_seeds)
    _slus_keep = lambda a: a < SLUS_CORE_END or _lifted(a)
    slus_funcs_list = [f for f in slus_funcs_list if _slus_keep(f[0])]
    # Only SLUS addresses are globally unique; overlays all load at 0x8009FC00.
    all_known = {s: "slus" for s, _ in slus_funcs_list}

    mods = {}
    mods["slus"] = emit_native_module(
        "slus", slus_core, 0x80034500,
        os.path.join(args.out, "slus_native.c"), os.path.join(args.out, "slus_native.h"),
        all_known, extra_seeds=slus_seeds, keep=_slus_keep)

    for name, path, lz, parts, _enum in OVERLAYS:
        code = _load(path, lz)
        # ponteiros de funcao guardados em tabelas de dados do proprio overlay (chamados por JALR)
        seeds = set(ovl_seeds)
        end = 0x8009FC00 + len(code)
        cands = []
        lui_hi = {}
        for i in range(0, len(code) - 3, 4):
            w = struct.unpack_from("<I", code, i)[0]
            cands.append(w)
            op = w >> 26
            rs, rt, imm = (w >> 21) & 31, (w >> 16) & 31, w & 0xFFFF
            if op == 0x0F:
                lui_hi[rt] = imm << 16
            elif op in (0x09, 0x0D) and rs in lui_hi:   # addiu / ori sobre um lui: constante de 32 bits
                c = (lui_hi[rs] + (imm - 0x10000 if (op == 0x09 and imm & 0x8000) else imm)) & 0xFFFFFFFF if op == 0x09 else lui_hi[rs] | imm
                cands.append(c)
        for v in cands:
            if 0x8009FC00 <= v < end and (v & 3) == 0:
                ins = struct.unpack_from("<I", code, v - 0x8009FC00)[0]
                prev = struct.unpack_from("<I", code, v - 0x8009FC00 - 8)[0] if v - 0x8009FC00 >= 8 else 0
                if ((ins >> 16) == 0x27BD and (ins & 0x8000)) or prev == 0x03E00008:   # prologo ou logo apos "jr ra"
                    seeds.add(v)
        seeds |= MANUAL_SEEDS.get(name, set())
        mods[name] = emit_native_module(
            name, code, 0x8009FC00,
            os.path.join(args.out, f"{name}_native.c"), os.path.join(args.out, f"{name}_native.h"),
            all_known, extra_seeds=seeds, parts=parts)

    # Indirect (JALR / cross-module) dispatch: SLUS by address; overlays live in DSOs loaded from the ROM one at a
    # time (only the active overlay occupies RAM). Each DSO exports <name>_dispatch(addr).
    os.makedirs(args.out, exist_ok=True)
    for name, _p, _lz, _parts, enum in OVERLAYS:
        L = [f"/* Auto-generated: dispatch por endereco do overlay {name} (exportado do DSO) */",
             "#include <stdint.h>", '#include "slus_native.h"', f'#include "{name}_native.h"',
             "extern void ct_unresolved_call(uint32_t addr);", "",
             f'__attribute__((visibility("default"))) void {name}_dispatch(uint32_t addr) {{', "    switch (addr) {"]
        for s_, _ in mods[name]:
            L.append(f"        case 0x{s_:08X}U: {name}_fn_{s_:08X}(); return;")
        L += ["        default: ct_unresolved_call(addr); return;", "    }", "}"]
        _write_if_changed(os.path.join(args.out, f"{name}_dispatch.c"), "\n".join(L) + "\n")
    L = ["/* Auto-generated indirect dispatch (no hash table, no address-space emulation) */",
         '#include "slus_native.h"', "void (*g_ct_ovl_dispatch)(uint32_t addr);", "extern uint8_t g_ct_active_ovl, g_ct_pending_ovl;", "extern void ct_ovl_swap(void);", ""]
    L.append("void ct_indirect_dispatch(uint32_t addr) {")
    L.append("    if (addr < 0x8009FC00U) {")
    L.append("        switch (addr) {")
    for s_, _ in mods["slus"]:
        if s_ not in NATIVE_HAL_TARGETS:
            L.append(f"            case 0x{s_:08X}U: slus_fn_{s_:08X}(); return;")
    L += ["            default: ct_unresolved_call(addr); return;", "        }", "    }",
          "    if (g_ct_pending_ovl != g_ct_active_ovl) ct_ovl_swap();", "    if (g_ct_ovl_dispatch) g_ct_ovl_dispatch(addr); else ct_unresolved_call(addr);", "}"]
    os.makedirs(args.out, exist_ok=True)
    _write_if_changed(os.path.join(args.out, "ct_indirect_dispatch.c"), "\n".join(L) + "\n")

    summary = ", ".join(f"{n}={len(f)}" for n, f in mods.items())
    print(f"Generated native C: {summary} funcs; acessos a RAM provados por constante (sem CT_ISRAM): {PROVEN_STATS[0]}/{PROVEN_STATS[1]}; pilha direta: {SP_FAST_STATS[0]} funcoes, {SP_FAST_STATS[1]} acessos, {SP_FAST_STATS[2]} recusadas")


if __name__ == "__main__":
    main()
