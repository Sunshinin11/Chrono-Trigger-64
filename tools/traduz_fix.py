#!/usr/bin/env python3
"""Textos do menu e da batalha: listas de trocas na memoria (build/fs2/lang/pt/menu.fix e btl.fix), aplicadas por src/hal/ct_lang.c
depois que o proprio jogo descomprime o modulo. Cada lista: 'CTFX', endereco e palavra que identificam o bloco original, n, o mesmo do modulo, e n trocas (endereco, tamanho, bytes)."""
import collections, os, re, struct, sys
AQUI = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, AQUI); RAIZ = os.path.dirname(AQUI)
import pak, traduz as T, mips2native as MN
BASE = 0x8009FC00; EX = os.path.join(RAIZ, "build/extracted")
le = lambda *p: open(os.path.join(EX, *p), "rb").read()
linhas = lambda n: [l.rstrip("\n").split("|", 1) for l in open(os.path.join(RAIZ, "lang/ptbr", n), encoding="utf-8") if l[0] != "#" and "|" in l]
A = {v: k for k, v in T.C.items() if v < 0xDC}; A[0xD2] = "→"; A[0xC0] = "/"
PONT = set(range(0xBE, 0xD3)) - {0xC0, 0xC9, 0xCA, 0xCB} | {0xDB}          # antes destes o jogo tira o espaco que vem depois da palavra

# neste codigo a tabela de larguras so tem 96 letras: os acentos ficam em casas que os textos nao usam. Os de 66 a 82 nunca comecam palavra,
# porque o jogo tira o espaco antes desses codigos (mesma lista em src/hal/ct_lang.c)
AC2 = {"ã": 66, "ç": 72, "ê": 78, "í": 80, "ó": 81, "õ": 82, "ú": 73, "á": 92, "é": 93, "Á": 94, "É": 95, "Í": 83}
C2 = {k: v for k, v in T.C.items() if k not in T.ACENTOS}; C2.update({k: 0x80 + v for k, v in AC2.items()})

class Lista:
    def __init__(s): s.r = []
    def poe(s, a, b): s.r.append((a, bytes(b)))
    def grava(s, nome, ea, ev, ma, mv):
        o = struct.pack(">6I", 0x43544658, ea, ev, len(s.r), ma, mv) + b"".join(struct.pack(">2I", a, len(b)) + b + b"\0" * (-len(b) % 4) for a, b in s.r)
        p = os.path.join(RAIZ, "build/fs2/lang/pt", nome + ".fix.pak"); os.makedirs(os.path.dirname(p), exist_ok=True); open(p, "wb").write(pak.pak(o, 32))
        print(f"[TEXTO] {nome}: {len(s.r)} trocas, {len(o)} bytes")

def palavra(m, p):
    e = m.index(0, p); return "".join(A.get(c, "<%02X>" % c) for c in m[p:e])
def dicio(m, off, n): return [palavra(m, struct.unpack_from("<I", m, off + 4 * k)[0] - BASE) for k in range(n)]

def cod(t, usa=None):
    """texto -> bytes; usa: {palavra: codigo} do dicionario novo. Nomes (11-20) e palavras do dicionario ja trazem o espaco seguinte."""
    t = re.sub(r"\{([A-Zc123])\}", lambda m: "<%02X>" % T.NOMES[m[1]], t).replace("♥", "<CF>").replace("→", "<D2>").replace("/", "\\")
    o = bytearray(); i = 0
    while i < len(t):
        m = re.match(r"<([0-9A-F]{2})>", t[i:])
        if m:
            v = int(m[1], 16); o.append(v); i += 4
            if 0x11 <= v <= 0x20 and v not in (0x12, 0x1F) and t[i:i + 1] == " ": i += 1
            continue
        if usa and (i == 0 or not t[i - 1].isalnum()):
            m = re.match(r"[^\W\d_]+", t[i:]); w = m[0] if m else ""; f = t[i + len(w):i + len(w) + 1]
            if w in usa and (f in (" ", "") or C2.get(f) in PONT):
                o += usa[w]; i += len(w) + (f == " "); continue
        o.append(C2[t[i]]); i += 1
    return bytes(o)
