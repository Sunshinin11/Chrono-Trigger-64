#!/bin/bash
# calibra a base dos DSO kok/kaz para o build atual: liga com a ordem em tools/icache_layout/order, roda o plano ate o mapa-mundi, le onde
# o dlopen pos o texto de cada DSO e regera os enchimentos (order/*_pad.S) e dso_base.h; relinka e confere.  uso: calibrate.sh PREFIXO_IC [flags]
# (precisa de /tmp/bld.sh-equivalente: aqui, make direto; ARES = ares-test do ares-64)
set -e
cd "$(dirname "$0")/../.."
IC=$1; FLAGS="$2"; ARES=${ARES:-/home/claude/dl/ares64/build_headless_debug/test-runner/ares-test}
export N64_INST=${N64_INST:-/opt/libdragon} PATH=${N64_INST:-/opt/libdragon}/bin:$PATH
PLAN=$(python3 tools/icache_layout/plan_prefix.py run/plan_newgame_to_worldmap.txt 130)
build() { python3 tools/mips2native.py > /dev/null; find build/obj -name 'hal_*.o' -delete; find build/obj -name '*_native*.o' -delete; rm -f build/obj/ct64_native.elf
          flock /tmp/ct.lock make ct64_native.z64 -j2 N64_INST=$N64_INST EXTRA_CFLAGS="$FLAGS" > /tmp/cal_build.txt 2>&1; }
measure() { flock /tmp/ct.lock $ARES run/planwin.js ct64_native.z64 /tmp/cal "$PLAN" --timeout 580 2>&1 | grep "base do texto" | sort -u; }
build; M=$(measure); echo "$M"
KOK=$(echo "$M" | grep "overlay 1 " | head -1 | sed 's/.*base do texto \([0-9A-F]*\).*/\1/'); KAZ=$(echo "$M" | grep "overlay 6 " | head -1 | sed 's/.*base do texto \([0-9A-F]*\).*/\1/')
python3 tools/icache_layout/mkld_ct.py $IC tools/icache_layout/order kok=$KOK kaz=$KAZ
build; M=$(measure); echo "$M"; echo "$M" | grep -q DIFERENTE && { echo "base ainda diferente"; exit 1; } || echo "bases ok"
