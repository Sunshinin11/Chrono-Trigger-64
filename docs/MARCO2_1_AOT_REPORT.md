# Marco 2.1 — Relatório de Cobertura AOT (`SLUS`, `KOK.BIN`, `KAZ.BIN`)

Gerado automaticamente por `tools/mips2c.py` a partir dos blobs locais do usuário.

## 1. Resumo de Tradução

| Módulo | Faixa de Código | Funções Geradas | Instruções | `JALR` Indiretos | Opcodes Não Tratados |
|---|---|---:|---:|---:|---:|
| `SLUS` | `0x80035E90..0x80047F30` | 264 | 16,843 | 9 | 0 |
| `KOK` | `0x800A0634..0x80110594` | 1728 | 113,765 | 8 | 0 |
| `KAZ` | `0x8009FF48..0x800DA358` | 1040 | 59,372 | 1 | 0 |

## 2. Chamadas Indiretas (`JALR`) e Padrões Especiais
- Todas as chamadas indiretas (`8` em `KOK.BIN`, `1` em `KAZ.BIN`, `9` em `SLUS` Game Core) são `jalr $ra, $v0` (`0x0040F809`), resolvidas via tabela hash `psx_dispatch_call(cpu, cpu->r[rs])`.
- **Código automodificável (SMC)**: 0 ocorrências.
- **Uso de GTE (`COP2`) na região de código**: 0 instruções executáveis.
- **Loads/stores desalinhados (`LWL`/`LWR`/`SWL`/`SWR`)**: traduzidos via `psx_lwl`/`psx_lwr`/`psx_swl`/`psx_swr` em little-endian.
- **Delay slots**: avaliados com semântica MIPS exata (condição antes do delay slot, jump depois); branch-in-delay-slot = 0 em `KAZ` e 0 na região de código válido de `KOK`.

## 3. Stubs Externos Chamados por `KOK.BIN` (94 alvos)

