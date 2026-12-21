from uni import *
D='/tmp/snap6'
ram=psx_ram(f'{D}/s_PRE_ram.bin'); scr=bytearray(open(f'{D}/s_PRE_scr.bin','rb').read())
regs=struct.unpack('>34I',open(f'{D}/s_PRE_regs.bin','rb').read()); ct=open(f'{D}/s_PRE_ct.bin','rb').read(); scr[0x3D3]=ct[8]
uc=build(ram,scr,regs); uc.reg_write(UC_MIPS_REG_RA,SENT)
last=[None]
def hook(uc,a,s,_):
    if a==SENT: uc.emu_stop(); return
    if (HAL_START<=a<0x8009FC00) or a in HAL_OV: uc.reg_write(UC_MIPS_REG_PC,uc.reg_read(UC_MIPS_REG_RA)); return
    if a==0x800af2a8:
        cur=bytes(uc.mem_read(0x2EA00,8)); st=bytes(uc.mem_read(0x2EA20,4)).hex()
        sc=bytes(uc.mem_read(0x1F8003C0,0x14)).hex()
        print('step stub',st,'EA00',cur.hex(),'scr',sc)
uc.hook_add(UC_HOOK_CODE,hook)
uc.emu_start(0x800A2074,SENT,count=5000000)
print('END',bytes(uc.mem_read(0x2EA00,8)).hex())
