# Phase 0 Audit — Chrono Trigger PSX (`SLUS-01363`) to N64

## 1. Verified Source Identity & Toolchain

- **Target Disc**: `Final Fantasy Chronicles - Chrono Trigger (USA) (Rev 1).bin`
  - Track 01 Size: `547,484,448` bytes
  - MD5: `ea9a248a933657f72641eccb5b372413`
  - SHA1: `d169c65f4d2ed543ac9bcb961e429c04a2674f28`
  - ISO9660 Files: `86` files (`476,299,664` bytes / `454.23 MiB` logical)
- **N64 Toolchain**:
  - `libdragon` (`preview` branch, commit `39d0d6096130836a65710da6730290701d060272`, `2026-09-15`)
  - `mips64-elf-gcc 16.2.0` (`C:\msys64\pyrite64-sdk`)
  - `LIBDRAGON_PREVIEW=2` required in `Makefile` for `mpeg1_codec` (`mpeg1.h`), `fmv.h`, and preview `rdpq` APIs.

---

## 2. Executable & Overlay Memory Map (`SLUS_013.63`)

The PSX version is TOSE's port of the SNES game: game logic runs on the R3000A while keeping SNES-shaped WRAM state in main RAM.

| Range (PSX) | Size | Contents |
|---|---|---|
| `0x8001E000..0x8002DFFF` | 64 KB | SNES WRAM bank `7E` mirror (`WRAM2`: inventory, chars, party, tech bits, config) |
| `0x8002E000..0x80033FFF` | 24+ KB | SNES `WRAM0` (pad buffers `0x8002E0F0`, map ID `0x8002E100`, LZ params `0x8002E300`, play time `0x8002E400`) |
| `0x80034500..0x80062D00` | 186 KB | `SLUS_013.63` executable `.text` + `.rdata` + `.data` (`PC0 = 0x80035E98`, `GP = 0x8006258C`) |
| `0x80062D00..0x8009FC30` | 243.8 KB | BSS (includes unused PsyQ debug font buffers `0x80099F30..0x8009E338`) |
| `0x8009FC30+` | ~536 KB max | Overlay code & data area (LZ16 blobs unpacked at runtime) |
| `0x801EC000..0x801FA97E` | ~58.4 KB | PSX Sound Engine data |
| `0x1F800000..0x1F8003FF` | 1 KB | PSX Scratchpad (used by world map `KAZ.BIN` stack) |

### Overlays (`/GAME1/*.BIN` and `/GAME2/*.BIN`)

| File | Raw Size | Blob 0 Unpacked | Role |
|---|---|---|---|
| `/GAME1/KOK.BIN` | 346,112 B | 536,872 B | Field (towns & dungeons) |
| `/GAME1/KAZ.BIN` | 714,752 B | 456,624 B | World map |
| `/GAME1/BTL.BIN` | 575,488 B | 732,600 B | Battle engine |
| `/GAME1/MENU.BIN` | 649,216 B | 341,852 B | Pause menu (status, equip, items, techs, config, save) |
| `/GAME2/WARP.BIN` | 193,288 B | — | Time Gate warp effect |
| `/GAME2/MINIGAME.BIN` | 534,528 B | 380,224 B | Minigames |
| `/GAME2/MC_READ.BIN` | 59,136 B | — | Memory Card Read + Title Menu |
| `/GAME2/MC_WRITE.BIN` | 63,024 B | — | Memory Card Write |
| `/GAME2/MC_SYSTM.BIN` | 46,336 B | — | Memory Card System |
| `/GAME2/MOVIE.BIN` | 4,936 B | — | FMV player stub |
| `/GAME2/OMAKE.BIN` | 258,960 B | — | Extras menu (Theater, Art Gallery, Music Box, Dojo, Bestiary, etc.) |
| `/GAME2/SYSDEMO.BIN` | 50,852 B | — | System demo |
| `/GAME2/STAFF.BIN` | 269,840 B | — | Staff roll / credits |
| `/GAME2/BITMAP.BIN` | 8,192 B | — | Bitmap helper |

---

## 3. PSX System Call & Hardware Replacement Map

Scanning `SLUS_013.63` reveals that all hardware access is centralized in PsyQ SDK wrappers (`0x80048000..0x80058000`) and the game's CD/GPU/SPU layers (`0x8003B788..0x80048000`):

