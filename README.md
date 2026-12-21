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
| **Marco 2.5 (native field, WIP)** | `ct64_native`: the field runs as native recompiled code (no PSX/SNES emulation at runtime). PsyQ calls are mapped natively (OT, `LoadImage`/`StoreImage`/`MoveImage`, pad), VRAM is kept as a data image and each sprite is converted to CI4/CI8 for the RDP, stretched 256→320 px. Crono's room draws completely (~50 ms/frame on ares-64), including flat/gouraud polygons (`POLY_F3/F4/G3/G4`) and per-pixel semi-transparency. **Not done yet:** dialogue text, colour modulation, 15bpp pages, audio, FMV, save | **In progress** |
| **Phase 3** | Full battle (`BTL`) and instant pause menu (`MENU`) | Pending |
| **Phase 4** | Audio: `libdragon` mixer, PSX/SNES music & SFX + reverb | Pending |
| **Phase 5** | FMVs: offline encoder + real-time N64 MPEG-1/ADPCM decoder + Theater | Pending |
| **Phase 6** | Full Extras (Bestiary, Item Encyclopedia, Dojo, Art Gallery, Music Box, Ending Log, Treasure Atlas) + SRAM unlocks | Pending |
| **Phase 7** | End-to-end playthrough to ending, New Game+, clean clone build | Pending |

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
- `EXTRA_CFLAGS="-DCT_AUDIO_OFF"` — makes the AKAO sequencer tick return early while audio is not implemented.
- `EXTRA_CFLAGS="-DCT_BOOT_FIELD"` — skips the opening FMV and enters the field (map `0x0002`) after the normal init, until the FMV exists on N64.
- `CT_DIAG_OT`, `CT_DIAG_UNRES`, `CT_DIAG_CALLS` — opt-in call/primitive diagnostics.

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
