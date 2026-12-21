import sys
sys.path.insert(0,'/home/claude/ct64/tools')
from mips2c import lz16_decompress
from capstone import *
mg=lz16_decompress(open('/home/claude/ct64/build/extracted/GAME2/MINIGAME.BIN','rb').read())
md=Cs(CS_ARCH_MIPS,CS_MODE_MIPS32+CS_MODE_LITTLE_ENDIAN)
a=int(sys.argv[1],16); n=int(sys.argv[2],0)
for i in md.disasm(mg[a-0x8009FC00:a-0x8009FC00+n*4],a): print(hex(i.address),i.mnemonic,i.op_str)
