#!/usr/bin/env python3
"""Traduz o .best de uma rodada anterior (indices de OLD.names) para os indices de NEW.names (por grupo, nome e arquivo) e grava NEW.init,
para a busca continuar da ordem anterior depois de mudancas no codigo.  uso: mkinit.py OLD NEW"""
import sys
old, new = sys.argv[1], sys.argv[2]
on = [tuple(l.rstrip('\n').split('\t')) for l in open(old + '.names')]
nn = {tuple(l.rstrip('\n').split('\t')): i for i, l in enumerate(open(new + '.names'))}
out = []
for l in open(old + '.best'):
    p = l.split()
    if not p: continue
    if p[0] == 'base': out.append(l.strip()); continue
    g = p[0]; ids = []
    for x in p[1:]:
        k = on[int(x)]
        if k in nn: ids.append(str(nn[k]))
    out.append(' '.join([g] + ids))
open(new + '.init', 'w').write('\n'.join(out) + '\n')
print('init:', sum(len(l.split()) - 1 for l in out if not l.startswith('base')), 'secoes')
