#!/usr/bin/env python3
"""
Assemble the complete build/romfs/ directory from the user's legal disc image.
Steps:
  1. Extract ISO9660 assets into build/extracted/ (if missing or --force).
  2. Deduplicate + zlib-9 compress SUBMAP.DAT and MONSTER.DAT into CTPK containers.
  3. Copy required runtime disc files into build/romfs/disc/.
  4. Convert FMV (op_60s.m1v/.wav64) and audio proofs (s_*.wav64, audio_proof.wav64).
  5. Verify inventory completeness and 60 MiB working ceiling (4 MiB reserve in 64 MiB).
"""

import argparse
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import wave
import zlib

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import extract_disc
import inspect_audio

WORKING_CEILING_BYTES = 60 * 1024 * 1024  # 60 MiB (4 MiB reserve in 64 MiB cart)
ELF_RESERVE_BYTES = 1200 * 1024           # ~1.14 MiB for resident ELF + IPL3 + TOC0 + msym

DISC_RUNTIME_FILES = [
    ("SLUS_013.63", "disc/slus_013.63"),
    ("ROM.BIN", "disc/rom.bin"),
    ("VRAMBIN.BIN", "disc/vrambin.bin"),
    ("BIN/INIT00.BIN", "disc/bin/init00.bin"),
    ("BIN/INIT01.BIN", "disc/bin/init01.bin"),
    ("BIN/ROGO.TIM", "disc/bin/rogo.tim"),
    ("GAME1/MENU.BIN", "disc/game1/menu.bin"),
    ("GAME2/MC_READ.BIN", "disc/game2/mc_read.bin"),
    ("GAME2/MC_WRITE.BIN", "disc/game2/mc_write.bin"),
    ("GAME2/MC_SYSTM.BIN", "disc/game2/mc_systm.bin"),
    ("GAME1/KOK.BIN", "disc/game1/kok.bin"),
    ("GAME1/KAZ.BIN", "disc/game1/kaz.bin"),
    ("GAME1/BTL.BIN", "disc/game1/btl.bin"),
    ("GAME1/PLYRCHR.BIN", "disc/game1/plyrchr.bin"),
    ("GAME2/MINIGAME.BIN", "disc/game2/minigame.bin"),
    ("GAME2/MOVIE.BIN", "disc/game2/movie.bin"),
    ("GAME2/BITMAP.BIN", "disc/game2/bitmap.bin"),
    ("GAME2/WARP.BIN", "disc/game2/warp.bin"),
    ("GAME2/OMAKE.BIN", "disc/game2/omake.bin"),
    ("GAME2/STAFF.BIN", "disc/game2/staff.bin"),
    ("GAME2/SYSDEMO.BIN", "disc/game2/sysdemo.bin"),
    ("SND/CHRONO.VB", "disc/snd/chrono.vb"),
    ("SND/CROBGM.BIN", "disc/snd/crobgm.bin"),
    ("SND/CTSE.SH", "disc/snd/ctse.sh"),
    ("SND/CROSSE.BIN", "disc/snd/crosse.bin"),
]

# Texturas pequenas do IMAI (menus, fontes, janelas): o jogo as carrega por nome. As grandes (MAP_TIM etc.) ficam de fora.
IMAI_MAX_BYTES = 150 * 1024

PROOF_COPY_FILES = [
    ("GAME1/KOK.BIN", "kok.bin"),
    ("DATA/submap0.bin", "submap0.bin"),
    ("SND/CROBGM.BIN", "crobgm_s0.bin"),
]

AUDIO_PROOF_SAMPLES = [
    (0, "audio_proof.wav64"),
    (16, "s_016.wav64"),
    (37, "s_037.wav64"),
    (52, "s_052.wav64"),
]

EXPECTED_ROMFS_FILES = (
    [dst for _, dst in DISC_RUNTIME_FILES]
    + [dst for _, dst in PROOF_COPY_FILES]
    + [
        "disc/data/submap.pak",
        "disc/data/monster.pak",
        "op_60s.m1v",
        "op_60s.wav64",
        "audio_proof.wav64",
        "s_016.wav64",
        "s_037.wav64",
        "s_052.wav64",
    ]
)


