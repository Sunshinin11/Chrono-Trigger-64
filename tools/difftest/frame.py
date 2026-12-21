# uso: frame.py SNAPDIR ENTRY  -> roda o ORIGINAL (Unicorn) da funcao ENTRY sobre PRE e compara com POS nativo
from uni import *
import sys, collections
D=sys.argv[1]; ENTRY=int(sys.argv[2],16)
def ls(tag):
    ram=psx_ram(f'{D}/s_{tag}_ram.bin'); scr=bytearray(open(f'{D}/s_{tag}_scr.bin','rb').read())
    regs=struct.unpack('>34I',open(f'{D}/s_{tag}_regs.bin','rb').read()); ct=open(f'{D}/s_{tag}_ct.bin','rb').read()
    scr[0x3D3]=ct[8]; return ram,scr,regs
ram,scr,regs=ls('PRE'); pram,pscr,_=ls('POS')
uc=build(ram,scr,regs); uc.reg_write(UC_MIPS_REG_RA,SENT)
hal=collections.Counter(); wr=[]
SX=0x80062658
def hook(uc,addr,size,_):
    if addr==SENT: uc.emu_stop(); return
    if (HAL_START<=addr<0x8009FC00) or addr in HAL_OV:
        hal[addr]+=1; uc.reg_write(UC_MIPS_REG_V0,0); uc.reg_write(UC_MIPS_REG_PC,uc.reg_read(UC_MIPS_REG_RA))
def whook(uc,access,addr,size,val,_):
    if SX<=addr<SX+2: wr.append((hex(uc.reg_read(UC_MIPS_REG_PC)),hex(val&0xffff),size))
def unm(uc,access,addr,size,val,_):
    print('UNMAPPED',access,hex(addr),size,'pc',hex(uc.reg_read(UC_MIPS_REG_PC)),'ra',hex(uc.reg_read(UC_MIPS_REG_RA)))
    pg=addr&~0xfff
    try: uc.mem_map(pg,0x1000)
    except Exception as e: return False
    return True
uc.hook_add(UC_HOOK_MEM_READ_UNMAPPED|UC_HOOK_MEM_WRITE_UNMAPPED,unm)
uc.hook_add(UC_HOOK_CODE,hook)
uc.hook_add(UC_HOOK_MEM_WRITE,whook,begin=SX&0x1fffff,end=(SX&0x1fffff)+1)
try: uc.emu_start(ENTRY,SENT,count=50000000)
except UcError as e: print('ERR',e,hex(uc.reg_read(UC_MIPS_REG_PC)))
print('HAL calls',{hex(k):v for k,v in hal.items()})
print('scrollX writes (orig)',wr)
out=bytes(uc.mem_read(0,0x200000))
slus=open(ROOT+'build/extracted/SLUS_013.63','rb').read()[0x800:0x800+0x17000]
raw=open(ROOT+'build/extracted/GAME2/MINIGAME.BIN','rb').read(); mg=lz16_decompress(raw)
_,cs,ce=discover_functions(mg,0x8009FC00)
p=bytearray(pram); p[0x34500:0x34500+len(slus)]=slus
o=cs-0x8009FC00; p[0x9FC00+o:0x9FC00+(ce-0x8009FC00)]=mg[o:ce-0x8009FC00]
d=[i for i in range(0x200000) if out[i]!=p[i]]
g=[]
for x in d:
    if g and x-g[-1][1]<=8: g[-1][1]=x
    else: g.append([x,x])
print('diff bytes',len(d),'groups',len(g))
for a,b in g[:int(sys.argv[3]) if len(sys.argv)>3 else 40]: print(hex(0x80000000+a),hex(0x80000000+b),'orig',bytes(out[a:b+1][:24]).hex(),'nat',bytes(p[a:b+1][:24]).hex())
print('scrollX orig',out[0x62658:0x6265a].hex(),'nat PRE',ram[0x62658:0x6265a].hex(),'nat POS',pram[0x62658:0x6265a].hex())
open(D+'/orig_out.bin','wb').write(out)
