import cv2,sys,glob,numpy as np
fs=sorted(sum([glob.glob(a) for a in sys.argv[2:]],[])); c=6; T=[]
for f in fs:
    i=cv2.imread(f); 
    if i is None: continue
    i=cv2.resize(i,(256,192)); cv2.putText(i,f.split('_')[-1][:-4],(2,12),0,.4,(0,255,255),1); T.append(i)
while len(T)%c: T.append(np.zeros((192,256,3),np.uint8))
cv2.imwrite(sys.argv[1],np.vstack([np.hstack(T[k:k+c]) for k in range(0,len(T),c)])); print(len(fs))
