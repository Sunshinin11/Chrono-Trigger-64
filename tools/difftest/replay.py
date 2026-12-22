# replay do ORIGINAL (MIPS no Unicorn) a partir de um snapshot de RAM/regs do nativo (run/plansnap.js com -DCT_DIAG_SNAPOVL=N).
# uso: python3 -I replay.py PREFIXO_SNAP ENTRADA_HEX [MAX_INSTR]   (ambiente: BLOB2=1 roda o 8004703C original do 2o blob do KAZ.BIN; REALRA=1 usa o ra/sp do snapshot; SETMAP=hex; SAMP/TRMAX)
# CD (0x8003B7E0/E8) e servido de build/extracted; o resto do hardware (>=0x8004AADC) retorna 0.
import os
import sys, struct, collections
from unicorn import *
from unicorn.mips_const import *
D=sys.argv[1]; ENTRY=int(sys.argv[2],16); MAXI=int(sys.argv[3]) if len(sys.argv)>3 else 200000000
def psx_ram(path):
    d=open(path,'rb').read(); b=bytearray(len(d))
    for i in range(0,len(d),4): b[i:i+4]=d[i:i+4][::-1]
    return b
ram=psx_ram(D+'_PRE_ram.bin'); scr=open(D+'_PRE_scr.bin','rb').read()
regs=struct.unpack('>34I',open(D+'_PRE_regs.bin','rb').read())
uc=Uc(UC_ARCH_MIPS, UC_MODE_MIPS32|UC_MODE_LITTLE_ENDIAN)
uc.mem_map(0,0x200000); uc.mem_write(0,bytes(ram))
uc.mem_map(0x1F800000,0x1000); uc.mem_write(0x1F800000,bytes(scr))
for i in range(1,32): uc.reg_write(UC_MIPS_REG_0+i,regs[i])
uc.reg_write(UC_MIPS_REG_HI,regs[32]); uc.reg_write(UC_MIPS_REG_LO,regs[33])
if os.environ.get('SETMAP'):
    m=int(os.environ['SETMAP'],16); uc.mem_write(0x2E100,struct.pack('<H',m))
SENT=0x80000100
if os.environ.get('BLOB2')=='1':
    # roda o ORIGINAL (SLUS 0x8004703C) para o segundo blob do KAZ.BIN: a0=0x8014E800 a1=0x00130000 (a1 no delay slot de 0x80036398)
    sv=[uc.reg_read(UC_MIPS_REG_0+i) for i in range(32)]
    uc.reg_write(UC_MIPS_REG_A0,0x8014E800); uc.reg_write(UC_MIPS_REG_A1,0x00130000)
    uc.reg_write(UC_MIPS_REG_SP,0x801ff000); uc.reg_write(UC_MIPS_REG_RA,SENT)
    uc.emu_start(0x8004703C,SENT,count=200000000)
    print('BLOB2 done; RAM[0x130000..+16]',bytes(uc.mem_read(0x130000,16)).hex(), 'blob2 end', bytes(uc.mem_read(0x1CFFF0,16)).hex())
    for i in range(1,32): uc.reg_write(UC_MIPS_REG_0+i,sv[i])
if os.environ.get("REALRA")!="1": uc.reg_write(UC_MIPS_REG_RA,SENT)
HAL_START=0x8004AADC
HAL_OV={0x8003B7E0,0x8003B7E8,0x8003BB6C,0x8003BB74}
LIFT=[(0x8004B45C,0x8004B4CC)]; LIFTX={0x8004E65C,0x80050C4C}
def is_hal(a):
    if a in HAL_OV: return True
    if HAL_START<=a<0x8009FC00:
        if a in LIFTX: return False
        for lo,hi in LIFT:
            if lo<=a<hi: return False
        return True
    return False
def rd(a,n=4):
    return int.from_bytes(bytes(uc.mem_read(a&0x1fffff,n)),'little')
import os
EXT='/home/claude/ct64/build/extracted/'
def findf(p):
    p=p.replace('\\','/').lstrip('/')
    cur=EXT
    for part in p.split('/'):
        ent={e.lower():e for e in os.listdir(cur)}
        if part.lower() not in ent: return None
        cur=cur+ent[part.lower()]+'/'
    return cur.rstrip('/')
