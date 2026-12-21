import sys, struct
sys.path.insert(0,'/home/claude/ct64/tools')
from unicorn import *
from unicorn.mips_const import *
from mips2c import lz16_decompress, discover_functions
from capstone import *
ROOT='/home/claude/ct64/'
import os
def psx_ram(path):
    if os.environ.get('RAW')=='1': return bytearray(open(path,'rb').read())
    d=open(path,'rb').read(); b=bytearray(len(d))
    for i in range(0,len(d),4): b[i:i+4]=d[i:i+4][::-1]
    return b
HAL_START=0x8004A52C
HAL_OV={0x8003B7E0,0x8003B7E8,0x8003BB6C,0x8003BB74}
SENT=0x80000100
def load_state(tag):
    ram=psx_ram(f'/tmp/snap3/s_{tag}_ram.bin')
    scr=bytearray(open(f'/tmp/snap3/s_{tag}_scr.bin','rb').read())
    regs=struct.unpack('>34I',open(f'/tmp/snap3/s_{tag}_regs.bin','rb').read())
    return ram,scr,regs
def build(ram,scr,regs,ovl='GAME2/MINIGAME.BIN',lz=True):
    slus=open(ROOT+'build/extracted/SLUS_013.63','rb').read()[0x800:0x800+0x17000]
    raw=open(ROOT+'build/extracted/'+ovl,'rb').read(); mg=lz16_decompress(raw) if lz else raw
    _,cs,ce=discover_functions(mg,0x8009FC00)
    ram=bytearray(ram)
    ram[0x34500:0x34500+len(slus)]=slus
    o=cs-0x8009FC00; ram[0x9FC00+o:0x9FC00+(ce-0x8009FC00)]=mg[o:ce-0x8009FC00]
    uc=Uc(UC_ARCH_MIPS, UC_MODE_MIPS32|UC_MODE_LITTLE_ENDIAN)
    uc.mem_map(0,0x200000); uc.mem_write(0,bytes(ram))
    uc.mem_map(0x1F800000,0x1000); uc.mem_write(0x1F800000,bytes(scr))
    
    for i in range(1,32): uc.reg_write(UC_MIPS_REG_0+i,regs[i])
    uc.reg_write(UC_MIPS_REG_HI,regs[32]); uc.reg_write(UC_MIPS_REG_LO,regs[33])
    return uc
