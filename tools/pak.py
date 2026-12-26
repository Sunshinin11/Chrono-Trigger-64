#!/usr/bin/env python3
"""Arquivos do disco em blocos comprimidos (CTPL), lidos por setor pelo src/hal/hal_cd_dfs.c.
Cada registro de N setores vira um bloco LZ4 independente; registros iguais sao guardados uma vez so."""
import struct, sys, lz4.block

def pak(raw, rec_sect):
    rb = rec_sect * 2048; nrec = (len(raw) + rb - 1) // rb; seen = {}; idx = []; blocos = []
    for r in range(nrec):
        rec = raw[r * rb:(r + 1) * rb].rstrip(b"\0")
        if rec not in seen:
            seen[rec] = len(blocos)
            c = lz4.block.compress(rec, mode="high_compression", compression=12, store_size=False) if rec else b""
            blocos.append((c, len(rec)) if len(c) < len(rec) else (rec, len(rec)))
        idx.append(seen[rec])
    n = len(blocos); cur = 20 + 4 * nrec + 12 * n; off = []
    for c, _ in blocos: off.append(cur); cur += (len(c) + 7) & ~7
    o = struct.pack(">5I", 0x4354504C, rec_sect, nrec, n, len(raw)) + struct.pack(f">{nrec}I", *idx)
    for (c, u), a in zip(blocos, off): o += struct.pack(">3I", a, len(c), u)
    return o + b"".join(c + b"\0" * (-len(c) & 7) for c, _ in blocos)

if __name__ == "__main__":
    src, dst, rs = sys.argv[1], sys.argv[2], int(sys.argv[3])
    d = open(src, "rb").read(); p = pak(d, rs); open(dst, "wb").write(p); print(f"{dst}: {len(d)} -> {len(p)}")
