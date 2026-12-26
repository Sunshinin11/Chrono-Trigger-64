#!/bin/bash
# roda.sh PASTA quadros args... : par convertido x original, telas em PASTA, folha em PASTA.png
D=$1; N=$2; shift 2; mkdir -p t/$D; timeout 110 ./ct p $N d:t/$D "$@" 2>&1 | head -${L:-60}; python3 folha.py f.png "t/$D/convertido*"