| Subsystem | PSX Addresses / BIOS Stubs | N64 Replacement |
|---|---|---|
| **CD-ROM** | `load()` `0x8003B7E8`, `cdq_pause` `0x8003D180`, `cdq_read` `0x8003D3DC`, dispatcher `0x8003DAA0`, `cd_wait_idle` `0x8003BB74`, `CdPosToInt` `0x8004E664`, `CdIntToPos` `0x80050C54`, `0x1F801800` (12 refs) | Direct cartridge ROM DMA (`dma_read`) / resident RAM cache (Expansion Pak). Zero wait states. |
| **GPU** | `0x1F801810` (`GP0`), `0x1F801814` (`GP1`), `VSync` `0x80051614`, `frame_service` `0x8003FE10`, `conv4bpp` `0x80038580`, `DMA` `0x1F801080` | Native `rdpq` display-list renderer on RDP (4bpp/8bpp CI textures, CLUT/TLUT, sprite layers, blend/transparency). |
| **SPU** | `0x1F801C00`, `SpuSetReverbAttr` `0x80048954`, `SpuClearReverbWorkArea` `0x80048EA4`, `SpuSetReverbDepth` `0x8004A8D4`, `SPU_REV_MODE` `0x80059798`, `SPU_REV_PARAM` `0x80059DB8` | `libdragon` `mixer.h` + `wav64` / custom sequencer + software echo/reverb filter matching PSX/SNES echo modes. |
| **MDEC** | `0x1F801820` (`MDEC_DATA`), `/GAME2/MOVIE.BIN` | Offline STR->MPEG-1 (`.m1v`) + VADPCM (`.wav64`) transcode; runtime `mpeg1_codec` (RSP) + `fmv.h` + RDP upscale. |
| **Pad** | `0x1F801040`, BIOS `B0(0x12..0x15)` (`InitPAD`/`StartPAD`/`StopPAD`), `ChangeClearPAD` `0x800565B4`, SNES pad latch `0x8002E0F0` / `0x80032218` | `joypad_poll()` mapped to PSX button bitmask (`WRAM0` pad buffers). |
| **Memory Card** | BIOS `A0(0x70)` (`_bu_init`), `B0(0x4A..0x50)` (`InitCARD`, `StartCARD`, `StopCARD`, `card_read`, `card_write`, `card_info`), `MC_READ`/`MC_WRITE`/`MC_SYSTM` | N64 **SRAM** (`sram.h`) storing save slots + `CFG_MUSIC` + Extras unlock flags. |
| **Kernel / C** | 66 BIOS `A0`/`B0`/`C0` stubs (`0x8004AADC..0x80057A20`): `setjmp`/`longjmp`, `memcpy`/`memset`, `malloc` (`0x80056D64`), `OpenEvent`/`EnableEvent`/`TestEvent` | Standard `newlib` + `libdragon` interrupt/timer primitives. |

---

## 4. Deduplication & 64 MB Cartridge Budget

### Evicted Duplicate / Dummy Files (Excluded from Cartridge)
Per `ct-fast-load` and disc verification, these 8 files are unused/duplicate table entries or padding (`~2.76 MiB` raw saved):
- `/GAME1/YANBIN6.BIN`, `/GAME1/K_NEW3.BIN`, `/GAME1/KAZ_ROM.BIN`, `/GAME1/LX01.SAV`, `/GAME1/JWKBIN.BIN`, `/BIN/SUGIDAT.BIN`, `/DUMMY.DAT`, `/DUMMY2.DAT`
- Duplicate TIMs (`/IMAI/DEMO0.TIM`, `OMK_MES.TIM`, `READ0.TIM`, `SYST0.TIM` are byte-identical) deduplicated to 1 copy.

### Record-Based Archive Deduplication (Measured)

| File | Raw Size | Unique / Total Records | Dedup + Trim Size | `zlib-9` Size |
|---|---|---|---|---|
| `/ROM.BIN` | 4,194,304 B (4.00 MiB) | 64 / 64 | 4,144,322 B (3.95 MiB) | **2.96 MiB** |
| `/DATA/SUBMAP.DAT` | 22,347,776 B (21.31 MiB) | 207 / 496 | 8,907,624 B (8.49 MiB) | **4.86 MiB** |
| `/DATA/MONSTER.DAT` | 23,363,584 B (22.28 MiB) | 411 / 496 (1 zero) | 18,304,210 B (17.46 MiB) | **7.26 MiB** |
| `/SND/CROBGM.BIN` | 2,211,840 B (2.11 MiB) | 97 / 108 | 617,192 B (0.59 MiB) | **0.09 MiB** |
| `/GAME1/PLYRCHR.BIN` | 344,064 B (0.33 MiB) | 7 / 7 | 344,052 B (0.33 MiB) | **0.22 MiB** |

