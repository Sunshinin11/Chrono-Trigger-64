import sys
f,a,b=sys.argv[1],int(sys.argv[2]),int(sys.argv[3]); N=['volL','volR','pit','add','a1','a2','env','rep']; n=0; ult=None
for l in open(f):
    t,o,v=l.split(); t=int(t); o=int(o,16)
    if a<=t<=b:
        if t!=ult: print('\n%d:'%t,end=' '); ult=t
        print(('v%d.%s=%s'%(o>>4,N[(o&15)//2],v)) if o<0x180 else '[%s=%s]'%({0x188:'KON',0x18a:'KON2',0x18c:'KOFF',0x18e:'KOFF2',0x198:'ECO',0x194:'RUI'}.get(o,hex(o)[2:]),v),end=' ')
print()
