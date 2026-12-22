#!/usr/bin/env python3
"""Gera os arquivos de ordem (--section-ordering-file) e as bases dos DSO a partir do .best do icsim_ct.
uso: mkld_ct.py PREFIXO_IC SAIDA_DIR NOME=BASE_HEX...   (PREFIXO_IC.names, .groups, PREFIXO_IC.best; BASE_HEX = onde o dlopen poe o texto do DSO NOME, medido no log [OVL])"""
import sys, os, re
pre, outd = sys.argv[1], sys.argv[2]
meas = {k: int(v, 16) for k, v in (x.split('=') for x in sys.argv[3:])}
names = [l.rstrip('\n').split('\t') for l in open(pre + '.names')]
groups = {}
for l in open(pre + '.groups'):
    p = l.split(); groups[int(p[0])] = p[2] if len(p) > 2 else 'main'
lists = {}; bases = {}
for l in open(pre + '.best'):
    p = l.split()
    if not p: continue
    if p[0] == 'base': bases[int(p[1])] = int(p[2]); continue
    lists[int(p[0])] = [int(x) for x in p[1:]]
os.makedirs(outd, exist_ok=True)
hdr = ['/* gerado por tools/icache_layout/mkld_ct.py (icsim_ct sobre tracos do ares-64): base (modulo 16 KiB) onde o dlopen poe o texto de cada DSO neste build; conferida no log [OVL] */']
for g, lst in sorted(lists.items()):
    nm = groups[g]
    if g > 0:
        B = meas[nm]; P = ((bases[g] * 32) - B) % 16384
        open(os.path.join(outd, nm + '_pad.S'), 'w').write('/* enchimento (nops, nunca executados) para o texto da lista quente cair no indice de cache escolhido pelo icsim_ct: gerado por mkld_ct.py */\n\t.section .text.layout_pad,"ax",@progbits\n\t.skip %d\n' % P)
    with open(os.path.join(outd, nm + '.ld'), 'w') as o:
        o.write('.text : {\n  /* ordem achada pelo simulador do cache de instrucoes (traco do ares-64): %d secoes */\n' % len(lst))
        if g > 0: o.write('  *%s_pad.o(.text.layout_pad)\n' % nm)
        for i in lst:
            _, sec, f = names[i]
            if g == 0: o.write('  *(%s)\n' % sec)
            else: o.write('  *%s(%s)\n' % (os.path.basename(f), sec))
        o.write('}\n')
    if g > 0: hdr.append('#define CT_DSO_BASE_%s 0x%04X' % (nm.upper(), meas[nm] & 0x3FFF))
open(os.path.join(outd, 'dso_base.h'), 'w').write('\n'.join(hdr) + '\n')
