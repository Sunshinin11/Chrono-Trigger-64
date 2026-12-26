# varre.py ini fim quadros semente [historia] : entra em cada mapa com botoes sorteados, convertido x original
import subprocess,sys,re,random
a,b,n,sem=int(sys.argv[1],16),int(sys.argv[2],16),int(sys.argv[3]),int(sys.argv[4]); hist=sys.argv[5:] 
ini=subprocess.run(". ./cam.sh; echo $INI $(ase 3400 50 5400)",shell=True,capture_output=True,text=True,executable="/bin/bash").stdout.split()
L=[]; rg=random.Random(sem)
def extra():   # semente 3: ponto da historia sorteado; 4 em diante: grupo sorteado tambem
    e=[]
    if sem>=3: e.append("5590:b:80020000:%02X"%rg.randrange(0,0xD6))
    if sem>=4: g=rg.sample(range(7),7); e+=["5590:b:%08X:%02X"%(0x80012980+i,g[i]) for i in range(7)]
    return e
for m in range(a,b):
    x,y=(0x10,0x10) if sem==1 else (rg.randrange(2,30),rg.randrange(2,30))
    L.append("%s 5600:h:8002E112:%04X 5600:h:8002E114:%02X%02X 5600:h:8002E116:8000 r:%d:5700"%(" ".join(hist+extra()),m,y,x,sem*1000+m))
p=subprocess.run(["./ctv","p",str(5600+n)]+ini+["ck=5580"],input="\n".join(L)+"\n",text=True,capture_output=True)
R={}
for l in p.stderr.splitlines():
    k=re.match(r"\[(\d+)[ \]]",l)
    if k: R.setdefault(int(k[1]),[]).append(l)
    elif 'DIF' in l or 'DIVERG' in l or 'ct(' in l: R.setdefault(-1,[]).append(l)
ruim=0
for i,m in enumerate(range(a,b)):
    x=[l for l in R.get(i,["[?] nada"]) if ' fim ' not in l and 'filme' not in l]
    if x: ruim+=1; print("%03X"%m,(x[0][:120]+' | '+x[-1][-90:]) if len(x)>1 else x[0][:170],len(x),flush=True)
print("mapas",b-a,"com aviso",ruim); print("\n".join(R.get(-1,[])[:12]))