| Endereço | Chamadas | Categoria / Nome | Estado no Marco 2.1/2.2 |
|---|---:|---|---|
| `0x8003616C` | 2 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x800369F0` | 5 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x80036AD4` | 2 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x80037960` | 7 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x80037D44` | 1 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x80038330` | 3 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x80038578` | 5 | SNES Bridge: `conv4bpp` | Traduzido via `slus_aot.c` |
| `0x800387B4` | 3 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x80038994` | 2 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x800389E4` | 1 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x80038AD4` | 1 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x80038B78` | 1 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x80038CCC` | 45 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x80039000` | 1 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003991C` | 2 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x8003998C` | 1 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x80039C28` | 1 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x80039E48` | 3 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x8003A610` | 1806 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x8003A628` | 40 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003A660` | 20 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003A6A4` | 1873 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x8003A6B4` | 10 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003A6E8` | 5 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003A724` | 106 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x8003A730` | 961 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003A754` | 106 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x8003A778` | 480 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x8003A794` | 962 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003A888` | 331 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003A8C8` | 304 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003A914` | 226 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003AB10` | 155 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x8003AB54` | 68 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x8003ABA4` | 79 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003AC5C` | 3 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003ACEC` | 19 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003AD20` | 1 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003ADC4` | 10 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003AE9C` | 1 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003AF60` | 177 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003AF94` | 318 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003AFD4` | 338 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x8003B008` | 56 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x8003B048` | 13 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x8003B080` | 1 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x8003B0C8` | 10 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x8003B150` | 580 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x8003B1A0` | 58 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x8003B1FC` | 83 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003B354` | 46 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003B36C` | 2 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003B398` | 87 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003B3B0` | 2 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003B3DC` | 293 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003B3FC` | 77 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003B52C` | 169 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003B5BC` | 19 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003B600` | 80 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x8003B650` | 5 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003B694` | 78 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003B6CC` | 1 | Game Core / SNES Bridge | **Não implementado** (loga `[STUB]`) |
| `0x8003B7E0` | 2 | CD-ROM: `cd_load` | Implementado nativo (`psx_aot_rt.c`) |
| `0x8003BB6C` | 3 | CD-ROM: `cd_wait_idle` | Implementado nativo (`psx_aot_rt.c`) |
| `0x8003E7E4` | 25 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x8003FE08` | 1 | FrameSvc: `frame_service` | Implementado nativo (`psx_aot_rt.c`) |
| `0x800410B4` | 2 | Game Core / SNES Bridge | Traduzido via `slus_aot.c` |
| `0x8004AAEC` | 1 | Kernel/C: `setjmp` | Implementado nativo (`psx_aot_rt.c`) |
| `0x8004AAFC` | 6 | Kernel/C: `longjmp` | Implementado nativo (`psx_aot_rt.c`) |
| `0x8004AB3C` | 3 | Kernel/C: `memcpy` | Implementado nativo (`psx_aot_rt.c`) |
| `0x8004AB5C` | 4 | Kernel/C: `memset` | Implementado nativo (`psx_aot_rt.c`) |
| `0x800515B8` | 2 | GPU: `ResetGraph` | Implementado nativo (`psx_aot_rt.c`) |
| `0x8005160C` | 10 | GPU/VSync: `VSync` | Implementado nativo (`psx_aot_rt.c`) |
| `0x80052668` | 1 | GPU: `SetGraphDebug` | Implementado nativo (`psx_aot_rt.c`) |
| `0x80052984` | 3 | GPU: `ClearImage` | Implementado nativo (`psx_aot_rt.c`) |
| `0x800530C8` | 21 | GPU: `LoadImage` | Implementado nativo (`psx_aot_rt.c`) |
| `0x8005324C` | 8 | GPU: `StoreImage` | Implementado nativo (`psx_aot_rt.c`) |
| `0x80053374` | 19 | GPU: `MoveImage` | Implementado nativo (`psx_aot_rt.c`) |
| `0x800533D4` | 5 | GPU: `DrawSync` | Implementado nativo (`psx_aot_rt.c`) |
| `0x80053434` | 4 | GPU: `ClearOTag` | Implementado nativo (`psx_aot_rt.c`) |
| `0x800534EC` | 4 | GPU: `ClearOTagR` | Implementado nativo (`psx_aot_rt.c`) |
| `0x80053E54` | 2 | GPU (`libgpu`/`libgte`) | **Não implementado** (loga `[STUB]`) |
| `0x80053F14` | 19 | GPU: `AddPrim` | **Não implementado** (loga `[STUB]`) |
| `0x800557E4` | 1 | GPU (`libgpu`/`libgte`) | **Não implementado** (loga `[STUB]`) |
| `0x800558D0` | 3 | GPU (`libgpu`/`libgte`) | **Não implementado** (loga `[STUB]`) |
| `0x80055DAC` | 2 | GPU: `SetDefDrawEnv` | **Não implementado** (loga `[STUB]`) |
| `0x80055EAC` | 16 | GPU (`libgpu`/`libgte`) | **Não implementado** (loga `[STUB]`) |
| `0x80055EEC` | 1 | GPU (`libgpu`/`libgte`) | **Não implementado** (loga `[STUB]`) |
| `0x80055FDC` | 4 | GPU: `SetPolyFT4` | **Não implementado** (loga `[STUB]`) |
| `0x8005600C` | 2 | GPU (`libgpu`/`libgte`) | **Não implementado** (loga `[STUB]`) |
| `0x8005607C` | 2 | GPU (`libgpu`/`libgte`) | **Não implementado** (loga `[STUB]`) |
| `0x800560BC` | 2 | GPU (`libgpu`/`libgte`) | **Não implementado** (loga `[STUB]`) |
| `0x800561DC` | 15 | GPU (`libgpu`/`libgte`) | **Não implementado** (loga `[STUB]`) |
| `0x8005653C` | 2 | Kernel/Events: `OpenEvent` | Implementado nativo (`psx_aot_rt.c`) |
