# Chrono Trigger PSX -> N64 Native Port: Function Inventory

Generated from `SLUS_013.63` and all 14 overlays in `build/extracted/`.
Every function in the native port must map 1:1 to a PSX address below (with `/* MODULE 0x800xxxxx */`).

## 1. Module Summary

| Module | Format | Base..End | Functions | Instructions | Role |
|---|---|---|---:|---:|---|
| `SLUS_013.63` | PSX-EXE | `0x80035E90..0x800587E8` | 765 | 34,138 | Core kernel, SNES bridge, CD/GPU/SPU/Pad wrappers, main loop |
| `KOK.BIN` | LZ16 (524 KiB) | `0x800A0604..0x80110564` | 1248 | 114,619 | Field engine, maps, actors, event VM |
| `KAZ.BIN` | LZ16 (445 KiB) | `0x8009FF18..0x800DA328` | 778 | 59,631 | World map (overworld) |
| `BTL.BIN` | LZ16 (715 KiB) | `0x800A1474..0x8014C124` | 1987 | 174,621 | ATB battle engine |
| `MENU.BIN` | LZ16 (333 KiB) | `0x800A0488..0x800DD078` | 959 | 62,146 | Pause, items, equip, techs, status, config |
| `MINIGAME.BIN` | LZ16 (371 KiB) | `0x8009FEB8..0x800D41C0` | 619 | 53,296 | Title screen, New Game/Continue, naming |
| `MOVIE.BIN` | Raw (4 KiB) | `0x8009FDE4..0x800A0DC4` | 11 | 1,014 | FMV STR player |
| `MC_READ.BIN` | Raw (57 KiB) | `0x800A1360..0x800ABA1C` | 188 | 10,516 | Memory Card load UI |
| `MC_WRITE.BIN` | Raw (61 KiB) | `0x800A19C4..0x800AC870` | 188 | 11,070 | Memory Card save UI |
| `MC_SYSTM.BIN` | Raw (45 KiB) | `0x800A1330..0x800A95D4` | 180 | 8,271 | Memory Card system check/format |
| `K_NEW3.BIN` | Raw (180 KiB) | `0x00000000..0x00000000` | 0 | 0 | UNIDENTIFIED: not LZ16, header u32 0x7FFF1065, no code discovered (role unverified) |
| `OMAKE.BIN` | Raw (252 KiB) | `0x800AE188..0x800C6864` | 471 | 24,853 | Extras (Theater, Art, Music, Dojo, Bestiary, etc.) |
| `STAFF.BIN` | Raw (263 KiB) | `0x8009FD50..0x800A0DAC` | 22 | 1,047 | End credits / Staff roll |
| `SYSDEMO.BIN` | Raw (49 KiB) | `0x800A17D0..0x800AB44C` | 176 | 9,817 | Attract / system demo |
| `WARP.BIN` | Raw (188 KiB) | `0x8009FC20..0x800A8B80` | 96 | 9,176 | Time warp / gate sequence |
| **TOTAL** | — | — | **7688** | **574,215** | Full game |

## 2. `KOK.BIN` Field Engine Entry & Reachability (`0x800BEA34`)

- **Init entry** (called from `SLUS L_8003640C` at `slus_aot.c:489`): `0x8010D894`
- **Main field entry** (called from `SLUS L_8003640C` at `slus_aot.c:507`): `0x800BEA34`
- **Reachable functions via direct JAL from `0x800BEA34`**: 412 / 1248 (rest are JALR/table callbacks such as event opcodes & actor/state handlers).

### Top-Level Call Tree (Depth 0..3 from `0x800ADD64`)

