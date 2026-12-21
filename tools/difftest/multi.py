from uni import *
import sys, collections
D=sys.argv[1]; NF=int(sys.argv[2])
ram=psx_ram(f'{D}/s_PRE_ram.bin'); scr=bytearray(open(f'{D}/s_PRE_scr.bin','rb').read())
regs=struct.unpack('>34I',open(f'{D}/s_PRE_regs.bin','rb').read()); ct=open(f'{D}/s_PRE_ct.bin','rb').read(); scr[0x3D3]=ct[8]
uc=build(ram,scr,regs)
hal=collections.Counter()
last=[]
def hook(uc,addr,size,_):
    last.append(addr); del last[:-6]
    if addr==SENT: uc.emu_stop(); return
    if (HAL_START<=addr<0x8009FC00) or addr in HAL_OV:
        hal[addr]+=1; uc.reg_write(UC_MIPS_REG_V0,0); uc.reg_write(UC_MIPS_REG_PC,uc.reg_read(UC_MIPS_REG_RA))
def unm(uc,access,addr,size,val,_):
    try: uc.mem_map(addr&~0xfff,0x1000)
    except Exception: return False
    return True
fr=[0]
WATCH=[(0x8002EA00,0x8002EA08,'EA0x'),(0x80062658,0x8006265A,'scrollX')]
def whook(uc,access,addr,size,val,_):
    for lo,hi,n in WATCH:
        if lo&0x1fffff<=addr<hi&0x1fffff:
            pc=uc.reg_read(UC_MIPS_REG_PC); ra=uc.reg_read(UC_MIPS_REG_RA)
            sp=struct.unpack('<H',bytes(uc.mem_read(0x1F8003D0,2)))[0]; bank=uc.mem_read(0x1F8003D2,1)[0]
            print(f'frame {fr[0]} WR {n} a={0x80000000+addr:08X} v={val&0xffffffff:X} size={size} pc={pc:08X} ra={ra:08X} snes pc={sp:04X} bank={bank:02X}')
uc.hook_add(UC_HOOK_MEM_READ_UNMAPPED|UC_HOOK_MEM_WRITE_UNMAPPED,unm)
uc.hook_add(UC_HOOK_CODE,hook)
for lo,hi,n in WATCH: uc.hook_add(UC_HOOK_MEM_WRITE,whook,begin=lo&0x1fffff,end=(hi&0x1fffff)-1)
sp0=regs[29]
for f in range(NF):
    fr[0]=f
    uc.reg_write(UC_MIPS_REG_RA,SENT)
    try: uc.emu_start(0x800A0180,SENT,count=50000000)
    except UcError as e: print('ERR',e,hex(uc.reg_read(UC_MIPS_REG_PC)),[hex(x) for x in last]); break
    b=bytes(uc.mem_read(0x2EA00,8)); s=bytes(uc.mem_read(0x62658,4))
    print('end frame',f,'EA00',b.hex(),'scrollX',s.hex())
