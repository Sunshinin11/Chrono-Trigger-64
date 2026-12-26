#!/bin/bash
# gera e compila o jogo para o computador (codigo convertido + interpretador do original)
set -e; cd "$(dirname "$0")/../.."; H=$PWD/tools/verificador
CT_SEM_MELHORIAS=${SEMM-1} python3 tools/mips2native.py --out $H/gen > $H/gen.log 2>&1 || { tail -5 $H/gen.log; exit 1; }
sed -i "0,/q3 = (ct_rd32(0x8006255CU + 0));/s//host_modo(); q3 = (ct_rd32(0x8006255CU + 0));/" $H/gen/slus_native.c; bash $H/halset.sh; python3 $H/porta.py
cd $H; cat > Makefile <<'M'
CC=gcc
CF=-D_GNU_SOURCE -O1 -g -w -I. -Iinc -Isrc -Isrc/hal -Igen -include host.h -DCT_NATIVE_FIELD -fno-strict-aliasing -fwrapv -fno-pie -mcmodel=small
G=$(patsubst gen/%.c,o/g_%.o,$(wildcard gen/*.c))
S=$(patsubst src/hal/%.c,o/h_%.o,$(wildcard src/hal/*.c)) o/host.o o/interp.o o/spu_host.o o/gpu_host.o
ct: $(G) $(S)
	$(CC) -no-pie -rdynamic -Wl,--wrap=hal_pad_read -Wl,--allow-multiple-definition -o $@ $^ -lm
o/g_%.o: gen/%.c src/hal/hal_native_rt.h
	@mkdir -p o; $(CC) $(CF) -DCT_GEN_CODE -c $< -o $@
o/h_%.o: src/hal/%.c src/hal/hal_native_rt.h
	@mkdir -p o; $(CC) $(CF) -c $< -o $@
ctf: $(patsubst o/g_%,o/f_%,$(G)) $(S)
	$(CC) -no-pie -rdynamic -Wl,--wrap=hal_pad_read -Wl,--allow-multiple-definition -o $@ $^ -lm
o/f_%.o: gen/%.c src/hal/hal_native_rt.h
	@mkdir -p o; $(CC) $(CF) -O0 -finstrument-functions -DCT_GEN_CODE -c $< -o $@
o/%.o: %.c src/hal/hal_native_rt.h
	@mkdir -p o; $(CC) $(CF) -O2 -c $< -o $@
M
make -j2 ct ctf 2>&1 | grep -v "^gcc\|warning" | head -${1:-40}
