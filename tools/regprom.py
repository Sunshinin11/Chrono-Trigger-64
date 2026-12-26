"""Promocao de registradores do codigo gerado (analise do programa inteiro).

O tradutor escreve cada registrador do MIPS como r[N] em memoria. Aqui cada funcao passa a usar variaveis locais (qN), e so o que
atravessa uma chamada continua na memoria, ou melhor, vira parametro/retorno de C:
  MOD(F)  registradores que podem voltar diferentes de F (s0-s8/sp/ra restaurados pelo epilogo nao contam);
  IN(F)   registradores lidos por F (ou por quem ela chama) antes de serem escritos;
  LO(F)   registradores vivos depois de alguma chamada a F. OUT(F) = MOD(F) & LO(F).
Salvamentos de s0-s8/ra na pilha do PSX somem quando so serviam para o proprio epilogo. Chamadas indiretas usam a uniao de todas as
funcoes; servicos do HAL leem a0-a3/gp/sp/ra e devolvem v0. lo/hi sao os registradores 32/33."""
import re

R_ = re.compile(r'\br\[(\d+)\]')
ASG = re.compile(r'^r\[(\d+)\] = (.*);$', re.S)
SPR = re.compile(r'^r\[(\d+)\] = \(CT_SPR32\(spp, (-?\d+)\)\);$')
SPW = re.compile(r'^CT_SPW32\(spp, (-?\d+), r\[(\d+)\]\);$')
SPANY = re.compile(r'CT_SP([RW])(8|16|32)\(spp, (-?\d+)')
SPX = re.compile(r'\bct_(rd|wr)(8|16|32)(?:_x)?\(r\[29\] \+ (-?\d+)(?:\)|, )')
CALL = re.compile(r'^(\w+)\(([^()]*)\);$')
FNCALL = re.compile(r'^(\w+_fn_[0-9A-F]{8}|slus_akao_tick_body)$')
SREGS = [16, 17, 18, 19, 20, 21, 22, 23, 30, 31]
# chamadas indiretas: convencao de C do PSX (as funcoes com endereco tomado sao conferidas em check_abi)
ABI_IN = frozenset([4, 5, 6, 7, 29]); ABI_MOD = frozenset(range(1, 16)) | {24, 25, 32, 33}
HAL_IN = frozenset([4, 5, 6, 7, 29]); HAL_MOD = frozenset([2])
PRIO = [4, 5, 6, 7, 29, 2, 3, 16, 17, 18, 19, 20, 21, 22, 23, 30, 8, 9, 10, 11, 12, 13, 14, 15, 24, 25, 1, 31, 32, 33]

def regs(s): return {int(x) for x in R_.findall(s)} - {0}

class St:   # um comando
    __slots__ = ("k", "t", "use", "df", "may", "callee", "tail", "succ")
    def __init__(s, k, t, use=(), df=(), callee=None):
        s.k = k; s.t = t; s.use = frozenset(use); s.df = frozenset(df); s.callee = callee; s.succ = None

def simple(t):
    t = t.strip()
    if not t or (t.startswith("/*") and t.endswith("*/")): return None
    m = ASG.match(t)
    if m and ';' not in m.group(2):
        d = int(m.group(1)); return St("s", t, regs(m.group(2)), {d} if d else ())
    if t.startswith("{ int64_t _p") or t.startswith("{ uint64_t _p"):
        a = t.index("; r[32]"); return St("s", t, regs(t[:a]), {32, 33})
    return St("s", t, regs(t))      # escrita na memoria, divisao (lo/hi contam como lidos: atribuicao condicional)

def call_st(t):
    m = CALL.match(t)
    if not m: raise ValueError(t)
    n, a = m.groups()
    if FNCALL.match(n): return St("c", t, (), (), n)
    if n == "ct_native_call":
        if a.startswith("0x"):
            v = int(a.rstrip("U"), 16)
            return St("c", t, (), (), "HAL" if (0x8004AADC <= v < 0x8009FC00 or v in HAL_CONST) else "IND")
        return St("c", t, (), (), "IND")
    return St("c", t, (), (), "HAL")
