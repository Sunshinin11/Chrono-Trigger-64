import capstone,sys
m=open(sys.argv[3],'rb').read()
md=capstone.Cs(capstone.CS_ARCH_MIPS,capstone.CS_MODE_MIPS32+capstone.CS_MODE_LITTLE_ENDIAN)
a=int(sys.argv[1],16);n=int(sys.argv[2],16)
print('\n'.join('%x %s %s'%(i.address&0xfffff,i.mnemonic,i.op_str) for i in md.disasm(m[a&0x1fffff:(a&0x1fffff)+n],a)))
