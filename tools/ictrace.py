#!/usr/bin/env python3
"""Le o traco de execucao do ares-64 (P64XTRC1) e simula o icache do VR4300 (16 KiB, mapeamento direto, linhas de 32 B).
Imprime instrucoes, linhas distintas, falhas simuladas e falhas que nao sao compulsorias (conflito/capacidade).
uso: ictrace.py traco.trc"""
import struct, sys
d = open(sys.argv[1], 'rb').read()
assert d[:8] == b'P64XTRC1'
hb = struct.unpack_from('<I', d, 12)[0]
tags = [None] * 512
for i in range(512):
    v = struct.unpack_from('<I', d, 32 + i * 4)[0]
    tags[i] = None if v == 0xFFFFFFFF else (v >> 5)
ninstr = 0; misses = 0; seen = set(); comp = 0
for k in range(hb, len(d) - 11, 12):
    a, b, tc = struct.unpack_from('<III', d, k)
    if tc >> 28 != 0: continue
    cnt = (tc & 0x0FFFFFFF) or 1
    a &= 0x1FFFFFFF; b &= 0x1FFFFFFF
    n = (b - a) // 4
    ninstr += n * cnt
    l0 = a >> 5; l1 = (b - 1) >> 5
    for ln in range(l0, l1 + 1):
        idx = ln & 511
        if tags[idx] != ln:
            misses += 1
            if ln not in seen: comp += 1
            tags[idx] = ln
        seen.add(ln)
print(f"instr={ninstr} linhas_distintas={len(seen)} falhas_simuladas={misses} (compulsorias={comp}, conflito/capacidade={misses-comp})")
