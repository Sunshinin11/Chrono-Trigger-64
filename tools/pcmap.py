#!/usr/bin/env python3
"""Agrega o histograma de ciclos por PC (ares-test pcHistWrite) por funcao.
uso: pcmap.py hist.txt main.elf dso.elf dso_base [topN]   (dso_base = endereco de kok_dispatch no log '[OVL] ... dispatch=')"""
import sys, subprocess, bisect, collections
def syms(elf):
    out = subprocess.run(["mips64-elf-nm", "-n", "--defined-only", elf], capture_output=True, text=True).stdout
    a = []
    for l in out.splitlines():
        p = l.split()
        if len(p) == 3 and p[1] in "tTwW":
            a.append((int(p[0], 16) & 0xFFFFFFFF, p[2]))
    return a
hist, mainelf, dsoelf, base = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4], 16)
topn = int(sys.argv[5]) if len(sys.argv) > 5 else 30
ms, ds = syms(mainelf), syms(dsoelf)
mk = [a for a, _ in ms]; dk = [a for a, _ in ds]
tot = collections.Counter(); grand = 0
dso_hi = base + 0x400000
for l in open(hist):
    a, c = l.split(); a = int(a, 16); c = int(c)
    grand += c
    if base <= a < dso_hi:
        i = bisect.bisect_right(dk, a - base) - 1
        n = ds[i][1] if i >= 0 else "?"
    else:
        i = bisect.bisect_right(mk, a) - 1
        n = ms[i][1] if i >= 0 else "?"
    tot[n] += c
print("total", grand)
cum = 0
for n, c in tot.most_common(topn):
    cum += c
    print(f"{100.0*c/grand:6.2f}% {100.0*cum/grand:6.2f}%  {c:12d}  {n}")
