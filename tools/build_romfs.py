#!/usr/bin/env python3
"""Monta a pasta de arquivos da ROM (build/fs) a partir do disco do proprio usuario.
  1. extrai o disco para build/extracted (se ainda nao existir);
  2. guarda os arquivos que o jogo le em blocos LZ4 (tools/pak.py) quando isso compensa;
  3. converte os videos (tools/convert_fmv.py) para H.264 + ULC.
Nada disso vai para o repositorio."""
import argparse, os, shutil, subprocess, sys
AQUI = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, AQUI)
import pak

# setores por bloco: o mesmo tamanho dos pedidos do jogo, para cada pedido abrir um bloco so
BLOCO = {"DATA/MONSTER.DAT": 23, "DATA/SUBMAP.DAT": 22, "SND/CROBGM.BIN": 10, "SND/OMKBGM.BIN": 10, "GAME1/PLYRCHR.BIN": 24}
# nao usados pelo jogo, ou grandes demais: filmes (viram H.264) e as fotos dos mapas do modo extra (83 MB)
FORA = {"DUMMY.DAT", "DUMMY2.DAT", "SYSTEM.CNF", "IMAI/MAP_TIM.BIN", "DATA/SUBMAP0.BIN", "DATA/LASS.BIN", "BIN/SUGIDAT.BIN",
        "GAME1/JWKBIN.BIN", "GAME1/KAZ_ROM.BIN", "GAME1/K_NEW3.BIN", "GAME1/LX01.SAV", "GAME1/YANBIN6.BIN"}

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", default="ROM/Final Fantasy Chronicles - Chrono Trigger (USA) (Rev 1).bin")
    ap.add_argument("--extracted", default="build/extracted"); ap.add_argument("--out", default="build/fs2")
    ap.add_argument("--sem-video", action="store_true"); a = ap.parse_args()
    if not os.path.isfile(os.path.join(a.extracted, "SLUS_013.63")):
        subprocess.run([sys.executable, os.path.join(AQUI, "extract_disc.py"), "--bin", a.bin, "--out", a.extracted], check=True)
    bruto = final = 0
    for raiz, _, nomes in os.walk(a.extracted):
        for n in sorted(nomes):
            src = os.path.join(raiz, n); rel = os.path.relpath(src, a.extracted).replace(os.sep, "/"); up = rel.upper()
            if up in FORA or up.startswith("MOVIE/"): continue
            dst = os.path.join(a.out, "disc", rel.lower()); os.makedirs(os.path.dirname(dst), exist_ok=True)
            d = open(src, "rb").read(); p = pak.pak(d, BLOCO.get(up, 32)) if up != "SLUS_013.63" else d
            if len(p) > len(d) * 95 // 100: p = d
            else: dst += ".pak"
            if not (os.path.isfile(dst) and open(dst, "rb").read() == p): open(dst, "wb").write(p)
            bruto += len(d); final += len(p)
    print(f"[ROMFS] dados do jogo: {bruto / 1048576:.2f} MiB -> {final / 1048576:.2f} MiB")
    if a.out.rstrip("/") == "build/fs2":   # textos em portugues (lang/ptbr)
        for t in ("traduz.py", "traduz_mod.py", "traduz_fix.py"): subprocess.run([sys.executable, os.path.join(AQUI, t)], check=True)
    if not a.sem_video: subprocess.run([sys.executable, os.path.join(AQUI, "convert_fmv.py"), "--extracted", a.extracted, "--out", os.path.join(a.out, "movie")], check=True)

if __name__ == "__main__": main()
