#!/bin/bash
# acha.sh MAPA quadro [args] : primeira funcao cujo resultado difere no quadro dado
m=$1; f=$2; shift 2; [ -f ct.bak ] || true
./um.sh o $m $((f-5599)) 1 tr=$f "$@" >/dev/null; sed 's#\./ct \$M#./ctf $M#' um.sh > umf.sh; chmod +x umf.sh; ./umf.sh n $m $((f-5599)) 1 tr=$f "$@" > /dev/null
python3 - <<'P'
import difflib
a=[l.split() for l in open('t/tr.n')]; b=[l.split() for l in open('t/tr.o')]; fa={x[0] for x in a}; b=[x for x in b if x[0] in fa]
def col(x):
    r=[]
    for i,(f,h) in enumerate(x):
        if not r or r[-1][0]!=h: r.append((h,i))
    return r
A,B=col(a),col(b); m=difflib.SequenceMatcher(None,[x[0] for x in A],[x[0] for x in B],autojunk=False)
ops=[o for o in m.get_opcodes() if o[0]!='equal']; print(len(A),len(B),'trechos',len(ops)); 
for o in ops[:6]:
    print(o,'| convertido', [a[x[1]][0] for x in A[max(0,o[1]-1):o[2]+1]][:8],'| original',[b[x[1]][0] for x in B[max(0,o[3]-1):o[4]+1]][:8])
P
