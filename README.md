# Chrono Trigger N64 (PSX / Final Fantasy Chronicles Port)

[Português (Brasil)](README.pt-BR.md) | English

Native Nintendo 64 port of **Chrono Trigger** (PlayStation / *Final Fantasy Chronicles*, `SLUS-01363` USA Rev 1), built via ahead-of-time (AOT) MIPS-to-C static recompilation and a native `libdragon` + RDP/RSP runtime targeting real N64 hardware.

> **No game data in repository.** Disc images, BIOS dumps, extracted assets, generated AOT C files (`build/generated/`), FMVs, saves, and compiled ROMs (`.z64`) are strictly excluded via `.gitignore`. All game assets and AOT code are extracted and generated locally from the user's own legal copy of `SLUS-01363`.

## Requirements

- **Nintendo 64 console or cycle-accurate emulator** (`ares` v147/v148+) with **Expansion Pak (8 MB RAM)** required (`N64_ROM_EXPANSIONPAK = required`)
- **Cartridge target**: 64 MB max ROM (`60 MiB` working ceiling), **SRAM 256K** (`sram256k`) for saves and Extras unlocks
- **User-provided game disc**: legal copy of *Final Fantasy Chronicles: Chrono Trigger* (`SLUS-01363` USA Rev 1, `.bin` track 01) placed in `ROM/`
- **Toolchain**:
  - `libdragon` (`preview` branch, commit `39d0d6096130836a65710da6730290701d060272`, `2026-09-15`), `LIBDRAGON_PREVIEW=2`
  - `mips64-elf-gcc` 16.2.0 (`N64_INST`, default `/opt/libdragon`; override with the environment variable)
  - Python 3 (for local disc extraction, AOT translation, and ROM verification)

## Current State & Milestones

| Milestone | What It Proved | Status |
|---|---|---|
| **Phase 0** | Full disc & architecture audit (`SLUS_013.63`, `GAME1`, `GAME2`, `ROM.BIN`), PSX syscall/GPU/SPU call map, asset deduplication, and 60 MiB ROM / 8 MiB RAM budget ([docs/PHASE0_AUDIT.md](docs/PHASE0_AUDIT.md)) | **Done** |
| **Phase 1** | N64 boot skeleton, cartridge DFS read, local disc extractor, title screen, and navigable Extras shell (`ct64.z64` booted in `ares`) | **Done** |
| **Marco 2.1 & 2.2** | Static AOT translator (`tools/mips2c.py`) for `SLUS` (317 funcs), `KOK` (1,250 funcs), `KAZ` (783 funcs), `MOVIE`, `MC_READ` with **0 unhandled opcodes**, plus SNES Bridge and PSX system stubs ([docs/MARCO2_1_AOT_REPORT.md](docs/MARCO2_1_AOT_REPORT.md)) | **Done** |
| **Marco 2.3** | First real `KOK` field frame rendered natively via RDP Ordering Table (`render_otag_rdp`), boot breadcrumbs, watchdog, semi-transparent `TILE` fade, and Option A bypass | **Done** |
| **Marco 2.4** | Playable field loop in Crono's Room (`map_id = 0x0002`), N64 controller → SNES pad latch, texture decode cache (`93.3%` hit rate), RDP mode batching, and `psx_rd8` inline fast-path: **86.30 ms → 36.99 ms/frame (27.0 fps)** with 0-pixel static parity ([docs/MARCO2_4_PROFILE.md](docs/MARCO2_4_PROFILE.md)) | **Done** |
| **Marco 2.5 (native field, WIP)** | `ct64_native`: the game logic runs as statically recompiled native code (no CPU interpreter). It is NOT free of PSX hardware layers yet (see "Native vs. PSX layer" below). PsyQ calls are mapped by address (OT, `LoadImage`/`StoreImage`/`MoveImage`, pad), VRAM is kept as a data image and each sprite is converted to CI4/CI8 for the RDP, stretched 256→320 px. Crono's room draws completely (~50 ms/frame on ares-64), including flat/gouraud polygons (`POLY_F3/F4/G3/G4`) and per-pixel semi-transparency. PSX RAM is one unified image (`g_ct_ram`), colour modulation and a two-level texture cache are in. The title, memory-card menu and NEW GAME now run natively (simulated empty memory card, `VSyncCallback` returns the previous callback, MENU jump-table seeding in `mips2native.py`); untextured semi-transparency approximates ABR1/2/3 (the box/logo fades). **Known open bugs:** the title pendulum is positioned wrong (its vertices already come out off-centre from the recompiled game code), the name-entry screen shows a kana keyboard, the card-open animation shows a lighter block for a few frames. **Not done yet:** dialogue text, 15bpp pages, save | **In progress** |
| **Phase 3** | Full battle (`BTL`) and instant pause menu (`MENU`) | Pending |
| **Phase 4** | Audio: the game's own `libspu` and the AKAO sequencer run as native code; SPU registers/RAM are plain data, DMA is a copy, and a native 24-voice mixer (`libdragon`) decodes PSX ADPCM with ADSR and pitch. Field music plays. **Missing:** reverb, noise/FM, XA, SFX validation, tempo check by ear (AKAO ticks at 60 Hz, `CT_AKAO_HZ`) | **In progress** |
| **Phase 5** | FMVs: `tools/convert_fmv.py` turns `MOVIE/*.STR` into MPEG-1 + Opus (offline, never committed); the `libdragon` player decodes on the RSP/RDP. Hooked at the movie-play function of `MOVIE.BIN` (`0x800A0C50`), Start skipping is currently disabled (the movie was being cut after ~3 s in ares). Checked in ares-64 headless (angrylion): decode, audio and return to the game work, but the YUV blit shows alternate-column stripes there (the stock `libdragon` `fmv_play` shows the same), so it still needs a look on another renderer / real hardware. Theater pending | **In progress** |
| **Phase 6** | Full Extras (Bestiary, Item Encyclopedia, Dojo, Art Gallery, Music Box, Ending Log, Treasure Atlas) + SRAM unlocks | Pending |
| **Phase 7** | End-to-end playthrough to ending, New Game+, clean clone build | Pending |

