import cv2,glob,numpy as np,sys
# mostra.py colunas pasta:ini:fim[:passo] ...
T=[]
for a in sys.argv[2:]:
    p=a.split(':'); T+=[cv2.imread(f) for f in sorted(glob.glob(p[0]+'/convertido_*.ppm')) if int(p[1])<=int(f[-10:-4])<int(p[2])][::int(p[3]) if len(p)>3 else 1]
T=[t if t.shape[1]==256 else cv2.resize(t,(256,t.shape[0])) for t in T]
T=[cv2.copyMakeBorder(t[:240],0,240-min(240,t.shape[0]),0,0,0) for t in T]
c=int(sys.argv[1]); T+=[T[0]*0]*(-len(T)%c); cv2.imwrite('f.png',np.vstack([np.hstack(T[k:k+c]) for k in range(0,len(T),c)])); print(len(T))
