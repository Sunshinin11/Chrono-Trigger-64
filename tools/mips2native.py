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
HAL_OVERRIDES = {0x8004703C, 0x8003B7E0, 0x8003B7E8, 0x8003BB6C, 0x8003BB74}
# Funcoes do SLUS acima de HAL_RANGE_START que sao so calculo (sem hardware, sem BIOS): traduzidas pelo gerador em vez de
# virarem servico do HAL. Faixas dentro do miolo (0x80034500..0x8004B4FF) e enderecos soltos alem dele.
LIFT_RANGES = [(0x8004B45C, 0x8004B4CC)]            # memmove (libc)
LIFT_EXTRA = {
    0x8004ABB8,  # corpo do sprintf (sem ele na tabela, todo texto formatado saia vazio: nomes de save, contadores do modo extra)
    0x8004E65C,  # CdPosToInt (BCD mm:ss:ff -> setor)
    0x80050C4C,  # CdIntToPos (setor -> BCD mm:ss:ff)
    0x80051910,  # chamada por ponteiro de funcao da tabela de callbacks (libapi)
    0x80052668, 0x80052984,   # libc: formatacao (printf-like) e lista de primitivos
    0x80053E54, 0x80053ED4, 0x8005439C, 0x80054434, 0x800544CC,   # libgpu: montagem de pacotes de rect/ponto
    0x8005603C, 0x800560FC, 0x8005614C,   # libgpu: SetPolyF3 / SetLineF2 / pacote de mover area
    0x800571BC, 0x80057310, 0x8005788C,   # libgte/libc: raiz quadrada, contagem de bits, divisao com tabela (ratan2)
    0x8005704C, 0x80057088, 0x8005711C,   # rsin/rcos com a tabela do jogo (a versao em float errava 1 na ultima casa)
    0x80056CFC, 0x80056D5C, 0x80056E0C,   # InitHeap/malloc/free do jogo (o HAL tratava InitHeap como bzero e nunca devolvia memoria)
    0x8005743C, 0x80057AEC,               # libgte: raiz quadrada inteira e contagem de zeros (so usam LZCS/LZCR do GTE)
}
SLUS_CORE_END = 0x8004B500   # fim do miolo do SLUS que o gerador sempre traduz inteiro


def _lifted(a):
    return a in LIFT_EXTRA or any(lo <= a < hi for lo, hi in LIFT_RANGES)


class _HalSet:
    def __contains__(self, a):
        return (a >= HAL_RANGE_START and not _lifted(a)) or a in HAL_OVERRIDES


NATIVE_HAL_TARGETS = _HalSet()
FORCED = {0x80035E98, 0x80035F54}   # entrada e callback de vsync (vem depois de uma tabela, sem jr antes)
REG_ITEMS = []; REG_FINISH = []
import regprom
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
        if fn == 0x0D: return ("BRK",), ("BRK",)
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
    if cnt < 1:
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

def _w(code, base, a):
    return struct.unpack_from("<I", code, a - base)[0]

def jump_table(code, base, pc, c_lo, c_hi):
    """Alvos do 'jr reg' em pc (switch do compilador): segue lw reg, off(idx + base) ate o lui/addiu da tabela. None = nao e tabela."""
    rs = (_w(code, base, pc) >> 21) & 31; idx = None; tb = None; off = 0; lim = None; a = pc - 4
    while a > pc - 56 and a >= base:
        w = _w(code, base, a); op = w >> 26; r1 = (w >> 21) & 31; r2 = (w >> 16) & 31; im = w & 0xFFFF; sim = s16(im)
        if op == 0x23 and r2 == rs and idx is None: idx = r1; off = sim
        elif isinstance(idx, int) and op == 0 and (w & 63) in (0x20, 0x21) and ((w >> 11) & 31) == idx: idx = (r1, r2)
        elif op == 9 and isinstance(idx, tuple) and r2 in idx and tb is None: tb = (r1, sim)
        elif op == 15 and isinstance(tb, tuple) and r2 == tb[0]: tb = (im << 16) + tb[1]
        elif op == 15 and isinstance(idx, tuple) and tb is None and r2 in idx: tb = im << 16
        elif op == 0x0B and lim is None: lim = im
        a -= 4
    if not isinstance(tb, int) or not (base <= tb + off < base + len(code)) or not (c_lo <= _w(code, base, (tb + off) & ~3) < c_hi):
        tb = None if isinstance(idx, tuple) else tb
    if tb is None and isinstance(idx, tuple):      # base da tabela guardada num registrador salvo (s0..s7, fp), montada antes do laco
        for r in idx:
            if not (16 <= r <= 23 or r == 30): continue
            a = pc - 4; lo = None; ra = None
            while a >= base and a > pc - 4096:
                w = _w(code, base, a); op = w >> 26; r1 = (w >> 21) & 31; r2 = (w >> 16) & 31; im = w & 0xFFFF
                if (w & 0xFFFF8000) == 0x27BD8000: break
                if ra is None and op in (9, 13) and r2 == r: lo = s16(im) if op == 9 else im; ra = r1
                elif ra is None and op == 15 and r2 == r: tb = im << 16; break
                elif ra is not None and op == 15 and r2 == ra: tb = (im << 16) + lo; break
                a -= 4
            if tb is not None: break
    if not isinstance(tb, int): return None
    t = (tb + off) & 0xFFFFFFFF; out = []; k = 0
    while base <= t + k * 4 < base + len(code) - 3 and k < (lim if lim else 256):
        v = _w(code, base, t + k * 4)
        if not (c_lo <= v < c_hi) or v & 3: break
        out.append(v); k += 1
    return (t, out) if out else None