## Native vs. PSX layer (`ct64_native`, audited 2026-12-21)

**Native:** the game code of `SLUS` and the overlays (`KOK`, `MINIGAME`, `MENU`, `MOVIE`, `MC_READ`, `KAZ`) is translated ahead of time to C (`tools/mips2native.py`) and runs as MIPS code on the VR4300; there is no CPU interpreter. Overlays are N64 DSOs loaded from the ROM. FMVs are MPEG-1 played by the libdragon decoder; audio output goes through the libdragon mixer.

**Still a PSX hardware layer (not native):**
- **GPU / VRAM:** a 1024x512 VRAM image (`s_vram`, `hal_gfx_rdp.c`) is kept in RAM, the game's Ordering Table is walked at run time (`ot_submit_and_draw`) and each PSX primitive is converted to RDP commands, with textures/CLUTs rebuilt from VRAM each frame (cache). Measured in the field: OT walk ~5 ms + RDP command building ~18 ms per frame.
- **Memory:** PSX RAM is one 2 MiB image (`g_ct_ram`); every game load/store goes through PSX-address translation (`ct_ptr`/`ct_rd*`/`ct_wr*`), and indirect calls are dispatched by PSX address (`ct_indirect_dispatch`, `ct_ovl_swap`).
- **Audio / SPU:** SPU registers and 512 KiB SPU RAM are plain data (`hal_spu.c`); a CPU mixer decodes PSX ADPCM with ADSR/pitch for 24 voices (`ct_spu_update`). Measured on ares-64 (headless, not real hardware): 5 voices 21.7 -> 14.3 ms, 7 voices 28.6 -> 19.2 ms per frame after adding a decoded-ADPCM block cache (keyed by SPU address + filter history, invalidated on SPU RAM writes; bit-identical output). Goal of 1.0 ms/frame NOT reached: resampling+mixing (~10 ms) now dominates. An RSP-mixer variant (`-DCT_SPU_RSPMIX`, libdragon mixer fed by the voice envelope) was measured at 16-30 ms in ares-64, not better, so it is off by default; real-hardware cost is unmeasured. Audio change not validated by ear.
- **Address-translation cost (measured, ares-64 headless, field room, `-DCT_DIAG_MEMCOUNT`):** ~21.5k RAM reads and ~11k writes per frame go through `ct_rd*`/`ct_wr*`. A microbenchmark (`ct_membench`) on a 16 KB window gave ~16.3 ticks per `ct_rd32` vs ~9.5 for a raw native load, so the translation adds roughly 4-5 ms per frame by that estimate (indicative only: ares-64, counters enabled, not real hardware). Not removed yet: it needs a native-endian memory model, which is a large change.
- Texture upload cut (agent 3): sprite upload now sets the RDP tile with the same low-level commands `texload_block_*` uses (LOAD_BLOCK, only when row stride == width bytes, stride <= 80 B so the libdragon DXT-error table does not apply) instead of the generic `rdpq_tex_upload`: `hal_gfx_end_frame` loop 13.2 -> 10.2 ms, uploads 5.15 -> ~3.6 ms (225/frame), 374-prim field scene on ares-64 headless; frame below the debug HUD is pixel-identical to the generic path (`-DCT_TEX_GENERIC=1`). Real-hardware cost unmeasured. Tile/size setup is then cached between uploads (loop 10.2 -> 9.5 ms, 225 uploads 3.1 ms). Measured and discarded: sorting prims by texture (only 179 distinct textures in 225 uploads, <1 ms potential, would need an overlap proof); palette upload is ~0.4 ms. Parity checked on 6 field frames and 3 static title frames (animated title frames differ only by animation phase, not by rendering).
- **PsyQ / BIOS:** about 70 library routines are reproduced by address in `ct_native_call` (`hal_native_rt.c`), including a simulated empty memory card and a CD read served from the ROM filesystem.
- **Controller:** the N64 pad is converted to the SNES-style bit mask that the game code reads from RAM.

