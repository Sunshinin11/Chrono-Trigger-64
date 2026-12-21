from uni import *
D='/tmp/snap6'
ram=psx_ram(f'{D}/s_PRE_ram.bin'); scr=bytearray(open(f'{D}/s_PRE_scr.bin','rb').read())
regs=struct.unpack('>34I',open(f'{D}/s_PRE_regs.bin','rb').read()); ct=open(f'{D}/s_PRE_ct.bin','rb').read(); scr[0x3D3]=ct[8]
uc=build(ram,scr,regs); uc.reg_write(UC_MIPS_REG_RA,SENT)
prev=[bytes(uc.mem_read(0x2EA20,4))]; seen=0
def hook(uc,a,s,_):
    if a==SENT: uc.emu_stop(); return
    if (HAL_START<=a<0x8009FC00) or a in HAL_OV: uc.reg_write(UC_MIPS_REG_PC,uc.reg_read(UC_MIPS_REG_RA)); return
    c=bytes(uc.mem_read(0x2EA20,4))
    if c!=prev[0]:
        print(f'EA20 {prev[0].hex()}->{c.hex()} after pc={a:08X} ra={uc.reg_read(UC_MIPS_REG_RA):08X} s0={uc.reg_read(UC_MIPS_REG_S0):08X} v0={uc.reg_read(UC_MIPS_REG_V0):X}'); prev[0]=c
uc.hook_add(UC_HOOK_CODE,hook)
uc.emu_start(0x800A2074,SENT,count=5000000)