# Melhorias pontuais no codigo gerado: funcao -> [(texto, troca, quantas vezes)]
# 800C1CA4 = badalo da abertura. O jogo muda a escala a cada 4 quadros e a altura 1 quadro depois dela, o que dava um tranco:
# ct_suave interpola os dois valores entre uma mudanca e outra (a escala em 1/16).
# 800ABC18 (menu) = binario -> decimal (BCD) bit a bit; com 0 bytes dava 65536 voltas (tela de nome). Conta direta em ct_bin2bcd.
MELHORIAS = {"menu_fn_800ABC18": [
    ("L_800ABC68:;\n", "{ uint32_t _y = CT_SPR16(spp, -18); if (ct_bin2bcd(CT_SPR16(spp, -22), &_y)) { CT_SPW16(spp, -18, (uint16_t)_y); goto L_fim; } }\nL_800ABC68:;\n", 1),
    ("    q2 = (CT_SPR16(spp, -18));\n    q1 = (0x1F800000U);\n", "L_fim:;\n    q2 = (CT_SPR16(spp, -18));\n    q1 = (0x1F800000U);\n", 1)],
    "minigame_fn_800C1CA4": [
    ("q5 = (ct_rd16(q5 + 9824));", "q5 = ct_suave(0, ct_rd16(q5 + 9824), 1);", 1),
    ("q3 = (ct_rd16(q18 + 20088));", "q3 = ct_suave(1, ct_rd16(q18 + 20088), 16);", 2),
    ("q17 = (q2 << 8);", "q17 = (q2 << 12);", 1),
    ("q2 = (q2 << 8);", "q2 = (q2 << 12);", 1)]}

def melhorias(text):
    if os.environ.get('CT_SEM_MELHORIAS') == '1': return text      # verificador: codigo igual ao original
    for fn, L in MELHORIAS.items():
        m = re.search(r"^\w+ " + fn + r"\([^)]*\) \{\n.*?^\}", text, re.S | re.M)
        if not m: continue
        b = m.group(0)
        for a, c, n in L:
            if b.count(a) != n: raise SystemExit(f"melhoria de {fn}: '{a}' aparece {b.count(a)}x")
            b = b.replace(a, c)
        text = text[:m.start()] + b + text[m.end():]
    return text

FORA = []      # alvos de tabela de salto que sao entrada de outra funcao
def nm_(n, e): return f"{n}_fn_{e:08X}"