The old SNES bridge and the earlier AOT runtime (`psx_aot_rt`, `sntp_player`) belong to the legacy `ct64.z64` target and are not linked into `ct64_native` (checked in the ELF symbols). Removing the layers above is the plan; until then this port is **recompiled, not free of PSX emulation layers**.

## How to Build

1. **Place your disc image** in `ROM/` (e.g. `ROM/Final Fantasy Chronicles - Chrono Trigger (USA) (Rev 1).bin`).
2. **Extract local assets & generate AOT C sources** into `build/extracted/`, `build/romfs/`, and `build/generated/`:
   ```bash
   python tools/extract_disc.py
   python tools/mips2c.py
   ```
3. **Compile the N64 ROM** (`ct64.z64`) and run the ROM integrity check (`tools/verify_rom.py`):
   ```bash
   make N64_INST=/path/to/pyrite64-sdk
   ```
   `N64_INST` defaults to `/opt/libdragon`.

### Development flags (all off by default)

For the native field target (`make ct64_native.z64`):

- `FIELD_ONLY=1` — leaves the minigame overlays out (replaced by empty generated stubs, see `tools/gen_field_stubs.py`) to free RAM for the VRAM image. Dev-only.
- `EXTRA_CFLAGS="-DCT_AUDIO_OFF"` — makes the AKAO sequencer tick return early (mutes the music path).
- `EXTRA_CFLAGS="-DCT_AKAO_HZ=N"` — AKAO tick rate (default 60).
- `EXTRA_CFLAGS="-DCT_BOOT_MAP=0xNNNN"` — map entered by `CT_BOOT_FIELD` (default `0x0002`).
- `EXTRA_CFLAGS="-DCT_DEV_FMV_SECS=N"` — cuts every cutscene after N seconds (tests only).
- `EXTRA_CFLAGS="-DCT_BOOT_FIELD"` — skips the opening FMV and enters the field (map `0x0002`) after the normal init, (skips the opening FMV).
- `CT_DIAG_OT`, `CT_DIAG_UNRES`, `CT_DIAG_CALLS`, `CT_DIAG_SPU`, `CT_DIAG_PRIM` — opt-in call/primitive/SPU diagnostics.
- `CT_DIAG_FNPROF`, `CT_DIAG_RDP`, `CT_DIAG_SLOW`, `CT_DIAG_MODE`, `CT_DIAG_NOMIX` — opt-in profilers (per-function self time, RDP/mixer timing, slow calls, mode changes). Title screen cost is dominated by SPU mixing (libdragon mixer rounds) and ~1000 8x8 sprites per frame.
- `CT_DEV_AUTOPAD=N` — dev only: presses Start+A for 20 frames every 120 frames after N drawn frames (headless tests past the title).
- Native overlays (KOK, MINIGAME, MENU, MOVIE, MC_READ) are DSOs under `romfs/novl/`, loaded from the ROM only while active (`ct_ovl_swap`, triggered by the game's own file loads): only one occupies RAM at a time, which frees ~2.6 MB of heap for FMV/audio/textures. SPU voices are mixed on the CPU straight into the audio buffer (no libdragon mixer channels).

Cutscenes: run `python3 tools/convert_fmv.py` (needs `ffmpeg` and `audioconv64`) before `make`; it writes `build/romfs/movie/` from your own extracted disc. Nothing from the disc is ever committed.

Testing and measurements use [ares-64](https://github.com/AXDOOMER/ares-64).

## 60 MiB Working Ceiling Budget (4 MiB Untouchable Reserve until Phase 7)

| Category | Raw Disc Size | Port Budget (Dedup + Compressed) |
|---|---|---|
| Code & Overlays (`SLUS_013.63`, `GAME1`, `GAME2`) | 4.11 MiB | 2.82 MiB |
| `ROM.BIN` (SNES core data + sound bank) | 4.00 MiB | 2.96 MiB |
| `SUBMAP.DAT` + `MONSTER.DAT` (deduped 496->207 / 411) | 43.59 MiB | 12.26 MiB |
| Sound (`CHRONO.VB` VADPCM 0.37 + `CROBGM`/`OMKBGM`/`SE` 0.27) | 6.00 MiB | 0.64 MiB |
| `IMAI/MAP_TIM.BIN` (385->350 deduped CI4/CI8 + `zlib-9`) | 79.70 MiB | 10.95 MiB |
| `IMAI/Other` (`PICCHARA`, `TECPICG`, `ENDPICS`, TIMs) | 7.75 MiB | 2.15 MiB |
| Boot & Misc (`VRAMBIN`, `INIT`, `ROGO`, `LASS`) | 0.73 MiB | 0.15 MiB |
| `/CROSTR/*.STR` (XA streams: essential 16 kHz mono VADPCM; `CTXMSE00` trimmed) | 65.56 MiB | 4.00 MiB |
| `/MOVIE/*.STR` (12 FMVs, 13.66 min -> 15fps MPEG-1 + 16 kHz mono VADPCM) | 240.04 MiB | 23.17 MiB |
| **Total Working Budget** | **451.48 MiB** | **59.10 MiB / 60.00 MiB** |
| **Untouchable Reserve (until Phase 7)** | — | **4.00 MiB** |

See [docs/PHASE0_AUDIT.md](docs/PHASE0_AUDIT.md) for the full breakdown, PSX system call map, and 8 MB RAM layout.
- Correction (2026-12-21, agent 1): the 9 targets of that batch were partly mislabelled. 0x8004A52C/0x8004A8CC/0x8004A8FC are **libspu** (main volume at SPU+0x180/0x184, reverb depth), not GPU, and 0x8004A8FC had been a silent no-op that dropped the reverb depth; 0x8004B4CC is **InitCARD** (BIOS memory-card driver init, `A0:70 _bu_init`), not CD init; 0x8004B958 is **MemCardInit** of libmcrd (disassembly: zeroes the card state at 0x800A9A80 and installs the IRQ7 controller/card handler with `InterruptCallback(7, 0x8004D0C4)`; the next functions 0x8004B9C8/0x8004BA08 are MemCardEnd/MemCardExist). libspu is now translated whole by `mips2native.py` (`HAL_RANGE_START = 0x8004AADC`), so those three are real game code again.
- Direct PsyQ calls (no address dispatch), batch 1: ClearOTag, AddPrim, SetDrawArea, GetTPage, SetSemiTrans are now `ct_psyq_*` functions emitted by `mips2native.py` (table `DIRECT_PSYQ`); origin address in each comment. `wram_hash` parity vs. previous build: identical at frames 60–300 (short idle run; field-run parity pending).
- Direct PsyQ calls, batch 2 (36 services: libc/BIOS mem*/str*, CD/memory-card/GPU/VRAM transfer wrappers): generated code calls `ct_psyq_<addr>()` (table `tools/psyq_direct.txt`). Parity (field via dev boot, ares-64): `wram_hash` identical to the switch build over 1500 frames; avg frame 39.9 → 39.3 ms (ares-64, indicative). Tried and reverted: sp/gp-relative RAM access without range checks (no measurable gain in the first 300 frames and the run stalled afterwards). Note: GTE setup stubs (0x800574CC..0x8005756C) stay empty because the game code has no cop2 instruction (verified).
- Direct PsyQ calls, batch 3 (35 more addresses, 418 call sites: DrawSync/SetDispMask-style GPU services, PutDispEnv/PutDrawEnv, SetDefDrawEnv/SetDefDispEnv, GetClut, SetShadeTex/SetPolyFT4/SetPolyG4/SetSprt/SetTile/SetDrawMode, setaddr/termPrim, rsin/rcos, OpenTIM/ReadTIM, GetSp): new `src/hal/hal_psyq_direct.c` (source address recorded in each comment), called straight from the generated code (`tools/psyq_direct.txt`). The `DrawSync`-family services return 0 because frame drawing is synchronous inside `DrawOTag` on the N64 (there is no GPU queue to wait for); that is a deliberate no-wait, not a PSX GPU. Parity (ares-64, field via dev boot): `wram_hash` identical to the previous build for 1440 frames (24 checkpoints); mean frame 37.02 -> 34.29 ms (ares-64, indicative; not real hardware). Remaining PsyQ layer still dispatched by address: VSync (59 sites, owns the frame pacing), LoadImage/ClearImage/MoveImage (VRAM), DrawOTag, cd_load, malloc/free, the SPU/CD/pad services and the 51 PsyQ targets that fell into `ct_unresolved_call` (resolved in the next item).
- The 51 unresolved PsyQ targets are resolved (agent 1, 2026-12-21; each identified by disassembly of `SLUS_013.63`, origin address in the code comments): **translated by the generator** (`LIFT_EXTRA`/`LIFT_RANGES` in `tools/mips2native.py`, no HAL involved): libspu tail 0x8004A52C..0x8004AAD8 (incl. 0x8004A54C, 0x8004AA1C), memmove 0x8004B45C, CdPosToInt 0x8004E65C, CdIntToPos 0x80050C4C, 0x80051910 (libapi callback thunk), printf-like 0x80052668/0x80052984, libgpu packet builders 0x80053E54/0x80053ED4/0x8005439C/0x80054434/0x800544CC and SetPolyF3/SetLineF2/move 0x8005603C/0x800560FC/0x8005614C, libgte/libc integer sqrt 0x8005743C/0x80057AEC/0x800571BC/0x80057310 and the table divide (ratan2) 0x8005788C (the only GTE instructions in these, `mtc2 $30`/`mfc2 $31`, are lowered to LZCS/LZCR, exact). **Direct C functions** (`hal_psyq_direct.c`): BIOS A0/B0 stubs strlen 0x8004B43C, memchr 0x8004B44C, rand 0x8004AB6C (BIOS LCG), malloc/free 0x8004AB7C/0x8004AB8C (same bump heap as the game's libc malloc; free does not reclaim), exit 0x8004AADC (stops with an on-screen assertion, as the BIOS would end the program), sprintf entry 0x8004ABAC (spills a1-a3 and enters the translated formatter 0x8004ABB8), StopCARD 0x8004B4FC, BIOS event stubs 0x8005646C/0x8005648C/0x800564CC (return 1, like the other event stubs). **Still PSX layer, now logged instead of silently falling through** (`[PSXHW]` once per address): libcd controller services 0x80050D5C/0x80050DCC/0x80050E2C/0x800510FC/0x8005126C/0x800513DC/0x800515EC (the game's asynchronous CD engine at 0x8003C0C8..0x8003E64C has no CD controller here; every load goes through `cd_load`/DFS and these services return failure), and libgte `RotTransPers3` 0x8005757C (no GTE; the setup stubs are empty; only the card/field overlays call it). **Proven dead** (callers only in code that is replaced): 17 targets reachable only from `MOVIE.BIN` (the SLUS enters that overlay only through 0x800A0C50, which `ct_native_call` intercepts and plays through `hal_fmv`) and `InitCARD` internals 0x8004B51C/0x8004B52C/0x8004B5BC (only called from `0x8004B4CC`, itself replaced); they trap with a log. Measured on ares-64 (field via dev boot, `-DCT_BOOT_FIELD -DCT_DEV_AUTOPAD`): `wram_hash` identical to the previous build at 25 checkpoints (60..1500 frames); the only target hit at run time (0x8004AA1C, libspu reverb depth, from 0x80043A98) now runs instead of being skipped; mean `logic` 420..1500 frames 28.9 -> 29.2 ms (noise: other agents share the machine). Finding to verify: `0x8004AB3C` is `bcopy(src,dst,n)` (A0:27) and `0x8004AB2C` is `strstr` (A0:24) in the BIOS table, but both were mapped to `memcpy(dst,src,n)`/memmove.
- Overlays WARP/OMAKE/STAFF/SYSDEMO are now translated and built as DSOs (`mips2native.py` OVERLAYS, Makefile, `CT_OVL_*`; `build_romfs.py` adds the raw files and BITMAP.BIN). Test (ares-64, dev-only `-DCT_BOOT_FIELD -DCT_BOOT_MODE=3`): WARP loads via dlopen, runs 600+ frames, 0 unresolved targets, no crash. OMAKE (mode 9), STAFF (mode 252) and SYSDEMO (title demo) not exercised yet.
- Memory card (native, SRAM): the game's libmcrd (SLUS `0x8004B958..0x8004E4FF`, which talks to the PSX BIOS card layer and the card ISR) is no longer a "card absent" stub. `src/hal/hal_mcard.c` implements the API the MC_* overlays actually call (Exist/Accept/Open/Close/ReadData/WriteData/ReadFile/WriteFile/GetDirentry/CreateFile/Format/Sync, addresses recorded in each comment; the previous labels in this repo were wrong: `0x8004BA08` is Exist (command 1), `0x8004BD8C` Accept (2), `0x8004C268` ReadData (5), `0x8004C4D0` WriteData (6), `0x8004C734`/`0x8004C954` ReadFile/WriteFile (3/4), `0x8004C09C` Open, `0x8004C224` Close, `0x8004CB74` GetDirentry, `0x8004CF00` CreateFile, `0x8004CFFC` Format, `0x8004CDE4` Sync) on a virtual card kept in the cartridge's 32 KB SRAM in a native format (header `CTMC` + 3-entry file table + three 8 KB blocks; it is NOT a PSX 128 KB card image, so PSX saves are not importable). `MC_WRITE.BIN` and `MC_SYSTM.BIN` (save UI and card check/format) were never part of the native build before; they are now native overlays (`novl/mc_write.dso`, `mc_systm.dso`, ROM +426 KB). Still emulated/unverified: the card is a function-level model, not translated libmcrd code; every command completes instantly (real cards take time); the card ISR/BIOS layer does not exist. Verified (ares-64): a dev self-test (`-DCT_DEV_MCTEST`) creates a file, writes 1 KB, drops the table cache, re-reads the table from SRAM and compares 1024 bytes (0 differences), lists it by wildcard; the title menu (NEW GAME / SLOT 1 / SLOT 2) and the MC_READ screen run without crash. NOT verified: persistence across power cycles (ares-test headless does not keep SRAM between runs; needs the console or a GUI emulator), and a real in-game save through `MC_WRITE` (no input script reaches a save point yet).
