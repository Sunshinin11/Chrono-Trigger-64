import os
import struct
import wave
import subprocess

VB_PATH = r"build\extracted\SND\CHRONO.VB"
BGM_PATH = r"build\extracted\SND\CROBGM.BIN"
OUT_DIR = r"build\extracted\SND\vag_test"
import os
AUDIOCONV = os.path.join(os.environ.get("N64_INST", "/opt/libdragon"), "bin", "audioconv64")

# PSX SPU ADPCM filter coefficients
K0 = [0.0, 60.0/64.0, 115.0/64.0, 98.0/64.0, 122.0/64.0]
K1 = [0.0, 0.0, -52.0/64.0, -55.0/64.0, -60.0/64.0]

def decode_vag_blocks(data):
    s1, s2 = 0.0, 0.0
    pcm = []
    for off in range(0, len(data) - 15, 16):
        shift_filter = data[off]
        flags = data[off + 1]
        shift = shift_filter & 0x0F
        filt = (shift_filter >> 4) & 0x0F
        if filt > 4:
            filt = 0
        if flags == 7:
            break
        for i in range(14):
            b = data[off + 2 + i]
            for nib in (b & 0x0F, (b >> 4) & 0x0F):
                val = nib - 16 if nib >= 8 else nib
                sample = (val << (12 - shift)) if shift <= 12 else (val >> (shift - 12))
                sample = float(sample) + s1 * K0[filt] + s2 * K1[filt]
                s2 = s1
                s1 = sample
                clamped = max(-32768, min(32767, int(round(sample))))
                pcm.append(clamped)
        if flags & 1:
            break
    return pcm

def main():
    with open(VB_PATH, "rb") as f:
        vb = f.read()

    # Split CHRONO.VB into VAG samples using end-flag (flags & 1) or flags == 7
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
            samples.append(vb[cur_start:off + 16])
            off += 16
            cur_start = off
            continue
        off += 16

    print(f"CHRONO.VB: {len(vb):,} B -> {len(samples)} VAG samples")
    os.makedirs(OUT_DIR, exist_ok=True)

    total_pcm_bytes = 0
    total_wav64_bytes = 0
    wav_files = []
    for idx, sdata in enumerate(samples):
        pcm = decode_vag_blocks(sdata)
        if len(pcm) < 28:
            continue
        total_pcm_bytes += len(pcm) * 2
        wpath = os.path.join(OUT_DIR, f"s_{idx:03d}.wav")
        with wave.open(wpath, "wb") as wf:
            wf.setnchannels(1)
            wf.setsampwidth(2)
            wf.setframerate(22050)
            wf.writeframes(struct.pack(f"<{len(pcm)}h", *pcm))
        wav_files.append(f"s_{idx:03d}.wav")

    # Convert all to wav64 (VADPCM) to measure exact total size
    conv_dir = os.path.join(OUT_DIR, "wav64")
    os.makedirs(conv_dir, exist_ok=True)
    subprocess.run([AUDIOCONV, "--wav-compress", "1", "-o", "wav64"] + wav_files, cwd=OUT_DIR, check=True, stdout=subprocess.DEVNULL)
    for fn in os.listdir(conv_dir):
        if fn.endswith(".wav64"):
            total_wav64_bytes += os.path.getsize(os.path.join(conv_dir, fn))

    print(f"  Total decoded 16-bit PCM: {total_pcm_bytes:,} B ({total_pcm_bytes/1048576:.2f} MiB)")
    print(f"  Total N64 VADPCM (.wav64): {total_wav64_bytes:,} B ({total_wav64_bytes/1048576:.2f} MiB)")

    # Inspect CROBGM.BIN records (108 records of 10*2048 = 20480 B)
    with open(BGM_PATH, "rb") as f:
        bgm = f.read()
    rec_sz = 10 * 2048
    nonempty = []
    for i in range(108):
        rec = bgm[i*rec_sz : (i+1)*rec_sz].rstrip(b"\x00")
        if rec[:4] == b"SNTp" or b"SNTp" in rec[:32]:
            nonempty.append((i, len(rec)))
    print(f"CROBGM.BIN: {len(nonempty)} records with SNTp; song[0]={nonempty[0] if nonempty else None}, song[1]={nonempty[1] if len(nonempty)>1 else None}")
    if nonempty:
        i0, l0 = nonempty[0]
        rec0 = bgm[i0*rec_sz : i0*rec_sz + l0]
        print(f"  Song 0 trimmed size: {l0:,} B, header: {rec0[:32].hex(' ')}")

if __name__ == "__main__":
    main()