def emit_native_module(name, code, base_addr, out_c, out_h, all_known_funcs, extra_seeds=None, parts=1, keep=None):
    """Separa o modulo em funcoes de C. Entradas: alvos de jal, ponteiros de funcao e prologos. O corpo de cada uma e tudo o que se alcanca
    por desvios, j e tabelas de salto (trechos compartilhados, como epilogos comuns, sao copiados em cada funcao que os usa)."""
    old, c_start, c_end = discover_functions(code, base_addr, extra_seeds=extra_seeds)
    n = len(code) // 4
    jt = {}; jtb = {}; jt_words = set()
    for a in range(c_start, c_end, 4):
        w = _w(code, base_addr, a)
        if (w >> 26) == 0 and (w & 63) == 8 and ((w >> 21) & 31) != 31 and not (w & 0x1FFFC0):
            r_ = jump_table(code, base_addr, a, c_start, c_end)
            if r_: jt[a] = r_[1]; jtb[a] = r_[0]; jt_words.update(range(r_[0], r_[0] + 4 * len(r_[1]), 4))
            elif ((w >> 21) & 31) not in (8, 9, 10): print(f"AVISO {name}: jr sem tabela em 0x{a:08X}")
    def plausible(a):      # comeco de funcao: prologo, ou logo depois do fim de outra (jr ra / j + delay slot, com nops de alinhamento)
        if (_w(code, base_addr, a) & 0xFFFF8000) == 0x27BD8000: return True
        b = a - 4
        if b >= c_start and (_w(code, base_addr, b) & 0xFC00003F) == 0x0D: return True     # break
        if b >= c_start and _w(code, base_addr, b - 4) in (0x03E00008,) or (_w(code, base_addr, b - 4) >> 26) == 2: return True
        while b >= c_start and _w(code, base_addr, b) == 0: b -= 4
        return b < c_start or (_w(code, base_addr, b) & 0xFC00003F) == 0x0D or _w(code, base_addr, b) == 0x03E00008 or _w(code, base_addr, b - 4) == 0x03E00008
    bases = sorted({b_ for b_ in jtb.values()})
    for a in jt:                 # sem limite achado: a tabela acaba onde comeca a proxima
        nb = next((x for x in bases if x > jtb[a]), None)
        if nb: jt[a] = jt[a][:(nb - jtb[a]) // 4]
    ent = set()
    extra_seeds = {s_ for s_ in (extra_seeds or ()) if c_start <= s_ < c_end and (s_ in FORCED or plausible(s_))}
    for s_ in extra_seeds: ent.add(s_)
    for a in range(c_start, c_end, 4):
        w = _w(code, base_addr, a)
        if (w >> 26) == 3:
            t = (a & 0xF0000000) | ((w & 0x03FFFFFF) << 2)
            if c_start <= t < c_end: ent.add(t)
        if (w & 0xFFFF8000) == 0x27BD8000: ent.add(a)
    for a in range(base_addr, min(c_start, base_addr + 1024), 4):
        v = _w(code, base_addr, a)
        if a not in jt_words and c_start <= v < c_end and not v & 3: ent.add(v)

    def flow(pc):
        """(alvos locais, continua, alvos de cauda)"""
        w = _w(code, base_addr, pc); op = w >> 26
        if op in (1, 4, 5, 6, 7): return [pc + 4 + s16(w & 0xFFFF) * 4], True
        if op == 2: return [(pc & 0xF0000000) | ((w & 0x03FFFFFF) << 2)], False
        if op == 0 and (w & 63) == 8:
            return (jt.get(pc, []), False)
        if op == 0 and (w & 63) == 0x0D: return [], False
        return [], True
    def is_ctl(pc):
        w = _w(code, base_addr, pc); op = w >> 26
        return op in (1, 2, 3, 4, 5, 6, 7) or (op == 0 and (w & 63) in (8, 9))
    def reach(e, ent_):
        seen = set(); w = [e]
        while w:
            a = w.pop()
            if a in seen or not (c_start <= a < c_end): continue
            seen.add(a)
            t, go = flow(a)
            for x in t:
                if x == e or x not in ent_: w.append(x)
            if go:
                x = a + (8 if is_ctl(a) else 4)
                if x == e or x not in ent_: w.append(x)
        return seen
    # prologos no meio de outra funcao (quadro ajustado depois do inicio) nao sao entradas
    hard = {e for e in ent if (_w(code, base_addr, e) & 0xFFFF8000) != 0x27BD8000}
    jal = set(extra_seeds or ())
    for a in range(c_start, c_end, 4):
        w = _w(code, base_addr, a)
        if (w >> 26) == 3: jal.add((a & 0xF0000000) | ((w & 0x03FFFFFF) << 2))
    soft = {e for e in ent if e not in jal and e not in hard}
    covered = set()
    for e in sorted(ent - soft): covered |= reach(e, ent - soft)
    ent -= {e for e in soft if e in covered}
    if keep is not None: ent = {e for e in ent if keep(e)}
    funcs = [(e, e) for e in sorted(ent)]
    func_set = set(ent)

    def call_expr(tgt):
        if tgt in func_set and (name != "slus" or tgt not in NATIVE_HAL_TARGETS): return f"{name}_fn_{tgt:08X}();"
        if tgt in DIRECT_PSYQ and tgt in NATIVE_HAL_TARGETS: return f"{DIRECT_PSYQ[tgt]}();"
        if tgt in NATIVE_HAL_TARGETS: return f"ct_native_call(0x{tgt:08X}U);"
        if tgt in func_set: return f"{name}_fn_{tgt:08X}();"
        if tgt in all_known_funcs: return f"{all_known_funcs[tgt]}_fn_{tgt:08X}();"
        return f"ct_native_call(0x{tgt:08X}U);"

    lines_h = [f"#ifndef NATIVE_{name.upper()}_H", f"#define NATIVE_{name.upper()}_H", '#include "hal/hal_native_rt.h"', '#include "hal/hal_psyq_direct.h"', '#include "hal/hal_mcard.h"', ""]
    for e, _ in funcs: lines_h.append(f"void {name}_fn_{e:08X}(void);")
    lines_h.append("#endif")
    lines_c = [f"/* Auto-generated native C from {name.upper()} */", f'#include "{os.path.basename(out_h)}"', '#include "slus_native.h"' if name != "slus" else "", "#include <libdragon.h>", ""]
    for e, _ in funcs:
        R = reach(e, func_set); A = sorted(R); L = []
        labels = set()
        for a in A:
            t, _g = flow(a); labels.update(x for x in t if x in R)
        ovl = name == "slus" and any((_w(code, base_addr, a) >> 26) == 3 and 0x8009FC00 <= ((a & 0xF0000000) | ((_w(code, base_addr, a) & 0x03FFFFFF) << 2)) < 0x80120000 for a in A)
        def go(x):      # continuar em x
            return f"goto L_{x:08X};" if x in R else f"{call_expr(x)} return;"
        if A[0] != e: labels.add(e); L.append(f"    goto L_{e:08X};")
        nxt_labels = set(); fora = set()
        for i, a in enumerate(A):      # rotulos para as quebras de sequencia
            f_ = a + (8 if is_ctl(a) else 4)
            if flow(a)[1] and f_ in R and (i + 1 >= len(A) or A[i + 1] != f_): labels.add(f_)
        for i, a in enumerate(A):
            if a in labels: L.append(f"L_{a:08X}:;")
            stmt, ctrl = translate_insn_native(_w(code, base_addr, a), a)
            nx = a + 4; more = True
            if ctrl is None:
                if stmt: L.append(f"    {stmt}")
            else:
                nx = a + 8
                ds, dc = translate_insn_native(_w(code, base_addr, a + 4), a + 4) if a + 8 <= base_addr + len(code) else ("", None)
                if dc is not None: ds = "/* desvio no delay slot */"
                k = stmt[0]
                if k == "RET":
                    L.append(f"    {ds}")
                    if e in OVL_RELOAD_FUNCS: L.append("    ct_ovl_swap_if_pending();")
                    elif ovl: L.append("    if (r[31] >= 0x8009FC00U) ct_ovl_swap_if_pending();")
                    L.append("    return;"); more = False
                elif k == "BRK": L.append("    noret;"); more = False
                elif k == "JR":
                    rs = stmt[1]; more = False
                    tg = [x for x in dict.fromkeys(jt.get(a, []))]
                    if tg:
                        cs = " ".join(f"case 0x{x:08X}U: goto L_{x:08X};" for x in tg)
                        fora.update(x for x in tg if x not in R)      # alvo que virou outra funcao: salta para ela no fim
                        L.append(f"    {{ uint32_t _tgt = r[{rs}]; {ds} switch (_tgt) {{ {cs} default: noret; }} }}")
                    else: L.append(f"    {{ uint32_t _tgt = r[{rs}]; {ds} ct_native_call(_tgt); return; }}")
                elif k == "JALR":
                    L.append(f"    {{ uint32_t _tgt = r[{stmt[1]}]; r[{stmt[2]}] = 0x{a + 8:08X}U; {ds} ct_native_call(_tgt); }}")
                elif k == "J": L.append(f"    {ds}"); L.append(f"    {go(stmt[1])}"); more = False
                elif k == "JAL":
                    L.append(f"    r[31] = 0x{a + 8:08X}U;"); L.append(f"    {ds}")
                    if stmt[1] == 0x8004AAEC: L.append("    { ct_jmpbuf_t *_jb = ct_get_jmpbuf(r[4]); }")
                    else: L.append(f"    {call_expr(stmt[1])}")
                    if stmt[1] == 0x8004AAFC: L.append("    noret;"); more = False      # longjmp
                elif k == "BR":
                    if stmt[3]: L.append(f"    r[31] = 0x{a + 8:08X}U;")
                    L.append(f"    {{ int _taken = ({stmt[1]}); {ds} if (_taken) {{"); L.append(f"        {go(stmt[2])}"); L.append("    } }")
            if more and (i + 1 >= len(A) or A[i + 1] != nx): L.append(f"    {go(nx)}")
        for x in sorted(fora): L += [f"L_{x:08X}:;", f"    {call_expr(x)} return;"]; FORA.append((nm_(name, e), x))
        nm = f"{name}_fn_{e:08X}"
        if name == "slus" and (0x8003E000 <= e < 0x80047000 or e >= 0x80047100):   # driver de som: registradores do SPU
            L = [re.sub(r'\bct_(rd|wr)(8|16|32)u?\(', r'ct_\1\2_x(', l) for l in L]
        L = [re.sub(r'\br\[28\]', '0x8006255CU', l) for l in L if l.strip() not in ("r[28] = (0x80060000U);", "r[28] = (r[28] + 9564);")]
        REG_ITEMS.append((nm, L))
        lines_c += [f"/* {name.upper()} 0x{e:08X} */", "@@" + nm]

    def write_if_changed(path, text):
        text = melhorias(text)
        if os.path.exists(path):
            with open(path, "r", encoding="utf-8") as rf:
                if rf.read() == text:
                    return
        with open(path, "w", encoding="utf-8") as wf:
            wf.write(text)

    def finish(ready, by):
        nonlocal lines_c, lines_h
        lines_h = [(regprom.sig(by[l[5:-7]]) + ";") if re.match(r"void \w+_fn_[0-9A-F]{8}\(void\);$", l) else l for l in lines_h]
        out = []
        for l in lines_c: out += ready[l[2:]] + [""] if l.startswith("@@") else [l]
        lines_c = out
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

    REG_FINISH.append(finish)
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
    ready, info = regprom.build(REG_ITEMS, [n for n, _ in REG_ITEMS]); by = info["by"]
    for fin in REG_FINISH: fin(ready, by)
    def table(mod, funcs):
        L = [f"const ct_ind_t {mod}_ind[] = {{"]
        for s_ in sorted(x for x, _ in funcs):
            f = by[f"{mod}_fn_{s_:08X}"]; P = (f.par + [0] * 4)[:4]
            L.append(f"    {{ 0x{s_:08X}U, (void *){f.name}, {{ {P[0]}, {P[1]}, {P[2]}, {P[3]} }}, {int(f.ret)} }},")
        return L + ["};"]
    for name, _p, _lz, _parts, enum in OVERLAYS:
        L = [f"/* Auto-generated: tabela de funcoes do overlay {name} (exportada do DSO) */", '#include "slus_native.h"', f'#include "{name}_native.h"']
        L += [l.replace("const ct_ind_t", "static const ct_ind_t", 1) if k == 0 else l for k, l in enumerate(table(name, mods[name]))]
        L += [f'__attribute__((visibility("default"))) const ct_ind_t *{name}_dispatch(uint32_t addr) {{', f"    return ct_ind_find({name}_ind, sizeof {name}_ind / sizeof {name}_ind[0], addr);", "}"]
        _write_if_changed(os.path.join(args.out, f"{name}_dispatch.c"), "\n".join(L) + "\n")
    L = ["/* Auto-generated: tabela de funcoes do SLUS */", '#include "slus_native.h"'] + table("slus", [f for f in mods["slus"] if f[0] not in NATIVE_HAL_TARGETS])
    L += ["const unsigned slus_ind_n = sizeof slus_ind / sizeof slus_ind[0];"]
    _write_if_changed(os.path.join(args.out, "ct_indirect_dispatch.c"), "\n".join(L) + "\n")
    print("registradores: IND in=%s mod=%s vivos=%s; salvamentos removidos=%d" % (sorted(info["ini"]), sorted(info["indm"]), sorted(info["loi"]), info["removed"]))

    print("alvos de tabela em outra funcao:", len(FORA), " ".join(f"{a}->{b:08X}" for a, b in FORA[:40]))
    summary = ", ".join(f"{n}={len(f)}" for n, f in mods.items())
    print(f"Generated native C: {summary} funcs; acessos a RAM provados por constante (sem CT_ISRAM): {PROVEN_STATS[0]}/{PROVEN_STATS[1]}; pilha direta: {SP_FAST_STATS[0]} funcoes, {SP_FAST_STATS[1]} acessos, {SP_FAST_STATS[2]} recusadas")


if __name__ == "__main__":
    main()
