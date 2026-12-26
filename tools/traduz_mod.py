#!/usr/bin/env python3
"""Textos do titulo, do cartao e do arquivo de sistema: grava versoes traduzidas dos modulos e das imagens de letras em build/fs2/lang/{pt,en}.
Nos modulos toda frase e apontada por tabela, entao as frases novas podem mudar de lugar dentro do proprio bloco de texto."""
import os, re, struct, sys
AQUI = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, AQUI); RAIZ = os.path.dirname(AQUI)
import pak
BASE = 0x8009FC00
# modulo -> imagem de letras
MODS = {"MC_READ": "READ0", "MC_WRITE": "WRIT0", "MC_SYSTM": "SYST0", "SYSDEMO": "OMK_MES"}
LIVRES = [92, 93, 94, 89, 95, 82, 83, 72, 66, 78, 79, 80, 73, 87, 86]        # letras que esses textos nao usam
LET = {c: i for i, c in enumerate("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789!?")}
LET.update({"~": 64, ":": 65, "'": 67, "-": 68, ".": 69, ",": 70, "…": 71, "+": 74, "%": 77, " ": 88, '"': 90, "/": 0x80})
INV = {v: k for k, v in LET.items()}; INV[91] = '"'; INV[66] = '"'
AC = {"á": "a/", "é": "e/", "í": "i/", "ó": "o/", "ú": "u/", "à": "a\\", "â": "a^", "ê": "e^", "ô": "o^", "ã": "a~", "õ": "o~", "ç": "c,", "É": "E/", "Á": "A/", "Í": "I/", "Ó": "O/", "Ú": "U/", "Ã": "A~", "Ç": "C,"}
DES = {"/": ["...33.", "..331."], "\\": [".33...", "..33.."], "^": ["..33..", ".31133"], "~": [".33.31", "33133."], ",": ["..33..", ".331..", "..11.."]}
LARG0 = bytes([7, 7, 7, 7, 6, 7, 7, 7, 5, 7, 8, 6, 9, 8])
EN = {"SLOT 1": "LOAD GAME", "SLOT 2": "LANGUAGE", "Load data from MEMORY CARD/slot 1.": "Load a saved game.",
      "Load data from MEMORY CARD/slot 2.": "Idioma: mudar para português.", "No save data found on /MEMORY CARD slot 2.": "Language: English"}
PT = {"SLOT 1": "CARREGAR", "SLOT 2": "IDIOMA", "Load data from MEMORY CARD/slot 1.": "Carregar um jogo salvo.", "Load data from MEMORY CARD/slot 2.": "Language: change to English.", "No save data found on /MEMORY CARD slot 2.": "Idioma: português"}

def rotulos(b, dic, nome):
    """textos 8x8 em casas de 32 bytes, terminados em zero: troca no proprio lugar"""
    A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789!?/:\"'-.,"; cod = lambda t: bytes(0xFF if c == " " else 0x80 + A.index(c) for c in t); n = 0
    for k, v in dic.items():
        c = bytes.fromhex("928b8e93ff7" + str(int(k[5]) + 3)) if k.startswith("SLOT") else cod(k); i = -1
        while (i := b.find(b"\0" + c + b"\0", i + 1, 0x12000)) >= 0:
            j = i + 1; e = j + len(c)
            while e < len(b) and b[e] == 0: e += 1
            if e - j <= len(v) or (nome not in ("MC_READ",) and k.startswith("SLOT")): continue
            b[j:j + max(len(c), len(v))] = cod(v).ljust(max(len(c), len(v)), b"\0"); n += 1
    return n

def frases(b):
    """{endereco no modulo: texto} de toda frase terminada em FF apontada por alguma palavra do modulo; ref: onde estao os ponteiros"""
    f, ref = {}, {}
    for i in range(0, len(b) - 3, 4):
        p = struct.unpack_from("<I", b, i)[0] - BASE
        if not 0 <= p < len(b) - 2 or (p > 0 and b[p - 1] not in (0, 0xFF, 0x80)): continue
        e = b.find(b"\xff", p, p + 400)
        if e <= p: continue
        s = b[p:e]
        if s[-1] != 0x80 or any(c > 0x5F and c != 0x80 for c in s): continue
        f[p] = "".join(INV.get(c, "{%02X}" % c) for c in s[:-1]); ref.setdefault(p, []).append(i)
    return f, ref

