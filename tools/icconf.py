#!/usr/bin/env python3
"""Atribui as falhas de icache que nao sao compulsorias (linha ja vista no traco) as funcoes. uso: icconf.py traco.trc main.elf dso.elf dso_base [N]"""
import struct, sys, subprocess, bisect, collections
trc, mainelf, dsoelf, base = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4], 16)
topn = int(sys.argv[5]) if len(sys.argv) > 5 else 40
def syms(e):
    out = subprocess.run(["mips64-elf-nm", "-n", "-S", "--defined-only", e], capture_output=True, text=True).stdout.split("\n")
    r = []
    for l in out:
        p = l.split()
        if len(p) == 4 and p[2] in "tT": r.append((int(p[0], 16), int(p[1], 16), p[3]))
    return r
ms, ds = syms(mainelf), syms(dsoelf)
mk = [a for a, _, _ in ms]; dk = [a for a, _, _ in ds]
def fname(addr):   # addr KSEG0
    if base <= addr < base + 0x400000:
        i = bisect.bisect_right(dk, addr - base) - 1
        return "DSO:" + (ds[i][2] if i >= 0 else "?")
    i = bisect.bisect_right(mk, addr) - 1
    return ms[i][2] if i >= 0 else "?"
d = open(trc, 'rb').read()
hb = struct.unpack_from('<I', d, 12)[0]
tags = [None] * 512
for i in range(512):
    v = struct.unpack_from('<I', d, 32 + i * 4)[0]
    tags[i] = None if v == 0xFFFFFFFF else (v >> 5)
seen = set(); conf = collections.Counter(); comp = collections.Counter(); evict = collections.Counter()
for k in range(hb, len(d) - 11, 12):
    a, b, tc = struct.unpack_from('<III', d, k)
    if tc >> 28 != 0: continue
    a &= 0x1FFFFFFF; b &= 0x1FFFFFFF
    for ln in range((a >> 5), ((b - 1) >> 5) + 1):
        idx = ln & 511
        if tags[idx] != ln:
            f = fname(0x80000000 | (ln << 5))
            if ln in seen:
                conf[f] += 1
                if tags[idx] is not None: evict[fname(0x80000000 | (tags[idx] << 5))] += 1
            else: comp[f] += 1
            tags[idx] = ln
        seen.add(ln)
print("compulsorias", sum(comp.values()), "conflito", sum(conf.values()))
print("--- falhas de conflito por funcao (refetch)")
for f, c in conf.most_common(topn): print(f"{c:7d} {f}")
print("--- quem expulsou (linha vitima) por funcao")
for f, c in evict.most_common(15): print(f"{c:7d} {f}")