| Depth | Address | Insns | Direct KOK Calls | External SLUS/HAL Calls |
|---:|---|---:|---|---|
| 0 | `0x800BEA34` | 8 | `0x800BEADC` | — |
| 1 | `0x800BEADC` | 192 | `0x800C2C1C`, `0x800C2C48`, `0x800C2C8C`, `0x8010D8DC`, `0x8010E6F4`, `0x8010E9F4` (+23) | `setjmp`, `0x80039E48`, `0x8003991C`, `0x8003A610`, `0x8003B1FC`, +3 |
| 2 | `0x800C2C1C` | 11 | — | — |
| 2 | `0x800C2C48` | 17 | — | `0x8003A6A4` |
| 2 | `0x800C2C8C` | 17 | — | `0x8003A6A4` |
| 2 | `0x8010D8DC` | 20 | — | — |
| 2 | `0x8010E6F4` | 12 | — | — |
| 2 | `0x8010E9F4` | 12 | — | — |
| 2 | `0x8010EF58` | 12 | — | — |
| 2 | `0x800FE5A8` | 10 | — | — |
| 2 | `0x800FD160` | 73 | — | — |
| 2 | `0x800FEEC8` | 9 | — | `longjmp` |
| 2 | `0x800D37FC` | 57 | — | `0x8003B3DC` |
| 2 | `0x800FD284` | 23 | — | `0x8003A610`, `cd_load` |
| 2 | `0x8010F44C` | 19 | — | `0x8003A610`, `0x800369F0` |
| 2 | `0x800C2CD0` | 266 | — | `0x8003A610`, `0x8003A6A4`, `0x8003A724` |
| 2 | `0x800BEEC4` | 30 | `0x800C14C0`, `0x800C55B0`, `0x800C1510`, `0x800BAC60`, `0x800BB890`, `0x800D8348` (+6) | — |
| 2 | `0x800E43D4` | 21 | `0x800F7254` | — |
| 2 | `0x800A0604` | 68 | `0x800BB320`, `0x800BBC5C`, `0x800F7254`, `0x800A1770`, `0x800E464C`, `0x800CC12C` (+3) | `0x8003A6A4`, `0x8003B3DC` |
| 2 | `0x800C92BC` | 27 | — | `0x8003A6A4`, `0x8003B1FC` |
| 2 | `0x800FC03C` | 41 | — | — |
| 2 | `0x800C90F8` | 60 | `0x800C91E8`, `0x800DB488`, `0x800BEDDC`, `0x800D3EE0` | `0x8003B150` |
| 2 | `0x800C4798` | 203 | `0x800D3EE0`, `0x800CF3F4`, `0x800C4AC4`, `0x800C5274`, `0x800C2C1C`, `0x800BEF3C` (+7) | `0x8003B52C` |
| 2 | `0x800C30F8` | 1448 | `0x800C69F8`, `0x800C6B1C`, `0x800C2C1C`, `0x800DB488`, `0x800FEE70`, `0x800D3EE0` (+32) | `0x8003B52C`, `0x8003A610`, `0x8003A6A4`, `longjmp`, `0x8003B3DC`, +11 |
| 2 | `0x800DB488` | 48 | `0x800DB768`, `0x800DB790`, `0x800DC068`, `0x800DE464`, `0x800E0F48`, `0x800DE5A0` (+1) | — |
| 2 | `0x800C5108` | 91 | `0x800C5AA4`, `0x800A1FF8`, `0x800C6174` | `0x8003B52C`, `0x8003A610`, `0x8003B1FC`, `0x8003A6A4`, `0x8003AF60` |
| 2 | `0x800C6C24` | 2 | — | — |
| 2 | `0x800C77B4` | 30 | — | `0x8003B3DC`, `0x8003AF60` |
| 2 | `0x800C8B50` | 315 | `0x800D5348` | `0x8003B52C`, `0x8003AFD4`, `0x8003B150`, `0x8003AF60`, `0x8003B398`, +11 |
| 2 | `0x800BEDDC` | 36 | `0x800A1AFC`, `0x800A1D98`, `0x800CF3F4`, `0x800FEE70`, `0x800CC198`, `0x800ED9EC` (+1) | `VSync` |
| 2 | `0x800D3EE0` | 31 | `0x800BCB6C`, `0x800D3920` | `0x8003A610`, `0x8003A730`, `0x8003A6A4` |
| 3 | `0x800C14C0` | 20 | — | `0x8003A610`, `0x8003A6A4` |
| 3 | `0x800C55B0` | 2 | — | — |
| 3 | `0x800C1510` | 150 | `0x800BA868`, `0x800BA9C0` | `0x8003A610`, `0x8003B150`, `0x8003B694`, `0x8003A794`, `0x8003A914`, +1 |
| 3 | `0x800BAC60` | 111 | `0x80103554`, `0x800D3620` | `0x8003A610`, `0x8003B150`, `0x8003A6A4`, `0x8003A794`, `0x8003A8C8` |
| 3 | `0x800BB890` | 129 | — | `0x8003A610`, `0x8003A794`, `0x8003A914`, `0x8003B3FC`, `0x8003A730` |
| 3 | `0x800D8348` | 19 | `0x800D370C` | `0x8003A6A4` |
| 3 | `0x800CA794` | 565 | `0x80103554`, `0x800D4AD4`, `0x800CB24C`, `0x800CB8B4` | `0x8003A610`, `0x8003A6A4`, `0x8003A794`, `0x8003A8C8`, `0x8003B52C`, +3 |
| 3 | `0x800FEEEC` | 8 | `0x801097E4` | — |
| 3 | `0x800C1768` | 264 | `0x80103554`, `0x800F7A84`, `0x800C1DC4` | `0x8003A610`, `0x8003B150`, `0x8003A6A4`, `0x8003A794`, `0x8003A8C8`, +1 |
| 3 | `0x800C266C` | 2 | — | — |
| 3 | `0x800A0714` | 335 | `0x80103554`, `0x800A2E24`, `0x800A2EF0` | `0x8003A610`, `0x8003A6A4`, `0x8003A794`, `0x8003A8C8`, `DrawSync`, +2 |
| 3 | `0x800FEF0C` | 8 | `0x8010AB38` | — |
| 3 | `0x800F7254` | 14 | — | — |
| 3 | `0x800BB320` | 25 | — | `0x8003A6A4`, `0x8003B600` |
| 3 | `0x800BBC5C` | 19 | — | — |
| 3 | `0x800A1770` | 35 | — | — |
| 3 | `0x800E464C` | 111 | — | `0x8003A6A4`, `0x8003B600`, `0x8003A754`, `0x8003B3FC` |
| 3 | `0x800CC12C` | 27 | — | `0x8003A6A4`, `0x8003B600` |
| 3 | `0x800A0D54` | 647 | `0x800D370C`, `0x800E236C` | `0x8003A6A4`, `0x8003AF94`, `0x8003B600`, `0x8003A794`, `0x8003A914`, +4 |
| 3 | `0x800A17FC` | 54 | — | `0x8003A724`, `0x8003A610`, `0x8003AF94` |
| 3 | `0x800FF7BC` | 126 | `0x800FFA80`, `0x800FFAA0`, `0x800FFCD4`, `0x800FFCB4`, `0x800FFDA0`, `0x800FFC50` (+7) | `0x8003AF60`, `0x8003B3DC` |
| 3 | `0x800C91E8` | 53 | `0x800C93FC`, `0x800C28D4`, `0x800BB320`, `0x800BBC5C`, `0x800F7254`, `0x800E464C` (+13) | — |
| 3 | `0x800CF3F4` | 95 | `0x800D014C`, `0x800D13A0`, `0x800D2874`, `0x800CF570`, `0x800D04F4`, `0x800D1E18` | `0x8003B52C`, `0x8003AF60`, `0x8003B398`, `0x8003B354` |
| 3 | `0x800C4AC4` | 81 | `0x800CF3F4`, `0x800D3EE0`, `0x800C2C1C`, `0x800BEF3C`, `0x800C4C08` | `0x8003A778`, `0x8003AB10` |
| 3 | `0x800C5274` | 148 | — | `0x8003B150`, `0x8003B52C`, `0x8003A6A4` |
| 3 | `0x800BEF3C` | 165 | `0x800C1468` | `0x8003A610`, `0x8003B3DC`, `0x8003A6A4`, `0x8003B1FC` |
| 3 | `0x800FEF2C` | 16 | `0x800FCF58`, `0x8010EE58`, `0x800FCFAC` | `0x8003998C`, `0x8003991C` |
| 3 | `0x800BF1D0` | 210 | `0x800FC03C`, `0x800C1410`, `0x800CF3F4`, `0x800CF170`, `0x800C1510`, `0x800BAC60` (+9) | `0x8003A6A4`, `0x8003A610`, `0x8003B3DC`, `0x8003B150` |
| 3 | `0x800C4D18` | 252 | `0x8010F74C`, `0x8010E68C`, `0x8010E74C`, `0x8010E6F4`, `0x8010D894`, `0x800A18D4` (+4) | `0x8003B150`, `0x8003B3DC`, `0x8003A610`, `0x8003A6A4`, `0x8003B1FC` |
| 3 | `0x800C903C` | 47 | `0x800C91E8`, `0x800DB488`, `0x800BEE6C`, `0x800D3EE0` | `0x8003B150` |
| 3 | `0x800C69F8` | 73 | — | `0x8003B150`, `0x8003B354` |
| 3 | `0x800C6B1C` | 66 | — | `0x8003B150`, `0x8003B354` |
| 3 | `0x800FEE70` | 8 | `0x8010AFD0` | — |
| 3 | `0x800C4C08` | 68 | `0x800FEF2C`, `0x800C2C1C`, `0x800C2C48`, `0x800C2C8C`, `0x800BF1D0`, `0x800C4D18` (+2) | `0x8003B3DC`, `0x8003B52C`, `0x8003B354`, `0x8003B398` |
| 3 | `0x8010F74C` | 119 | `0x8010DB48`, `0x8010DF14` | — |
| 3 | `0x800C9328` | 53 | — | `0x8003A610`, `0x8003B1A0`, `0x8003B1FC`, `0x8003A6A4` |
| 3 | `0x800C5670` | 2 | — | — |
| 3 | `0x800CA514` | 50 | — | `0x8003AF94`, `0x8003A778`, `0x8003AB54`, `0x8003A794`, `0x8003A8C8`, +1 |
| 3 | `0x800C56FC` | 2 | — | — |
| 3 | `0x800C54C4` | 59 | — | `0x8003A6A4`, `0x8003B1FC`, `0x8003A794`, `0x8003A8C8`, `0x8003A778`, +2 |
| 3 | `0x800DB548` | 136 | `0x800DE5A0`, `0x800DF25C` | `0x8003B150` |
| 3 | `0x800CE700` | 422 | `0x800CED98` | `0x8003B52C`, `0x8003A6A4`, `0x8003A778`, `0x8003AB10`, `0x8003A610`, +4 |
| 3 | `0x800D5408` | 45 | `0x800D54BC` | `0x8003A6A4`, `0x8003B600` |
| 3 | `0x800D4E90` | 20 | `0x800D4EE0` | `0x8003A724` |
| 3 | `0x800BEE6C` | 10 | `0x800CF3F4`, `0x800FEE70` | — |
| 3 | `0x800D61F4` | 51 | `0x800D6420`, `0x800D62C0`, `0x800D6354` | `0x8003A6A4`, `0x8003B600`, `0x8003B52C` |
| 3 | `0x800D4F00` | 24 | `0x800D4EE0` | `0x8003A724` |
| 3 | `0x800D7504` | 69 | `0x800D7618`, `0x800D78CC` | `0x8003A6A4`, `0x8003B600`, `0x8003B52C` |
| 3 | `0x800D4F60` | 20 | `0x800D4EE0` | `0x8003A724` |
| 3 | `0x800DB398` | 60 | `0x800D9B48`, `0x800D9C90`, `0x800D9BEC`, `0x800D9D34`, `0x800D8394` | `0x8003B52C` |
| 3 | `0x800BF518` | 55 | `0x800F8268`, `0x800C079C`, `0x800BFC20`, `0x800C1468`, `0x800BFB14` | `0x8003A610`, `0x8003A794`, `0x8003A778` |
| 3 | `0x800C9EE4` | 396 | — | `0x8003B52C`, `0x8003A794`, `0x8003A888`, `0x8003AFD4`, `0x8003A8C8`, +4 |
| 3 | `0x800FEF6C` | 18 | `0x800FCF58`, `0x8010E21C`, `0x800FD064` | `0x80039C28` |
| 3 | `0x800BF5F4` | 328 | `0x800FC03C`, `0x800E4808`, `0x800C1410`, `0x800CA794`, `0x800C1768`, `0x800C266C` (+13) | `0x8003B52C`, `0x800410B4`, `StoreImage`, `LoadImage`, `OpenEvent`, +6 |
| 3 | `0x800C93FC` | 35 | `0x800C9488` | `0x8003A610`, `0x8003B1FC` |
| 3 | `0x800BEE94` | 12 | `0x800DB488`, `0x800BEE6C`, `0x800D3EE0` | — |
| 3 | `0x800DB768` | 10 | — | — |
| 3 | `0x800DB790` | 2 | — | — |
| 3 | `0x800DC068` | 2 | — | — |
| 3 | `0x800DE464` | 79 | `0x800A24E4`, `0x800A2488`, `0x800A2440`, `0x800A23E0` | `0x8003B3DC` |
| 3 | `0x800E0F48` | 107 | `0x800E1308`, `0x800E13FC`, `0x800E10F4`, `0x800E11E8` | `0x8003AFD4` |
| 3 | `0x800DE5A0` | 2 | — | — |
| 3 | `0x800DF25C` | 61 | `0x800DF350`, `0x800DF4D0`, `0x800DF7AC`, `0x800DF62C`, `0x800DF908`, `0x800DFA9C` (+10) | — |
| 3 | `0x800C5AA4` | 51 | — | `0x8003A6A4`, `0x8003A610`, `0x8003AF60` |
| 3 | `0x800A1FF8` | 2 | — | — |
| 3 | `0x800C6174` | 2 | — | — |
| 3 | `0x800D5348` | 48 | — | `0x8003B3FC` |
| 3 | `0x800A1AFC` | 16 | — | `0x8003AF60` |
| 3 | `0x800A1D98` | 71 | `0x800A1EB4` | `VSync`, `0x8003B150` |
| 3 | `0x800CC198` | 172 | `0x800CCC28`, `0x800CC448`, `0x800ED3E4`, `0x800CC9EC`, `0x800CD248`, `0x800CCB2C` (+2) | `0x8003AF60`, `0x8003B150` |
| 3 | `0x800ED9EC` | 2 | — | — |
| 3 | `0x800E4854` | 228 | `0x800E4BE4` | `0x8003A6A4`, `0x8003B600`, `0x8003A610`, `0x8003A754`, `0x8003B1A0`, +1 |
| 3 | `0x800BCB6C` | 2 | — | — |
| 3 | `0x800D3920` | 368 | `0x800BAFF4`, `0x800BB13C`, `0x800BAEC0`, `0x800BB2B8`, `0x800D82A0`, `0x800D8250` (+10) | `0x8003B52C`, `0x8003B354`, `0x8003B150`, `0x8003A610`, `0x8003A6A4`, +3 |

