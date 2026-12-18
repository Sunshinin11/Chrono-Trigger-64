# Chrono Trigger N64 (PSX / Final Fantasy Chronicles Port)

Native Nintendo 64 port of **Chrono Trigger** (PlayStation / *Final Fantasy Chronicles*, `SLUS-01363` USA Rev 1), targeting real N64 hardware with the **Expansion Pak (8 MB RAM)**, a **64 MB max cartridge**, and **SRAM** save persistence (including all Extras unlocks).

> **No game data in repository.** Disc images, BIOS dumps, extracted assets, FMVs, and compiled ROMs are strictly excluded via `.gitignore`. All game assets are extracted and converted locally from the user's legal copy of `SLUS-01363`.

## Toolchain

- **SDK**: libdragon (`preview` branch, commit `39d0d6096130836a65710da6730290701d060272`, `2026-09-15`)
- **Compiler**: `mips64-elf-gcc 16.2.0` (`C:\msys64\pyrite64-sdk`)
- **Preview APIs**: Unlocked via `LIBDRAGON_PREVIEW=2` in `Makefile` (used for `mpeg1_codec`, `fmv.h`, `rdpq`, etc.)

## Project Status

| Phase | Description | Status |
|---|---|---|
| **Phase 0** | Architecture audit, PSX call map, deduplication & 64 MB budget | **Done** ([docs/PHASE0_AUDIT.md](docs/PHASE0_AUDIT.md)) |
| **Phase 1** | N64 boot skeleton, cartridge read, local disc extractor, title & navigable Extras shell | **Done** (`ct64.z64` `6.27 MiB`, booted in `ares v148`) |
| **Phase 2** | **Marco 2.1** (`SLUS`/`KOK`/`KAZ` AOT, 0 unhandled) & **Marco 2.2** (SNES Bridge + stubs) | **2.1 & 2.2 Done** ([docs/MARCO2_1_AOT_REPORT.md](docs/MARCO2_1_AOT_REPORT.md)); 2.3+ next |
| **Phase 3** | Full battle (`BTL`) and instant pause menu (`MENU`) | Pending |
| **Phase 4** | Audio: `libdragon` mixer, PSX/SNES music & SFX + reverb | Pending |
| **Phase 5** | FMVs: offline encoder + real-time N64 MPEG-1/ADPCM decoder + Theater | Pending |
| **Phase 6** | Full Extras (Bestiary, Item Encyclopedia, Dojo, Art Gallery, Music Box, Ending Log, Treasure Atlas) + SRAM unlocks | Pending |
| **Phase 7** | End-to-end playthrough to ending, New Game+, clean clone build | Pending |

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