cdlog=[]
def cdload(a):
    b=bytes(uc.mem_read(a[0]&0x1fffff,64)).split(b'\0')[0].decode()
    dst=a[1]; nsect=a[2]-(1<<32) if a[2]&0x80000000 else a[2]; off=a[3]
    f=findf(b)
    if not f or os.path.isdir(f): cdlog.append((b,dst,nsect,off,'MISSING')); return 0
    d=open(f,'rb').read()
    if nsect<=0: chunk=d
    else: chunk=d[off*2048:off*2048+nsect*2048]
    if dst==0: return 0
    uc.mem_write(dst&0x1fffff,chunk); cdlog.append((b,hex(dst),nsect,off,len(chunk))); return len(chunk)
SAMP=int(os.environ.get('SAMP','100000000'))
def samp():
    sp=uc.reg_read(UC_MIPS_REG_SP)
    print('SAMP n',cnt[0],'pc',hex(uc.reg_read(UC_MIPS_REG_PC)),'sp+1c',hex(rd(sp+0x1c,2)),'sp+1e',hex(rd(sp+0x1e,2)),'end e309',hex(rd(0x8002E309,2)),'cnt e30b',hex(rd(0x8002E30B,1)),'P',hex(rd(0x1F8003D3|0x80000000,1)) if False else '', 's2',hex(uc.reg_read(UC_MIPS_REG_S2)),'s3',hex(uc.reg_read(UC_MIPS_REG_S3)))
cnt=[0]; hal=collections.Counter(); calls=[]
def hook(uc,addr,size,_):
    cnt[0]+=1
    if cnt[0]%SAMP==0: samp()
    if addr==SENT: uc.emu_stop(); return
    if addr in (0x800b0910,0x800b0934,0x800b0950,0x800b095c,0x800b0974,0x800b09a4):
        sp=uc.reg_read(UC_MIPS_REG_SP)
        print('PC',hex(addr),'sp10',hex(rd(sp+0x10,2)),'e100',hex(rd(0x8002E100,2)),'e0ed',hex(rd(0x8002E0ED,2)),'e0e5',hex(rd(0x8002E0E5,2)),'e0e7',hex(rd(0x8002E0E7,2)),'e0e9',hex(rd(0x8002E0E9,2)))
    if addr==0x800d83b8 and cnt[0]<int(os.environ.get('TRMAX','1000000')):
        sp=uc.reg_read(UC_MIPS_REG_SP)
        print('LOOP n',cnt[0],'src',hex(rd(sp+0x1c,2)),'sp1e',hex(rd(sp+0x1e,2)),'sp18',hex(rd(sp+0x18,2)),'s2',hex(uc.reg_read(UC_MIPS_REG_S2)),'e30b',hex(rd(0x8002E30B,1)),'e30d',hex(rd(0x8002E30D,2)))
    if addr==0x8003b1a0 and cnt[0]<int(os.environ.get('TRMAX','1000000')):
        a0=uc.reg_read(UC_MIPS_REG_A0); a1=uc.reg_read(UC_MIPS_REG_A1)
        print('CMP n',cnt[0],'ra',hex(uc.reg_read(UC_MIPS_REG_RA)),'a0',hex(a0),hex(rd(a0,2)),'a1',hex(a1),hex(rd(a1,2)),'s2',hex(uc.reg_read(UC_MIPS_REG_S2)))
    if addr in (0x800b0a3c,0x800b0a78) and cnt[0]<400000:
        sp=uc.reg_read(UC_MIPS_REG_SP)
        print('SRCH pc',hex(addr),'sp10',hex(rd(sp+0x10,2)),'sp12',hex(rd(sp+0x12,2)),'e008',hex(rd(0x8002E008,2)),'e010',hex(rd(0x8002E010,2)),'e012',hex(rd(0x8002E012,1)))
    if addr==0x800b0ac4:
        s0=uc.reg_read(UC_MIPS_REG_S0); a1=uc.reg_read(UC_MIPS_REG_A1)
        print('TBL s0',hex(s0),'a1',hex(a1),'bytes',bytes(uc.mem_read(a1&0x1fffff,8)).hex(), 'sp10',hex(rd(uc.reg_read(UC_MIPS_REG_SP)+0x10,2)))
    if is_hal(addr):
        a=[uc.reg_read(UC_MIPS_REG_A0+i) for i in range(4)]
        ra=uc.reg_read(UC_MIPS_REG_RA)
        hal[addr]+=1; calls.append((cnt[0],addr,a,ra))
        v0=0
        if addr in (0x8003B7E0,0x8003B7E8): v0=cdload(a)
        uc.reg_write(UC_MIPS_REG_V0,v0); uc.reg_write(UC_MIPS_REG_PC,ra)
