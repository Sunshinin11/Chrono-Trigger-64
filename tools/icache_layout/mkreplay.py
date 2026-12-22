#!/usr/bin/env python3
# uso: mkreplay.py LOG.txt > build/generated/replay_pad.inc : le as linhas "[PADLOG] F=n raw=XXXX" de uma execucao com -DCT_DIAG_PADLOG e gera a tabela do CT_DEV_REPLAY
import re, sys
print("static const uint32_t g_replay[][2] = {")
last = None
for l in open(sys.argv[1], errors="replace"):
    m = re.search(r"\[PADLOG\] F=(\d+) raw=([0-9A-Fa-f]+)", l)
    if m and (int(m.group(1)), m.group(2)) != last:
        last = (int(m.group(1)), m.group(2)); print("    {%d, 0x%s}," % last)
print("    {0xFFFFFFFFu, 0}\n};")