## 3. External `SLUS` / PsyQ Functions Called by `KOK.BIN`

| Address | Call Sites | Category / Name | Native N64 HAL / Port Target |
|---|---:|---|---|
| `0x8003A6A4` | 1873 | SLUS Game Core / SNES Bridge | — |
| `0x8003A610` | 1806 | SLUS Game Core / SNES Bridge | — |
| `0x8003A794` | 962 | SLUS Game Core / SNES Bridge | — |
| `0x8003A730` | 961 | SLUS Game Core / SNES Bridge | — |
| `0x8003B150` | 580 | SLUS Game Core / SNES Bridge | — |
| `0x8003A778` | 480 | SLUS Game Core / SNES Bridge | — |
| `0x8003AFD4` | 338 | SLUS Game Core / SNES Bridge | — |
| `0x8003A888` | 331 | SLUS Game Core / SNES Bridge | — |
| `0x8003AF94` | 318 | SLUS Game Core / SNES Bridge | — |
| `0x8003A8C8` | 304 | SLUS Game Core / SNES Bridge | — |
| `0x8003B3DC` | 293 | SLUS Game Core / SNES Bridge | — |
| `0x8003A914` | 226 | SLUS Game Core / SNES Bridge | — |
| `0x8003AF60` | 177 | SLUS Game Core / SNES Bridge | — |
| `0x8003B52C` | 169 | SLUS Game Core / SNES Bridge | — |
| `0x8003AB10` | 155 | SLUS Game Core / SNES Bridge | — |
| `0x8003A724` | 106 | SLUS Game Core / SNES Bridge | — |
| `0x8003A754` | 106 | SLUS Game Core / SNES Bridge | — |
| `0x8003B398` | 87 | SLUS Game Core / SNES Bridge | — |
| `0x8003B1FC` | 83 | SLUS Game Core / SNES Bridge | — |
| `0x8003B600` | 80 | SLUS Game Core / SNES Bridge | — |
| `0x8003ABA4` | 79 | SLUS Game Core / SNES Bridge | — |
| `0x8003B694` | 78 | SLUS Game Core / SNES Bridge | — |
| `0x8003B3FC` | 77 | SLUS Game Core / SNES Bridge | — |
| `0x8003AB54` | 68 | SLUS Game Core / SNES Bridge | — |
| `0x8003B1A0` | 58 | SLUS Game Core / SNES Bridge | — |
| `0x8003B008` | 56 | SLUS Game Core / SNES Bridge | — |
| `0x8003B354` | 46 | SLUS Game Core / SNES Bridge | — |
| `0x80038CCC` | 45 | SLUS Game Core / SNES Bridge | — |
| `0x8003A628` | 40 | SLUS Game Core / SNES Bridge | — |
| `0x8003E7E4` | 25 | SLUS Game Core / SNES Bridge | — |
| `0x800530C8` | 21 | GPU: `LoadImage` | — |
| `0x8003A660` | 20 | SLUS Game Core / SNES Bridge | — |
| `0x80053374` | 19 | GPU: `MoveImage` | — |
| `0x8003ACEC` | 19 | SLUS Game Core / SNES Bridge | — |
| `0x8003B5BC` | 19 | SLUS Game Core / SNES Bridge | — |
| `0x80053F14` | 19 | GPU: `AddPrim` | — |
| `0x80055EAC` | 16 | GPU (`libgpu`/`libgte`) | — |
| `0x800561DC` | 15 | GPU (`libgpu`/`libgte`) | — |
| `0x8003B048` | 13 | SLUS Game Core / SNES Bridge | — |
| `0x8005160C` | 10 | GPU/VSync: `VSync` | — |
| `0x8003ADC4` | 10 | SLUS Game Core / SNES Bridge | — |
| `0x8003A6B4` | 10 | SLUS Game Core / SNES Bridge | — |
| `0x8003B0C8` | 10 | SLUS Game Core / SNES Bridge | — |
| `0x8005324C` | 8 | GPU: `StoreImage` | — |
| `0x80037960` | 7 | SLUS Game Core / SNES Bridge | — |
| `0x8004AAFC` | 6 | Kernel/C: `longjmp` | — |
| `0x800533D4` | 5 | GPU: `DrawSync` | — |
| `0x8003A6E8` | 5 | SLUS Game Core / SNES Bridge | — |
| `0x8003B650` | 5 | SLUS Game Core / SNES Bridge | — |
| `0x800369F0` | 5 | SLUS Game Core / SNES Bridge | — |
| `0x80038578` | 5 | SNES Bridge: `conv4bpp` | — |
| `0x80053434` | 4 | GPU: `ClearOTag` | — |
| `0x8004AB5C` | 4 | Kernel/C: `memset` | — |
| `0x800534EC` | 4 | GPU: `ClearOTagR` | — |
| `0x80055FDC` | 4 | GPU: `SetPolyFT4` | — |
| `0x8003AC5C` | 3 | SLUS Game Core / SNES Bridge | — |
| `0x80039E48` | 3 | SLUS Game Core / SNES Bridge | — |
| `0x8003BB6C` | 3 | CD-ROM: `cd_wait_idle` | — |
| `0x800558D0` | 3 | GPU (`libgpu`/`libgte`) | — |
| `0x800387B4` | 3 | SLUS Game Core / SNES Bridge | — |
| `0x80038330` | 3 | SLUS Game Core / SNES Bridge | — |
| `0x8004AB3C` | 3 | Kernel/C: `memcpy` | — |
| `0x80052984` | 3 | GPU: `ClearImage` | — |
| `0x80036AD4` | 2 | SLUS Game Core / SNES Bridge | — |
| `0x800410B4` | 2 | SLUS Game Core / SNES Bridge | — |
| `0x8005653C` | 2 | Kernel/Events: `OpenEvent` | — |
| `0x8003616C` | 2 | SLUS Game Core / SNES Bridge | — |
| `0x8003991C` | 2 | SLUS Game Core / SNES Bridge | — |
| `0x80038994` | 2 | SLUS Game Core / SNES Bridge | — |
| `0x800515B8` | 2 | GPU: `ResetGraph` | — |
| `0x8003B3B0` | 2 | SLUS Game Core / SNES Bridge | — |
| `0x80055DAC` | 2 | GPU: `SetDefDrawEnv` | — |
| `0x80053E54` | 2 | GPU (`libgpu`/`libgte`) | — |
| `0x800560BC` | 2 | GPU (`libgpu`/`libgte`) | — |
| `0x8005607C` | 2 | GPU (`libgpu`/`libgte`) | — |
| `0x8005600C` | 2 | GPU (`libgpu`/`libgte`) | — |
| `0x8003B7E0` | 2 | CD-ROM: `cd_load` | — |
| `0x8003B36C` | 2 | SLUS Game Core / SNES Bridge | — |
| `0x8004AAEC` | 1 | Kernel/C: `setjmp` | — |
| `0x800557E4` | 1 | GPU (`libgpu`/`libgte`) | — |
| `0x8003FE08` | 1 | FrameSvc: `frame_service` | — |
| `0x80039000` | 1 | SLUS Game Core / SNES Bridge | — |
| `0x80038B78` | 1 | SLUS Game Core / SNES Bridge | — |
| `0x8003B6CC` | 1 | SLUS Game Core / SNES Bridge | — |
| `0x80037D44` | 1 | SLUS Game Core / SNES Bridge | — |
| `0x800389E4` | 1 | SLUS Game Core / SNES Bridge | — |
| `0x80038AD4` | 1 | SLUS Game Core / SNES Bridge | — |
| `0x80055EEC` | 1 | GPU (`libgpu`/`libgte`) | — |
| `0x8003998C` | 1 | SLUS Game Core / SNES Bridge | — |
| `0x80039C28` | 1 | SLUS Game Core / SNES Bridge | — |
| `0x8003AE9C` | 1 | SLUS Game Core / SNES Bridge | — |
| `0x8003B080` | 1 | SLUS Game Core / SNES Bridge | — |
| `0x8003AD20` | 1 | SLUS Game Core / SNES Bridge | — |
| `0x80052668` | 1 | GPU: `SetGraphDebug` | — |