larg = lambda t: T.larg(re.sub(r"<..>", "", t.replace("/", "\\")).replace("→", ">").replace("♥", "").replace(">", "")) + 8 * t.count("♥")

def larguras(l, off):
    for c, k in AC2.items(): l.poe(BASE + off + k, [T.LARG[T.C[c] - 0x80]])
def rotulo(l, d, a0, de, para, n=1, sps=(0xEF, 0xFF, 0xD8)):
    """troca um rotulo 8x8 (letras em 80, espaco EF ou FF) por outro que caiba no mesmo lugar"""
    r = lambda t, sp: bytes(sp if c == " " else T.C["\\" if c == "/" else c] for c in t)
    for sp in sps:
        k = r(de, sp); i = d.find(k)
        if i >= 0: break
    else: raise SystemExit("rotulo nao achado: " + de)
    assert len(para) <= len(de), para
    while i >= 0 and n: l.poe(a0 + i, r(para.ljust(len(de)), sp)); i = d.find(k, i + 1); n -= 1

PAL = r"(?<!\w)[^\W\d_]{2,}(?=[ .,!…:;?”)]|$)"
limpa = lambda t: re.sub(r"<..>|\{.\}", " ", t)
def unid(t, usa):
    """o jogo desenha as frases aos poucos: uma letra ou uma palavra do dicionario por vez"""
    b = cod(t, usa); return len(b) - sum(1 for c in b if c == 0xE0)
def escolhe(frases, codigos, maxu, antes=()):
    """dicionario: primeiro o que falta para cada frase caber no limite de unidades, depois o que mais economiza"""
    usa = {}; c = collections.Counter(w for t in frases for w in re.findall(PAL, limpa(t)))
    for w in antes: usa.setdefault(w, codigos[len(usa)])
    while len(usa) < len(codigos):
        p = collections.Counter()
        for t in frases:
            f = unid(t, usa) - maxu
            if f > 0:
                for w in set(re.findall(PAL, limpa(t))) - set(usa): p[w] += min(f, len(w) - 1) * 100 + len(w)
        if not p: break
        w = max(p, key=lambda w: (p[w], w)); usa[w] = codigos[len(usa)]
    for w in sorted(c, key=lambda w: (-(len(w) - 1) * c[w], w)):
        if len(usa) == len(codigos): break
        if w not in usa and c[w] > 1: usa[w] = codigos[len(usa)]
    ruim = [(unid(t, usa), t) for t in frases if unid(t, usa) > maxu]
    if ruim: print("  acima de", maxu, "unidades:", len(ruim), ruim[:12])
    return usa

CONFIG = ["Som estéreo<FE>", "Modo de batalha<FE>", "Lembrar cursor do menu?<FE>", "Lembrar cursor da batalha?<FE>", "Lembrar técnica / item?<FE>", "Vel. da batalha", "Cor da janela<FE>",
          "Barra de batalha<FE>", "Controle<FE>", "Ajuda de técnica / item<FE>", "Vel. da barra<FE>", "Vel. das mensagens<FE>", " N", " S"]
VALOR = {"[Standard]": "Padrão", "[Custom]": "Próprio", "[Wait]": "Espera", "[Active]": "Ativo", "[Off]": "Não", "[On]": "Sim", " Y": " S"}