def traduz(nome, dic, fora, aviso):
    b = bytearray(open(os.path.join(RAIZ, "build/extracted/GAME2", nome + ".BIN"), "rb").read())
    f, ref = frases(b); w = b.find(LARG0); assert w > 0, nome
    larg = lambda t: sum(b[w + (cod[c] if c in cod else LET[c])] for c in t)
    acentos = sorted({c for t in f.values() for c in dic.get(t, "") if c in AC}); assert len(acentos) <= len(LIVRES), acentos
    cod = dict(zip(acentos, LIVRES))
    for c in acentos: b[w + cod[c]] = b[w + LET[AC[c][0]]] + (1 if c == "í" else 0)
    muda = {p: dic[t] for p, t in f.items() if t in dic}
    fora |= {t for t in f.values() if t not in dic and re.search("[a-z]{3}", t)}
    # espaco das frases trocadas (com o alinhamento de 4 que vem depois) vira espaco livre
    vaos = []
    for p in sorted(muda):
        e = b.index(0xFF, p) + 1; e = (e + 3) & ~3
        if vaos and vaos[-1][1] >= p: vaos[-1][1] = max(e, vaos[-1][1])
        else: vaos.append([p, e])
    feito = {}
    for p in sorted(muda, key=lambda p: -len(muda[p])):
        t = muda[p]; s = bytes(cod[c] if c in cod else LET[c] for c in t) + b"\x80\xff"; mx = max(map(larg, f[p].split("/")))
        for l in t.split("/"):
            if larg(l) > max(mx, 190 if len(f[p]) > 25 else 0) + 8: aviso.append(f"{nome}: {larg(l)}>{mx}: {l}")
        if s not in feito:
            v = min((v for v in vaos if v[1] - v[0] >= len(s)), key=lambda v: v[1] - v[0], default=None)
            if v is None: raise SystemExit(f"{nome}: sem espaco para {t}")
            feito[s] = v[0]; b[v[0]:v[0] + len(s)] = s; v[0] = (v[0] + len(s) + 3) & ~3
        for i in ref[p]: struct.pack_into("<I", b, i, BASE + feito[s])
    return bytes(b), cod

def letras(nome, cod):
    """desenha as letras com acento nas casas livres da imagem (4 bits, casas de 12x12, 21 por linha)"""
    d = bytearray(open(os.path.join(RAIZ, "build/extracted/IMAI", nome + ".TIM"), "rb").read())
    n = struct.unpack_from("<I", d, 8)[0]; o = 8 + n + 12; lin = struct.unpack_from("<H", d, 8 + n + 8)[0] * 2
    def pos(k, x, y): return o + (k // 21 * 12 + y) * lin + (k % 21 * 12 + x) // 2, (k % 21 * 12 + x) % 2 * 4
    def le(k, x, y): p, s = pos(k, x, y); return d[p] >> s & 15
    def poe(k, x, y, v): p, s = pos(k, x, y); d[p] = d[p] & ~(15 << s) | v << s
    claro = max(le(LET["a"], x, y) for y in range(12) for x in range(12)); mapa = {}
    topo = min(y for y in range(12) if any(le(LET["a"], x, y) for x in range(12)))
    from collections import Counter
    cs = [v for v, _ in Counter(le(LET["a"], x, y) for y in range(12) for x in range(12)).most_common() if v]
    luz, som = cs[0], cs[1]
    for c, k in cod.items():
        bb, t = LET[AC[c][0]], AC[c][1]; m = AC[c][0].isupper(); G = [[le(bb, x, y) for x in range(12)] for y in range(12)]
        if t != ",":
            if m: G = [[0] * 12] * 2 + [G[y] for y in (0, 1, 3, 4, 6, 7, 8, 9, 10, 11)]
            else: G = [[0] * 12] * 2 + G[2:]
        G = [list(l) for l in G]; y0 = 8 if t == "," else topo - 3 if topo >= 3 else 0; dx = -1 if AC[c][0] in "iI" else 0
        for y, l in enumerate(DES[t]):
            for x, v in enumerate(l):
                if v != "." and 0 <= x + dx: G[y0 + y][x + dx] = luz if v == "3" else som
        for y in range(12):
            for x in range(12): poe(k, x, y, G[y][x])
    return bytes(d)

def grava(idioma, rel, d):
    p = os.path.join(RAIZ, "build/fs2/lang", idioma, rel.lower() + ".pak"); os.makedirs(os.path.dirname(p), exist_ok=True)
    open(p, "wb").write(pak.pak(d, 32))

def main():
    dic = {}
    for l in open(os.path.join(RAIZ, "lang/ptbr/menus8.txt"), encoding="utf-8"):
        if l[0] != "#" and "|" in l: k, v = l.rstrip("\n").split("|", 1); dic[k] = v
    fora, aviso = set(), []
    rot = dict(l.rstrip("\n").split("|") for l in open(os.path.join(RAIZ, "lang/ptbr/rotulos8.txt"), encoding="utf-8") if l[0] != "#" and "|" in l)
    for m, t in MODS.items():
        dm = dict(dic); dm.update(PT if m == "MC_READ" else {})
        b, cod = traduz(m, dm, fora, aviso); b = bytearray(b); nr = rotulos(b, rot, m); print(f"[TEXTO] {m}: {nr} rotulos"); grava("pt", f"GAME2/{m}.BIN", bytes(b)); tim = {**cod}; grava("pt", f"IMAI/{t}.TIM", letras(t, tim))
    b, cod = traduz("MC_READ", EN, set(), aviso); b = bytearray(b); rotulos(b, {"SLOT 1": "LOAD GAME", "SLOT 2": "LANGUAGE"}, "MC_READ"); b = bytes(b); grava("en", "GAME2/MC_READ.BIN", b); grava("en", "IMAI/READ0.TIM", letras("READ0", cod))
    o = bytearray(open(os.path.join(RAIZ, "build/extracted/GAME2/OMAKE.BIN"), "rb").read()); rotulos(o, rot, "OMAKE"); grava("pt", "GAME2/OMAKE.BIN", bytes(o))
    print("[TEXTO] sem traducao:", sorted(fora)); print("\n".join(aviso))

if __name__ == "__main__": main()
