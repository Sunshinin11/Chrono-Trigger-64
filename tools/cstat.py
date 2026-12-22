#!/usr/bin/env python3
"""Le o stdout de run/cstat.js e imprime, por janela de 60 quadros do jogo ([WIN] f=N), ciclos de CPU por quadro, instrucoes (acertos+falhas
do icache) por quadro e falhas de icache por quadro. uso: cstat.py log.txt"""
import sys, re
last = None; prev = None; out = []
for l in open(sys.argv[1], errors='replace'):
    m = re.match(r'\[C\] (\d+) (\d+) (\d+)', l)
    if m: last = tuple(int(x) for x in m.groups()); continue
    m = re.match(r'\[WIN\] f=(\d+) logic=([\d.]+) draw=([\d.]+)', l)
    if m and last:
        f = int(m.group(1))
        if prev:
            d = [a - b for a, b in zip(last, prev[1])]
            fr = f - prev[0]
            if 0 < fr <= 60:
                out.append((f, d[0] / fr, (d[1] + d[2]) / fr, d[2] / fr, float(m.group(2)), float(m.group(3))))
        prev = (f, last)
for f, cyc, ins, mis, lg, dr in out:
    print(f"f={f} cyc/frame={cyc/1000:.0f}k instr/frame={ins/1000:.0f}k imiss/frame={mis/1000:.2f}k  logic={lg} draw={dr}")
