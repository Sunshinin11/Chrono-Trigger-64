#!/usr/bin/env python3
"""Gera build/field_stubs.c: stubs vazios das funcoes de minigame (modo de desenvolvimento FIELD_ONLY)."""
import re, sys
src = sys.argv[1] if len(sys.argv) > 1 else "build/generated/ct_indirect_dispatch.c"
out = sys.argv[2] if len(sys.argv) > 2 else "build/field_stubs.c"
names = sorted(set(re.findall(r"\b(minigame_fn_[0-9A-Fa-f]+)\(\);", open(src).read())))
with open(out, "w") as f:
    f.write("#include <stdint.h>\n")
    for n in names:
        f.write("void %s(void){}\n" % n)
