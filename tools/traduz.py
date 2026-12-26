#!/usr/bin/env python3
"""Monta os bancos de texto em portugues (build/fs2/lang/pt/bXX.bin.pak) com o mesmo formato dos bancos de 64 KB da ROM.BIN:
as tabelas de ponteiros ficam onde estavam, e as frases de lang/ptbr/*.txt entram no lugar das originais.
Notacao: / quebra de linha, paragrafo e secao = fim de pagina, {C}{M}... nomes, {>07} recuo (opcao), {>c} centralizado, {3:0A} pausa.
As linhas longas quebram sozinhas pela largura real das letras."""
import glob, os, re, struct, sys
AQUI = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, AQUI); RAIZ = os.path.dirname(AQUI)
import pak
BANCOS = [(0x370000, 900), (0x385000, 768), (0x38F000, 106), (0x39B000, 529), (0x3CBC00, 542), (0x36AD10, 187), (0x18F000, 81), (0x1ED000, 78), (0x1EE700, 39), (0x1EEE00, 145)]
ARQ = {"3700": 0x370000, "3850": 0x385000, "38f0": 0x38F000, "39b0": 0x39B000, "3cbc": 0x3CBC00, "36ad": 0x36AD10, "18f0": 0x18F000, "1ed0": 0x1ED000, "1ee7": 0x1EE700, "1eee": 0x1EEE00}
C = {c: 0x80 + i for i, c in enumerate("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789!?")}
C.update({"\\": 0xC0, ":": 0xC1, "'": 0xC3, "-": 0xC4, ".": 0xC5, ",": 0xC6, "…": 0xC7, ";": 0xC8, "&": 0xC9, "+": 0xCA, "(": 0xCB, ")": 0xCC, "%": 0xCD, " ": 0xD8, "“": 0xDA, "”": 0xDB})
ACENTOS = "áâãàçéêíóôõúÁÃÉÊÍÓÔÇÚÀ"                       # mesma ordem de src/hal/ct_lang.c
C.update(dict(zip(ACENTOS, [0xDC, 0xDD, 0xDE, 0xDF, 0xE8, 0xEA, 0xEB, 0xEC, 0xED, 0xEE, 0xEF, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA, 0xFB, 0xFC])))
LARG = [7,7,7,7,6,6,7,7,5,7,8,6,9,8,7,7,7,7,6,7,7,7,11,7,7,7,7,7,6,7,7,6,7,7,3,6,7,3,11,7,7,7,7,6,6,5,7,7,11,7,7,7,7,4,7,7,8,7,7,7,7,7,3,7,5,3,6,3,8,3,3,9,3,7,8,4,4,9,8,6,7,10,8,8,12,12,12,12,4,12,6,6] + [4] * 36
for c, b in zip(ACENTOS, "aaaaceeiooouAAEEIOOCUA"): LARG[C[c] - 0x80] = LARG[C[b] - 0x80] + (1 if b == "i" else 0)
NOMES = {"C": 0x13, "M": 0x14, "L": 0x15, "R": 0x16, "F": 0x17, "A": 0x18, "G": 0x19, "c": 0x1A, "1": 0x1B, "2": 0x1C, "3": 0x1D, "N": 0x1E, "I": 0x1F, "E": 0x20}
LARG_NOME, LARG_CAIXA, LINHAS = 38, 230, 4

def pecas(t): return re.findall(r"\{[^}]*\}|.", t)
def larg(t):
    n = 0
    for p in pecas(t):
        if p[0] != "{": n += LARG[C[p] - 0x80]
        elif p[1:-1] in NOMES: n += LARG_NOME + 4
        elif p[1] == ">": n += 0 if p[2] == "c" else 4 * int(p[2:4], 16)
        elif re.fullmatch(r"\{[0-9A-F]{2}\}", p): n += LARG[max(0, int(p[1:3], 16) - 0x80)] if int(p[1:3], 16) >= 0x80 else 14
    return n
def quebra(l):
    if larg(l) <= LARG_CAIXA or l.startswith("{>"): return [l]
    o, a = [], ""
    for w in l.split(" "):
        n = a + (" " if a else "") + w
        if a and larg(n) > LARG_CAIXA: o.append(a); a = w
        else: a = n
    return o + [a]
