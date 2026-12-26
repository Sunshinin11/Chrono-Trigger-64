#!/usr/bin/env python3
"""Converte os filmes do disco (MOVIE/*.STR) para o player do libdragon: H.264 (decodificado no RSP), no tamanho e
na cadencia do original (320x240, 15 quadros/s), + wav64 ULC em estereo. Roda uma vez, na montagem da ROM; a saida
sao dados do jogo do proprio usuario e nao vai para o repositorio.
Uso: python3 tools/convert_fmv.py [--extracted build/extracted] [--out build/fs2/movie] [--crf 24]"""
import argparse, os, re, struct, subprocess, sys, tempfile

# Ids 1 e 2 (ESP1/ESP2) nao existem no disco e tem a duracao de ENOSP1/ENOSP2, entao usam esses.
FILMES = ["OP", "ENOSP1", "ENOSP2", "M1", "M2", "M3", "M4", "M5", "M6", "M7"]

def com_tamanho(d):
    """Grava no fluxo o tamanho da maior fatia (SEI que o decodificador do libdragon le), para o buffer nunca cortar uma."""
    pos = [m.start() for m in re.finditer(b"\0\0\1", d)] + [len(d)]
    maior = max(b - a for a, b in zip(pos, pos[1:])) + 16
    corpo = b"LIBDRAGON" + bytes(7) + b"LDSZ" + b"\1" + struct.pack(">I", maior)
    nal = bytearray([6, 5, len(corpo)]); z = 0
    for x in corpo:
        if z >= 2 and x <= 3: nal.append(3); z = 0
        nal.append(x); z = z + 1 if x == 0 else 0
    nal.append(0x80)
    return b"\0\0\0\1" + bytes(nal) + d, maior

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--extracted", default="build/extracted"); ap.add_argument("--out", default="build/fs2/movie")
    ap.add_argument("--crf", default="24"); a = ap.parse_args()
    conv = os.path.join(os.environ.get("N64_INST", "/opt/libdragon"), "bin", "audioconv64")
    os.makedirs(a.out, exist_ok=True); total = 0
    with tempfile.TemporaryDirectory() as tmp:
        for n in FILMES:
            src = os.path.join(a.extracted, "MOVIE", n + ".STR"); b = n.lower()
            v, s = os.path.join(a.out, b + ".h264"), os.path.join(a.out, b + ".wav64")
            if not (os.path.isfile(v) and os.path.isfile(s)):
                t, w = os.path.join(tmp, b + ".h264"), os.path.join(tmp, b + ".wav")
                ff = ["ffmpeg", "-y", "-nostdin", "-v", "error", "-f", "psxstr", "-i", src]
                subprocess.run(ff + ["-map", "0:v:0", "-vf", "setsar=1,fps=15", "-c:v", "libx264", "-profile:v", "baseline",
                    "-pix_fmt", "yuv420p", "-preset", "veryslow", "-tune", "animation", "-crf", a.crf, "-threads", "1", "-x264-params",
                    "no-deblock=1:cabac=0:bframes=0:ref=1:weightp=0:keyint=150:vbv-maxrate=1100:vbv-bufsize=1400", "-f", "h264", t], check=True)
                subprocess.run(ff + ["-map", "0:a:0", "-ac", "2", "-ar", "32000", w], check=True)
                subprocess.run([conv, "--wav-compress", "ulc,quality=65", "-o", a.out, w], check=True, stdout=subprocess.DEVNULL)
                d, m = com_tamanho(open(t, "rb").read()); open(v, "wb").write(d)
                print(f"{n:7s} video {len(d) / 1048576:5.2f} MiB  maior fatia {m}  audio {os.path.getsize(s) / 1048576:5.2f} MiB", flush=True)
            total += os.path.getsize(v) + os.path.getsize(s)
    print(f"filmes: {total / 1048576:.2f} MiB")

if __name__ == "__main__": sys.exit(main())