HAL_CONST = {0x8004703C, 0x8003B7E0, 0x8003B7E8, 0x8003BB6C, 0x8003BB74, 0x800A0C50}

class Fn:
    def __init__(f, name, lines):
        f.name = name; f.st = []; f.lab = {}; f.spp = False; f.setjmp = False; f.parse(lines)
    def add(f, s):
        if s is not None: f.st.append(s)
    def parse(f, lines):
        lines = "\n".join(lines).split("\n")
        i = 0; n = len(lines); depth = 0; pend = []
        while i < n:
            t = lines[i].strip(); i += 1
            if not t or t.startswith("/*") and t.endswith("*/"): continue
            if t.startswith("#if"):
                d = 1
                while d:
                    u = lines[i].strip(); i += 1
                    d += u.startswith("#if") - u.startswith("#endif")
                continue
            t = t.replace("g_ct_regs.lo", "r[32]").replace("g_ct_regs.hi", "r[33]")
            if t in ("uint32_t * const r = g_ct_regs.r;", "r[0] = 0;"): continue
            if t.startswith("uint8_t * const spp"): f.spp = True; f.add(St("spp", t, {29})); continue
            if t.startswith("L_") and t.endswith(":;"): f.lab[t[:-2]] = len(f.st); f.add(St("l", t)); continue
            m = re.match(r'^\{ int _taken = \((.*?)\); (.*?) ?if \(_taken\) \{$', t)
            if m:
                cond, ds = m.groups()
                c = St("b", cond, regs(cond)); f.add(c); f.add(simple(ds)); b = St("if", ""); f.add(b); pend.append(b); continue
            if t == "} }": e = St("e", ""); f.add(e); pend.pop().succ = e; continue
            m = re.match(r'^goto (\w+);$', t)
            if m: f.add(St("g", m.group(1))); continue
            m = re.match(r'^\{ uint32_t _tgt = r\[(\d+)\]; (.*)\}$', t)
            if m:
                rest = m.group(2).strip(); f.add(St("t", "_tgt = r[%s];" % m.group(1), {int(m.group(1))} - {0}))
                q = re.match(r'^(r\[\d+\] = 0x[0-9A-F]+U;)? ?(.*?) ?(switch \(_tgt\) \{.*\}|ct_native_call\(_tgt\); return;|ct_native_call\(_tgt\);)$', rest)
                f.add(simple(q.group(1) or "")); f.add(simple(q.group(2))); z = q.group(3)
                if z.startswith("switch"): f.add(St("w", z))
                else:
                    f.add(St("c", "ct_native_call(_tgt);", (), (), "IND"))
                    if "return" in z: f.add(St("r", ""))
                continue
            if t.startswith("{ ct_jmpbuf_t"): f.setjmp = True; f.add(St("j", t, {4}, {2})); continue
            if t.startswith("if (r[31]"): f.add(St("s", t, {31})); continue
            if t == "noret;": f.add(St("x", "")); continue
            if t == "return;": f.add(St("r", "")); continue
            if t.endswith("return;"):
                f.add(call_st(t[:-7].strip())); f.add(St("r", "")); continue
            m = CALL.match(t)
            if m and not re.match(r'ct_(wr|sw|SP)|CT_SP', t): f.add(call_st(t)); continue
            f.add(simple(t))
        f.add(St("r", ""))
        s = f.st; pos = {id(x): k for k, x in enumerate(s)}
        for k, x in enumerate(s):
            if x.k == "g": x.succ = [f.lab[x.t]]
            elif x.k in ("r", "x"): x.succ = []
            elif x.k == "if": x.succ = [k + 1, pos[id(x.succ)]]
            elif x.k == "w": x.succ = [f.lab[l] for l in re.findall(r'goto (L_\w+);', x.t)]
            else: x.succ = [k + 1]
        # alcancaveis
        seen = {0}; w = [0]
        while w:
            for j in s[w.pop()].succ:
                if j not in seen: seen.add(j); w.append(j)
        f.reach = seen
        f.pred = [[] for _ in s]
        for k in seen:
            for j in s[k].succ: f.pred[j].append(k)
    def spfast(f):
        """acessos sp+K viram ponteiro fixo da entrada + K (K absoluto), se o deslocamento de sp e unico em cada ponto"""
        A = {0: 0}; w = [0]
        while w:
            k = w.pop(); x = f.st[k]; a = A[k]
            if 29 in x.df:
                m = re.match(r'^r\[29\] = \(r\[29\] \+ (-?\d+)\);$', x.t)
                if not m: return
                if SPX.search(x.t): return
                a += int(m.group(1))
            for j in x.succ:
                if j not in A: A[j] = a; w.append(j)
                elif A[j] != a: return
        any_ = False
        for k in f.reach:
            x = f.st[k]
            if x.k not in ("s", "b") or not SPX.search(x.t): continue
            a = A[k]
            def rp(m):
                wd = int(m.group(2)); kk = a + int(m.group(3))
                if kk % (wd // 8): return m.group(0)
                kk ^= 3 if wd == 8 else 2 if wd == 16 else 0
                return ("CT_SPR%d(spp, %d)" % (wd, kk)) if m.group(1) == "rd" else ("CT_SPW%d(spp, %d, " % (wd, kk))
            t = SPX.sub(rp, x.t)
            if t != x.t:
                any_ = True; x.t = t; x.use = frozenset(regs(t) if not (x.k == "s" and x.df and ASG.match(t)) else regs(ASG.match(t).group(2)))
        if any_:
            f.spp = True; s0 = St("spp", "", {29}); s0.succ = [1]
            f.st.insert(0, s0)
            for x in f.st[1:]: x.succ = [j + 1 for j in x.succ]
            f.lab = {a: b + 1 for a, b in f.lab.items()}; f.reach = {0} | {k + 1 for k in f.reach}; f.pred = [[]] + [[j + 1 for j in p] for p in f.pred]; f.pred[1].append(0)
    def spnet(f):
        """sp volta ao valor de entrada em todas as saidas?"""
        A = {0: 0}; w = [0]
        while w:
            k = w.pop(); x = f.st[k]; a = A[k]
            if 29 in x.df:
                m = re.match(r'^r\[29\] = \(r\[29\] \+ (-?\d+)\);$', x.t)
                if not m: return False
                a += int(m.group(1))
            if x.k == "r" and a: return False
            for j in x.succ:
                if j not in A: A[j] = a; w.append(j)
                elif A[j] != a: return False
        return True

def analyze(fns, dispatch_all):
    by = {f.name: f for f in fns}
    MOD = {f.name: set() for f in fns}
    for f in fns: f.spfast(); f.spok = f.spnet()
    ALLS = frozenset(SREGS)
    def modset(c, indm): return HAL_MOD if c == "HAL" else indm if c == "IND" else MOD[c]
    indm = set(ABI_MOD)
    # MOD + registradores preservados (ponto fixo)
    order = list(fns); it = 0
    callers = {}
    for f in fns:
        for x in f.st:
            if x.k == "c" and x.callee in by: callers.setdefault(x.callee, set()).add(f.name)
    work = set(MOD); ind_users = [f.name for f in fns if any(x.k == "c" and x.callee == "IND" for x in f.st)]
    while work:
        it += 1; nxt = set(); oldind = frozenset(indm)
        for nme in sorted(work):
            f = by[nme]; m = set()
            for k in f.reach:
                x = f.st[k]; m |= x.df
                if x.k == "c": m |= modset(x.callee, indm)
            if f.spok: m.discard(29)
            cand = (m & ALLS) if f.spp else set()
            f.pres = preserved(f, cand, lambda c: modset(c, indm)) if cand else set()
            m -= f.pres
            if m - MOD[nme]:
                MOD[nme] |= m; nxt |= callers.get(nme, set())
        if frozenset(indm) != oldind: nxt |= set(ind_users)
        work = nxt
    # salvamentos inuteis
    removed = 0
    for f in fns: removed += drop_saves(f)
    # IN / LO
    IN = {n: set() for n in MOD}; LO = {n: set() for n in MOD}; ini = set(ABI_IN); loi = {2, 3}
    work = set(MOD)
    def inset(c): return HAL_IN if c == "HAL" else ini if c == "IND" else IN[c]
    passes = 0
    while work:
        passes += 1; nxt = set(); a0 = frozenset(ini); l0 = frozenset(loi)
        for nme in sorted(work):
            f = by[nme]; out = MOD[nme] & (LO[nme] | (loi if nme in dispatch_all else set()))
            live = f.live = liveness(f, out, inset, lambda c: modset(c, indm))
            new = live[0][0] - {0}
            if new - IN[nme]: IN[nme] |= new; nxt |= callers.get(nme, set()) | {nme}
            for k in f.reach:
                x = f.st[k]
                if x.k == "c":
                    la = live[k][1]
                    if x.callee == "IND": continue         # convencao de C: so v0/v1 voltam
                    if x.callee in by and (la & MOD[x.callee]) - LO[x.callee]: LO[x.callee] |= la & MOD[x.callee]; nxt.add(x.callee)
        if frozenset(ini) != a0: nxt |= set(ind_users)
        if frozenset(loi) != l0: nxt |= set(dispatch_all)
        work = nxt
    for f in fns:
        f.IN = set(IN[f.name]); f.OUT = MOD[f.name] & (LO[f.name] | (loi if f.name in dispatch_all else set())); f.MOD = MOD[f.name]
        f.live = liveness(f, f.OUT, inset, lambda c: modset(c, indm)); f.IN = set(f.live[0][0]) - {0}
        f.par = [r for r in PRIO if r in f.IN][:4]; f.inm = [r for r in sorted(f.IN) if r not in f.par]
        f.ret = 2 in f.OUT; f.outm = sorted(f.OUT - {2})
    return dict(by=by, ini=set(ini), indm=set(indm), loi=set(loi), removed=removed)

def preserved(f, cand, mod):
    st = f.st; IN = {0: (frozenset(cand), {})}; w = [0]
    while w:
        k = w.pop(); x = st[k]; bits, sl = IN[k]; bits = set(bits); sl = dict(sl)
        m = SPW.match(x.t) if x.k == "s" else None
        if m and int(m.group(2)) in cand and int(m.group(2)) in bits: sl[int(m.group(1))] = int(m.group(2))
        elif x.k == "s":
            for rw, sz, o in SPANY.findall(x.t):
                if rw == "W":
                    o = int(o) & ~3; sl.pop(o, None)
        if x.df:
            m = SPR.match(x.t)
            for d in x.df:
                bits.discard(d)
                if m and sl.get(int(m.group(2))) == d: bits.add(d)
        if x.k == "c": bits -= set(mod(x.callee))
        nb = frozenset(bits)
        for j in x.succ:
            if j not in IN: IN[j] = (nb, sl); w.append(j)
            else:
                ob, os_ = IN[j]; b2 = ob & nb; s2 = {a: b for a, b in os_.items() if sl.get(a) == b}
                if b2 != ob or len(s2) != len(os_): IN[j] = (b2, s2); w.append(j)
    res = set(cand)
    for k in f.reach:
        if st[k].k == "r": res &= IN[k][0]
    f.ent = IN
    return res

def drop_saves(f):
    if not f.pres or not f.spp: return 0
    st = f.st; n = 0
    loads = {}; other = set()
    for k in f.reach:
        x = st[k]
        if x.k not in ("s", "b"): continue
        m = SPR.match(x.t) if x.k == "s" else None
        if m: loads.setdefault(int(m.group(2)), []).append((k, int(m.group(1))))
        for rw, sz, o in SPANY.findall(x.t):
            if rw == "R" and not m: other.add(int(o) & ~3)
    for k in sorted(f.reach):
        x = st[k]; m = SPW.match(x.t) if x.k == "s" else None
        if not m: continue
        K, s = int(m.group(1)), int(m.group(2))
        if s not in f.pres or s not in f.ent[k][0] or K in other or K not in loads: continue
        if any(d != s for _, d in loads[K]): continue
        ok = True
        for lk, _ in loads[K]:      # depois do carregamento o registrador nao pode ser usado
            seen = set(); w = list(st[lk].succ)
            while w and ok:
                j = w.pop()
                if j in seen: continue
                seen.add(j); y = st[j]
                if s in y.use: ok = False
                if y.k == "c": ok = False
                if s in y.df: continue
                w += y.succ
            if not ok: break
        if not ok: continue
        st[k] = z = St("n", ""); z.succ = x.succ; n += 1
        for lk, _ in loads[K]:
            if st[lk].k != "n": o = st[lk]; st[lk] = z = St("n", ""); z.succ = o.succ
    return n

def liveness(f, out, inset, mod):
    st = f.st; N = len(st); L = [frozenset()] * N; A = [frozenset()] * N; fo = frozenset(out)
    w = sorted(f.reach); inq = set(w)
    while w:
        k = w.pop(); inq.discard(k); x = st[k]
        if x.k == "r": a = fo; b = fo
        elif x.k == "x": a = b = frozenset()
        else:
            a = L[x.succ[0]] if len(x.succ) == 1 else frozenset().union(*[L[j] for j in x.succ])
            if x.k == "c": b = (a - frozenset(mod(x.callee))) | frozenset(inset(x.callee))
            else: b = (a - x.df) | x.use
        A[k] = a
        if b != L[k]:
            L[k] = b
            for j in f.pred[k]:
                if j not in inq: inq.add(j); w.append(j)
    return [(L[k], A[k]) for k in range(N)]

def sig(f, proto=False):
    p = ", ".join(("uint32_t q%d" % r) for r in f.par) or "void"
    return "%s %s(%s)" % ("uint32_t" if f.ret else "void", f.name, p)

def q(s): return R_.sub(lambda m: "0U" if m.group(1) == "0" else "q" + m.group(1), s)

def emit(f, info):
    by = info["by"]; o = []; used = set()
    for k in f.reach:
        x = f.st[k]; used |= x.use | x.df
        if x.k == "c":
            la = f.live[k][1]
            g = by.get(x.callee)
            used |= (g.IN | (g.OUT & la)) if g else (HAL_IN if x.callee == "HAL" else info["ini"]) | ((HAL_MOD if x.callee == "HAL" else info["indm"]) & la)
    used |= f.IN | f.OUT
    used.discard(0); used.discard(28)
    vol = "volatile " if f.setjmp else ""
    o.append("%s {" % (sig(f) if not f.setjmp else sig(f).replace("uint32_t q", "uint32_t p")))
    o.append("    uint32_t * const R = g_ct_regs.r; (void)R;")
    dec = []
    for r in sorted(used):
        if r in f.par:
            if f.setjmp: dec.append("q%d = p%d" % (r, r))
        elif r in f.IN: dec.append("q%d = R[%d]" % (r, r))
        else: dec.append("q%d = 0" % r)
    for i in range(0, len(dec), 8): o.append("    %suint32_t %s;" % (vol, ", ".join(dec[i:i + 8])))
    if f.setjmp: o.append("    ct_jmpbuf_t * volatile _jb;")
    if any(x.k == "t" for x in f.st): o.append("    uint32_t _tgt;")
    k = 0; st = f.st
    for k, x in enumerate(st):
        if x.k == "l": o.append(x.t); continue
        if k not in f.reach:
            if x.k == "if": o.append("    { if (0) {")
            elif x.k == "e": o.append("    } }")
            continue
        if x.k in ("n",): continue
        if x.k == "s": o.append("    " + q(x.t))
        elif x.k == "spp": o.append("    uint8_t * const spp = (uint8_t *)(uintptr_t)q29;")
        elif x.k == "b": o.append("    { const int _taken = (%s);" % q(x.t))
        elif x.k == "if": o.append("    if (_taken) {")
        elif x.k == "e": o.append("    } }")
        elif x.k == "g": o.append("    goto %s;" % x.t)
        elif x.k == "t": o.append("    " + q(x.t))
        elif x.k == "w": o.append("    " + re.sub(r'case \w+: (goto \w+;) default:.*$', r'default: \1 }', x.t))
        elif x.k == "x": o.append("    return%s;" % (" 0" if f.ret else ""))
        elif x.k == "r":
            s = " ".join("R[%d] = q%d;" % (r, r) for r in f.outm)
            o.append("    { %s return%s; }" % (s, " q2" if f.ret else ""))
        elif x.k == "j":
            sv = [r for r in sorted(used) if r in (16, 17, 18, 19, 20, 21, 22, 23, 29, 30, 31)]
            o.append("    { _jb = ct_get_jmpbuf(q4); %s int _jr = setjmp(_jb->jb); if (_jr != 0) { %s } q2 = (uint32_t)_jr; }"
                     % (" ".join("_jb->saved.r[%d] = q%d;" % (r, r) for r in sv), " ".join("q%d = _jb->saved.r[%d];" % (r, r) for r in sv)))
        elif x.k == "c":
            la = f.live[k][1]; g = by.get(x.callee)
            if g:
                pre = " ".join("R[%d] = %s;" % (r, "q%d" % r) for r in g.inm)
                a = ", ".join("q%d" % r for r in g.par)
                post = " ".join("q%d = R[%d];" % (r, r) for r in g.outm if r in la)
                c = "%s(%s);" % (g.name, a)
                if g.ret and 2 in la: c = "q2 = " + c
            else:
                S = HAL_IN if x.callee == "HAL" else info["ini"]; M = HAL_MOD if x.callee == "HAL" else info["indm"]
                pre = " ".join("R[%d] = q%d;" % (r, r) for r in sorted(S) if r != 28)
                post = " ".join("q%d = R[%d];" % (r, r) for r in sorted(M) if r in la)
                c = x.t
            o.append("    %s %s %s" % (pre, c, post))
    o.append("}")
    return o


def build(items, dispatch_all):
    """items: lista (nome, linhas do corpo). Devolve {nome: linhas prontas}, e as assinaturas."""
    fns = [Fn(n, l) for n, l in items]
    info = analyze(fns, dispatch_all)
    out = {}
    for f in fns:
        l = emit(f, info)
        if f.name == "slus_fn_80046754":     # tick do sequenciador de som: roda na cadencia do tempo real
            n = f.name + "_b"; l[0] = "static " + l[0].replace(f.name, n)
            sv = " ".join("const uint32_t s%d = g_ct_regs.r[%d];" % (r, r) for r in f.inm); rs = " ".join("g_ct_regs.r[%d] = s%d;" % (r, r) for r in f.inm)
            l += ["%s {" % sig(f), "    uint32_t v = 0; %s" % sv, "    for (uint32_t n = ct_akao_ticks_due(); n; n--) { %s %s%s(%s); ct_spu_tick(); }" % (rs, "v = " if f.ret else "", n, ", ".join("q%d" % r for r in f.par)),
                  "    (void)v; return%s;" % (" v" if f.ret else ""), "}"]
        out[f.name] = l
    return out, info