### FMV (`/MOVIE/*.STR`) & XA Audio (`/CROSTR/*.STR`) Inventory (Measured)
- **12 FMVs** (`/MOVIE/OP.STR`, `M1..M7.STR`, `ESP1.STR`, `ESP2.STR`, `ENOSP1.STR`, `ENOSP2.STR`), all `320x240`:
  - Total raw disc size: `240.04 MiB`, **13.66 minutes** (`~819.3 s` @ 2x CD / 15 fps).
  - *Note*: `ESP1` vs `ENOSP1` differ in 630/1000 video sectors and 116/1000 XA sectors (credits/no-credits variants), so both are kept in the FMV budget.
  - At **~240 kbps total** (variable-bitrate MPEG-1 video ~210 kbps + 22 kHz mono/stereo VADPCM ~30-44 kbps), 819.3 s = **~24.00 MiB** (matching *Resident Evil 2* N64's ~15 min in 24 MB benchmark).
- **9 XA Audio Streams** (`/CROSTR/CTXBSE00..02.STR`, `CTXMSE00..05.STR`):
  - `65.56 MiB` raw, `0` video frames, `17,327` XA audio sectors (~4 min total).
  - Re-encoded to 22 kHz VADPCM (`.wav64`): **~7.00 MiB**.

### Closed 64 MB Cartridge Budget

| Component | Budgeted Size (MiB) | Notes |
|---|---|---|
| N64 Engine + `libdragon` + `SLUS` ported code & overlays | 2.82 | Compressed overlays + native N64 code |
| `ROM.BIN` (SNES core data & sound bank) | 2.96 | `zlib-9` (or uncompressed 3.95 MiB if fast-read needed) |
| `SUBMAP.DAT` + `MONSTER.DAT` (deduped) | 12.12 | 207 + 411 unique records, `zlib-9` |
| Sound (`CHRONO.VB`, `CROBGM`, `OMKBGM`, `CROSSE`, `CTSE`) | 0.56 | `zlib-9` / N64 mixer assets |
| `IMAI/MAP_TIM.BIN` (Treasure Atlas / maps) | 11.51 | 79.70 MiB raw -> `zlib-9` (further reducible via tile dedup) |
| `IMAI/Other` (`PICCHARA`, `TECPICG`, `ENDPICS`, TIMs) | 2.15 | `zlib-9` |
| Boot & Misc (`VRAMBIN`, `INIT`, `ROGO`, `LASS`) | 0.15 | `zlib-9` |
| `/CROSTR/*.STR` (9 XA audio streams -> VADPCM) | 7.00 | 22 kHz VADPCM |
| `/MOVIE/*.STR` (12 anime FMVs, 13.66 min) | 24.00 | Variable-bitrate MPEG-1 (RSP) + 22 kHz VADPCM |
| **Total Cartridge Usage** | **63.27 MiB** | **0.73 MiB margin** under 64.00 MiB cap |

> *Headroom note*: Converting `MAP_TIM.BIN` from raw PSX TIMs to deduplicated 4bpp/8bpp CI N64 textures will free an additional **3–5 MiB** if needed for FMV quality or uncompressed `ROM.BIN` streaming.

---

## 5. 8 MB Expansion Pak RAM Budget

| Region | Size | Purpose |
|---|---|---|
| `libdragon` kernel, stack, framebuffers (2x 320x240x16bpp) | ~0.65 MiB | OS, VI buffers, `rdpq` display list |
| Ported Game Code + BSS + SNES WRAM (`7E`/`WRAM0`) | ~0.55 MiB | Always resident |
| Resident Overlays (`KOK` + `KAZ` + `BTL` + `MENU` unpacked) | ~2.10 MiB | Kept resident in 8 MB RAM -> **0 ms** transitions |
| Current Map (`SUBMAP` + `MONSTER` + `PLYRCHR` + `ROM.BIN` bank) | ~1.20 MiB | Decompressed on demand from cart DMA |
| Audio Engine + Mixer + Sample Bank (`CHRONO.VB` / VADPCM) | ~0.80 MiB | Resident SFX + streaming BGM buffer |
| FMV Playback / Extras Scratch | ~1.50 MiB | MPEG-1 frame buffers / `MAP_TIM` / `PICCHARA` |
| **Free Headroom** | **~1.20 MiB** | Safe margin within 8.00 MiB |

---

## 6. Feasibility Verdict

**FEASIBLE — No blockers found.**
- All 86 ISO9660 files, overlays, and PSX system calls are mapped.
- Deduplicating `SUBMAP.DAT` (496 -> 207) and `MONSTER.DAT` (496 -> 411) plus compressing `MAP_TIM.BIN` (79.70 -> 11.51 MiB) and re-encoding `/CROSTR` + `/MOVIE` fits **all game modes, Extras, and all 12 anime FMVs** within **63.27 MiB (< 64 MiB)** and **~6.8 MiB (< 8 MB Expansion Pak)**.
- Ready to proceed to **Phase 1 — Esqueleto** upon user approval.