def find_audioconv64():
    n64_inst = os.environ.get("N64_INST", "/opt/libdragon")
    cand = os.path.join(n64_inst, "bin", "audioconv64.exe")
    if os.path.isfile(cand):
        return cand
    cand_unix = os.path.join(n64_inst, "bin", "audioconv64")
    if os.path.isfile(cand_unix):
        return cand_unix
    found = shutil.which("audioconv64")
    if found:
        return found
    raise FileNotFoundError("audioconv64 not found (set N64_INST or add to PATH)")


def build_ctpk(src_path, dst_path, rec_sect, nrec):
    with open(src_path, "rb") as f:
        raw = f.read()
    rec_bytes = rec_sect * 2048
    seen = {}
    rec_to_uniq = []
    payloads = []
    for r in range(nrec):
        rec = raw[r * rec_bytes : (r + 1) * rec_bytes].rstrip(b"\x00")
        h = hashlib.sha256(rec).digest()
        if h not in seen:
            uidx = len(payloads)
            seen[h] = uidx
            comp = rec  # raw deduplicated record (zero-copy fread on N64)
            payloads.append((comp, len(rec)))
        rec_to_uniq.append(seen[h])

    uniq_cnt = len(payloads)
    tbl_bytes = 16 + nrec * 4 + uniq_cnt * 12
    offsets = []
    cur = tbl_bytes
    for comp, _ in payloads:
        offsets.append(cur)
        cur += len(comp)

    os.makedirs(os.path.dirname(dst_path), exist_ok=True)
    with open(dst_path, "wb") as out:
        out.write(struct.pack(">IIII", 0x4354504B, rec_sect, nrec, uniq_cnt))
        for u in rec_to_uniq:
            out.write(struct.pack(">I", u))
        for off in offsets:
            out.write(struct.pack(">I", off))
        for comp, _ in payloads:
            out.write(struct.pack(">I", len(comp)))
        for _, usize in payloads:
            out.write(struct.pack(">I", usize))
        for comp, _ in payloads:
            out.write(comp)

    return len(raw), cur, uniq_cnt, nrec


def convert_audio_proofs(vb_path, out_dir, tmp_dir, force=False):
    need = [
        (idx, name)
        for idx, name in AUDIO_PROOF_SAMPLES
        if force or not os.path.isfile(os.path.join(out_dir, name))
    ]
    if not need:
        return

    with open(vb_path, "rb") as f:
        vb = f.read()

    samples = []
    cur_start = 0
    off = 0
    while off + 16 <= len(vb):
        flags = vb[off + 1]
        if flags == 7:
            if off > cur_start:
                samples.append(vb[cur_start:off])
            off += 16
            cur_start = off
            continue
        if flags & 1:
            samples.append(vb[cur_start : off + 16])
            off += 16
            cur_start = off
            continue
        off += 16

    audioconv = find_audioconv64()
    os.makedirs(tmp_dir, exist_ok=True)
    for idx, out_name in need:
        if idx >= len(samples):
            raise RuntimeError(f"Sample index {idx} out of range in CHRONO.VB ({len(samples)})")
        pcm = inspect_audio.decode_vag_blocks(samples[idx])
        wav_name = os.path.splitext(out_name)[0] + ".wav"
        wav_path = os.path.join(tmp_dir, wav_name)
        with wave.open(wav_path, "wb") as wf:
            wf.setnchannels(1)
            wf.setsampwidth(2)
            wf.setframerate(22050)
            wf.writeframes(struct.pack(f"<{len(pcm)}h", *pcm))
        subprocess.run(
            [audioconv, "--wav-compress", "1", "-o", os.path.abspath(out_dir), wav_name],
            cwd=tmp_dir,
            check=True,
            stdout=subprocess.DEVNULL,
        )