def menu():
    m = bytes(MN._load(os.path.join(EX, "GAME1/MENU.BIN"), True)); j = le("GAME1/JWKBIN.BIN"); J = 0x80110000; l = Lista()
    W = dicio(m, 0x3FBEC, 227); tr = dict(linhas("descricoes.txt")); u = lambda o: struct.unpack_from("<H", j, o)[0]
    def dec(p):
        o = ""
        while j[p]:
            if j[p] == 0xE0: o += "[" + W[j[p + 1]] + "]"; p += 2
            else: o += A.get(j[p], "<%02X>" % j[p]); p += 1
        return o
    livre = 0x9A000; feito = {}; falta = []; pt = []; uso = []                 # depois do fim do bloco (0x99AEB) ate 0x801B0000 so ha sobra da leitura
    for tab, n in ((0x9329E, 100), (0x93B45, 120)):
        for k in range(n):
            t = dec(0x90000 | u(tab + 2 * k)); p = tr.get(t); pt.append(p)
            if p is None:
                if len(t) > 3: falta.append(t)
                continue
            if larg(p) > 232: print("larga", larg(p), p)
            uso.append((J + tab + 2 * k, p))
    conf = {}; tc = 0x6D0CD                                             # tela de configuracao: tabela no banco 17, frases reescritas no mesmo trecho
    for k in range(50):
        o = 0x60000 | u(tc + 2 * k); t = dec(o)
        conf[tc + 2 * k] = CONFIG[k] if k < 12 else VALOR.get(t, t)
    usa = escolhe(sorted({p for _, p in uso} | set(conf.values())), [bytes([0xE0, k]) for k in range(227)], 18, [w for t in CONFIG + list(VALOR.values()) for w in re.findall(r"[^\W\d_]{3,}", limpa(t))]); a = 0x6D131
    for p in dict.fromkeys(p for _, p in uso): s = cod(p, usa) + b"\0"; feito[p] = livre; l.poe(J + livre, s); livre += len(s)
    for q, p in uso: l.poe(q, struct.pack("<H", feito[p] & 0xFFFF))
    fc = {}
    for t in dict.fromkeys(conf.values()): s = cod(t, usa) + b"\0"; fc[t] = a; l.poe(J + a, s); a += len(s)
    assert a <= 0x6D1FC, a - 0x6D1FC
    for q, t in conf.items(): l.poe(J + q, struct.pack("<H", fc[t] & 0xFFFF))
    for w, c in usa.items():
        s = cod(w) + b"\0"; l.poe(J + livre, s); l.poe(BASE + 0x3FBEC + 4 * c[1], struct.pack("<I", J + livre)); livre += len(s)
    # primeiro dicionario: so as frases da tela de nome e do modo de batalha usam estas palavras
    novas = {14: "Escreva", 15: "um", 16: "nome", 17: "Os", 18: "inimigos", 19: "atacam", 20: "mesmo", 21: "que", 22: "você", 23: "não", 24: "esteja", 25: "pronto",
             26: "Escolha", 27: "com", 28: "calma", 29: "os", 30: "itens", 31: "", 32: "e", 33: "lute", 34: "com estratégia", 35: "depois", 36: "aperte", 37: "o", 38: "botão", 39: "START"}
    for k, w in novas.items():
        s = cod(w) + b"\0"; l.poe(J + livre, s); l.poe(BASE + 0x3F330 + 4 * k, struct.pack("<I", J + livre)); livre += len(s)
    assert livre < 0xA0000
    for de, para in (("Swap", "Muda"), ("replace?", "sair?"), ("Use/Move  Organize", "Usar      Arrumar"), ("FastSlow", "Rap.Len."), ("Confirm", "Aceitar"), ("Cancel", "Voltar"),
                     ("Can't swap", "Troca"), ("members.", "vetada."), ("MP Used", "Uso MP"), ("Pts Need", "Faltam"), ("Attack ", "Ataque"), ("Defense", "Defesa"), ("Owned", "Tem"), ("Equipped", "Equipado"),
                     ("Tech Pts.", "Pts. Tec."), ("Weapon  Helmet  Armor   Accessory", "Arma    Elmo    Corpo   Extra")): rotulo(l, j, J, de, para)
    i = j.find(cod("Tech Pts.").replace(b"\xd8", b"\xef") + b"\x01" + cod("Need")); i = i if i >= 0 else j.find(b"\x01" + cod("Need")) - 9; assert i > 0; l.poe(J + i + 10, cod("Meta"))
    i = j.find(bytes.fromhex("96a1a8c3")); l.poe(J + i, cod("Quem vai")[:4] + b"\xef" + cod("vai  "))   # "Who'll you" / "replace?"
    for de, para in (("WEAPON", "ARMA"), ("HELMET", "ELMO"), ("ARMOR", "CORPO"), ("ACCESSORY", "EXTRA")): rotulo(l, m, BASE, de, para, 1, (0xFF,))
    l.poe(J + 0x93754, b"\0\0\0\0"); larguras(l, 0x3FF80); l.grava("menu", J + 0x93754, struct.unpack_from("<I", j, 0x93754)[0], BASE + 0x3FBEC, struct.unpack_from("<I", m, 0x3FBEC)[0]); print("  sem traducao:", falta)
    return pt[-120:]

