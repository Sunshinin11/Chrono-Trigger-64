cd "$(dirname "$0")/../.."; python3 - <<'P'
import sys,os; sys.path.insert(0,'tools')
import mips2native as m
ex={a for a in m.DIRECT_PSYQ if a in m.NATIVE_HAL_TARGETS}|set(m.HAL_OVERRIDES)|{0x8004AAEC,0x8004AAFC}
li=set(m.LIFT_EXTRA)|{0x8004B45C}
arr=lambda n,s:'static const uint32_t %s[]={%s};\n'%(n,','.join('0x%08Xu'%x for x in sorted(s)))
open('tools/verificador/halset.inc','w').write(arr('hx',ex)+arr('lx',li))
t={}
for l in open('tools/psyq_direct.txt'):
    a,n=l.split(); a=int(a,16)
    if a in m.NATIVE_HAL_TARGETS: t[a]=n
open('tools/verificador/tab.inc','w').write(''.join('void %s(void);'%n for n in sorted(set(t.values())))+'static const struct{uint32_t a;void(*f)(void);}tb[]={%s};\n'%','.join('{0x%08Xu,%s}'%x for x in t.items()))
P