def convert_fmv_proof(str_path, out_dir, tmp_dir, force=False):
    m1v_out = os.path.join(out_dir, "op_60s.m1v")
    wav64_out = os.path.join(out_dir, "op_60s.wav64")
    if not force and os.path.isfile(m1v_out) and os.path.isfile(wav64_out):
        return

    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        raise FileNotFoundError("ffmpeg not found in PATH (needed for OP_60s.str -> op_60s.m1v)")
    audioconv = find_audioconv64()
    os.makedirs(tmp_dir, exist_ok=True)
    tmp_wav = os.path.join(tmp_dir, "op_60s.wav")

    subprocess.run(
        [
            ffmpeg, "-y", "-i", str_path,
            "-an", "-vf", "scale=320:240:flags=lanczos", "-r", "15",
            "-strict", "unofficial", "-pix_fmt", "yuv420p", "-c:v", "mpeg1video",
            "-b:v", "160k", "-maxrate", "220k", "-bufsize", "160k",
            "-f", "mpeg1video", m1v_out,
        ],
        check=True,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    subprocess.run(
        [
            ffmpeg, "-y", "-i", str_path,
            "-vn", "-ac", "1", "-ar", "16000", "-c:a", "pcm_s16le", tmp_wav,
        ],
        check=True,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    subprocess.run(
        [audioconv, "--wav-compress", "1", "-o", os.path.abspath(out_dir), "op_60s.wav"],
        cwd=tmp_dir,
        check=True,
        stdout=subprocess.DEVNULL,
    )


def dir_size_bytes(path):
    total = 0
    if not os.path.exists(path):
        return 0
    for root, _, files in os.walk(path):
        for fn in files:
            total += os.path.getsize(os.path.join(root, fn))
    return total


def main():
    ap = argparse.ArgumentParser(description="Build complete build/romfs/ from Chrono Trigger PSX disc.")
    ap.add_argument("--bin", default="ROM/Final Fantasy Chronicles - Chrono Trigger (USA) (Rev 1).bin")
    ap.add_argument("--extracted", default="build/extracted")
    ap.add_argument("--out", default="build/romfs")
    ap.add_argument("--force", action="store_true", help="Force re-extraction and re-conversion")
    args = ap.parse_args()

    slus_ext = os.path.join(args.extracted, "SLUS_013.63")
    if args.force or not os.path.isfile(slus_ext):
        print("[ROMFS] Extracting disc assets...")
        sys.argv = ["extract_disc.py", "--bin", args.bin, "--out", args.extracted]
        extract_disc.main()

    os.makedirs(args.out, exist_ok=True)

    # Remove stale raw bloated files if migrating from old build/romfs
    for stale in ("disc/data/submap.dat", "disc/data/monster.dat", "disc/imai/map_tim.bin"):
        sp = os.path.join(args.out, stale)
        if os.path.isfile(sp):
            os.remove(sp)

    imai_dir = os.path.join(args.extracted, "IMAI")
    imai_files = []
    if os.path.isdir(imai_dir):
        for fn in sorted(os.listdir(imai_dir)):
            fp = os.path.join(imai_dir, fn)
            if os.path.isfile(fp) and os.path.getsize(fp) <= IMAI_MAX_BYTES:
                imai_files.append(("IMAI/" + fn, "disc/imai/" + fn.lower()))
    for src_rel, dst_rel in DISC_RUNTIME_FILES + imai_files + PROOF_COPY_FILES:
        src_p = os.path.join(args.extracted, src_rel)
        dst_p = os.path.join(args.out, dst_rel)
        if not os.path.isfile(src_p):
            print(f"FAIL: Missing extracted file: {src_p}")
            sys.exit(1)
        os.makedirs(os.path.dirname(dst_p), exist_ok=True)
        if args.force or not os.path.isfile(dst_p) or os.path.getsize(src_p) != os.path.getsize(dst_p):
            shutil.copy2(src_p, dst_p)

    # Deduplicate + zlib-9 pack SUBMAP.DAT & MONSTER.DAT
    sm_src = os.path.join(args.extracted, "DATA", "SUBMAP.DAT")
    sm_dst = os.path.join(args.out, "disc", "data", "submap.pak")
    if args.force or not os.path.isfile(sm_dst):
        raw_sz, pak_sz, uq, tot = build_ctpk(sm_src, sm_dst, 22, 496)
        print(f"[ROMFS] submap.pak  : {uq}/{tot} unique | {raw_sz:,} B -> {pak_sz:,} B ({pak_sz/1048576:.2f} MiB)")

    mn_src = os.path.join(args.extracted, "DATA", "MONSTER.DAT")
    mn_dst = os.path.join(args.out, "disc", "data", "monster.pak")
    if args.force or not os.path.isfile(mn_dst):
        raw_sz, pak_sz, uq, tot = build_ctpk(mn_src, mn_dst, 23, 496)
        print(f"[ROMFS] monster.pak : {uq}/{tot} unique | {raw_sz:,} B -> {pak_sz:,} B ({pak_sz/1048576:.2f} MiB)")

    tmp_conv = os.path.join("build", "romfs_tmp")
    convert_audio_proofs(os.path.join(args.extracted, "SND", "CHRONO.VB"), args.out, tmp_conv, force=args.force)
    convert_fmv_proof(os.path.join(args.extracted, "MOVIE", "OP_60s.str"), args.out, tmp_conv, force=args.force)

    # Verify all expected files exist and are non-empty
    missing = []
    for rel in EXPECTED_ROMFS_FILES:
        p = os.path.join(args.out, rel)
        if not os.path.isfile(p) or os.path.getsize(p) == 0:
            missing.append(rel)
    if missing:
        print(f"FAIL: Missing or empty required romfs files: {missing}")
        sys.exit(1)

    # Category composition table
    cat_code = dir_size_bytes(os.path.join(args.out, "ovl")) + ELF_RESERVE_BYTES
    cat_boot = sum(
        os.path.getsize(os.path.join(args.out, r))
        for r in (
            "disc/slus_013.63", "disc/rom.bin", "disc/vrambin.bin",
            "disc/bin/init00.bin", "disc/bin/rogo.tim",
            "disc/game1/kok.bin", "disc/game1/plyrchr.bin",
            "disc/game2/minigame.bin", "disc/game2/movie.bin",
            "disc/imai/read0.tim",
        )
    )
    cat_data = (
        os.path.getsize(os.path.join(args.out, "disc/data/submap.pak"))
        + os.path.getsize(os.path.join(args.out, "disc/data/monster.pak"))
    )
    cat_snd = sum(
        os.path.getsize(os.path.join(args.out, r))
        for r in (
            "disc/snd/chrono.vb", "disc/snd/crobgm.bin", "disc/snd/ctse.sh",
            "crobgm_s0.bin", "audio_proof.wav64", "s_016.wav64", "s_037.wav64", "s_052.wav64",
        )
    )
    cat_fmv = (
        os.path.getsize(os.path.join(args.out, "op_60s.m1v"))
        + os.path.getsize(os.path.join(args.out, "op_60s.wav64"))
    )
    cat_proofs = (
        os.path.getsize(os.path.join(args.out, "kok.bin"))
        + os.path.getsize(os.path.join(args.out, "submap0.bin"))
    )
    total = cat_code + cat_boot + cat_data + cat_snd + cat_fmv + cat_proofs

    print("\n=== DFS & ROM Budget Composition ===")
    print(f"  Code (ELF est + DSOs)   : {cat_code:10,d} B ({cat_code/1048576:5.2f} MiB)")
    print(f"  Boot/Core/ROM.BIN       : {cat_boot:10,d} B ({cat_boot/1048576:5.2f} MiB)")
    print(f"  SUBMAP + MONSTER (CTPK) : {cat_data:10,d} B ({cat_data/1048576:5.2f} MiB)")
    print(f"  Sound & Proofs          : {cat_snd:10,d} B ({cat_snd/1048576:5.2f} MiB)")
    print(f"  FMV Proof (OP 60s)      : {cat_fmv:10,d} B ({cat_fmv/1048576:5.2f} MiB)")
    print(f"  Phase 1 Proof Copies    : {cat_proofs:10,d} B ({cat_proofs/1048576:5.2f} MiB)")
    print(f"  -----------------------------------------------")
    print(f"  Estimated ROM Total     : {total:10,d} B ({total/1048576:5.2f} MiB / 60.00 MiB ceiling, 4.00 MiB reserve)")

    if total > WORKING_CEILING_BYTES:
        print(f"FAIL: Estimated ROM size {total:,} B exceeds 60 MiB working ceiling!")
        sys.exit(1)
    print("[ROMFS] OK: All expected files present and within 60 MiB working ceiling.")


if __name__ == "__main__":
    main()