def bytes_linha(l):
    o = bytearray()
    if l.startswith("{>c}"):
        l = l[4:]; o += bytes([0xD9, max(1, (LARG_CAIXA + 6 - larg(l)) // 8)])
    ps = pecas(l); i = 0
    while i < len(ps):
        p = ps[i]; i += 1
        if p[0] != "{": o.append(C[p]); continue
        v = p[1:-1]
        if v in NOMES:
            o.append(NOMES[v])
            if i < len(ps) and ps[i] == " ": i += 1          # o jogo ja poe um espaco depois do nome
        elif v[0] == ">": o += bytes([0xD9, int(v[1:], 16)])
        elif v[0] == "3" and v[1:2] == ":": o += bytes([3, int(v[2:], 16)])
        else: o.append(int(v, 16))
    return bytes(o)
def monta(t, orig, nome, avisos):
    nl = 0xF1 if 0xF1 in orig or (0xF0 not in orig and ("¶" in t or re.search(r"^[^/¶§]{1,24}: ", t))) else 0xF0
    fim = b"\0"
    if t.endswith("{3:00}"): t = t[:-6]; fim = b"\3\0"
    out = bytearray(); sep = re.findall("[¶§]", t); cont = None
    for k, pg in enumerate(re.split("[¶§]", t)):
        if k: out.append(0x0C if sep[k - 1] == "¶" else 0x0B)
        L = [x for l in pg.split("/") for x in quebra(l)]
        if any("{>07}" in l for l in L):
            if len(L) != len(pg.split("/")) or len(L) > LINHAS: avisos.append(f"{nome}: opcoes mudaram de linha: {pg}")
        for l in L:
            if larg(l) > LARG_CAIXA + 6: avisos.append(f"{nome}: linha larga ({larg(l)}): {l}")
        for j in range(0, len(L), LINHAS):
            if j: out.append(0x0C if nl == 0xF1 else 0x0B)
            out += bytes([nl]).join(bytes_linha(l) for l in L[j:j + LINHAS])
    return bytes(out) + fim

def main(rom=os.path.join(RAIZ, "build/extracted/ROM.BIN"), out=os.path.join(RAIZ, "build/fs2/lang/pt")):
    R = open(rom, "rb").read(); u = lambda a: struct.unpack_from("<H", R, a)[0]; tr = {}; avisos = []
    for f in sorted(glob.glob(os.path.join(RAIZ, "lang/ptbr/*.txt"))):
        b = ARQ.get(os.path.basename(f)[:4])
        if b is None: continue
        for l in open(f, encoding="utf-8"):
            i, _, t = l.rstrip("\n").partition("|")
            if t: tr[(b, int(i))] = t
    def bruto(o, k):
        a = i = (o & ~0xFFFF) + u(o + 2 * k)
        while R[i]:
            if R[i] == 3 and R[i + 1] == 0: return R[a:i + 2]
            i += 2 if R[i] in (3, 0xD9) or 0xE0 <= R[i] <= 0xE7 else 1
        return R[a:i + 1]
    igual = {}
    for (b, k) in sorted(tr): igual.setdefault(bruto(b, k), (b, k))
    os.makedirs(out, exist_ok=True); falta = 0; mem = {}
    for banco in sorted({b & ~0xFFFF for b, _ in BANCOS}):
        d = bytearray(R[banco:banco + 65536]); tabs = [(b, n) for b, n in BANCOS if b & ~0xFFFF == banco]; frases = {}
        usado = bytearray(65536)                              # so os trechos de texto e as tabelas podem mudar
        for b, n in tabs:
            for k in range(2 * n): usado[(b & 0xFFFF) + k] = 2
        for b, n in tabs:
            for k in range(n):
                o = bruto(b, k); key = igual.get(o)
                if key: s = mem.setdefault(key, None) or monta(tr[key], o, "%x:%d" % key, avisos); mem[key] = s
                else: s = o; falta += any(0x9A <= x <= 0xB3 or 0x21 <= x <= 0x72 or 0xE0 <= x <= 0xE7 for x in o)
                frases.setdefault(s, []).append((b, k))
        livre = [(tabs[i][0] & 0xFFFF) + 2 * tabs[i][1] for i in range(len(tabs))]; fins = [(t[0] & 0xFFFF) for t in tabs[1:]] + [0x10000]
        reg = list(zip(livre, fins)) + ([(0x100, tabs[0][0] & 0xFFFF)] if (tabs[0][0] & 0xFFFF) > 0x200 else [])
        ir = 0; p, f = reg[0]
        for s, usos in sorted(frases.items(), key=lambda x: -len(x[0])):
            while p + len(s) > f:
                ir += 1
                if ir >= len(reg): raise SystemExit(f"banco {banco:x}: texto nao cabe")
                p, f = reg[ir]
            d[p:p + len(s)] = s
            for b, k in usos: struct.pack_into("<H", d, (b & 0xFFFF) + 2 * k, p)
            p += len(s)
        open(os.path.join(out, f"b{banco >> 16:02x}.bin.pak"), "wb").write(pak.pak(bytes(d), 32))
        print(f"[TEXTO] banco {banco >> 16:02x}: {sum(map(len, frases))} bytes")
    print(f"[TEXTO] {len(tr)} frases em portugues, {falta} sem traducao, {len(avisos)} avisos"); print("\n".join(avisos[:60]))

if __name__ == "__main__": main()
