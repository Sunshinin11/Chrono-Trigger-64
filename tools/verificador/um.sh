#!/bin/bash
# um.sh MODO MAPA quadros semente [args] : um mapa da varredura (mesmos parametros do varre.py com semente 1)
. ./cam.sh; m=$((16#$2)); M=$1; F=$3; S=$4; H=$2; shift 4
timeout 60 ./ct $M $((5600+F)) d:t $INI $(ase 3400 50 5400) $(pula 5600 $(printf %04X $m) 1010) r:$((S*1000+m)):5700 "$@" 2>&1 | grep -v filme
