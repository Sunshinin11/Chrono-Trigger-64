#!/usr/bin/env python3
"""Prepara os arquivos do icsim_ct (simulador do cache de instrucoes do VR4300 para o CT64: modulo principal + overlays DSO).
uso: prep_ct.py SAIDA --main main.json --dso NOME dso.json BASE_HEX [--dso ...] --scn NOME TRACO DSO|- MARC_INI NMARC [--scn ...]
  main.json / dso.json: saida de mapsec.py do build SEM lista (ordem natural do linker). BASE_HEX: endereco onde o dlopen pos o texto
  do DSO no traco (kseg0). Os trechos do traco (a,b) sao mapeados as secoes; MARC_INI/NMARC escolhem um intervalo de quadros (marcadores tipo 1)."""
import json, struct, sys, bisect
from collections import Counter
a = sys.argv[1:]; out = a[0]; i = 1
main = None; dsos = []; scns = []
while i < len(a):
    if a[i] == '--main': main = json.load(open(a[i+1])); i += 2
    elif a[i] == '--dso': dsos.append((a[i+1], json.load(open(a[i+2])), int(a[i+3], 16))); i += 4
    elif a[i] == '--scn': scns.append((a[i+1], a[i+2], a[i+3], int(a[i+4]), int(a[i+5]))); i += 6
    else: raise SystemExit('arg ' + a[i])
# secoes: grupo 0 = principal; 1.. = dsos. so entram .text.* e .text (a pseudo .boot e fixa)
S = []   # (grupo, nome, arquivo, tamanho, alinh, endereco_real(abs p/ principal, offset p/ dso), movel)
def add(g, lst, base):
    names = Counter((s['name']) for s in lst)
    for s in lst:
        if s['size'] == 0: continue
        key_unique = names[s['name']] == 1
        # DSO: secoes duplicadas se distinguem pelo objeto (padrao *obj.o(.text.x)); principal: so as de nome unico se movem
        mov = 1 if (s['name'].startswith('.text.') and (key_unique or g > 0)) else 0
        S.append((g, s['name'], s['file'], s['size'], s['align'] or 1, s['addr'], mov))
add(0, main, 0)
for gi, (nm, lst, base) in enumerate(dsos): add(gi + 1, lst, base)
ordg = {}   # por grupo: lista de (addr, idx) ordenada para busca
for idx, s in enumerate(S): ordg.setdefault(s[0], []).append((s[5], idx))
for g in ordg: ordg[g].sort()
gaddr = {g: [x[0] for x in ordg[g]] for g in ordg}
def find(g, addr):   # addr no espaco do grupo; devolve (idx, offset) ou None
    j = bisect.bisect_right(gaddr[g], addr) - 1
    if j < 0: return None
    idx = ordg[g][j][1]; s = S[idx]
    if addr < s[5] + s[3]: return idx
    return None
TEXT0 = 0x80000400
with open(out + '.names', 'w') as o:
    for s in S: o.write('%d\t%s\t%s\n' % (s[0], s[1], s[2]))
with open(out + '.secs', 'wb') as o:
    o.write(struct.pack('<II', len(S), len(dsos) + 1))
    for s in S: o.write(struct.pack('<IIIIII', s[0], s[3], s[4], s[5], s[6], 0))
with open(out + '.groups', 'w') as o:
    o.write('%d %d\n' % (0, TEXT0))
    for gi, (nm, lst, base) in enumerate(dsos): o.write('%d %d %s\n' % (gi + 1, base, nm))
dso_ext = [(base, base + max(s['addr'] + s['size'] for s in lst), gi + 1) for gi, (nm, lst, base) in enumerate(dsos)]
for (sn, trace, dsoname, m0, nm) in scns:
    dg = 0
    for gi, (n, _, _) in enumerate(dsos):
        if n == dsoname: dg = gi + 1
    d = open(trace, 'rb').read()
    assert d[:8] == b'P64XTRC1'
    hb = struct.unpack_from('<I', d, 12)[0]
    runs = []; fixed = 0; mk = 0
    for k in range(hb, len(d) - 11, 12):
        x, y, tc = struct.unpack_from('<III', d, k)
        t = tc >> 28
        if t == 1: mk += 1; continue
        if t != 0 or mk < m0 or mk >= m0 + nm: continue
        x |= 0x80000000 if x < 0x20000000 else 0; y |= 0x80000000 if y < 0x20000000 else 0
        x &= 0xFFFFFFFF
        while x < y:
            if dg and dso_ext[dg - 1][0] <= x < dso_ext[dg - 1][1]:
                idx = find(dg, x - dso_ext[dg - 1][0]); g = dg; base = dso_ext[dg - 1][0]
            else:
                idx = find(0, x); base = 0
            if idx is None:
                runs.append((0xffffffff, x, y)); fixed += 1; break
            s = S[idx]; end = min(y, base + s[5] + s[3])
            runs.append((idx, x - base - s[5], end - base - s[5])); x = end
    with open(out + '.' + sn + '.runs', 'wb') as o:
        o.write(struct.pack('<II', len(runs), dg))
        for r in runs: o.write(struct.pack('<III', *r))
    print(sn, 'trechos', len(runs), 'fixos', fixed, 'secoes executadas', len(set(r[0] for r in runs)), 'marcadores', mk)