def batalha(desc):
    y = le("GAME1/YANBIN6.BIN"); Y = 0x80154FEC; m = bytes(MN._load(os.path.join(EX, "GAME1/BTL.BIN"), True)); l = Lista(); L = linhas("batalha.txt")
    r8 = lambda a: a - Y                                        # endereco -> posicao no arquivo
    fr = {}                                                     # posicao na tabela -> texto
    for k, t in L: fr[(0x8017D000 + 2 * int(k)) if k[0] != "v" else 0x8019EF11 + 2 * int(k[1:])] = t
    for k, t in enumerate(desc):
        if t: fr[0x80173802 + 2 * k] = t
    # dicionario novo: as palavras que mais economizam (82 codigos de 1 byte, 98 de 2)
    usa = escolhe(sorted(set(fr.values())), [bytes([0x21 + k]) for k in range(82)] + [bytes([0xE0, 1 + k]) for k in range(98)], 30); top = list(usa)
    livres = {0x17: [(0x8017364E, 434), (0x801741D2, 1582), (0x8017FC4F, 945), (0x80173820, 0x173DDB - 0x173820), (0x8017D201, 0x17DE8C - 0x17D201)], 0x19: [(0x8019DC1A, 998)]}
    for b, v in livres.items():
        for a, n in v[:3] if b == 0x17 else v: assert set(y[r8(a):r8(a) + n]) == {0xFF}, hex(a)
    # as palavras tambem vao para o espaco livre (ponteiros de 32 bits)
    pos = {b: [list(x) for x in v] for b, v in livres.items()}
    def aloca(b, s):
        for v in pos[b]:
            if v[1] >= len(s): a = v[0]; v[0] += len(s); v[1] -= len(s); l.poe(a, s); return a
        raise SystemExit("batalha: texto nao cabe")
    tam = sum(len(cod(t, usa)) + 1 for t in set(fr.values())); feito = {}
    for a, t in sorted(fr.items(), key=lambda x: -len(x[1])):
        b = (a >> 16) & 0xFF
        if larg(t) > 240: print("larga", larg(t), t)
        if (b, t) not in feito: feito[(b, t)] = aloca(b, cod(t, usa) + b"\0")
        l.poe(a, struct.pack("<H", feito[(b, t)] & 0xFFFF))
    # palavras: no lugar das originais, dentro do modulo
    tabs = [(0xAC8A0, 82, 0), (0xACDBC, 98, 82)]; regs = []
    for off, n, _ in tabs:
        for k in range(n):
            p = struct.unpack_from("<I", m, off + 4 * k)[0] - BASE; e = m.index(0, p); e = (e + 4) & ~3; regs.append([p, e])
    regs.sort(); junta = []
    for a, b in regs:
        if junta and a <= junta[-1][1]: junta[-1][1] = max(b, junta[-1][1])
        else: junta.append([a, b])
    for off, n, d in tabs:
        for k in range(n):
            w = top[d + k] if d + k < len(top) else ""; s = cod(w) + b"\0"
            v = next((v for v in junta if v[1] - v[0] >= len(s)), None); assert v, "dicionario nao cabe"
            l.poe(BASE + v[0], s); l.poe(BASE + off + 4 * k, struct.pack("<I", BASE + v[0])); v[0] += len(s)
    larguras(l, 0xACF48); rotulo(l, y, Y, "Att.", "Atq.", 0)
    i = y.find(b"\xff\xff\xff\xff\x80\xad\xad\xc5\xff"); l.poe(Y + i + 4, cod("Atq."))
    print(f"[TEXTO] batalha: {len(fr)} frases em {tam} bytes, {min(len(top), 180)} palavras no dicionario")
    l.grava("btl", 0x8017D004, struct.unpack_from("<I", y, r8(0x8017D004))[0], BASE + 0xAC8A0, struct.unpack_from("<I", m, 0xAC8A0)[0])

if __name__ == "__main__": batalha(menu())
