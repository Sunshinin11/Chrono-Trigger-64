# Marco 2.4 — Perfil de Frame e Otimizações (Campo Jogável)

## 1. Cenário e Metodologia
- **Cena:** Quarto do Crono (`map_id = 0x0002`, spawn `(0x18, 0x08)`, `storyline = 0x0C`).
- **Amostragem:** Loop de campo andando nas quatro direções (`Down`, `Left`, `Up`, `Right`), descartando os 60 frames iniciais de fade-in/aquecimento.
- **Emulador:** `ares` v147 (`--settings-file build/ares_settings.bml`), medição via `timer_ticks()`/`TICKS_PER_SECOND` lida por GDB RSP.

---

## 2. Perfil Baseline vs Pós-Otimização (`ares`)

| Métrica por Frame | Baseline (360 frames) | Otimizado (352 frames) | Ganho |
|---|---:|---:|---|
| **Total frame (média)** | **86,30 ms** (11,6 fps) | **36,99 ms** (27,0 fps) | **-49,31 ms (2,33x)** |
| **Total frame (pior)** | **94,77 ms** | **49,19 ms** | **-45,58 ms** |
| **AOT KOK/SLUS (lógica)** | 22,04 ms (25,5%) | 22,56 ms (61,0%) | Sem stall de RDP; `psx_rd` inline |
| **Decodificação de sprites** | **39,31 ms** (45,5%) | **1,34 ms** (3,6%) | **-37,97 ms (29,3x)** |
| **TMEM / Blits RDP** | **20,82 ms** (24,1%) | **6,89 ms** (18,6%) | **-13,93 ms (3,02x)** |
| **render_otag_rdp (walk OT)** | 3,85 ms (4,5%) | 6,11 ms (16,5%) | +2,26 ms (lookup de cache + timers) |
| **Espera VSync / RDP** | 0,26 ms (0,3%) | 0,06 ms (0,2%) | Overlap assíncrono (`rspq_wait` só M2.3) |
| **Resto (scan + stats)** | 0,03 ms (0,0%) | 0,03 ms (0,1%) | — |

### Contadores por Frame

| Contador | Baseline | Otimizado |
|---|---:|---:|
| **Primitivas (`sprt`/`tile`/`poly`/`line`/`mode`)** | `358,0` / `0,0` / `2,0` / `0,0` / `32,0` | `358,0` / `0,0` / `2,0` / `0,0` / `32,0` |
| **Sprites decodificados / frame** | `358,0` | `24,0` |
| **Bytes de textura decodificados / frame** | `148.352 B` | `3.561 B` (**-97,6%**) |
| **Blits emitidos / frame** | `358,0` | `358,0` |
| **Dispatches AOT / frame** | `1.239,4` | `1.239,6` |
| **Chamadas `psx_rd` / `psx_wr` / frame** | `17.278,7` / `10.007,5` | `12.447,9` / `10.000,4` (`psx_rd8` inline) |
| **Cache de textura (`hits` / `misses` / `invals`)** | `0 / 0 / 0` | `137.604 / 9.892 / 9.742` (**93,3% hit**) |

---

## 3. Verificação das 4 Hipóteses
1. **Textura 4bpp/8bpp decodificada todo frame (CONFIRMADA — gargalo #1):** `39,31 ms/frame` (45,5%), `358` sprites e `148.352 B/frame` decodificados para `RGBA16` + `data_cache_hit_writeback` todo frame.
2. **Blit individual por sprite com troca de modo frequente (CONFIRMADA — gargalo #2):** `20,82 ms/frame` (24,1%), `358` chamadas completas de `rdpq_set_mode_standard()` + `rdpq_mode_alphacompare(1)` + `rdpq_tex_blit()`.
3. **Acesso byte a byte / chamada out-of-line em `psx_rd`/`psx_wr` (CONFIRMADA — gargalo #3):** `27.286,2` chamadas out-of-line por frame via `psx_ptr()` + reconstrução byte a byte, consumindo `22–30 ms/frame`.
4. **Dispatch por tabela hash (CONFIRMADA — impacto moderado #4):** `1.239,4` dispatches/frame; mitigado com cache direto de 256 entradas (`g_disp_cache`).

---

## 4. Otimizações Aplicadas (sem perda visual)
1. **Cache de Textura Decodificada (`1024` slots, arena compartilhada de `448 KiB`, probe linear de 16 slots):** chaveado por `(tpage_base, clut, u0, v0, w, h)` com geração por linha da VRAM (`g_vram_row_gen[512]`) invalidada em `LoadImage`/`ClearImage`/`MoveImage`. Cortou a decodificação de `39,31 ms` para `1,34 ms`.
2. **Batching de Modo RDP + `rdpq_tex_upload`/`rdpq_texture_rectangle` + Overlap Assíncrono:** elimina reemissão de `rdpq_set_mode_standard()`/`alphacompare(1)` entre sprites consecutivos de mesmo modo, evita `rdpq_tex_blit` no caso sem clipping, deduplica uploads consecutivos do mesmo ponteiro `tb` e remove `rspq_wait()` no loop de campo. Cortou `TMEM/blits` de `20,82 ms` para `6,89 ms`.
3. **Caminho Rápido de Memória + Dispatch Cache + `memcpy` rápido:** `psx_rd8` inline (`PSX_FAST_INLINE`) no `kok_aot.o` (sem estourar os 8 MiB do Expansion Pak), `__builtin_bswap16`/`32` com fast-path `0x80000000` em `psx_rd16/32`/`psx_wr8/16/32`, `memcpy` em bloco em `stub_memcpy` e cache direto de 256 entradas em `psx_dispatch_call`.

---

## 5. Paridade de Imagem e ROM Final
- **Paridade pixel a pixel (`build/m24_bright.png` vs `build/m24_after.png`):** `0` pixels diferentes na região estática do quarto (`460x575`); diferença restrita exclusivamente à posição/passo do Crono andando.
- **ROM limpa:** `ct64.z64`
- **Tamanho:** `60.096.512` bytes (`57,31 MiB`, dentro do teto de `60 MiB`)
- **SHA-256:** `f9f5b1d12e75cdb6388cf21f5b354d0ce74a8594e6be3e0fd6a5f610e2d6f416`
- **`verify_rom.py`:** `OK` (`TOC0=0x1930`, ELF `0x1E00`, `1.074.944 B`, alinhado em 256 B, magia `7F454C46` conferida)

---

## 6. Emulador vs N64 Real
**O que o `ares` não decide (só o console real confirma):**
- Latência real de I-cache/D-cache do VR4300 com `.text` de `2,51 MB` (`psx_rd8` inline no `KOK`) e latência real de TMEM/RDP para `358` retângulos texturizados.
- `MinFreeRAM` real no hardware com `448 KiB` de cache + `64 KiB` fallback dentro dos 8 MiB do Expansion Pak.
- Sensação de fluidez (fps e pior frame) andando pelo quarto no N64 real.
