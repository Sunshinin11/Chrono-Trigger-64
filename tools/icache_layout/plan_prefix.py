#!/usr/bin/env python3
# uso: plan_prefix.py PLANO.txt SEGUNDOS : corta o plano do controle virtual (planwin.js) no primeiro item depois de SEGUNDOS emulados
import sys
t = 0.0; out = []
for it in open(sys.argv[1]).read().strip().split(','):
    if not it: continue
    out.append(it)
    if it[0] == 'w': t += float(it[1:])
    elif it != 's': t += float(it.split(':')[1] if ':' in it else 0.2) + 0.3
    if t >= float(sys.argv[2]): break
print(','.join(out))
