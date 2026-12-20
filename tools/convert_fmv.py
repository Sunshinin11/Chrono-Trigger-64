#!/usr/bin/env python3
"""Converte as cutscenes do disco (MOVIE/*.STR, MDEC + XA-ADPCM) em arquivos nativos do N64:
MPEG-1 (decodificado pelo RSP/RDP do libdragon) + wav64 Opus. Roda so offline, na hora de montar a ROM.
Nada disso vai para o repositorio: a saida fica em build/romfs/movie/ (dados do jogo do proprio usuario).

Uso: python3 tools/convert_fmv.py [--extracted build/extracted] [--out build/romfs/movie]
                                  [--kbps 170] [--stereo] [--force]
"""
import argparse, os, shutil, subprocess, sys, tempfile

# Indice do jogo (tabela em MOVIE.BIN) -> arquivo no disco. Os ids 1 e 2 (ESP1/ESP2) nao existem no disco
# e tem a mesma duracao de ENOSP1/ENOSP2, entao usam esses.
MOVIES = ["OP", "ENOSP1", "ENOSP2", "M1", "M2", "M3", "M4", "M5", "M6", "M7"]


def find_tool(name):
    inst = os.environ.get("N64_INST", "/opt/libdragon")
    for cand in (os.path.join(inst, "bin", name), os.path.join(inst, "bin", name + ".exe")):
        if os.path.isfile(cand):
            return cand
    p = shutil.which(name)
    if p:
        return p
    raise FileNotFoundError(name)


def run(cmd, **kw):
    # ffmpeg reclama de EOF no meio de um setor do STR no fim do arquivo; a saida ja esta completa.
    return subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, **kw)


def convert(name, src, out_dir, kbps, stereo, tmp):
    base = name.lower()
    m1v = os.path.join(out_dir, base + ".m1v")
    w64 = os.path.join(out_dir, base + ".wav64")
    ff = shutil.which("ffmpeg")
    if not ff:
        raise FileNotFoundError("ffmpeg")
    run([ff, "-y", "-i", src, "-an", "-vf", "fps=15,fps=30,scale=320:240:flags=lanczos", "-r", "30",
         "-strict", "unofficial", "-pix_fmt", "yuv420p", "-c:v", "mpeg1video",
         "-b:v", f"{kbps}k", "-maxrate", f"{int(kbps * 1.7)}k", "-bufsize", f"{int(kbps * 0.8)}k",
         "-g", "30", "-f", "mpeg1video", m1v])
    wav = os.path.join(tmp, base + ".wav")
    run([ff, "-y", "-i", src, "-vn", "-ac", "2" if stereo else "1", "-ar", "32000",
         "-c:a", "pcm_s16le", wav])
    args = [find_tool("audioconv64"), "--wav-compress", "opus"]
    if not stereo:
        args.append("--wav-mono")
    run(args + ["-o", out_dir, wav])
    for f in (m1v, w64):
        if not os.path.isfile(f) or os.path.getsize(f) == 0:
            raise RuntimeError(f"conversao falhou: {f}")
    return os.path.getsize(m1v), os.path.getsize(w64)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--extracted", default="build/extracted")
    ap.add_argument("--out", default="build/romfs/movie")
    ap.add_argument("--kbps", type=int, default=170)
    ap.add_argument("--stereo", action="store_true")
    ap.add_argument("--force", action="store_true")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    total = 0
    with tempfile.TemporaryDirectory() as tmp:
        for n in MOVIES:
            src = os.path.join(a.extracted, "MOVIE", n + ".STR")
            if not os.path.isfile(src):
                print(f"AVISO: {src} nao existe, pulando")
                continue
            base = n.lower()
            m1v = os.path.join(a.out, base + ".m1v")
            w64 = os.path.join(a.out, base + ".wav64")
            if not a.force and os.path.isfile(m1v) and os.path.isfile(w64):
                v, s = os.path.getsize(m1v), os.path.getsize(w64)
            else:
                v, s = convert(n, src, a.out, a.kbps, a.stereo, tmp)
            total += v + s
            print(f"{n:7s} video {v/1048576:5.2f} MiB  audio {s/1048576:5.2f} MiB")
    print(f"total FMV: {total/1048576:.2f} MiB")


if __name__ == "__main__":
    sys.exit(main())