def unm(uc,access,addr,size,val,_):
    print('UNMAPPED',access,hex(addr),'pc',hex(uc.reg_read(UC_MIPS_REG_PC)))
    try: uc.mem_map(addr&~0xfff,0x1000)
    except Exception: return False
    return True
uc.hook_add(UC_HOOK_MEM_READ_UNMAPPED|UC_HOOK_MEM_WRITE_UNMAPPED,unm)
uc.hook_add(UC_HOOK_CODE,hook)
def whook(uc,access,addr,size,val,_):
    print('WR',hex(0x80000000+addr),size,hex(val&0xffffffff),'pc',hex(uc.reg_read(UC_MIPS_REG_PC)),'ra',hex(uc.reg_read(UC_MIPS_REG_RA)),'n',cnt[0])
uc.hook_add(UC_HOOK_MEM_WRITE,whook,begin=0x6255C,end=0x6255F)
def wmap(uc,access,addr,size,val,_):
    print('MAPWR',hex(0x80000000+addr),size,hex(val&0xffffffff),'pc',hex(uc.reg_read(UC_MIPS_REG_PC)),'ra',hex(uc.reg_read(UC_MIPS_REG_RA)),'n',cnt[0])
uc.hook_add(UC_HOOK_MEM_WRITE,wmap,begin=0x2E100,end=0x2E101)

nw=[0]
def whook2(uc,access,addr,size,val,_):
    if nw[0]<12:
        nw[0]+=1
        print('E309WR',hex(0x80000000+addr),size,hex(val&0xffff),'pc',hex(uc.reg_read(UC_MIPS_REG_PC)),'ra',hex(uc.reg_read(UC_MIPS_REG_RA)),'n',cnt[0])
uc.hook_add(UC_HOOK_MEM_WRITE,whook2,begin=0x2E309,end=0x2E309)
def w3(uc,access,addr,size,val,_):
    print('E300WR',hex(0x80000000+addr),size,hex(val&0xffffffff),'pc',hex(uc.reg_read(UC_MIPS_REG_PC)),'ra',hex(uc.reg_read(UC_MIPS_REG_RA)),'n',cnt[0])
uc.hook_add(UC_HOOK_MEM_WRITE,w3,begin=0x2E300,end=0x2E300)
def w4(uc,access,addr,size,val,_):
    print('S4',hex(uc.reg_read(UC_MIPS_REG_S4)),'script',bytes(uc.mem_read(0x12001+uc.reg_read(UC_MIPS_REG_S4)-0x20,0x50)).hex()) if size==1 and (val&0xff)==0xf0 else None
    print('E112WR',hex(0x80000000+addr),size,hex(val&0xffffffff),'pc',hex(uc.reg_read(UC_MIPS_REG_PC)),'ra',hex(uc.reg_read(UC_MIPS_REG_RA)),'n',cnt[0])
uc.hook_add(UC_HOOK_MEM_WRITE,w4,begin=0x2E112,end=0x2E113)




try: uc.emu_start(ENTRY,SENT,count=MAXI)
except UcError as e: print('ERR',e,hex(uc.reg_read(UC_MIPS_REG_PC)))
print('instr',cnt[0],'pc',hex(uc.reg_read(UC_MIPS_REG_PC)))
print('map',hex(rd(0x8002E100,2)),'mode',rd(0x8006255C))
print('CDLOG',cdlog)
print('E300',bytes(uc.mem_read(0x2E300,32)).hex()); print('src@s3',bytes(uc.mem_read(0x1d0000,0x10)).hex(), bytes(uc.mem_read(0x1d0000+0x300,0x10)).hex())
print('HAL',{hex(k):v for k,v in hal.items()})
def cstr(a):
    b=bytes(uc.mem_read(a&0x1fffff,40)); return b.split(b'\0')[0]
for c in calls:
    if c[1] in HAL_OV: print('CDCALL',c[0],hex(c[1]),[hex(x) for x in c[2]],hex(c[3]),cstr(c[2][0]) if (c[2][0]>>24)==0x80 else '')
for c in calls[:0]: print(c[0],hex(c[1]),[hex(x) for x in c[2]],hex(c[3]))
