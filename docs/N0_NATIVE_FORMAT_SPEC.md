# Marco N0 — Inventário de Formatos e Especificação de Pacotes Nativos (Chrono Trigger 64)

> **Status:** N0 fechado (documentação e correlação completas; nenhum código de motor nativo implementado ainda).  
> **Oráculo de referência:** `SLUS_013.63` + `KOK.BIN` + `ROM.BIN` + `SUBMAP.DAT` + `MONSTER.DAT` + `PLYRCHR.BIN` (disco PSX USA Rev 1).

---

## 1. Correlação Bruta → Estado Carregado → Imagem Final

### 1.1 Cena 1: Quarto do Crono (`map_id = 0x0002`)
| Camada / Dado | Fonte Bruta no Disco | Estado Carregado (Oráculo PSX) | Saída na Imagem Final (`fb=0x98590637`) |
| --- | --- | --- | --- |
| **Metadados do mapa** | `ROM.BIN` `@0x360000 + 2*14`: `ff 02 01 02 3c 00 00 00 44 01 10 01 1f 0e` | `0x8002E100 = 0x0002`, bounds `(16,1)–(31,14)` (`16×14` metatiles = `256×224` px) | Viewport `256×224` centrado/escalado em `320×240` |
| **Tileset L1/L2** | `SUBMAP[2]` (`off=0x16000`, `45.056 B`, `nonzero=43.032 B`), `slot[0..5]` (`0x0000..0x382B`), `slot[6..7]=0xFFFF` | 6 chunks LZSS (~4 KiB cada) -> tiles 4bpp PSX `8×8` (32 B/tile) em VRAM | Blocos de textura `64×64` CI4 (`tpages=3`, `blocks64=26`, `cluts=7`) |
| **Tileset + Assembly L3** | `SUBMAP[2]` `slot[8]=0x440C` (`dec=3.866 B`), `slot[11]=0x6BDD` (`dec=1.097 B`) | Tileset e metatiles `16×16` da camada frontal (L3) | Camada sobreposta (telhado/cortina/borda) |
| **Tilemap (L1/L2/L3)** | `SUBMAP[2]` `slot[9]=0x4763` (`dec=11.520 B = 0x2D00`) | Cabeçalho `ff 8f 00 00` + 3 camadas de `64×60` (`3.840 B` cada) | Fundo do quarto (`L1+L2`), condividido com `0x0001` (Cozinha) e `0x000C` via `map=0x003C` |
| **Assembly `16×16` L1/L2** | `SUBMAP[2]` `slot[10]=0x5E5A` (`dec=3.752 B`, `469 × 8 B`) | 4× `uint16_t` SNES tilemap por metatile (`0x03FF` tile, `0x1C00` pal, `0x2000` prio, `0x4000` H-flip, `0x8000` V-flip) | `358` primitivas `SPRT` desenhadas por frame (`poly=2`, `mode=32`) |
| **Paletas** | `ROM.BIN` `@0x3624C0` (`pal_id=0x01`), BGR555 | Convertidas para CLUTs PSX na VRAM | 7 CLUTs CI4 em TMEM |
| **Saída / Porta** | `ROM.BIN` `@0x250000` (`loc 2` -> `17 0d 81 01 16 0c 06`) | Escada em `(23, 13)` -> destino `0x0001` (`(12, 6)`) | Transição para Cozinha do Crono |
| **Ator Jogador** | `PLYRCHR.BIN` `@0x00000..0x0BFFF` (`49.152 B` Crono) | `0x8002F800` / `0x8002F880` (`xy=(4992, 1759)` após walk) | Sprite 4bpp montado por tabela OAM (`+0x0000..0x7FFF`) |
| **Atores/Objetos do Mapa** | `MONSTER[2]` (`47.104 B`, `nonzero=45.102 B`), `0xB000` aponta `$D9/D2BC`, `$DA/158D`, `$DA/D28C` | Tiles 4bpp em `0x8000+` e paletas BGR555 em `0xA800+` | Objetos/NPCs da sala (mãe/gato/objetos) |
| **Evento de Entrada** | `ROM.BIN` `@0x3CFCCC` (`evt=0x0144` -> `$88/E6E4`) | Script de localização executado pelo `KOK` | Estado inicial / despertar do Crono |

### 1.2 Cena 2: Mapa com NPC, Inimigo, Camada Frontal (L3) e Porta (`map_id = 0x0005`)
| Camada / Dado | Fonte Bruta no Disco | Estrutura Decodificada |
| --- | --- | --- |
| **Metadados (`ROM.BIN`)** | `@0x360000 + 5*14`: `06 00 00 00 4d 00 00 00 1b 00 00 13 2f 2f` | `mus=0x06`, `ts=0x00`, `pal=0x00`, `map=0x004D`, `evt=0x001B`, bounds `(0,19)–(47,47)` (`48×29` metatiles) |
| **`SUBMAP[5]`** | `slot[8]=0x6321` (L3 tiles), `slot[9]=0x6683` (`dec=8.174 B`, hdr `ee 8e 00 00`), `slot[10]=0x77DA` (assembly L1/L2), `slot[11]=0x8590` (assembly L3) | Possui todas as 3 camadas (L1, L2 e camada frontal L3 com prioridade) + mapa de colisão em `chunk[9]` |
| **`MONSTER[5]`** | `nonzero=45.210 B`; rodapé `0xB000` lista 3 bancos de sprite: `$D7/E897` (`0x1BC0 B` -> `0x8000`), `$D8/3486` (`0x0EE0 B` -> `0x9BC0`), `$DA/158D` (`0x03C0 B`) | Múltiplos inimigos/NPCs com frames OAM em `0x0000..0x7FFF`, tiles 4bpp em `0x8000..0xA7FF` e paletas em `0xA800..0xAFFF` |
| **Portas / Saídas** | `ROM.BIN` `@0x250000` (`loc 5` -> registros de 7 B) | Retângulos de gatilho `(x, y, tamanho/orientação)` com `dest_loc`, `dest_x`, `dest_y`, facing |

---

## 2. Layouts Binários Decodificados (Fontes Originais)

### 2.1 `DATA/SUBMAP.DAT` (496 registros × 22 setores = `45.056 B/reg`, 207 únicos)
- **Corpo (`0x0000..0xA7FF`)**: chunks comprimidos em **Chrono Trigger SNES LZSS**:
  - Header `uint16_t comp_end` (little-endian): o loop externo continua enquanto `p < off + 2 + comp_end` (lendo os 8 itens do último byte de flags mesmo se cruzar `comp_end`).
  - Flag byte `flags`: bits `0..7` (LSB→MSB); `0` = 1 byte literal, `1` = back-ref 2 bytes `(lo, hi)` com `dist = lo | ((hi & 0x0F) << 8)`, `len = (hi >> 4) + 3`.
- **Rodapé (`0xA800..0xA817`)**: `12 × uint16_t` offsets relativos ao início do registro (`0xFFFF` = ausente; `0xA818..0xAFFF` sempre zero em todos os 496 registros):
  - `[0..6]`: até 7 chunks de tileset L1/L2 (4bpp PSX `8×8`, 32 B/tile, ~4 KiB cada; usados em 479/496 mapas).
  - `[7]`: sempre `0xFFFF` (`0/496`).
  - `[8]`: tileset L3 (`265/496`).
  - `[9]`: tilemap + dimensões (`496/496`); byte 0 codifica larguras/alturas em blocos de 16 metatiles (2 bits/eixo), seguido pelas matrizes de índices de metatiles (`1 B/metatile` por camada).
  - `[10]`: tabela de assembly `16×16` L1/L2 (`480/496`), `4 × uint16_t` por metatile (TL, TR, BL, BR).
  - `[11]`: tabela de assembly `16×16` L3 (`265/496`).

### 2.2 `DATA/MONSTER.DAT` (496 registros × 23 setores = `47.104 B/reg`, 411 únicos) e `GAME1/PLYRCHR.BIN` (`344.064 B`)
- **`MONSTER.DAT` por registro**:
  - `0x0000..0x7FFF` (`32 KiB`): tabela de frames/OAM (pares de `uint16_t` tile ID + offsets `(dx, dy)` com sinal e flags por sub-sprite `16×16`).
  - `0x8000..0xA7FF` (`10 KiB`): tiles 4bpp PSX pré-convertidos.
  - `0xA800..0xAFFF` (`2 KiB`): paletas BGR555.
  - `0xB000..0xB7FF`: tabela de descritores de 12 bytes (`uint32_t snes_rom_addr`, `uint32_t size`, `uint32_t dst_off_in_record`) documentando a origem exata de cada bloco em `ROM.BIN` (`$D7..$DA`).
- **`PLYRCHR.BIN`**: `7 × 49.152 B` (`0xC000` por personagem jogável: Crono, Marle, Lucca, Frog, Robo, Ayla, Magus), com `+0x0000..0x7FFF` OAM/frames e `+0x8000..0xBFFF` tiles 4bpp PSX.

### 2.3 `ROM.BIN` (`4.194.304 B` — SNES HiROM `0x31`)
- **`0x360000` (`Location Data Table`)**: `512 × 14 B` (`mus, ts_l12, pal_id, map_id[2], u5[2], evt_id[2], scroll_bounds[4]`).
- **`0x361C00` (`Tileset Chunk IDs`)**: `uint8_t[8]` por `ts_id`, correspondendo 1-para-1 aos `slot[0..7]` do `SUBMAP`.
- **`0x3624C0` (`Map Palettes`)**: paletas BGR555 indexadas por `pal_id`.
- **`0x250000` (`Location Exits`)**: tabela de `512 × uint16_t` ponteiros + registros de `7 B` (`x, y, size_flags, dest_loc_lo, dest_flags_hi, dest_x, dest_y`).
- **`0x3CF900` (`Location Event Pointers`)**: `512 × 3 B` ponteiros SNES 24-bit para scripts LZSS de mapa/NPC/diálogo.

---

## 3. Especificação dos Pacotes Nativos N64 (`CTN0`, Big-Endian)

Pipeline offline em `tools/` extrai do disco, descomprime o LZSS, converte tudo para **big-endian alinhado a 8/16 bytes** e empacota para carga por DMA direto nas arenas N64 (teto total da ROM: `60 MiB` com `4 MiB` de reserva):

1. **Diretório Mestre (`rom:/native/manifest.ctn`)**
   - Header: `magic="CTN0"`, `version=1`, `num_maps=496`, `num_chars=7`.
   - Tabela `ctn_map_index_t[496]` (`16 B/entrada`): `map_pak_id` (deduplicado `0..206`), `actr_pak_id` (deduplicado `0..410`), `pal_id`, `evt_id`, `bounds[4]` (`x0, y0, x1, y1`), `music_id`, `flags`.
2. **Pacote de Mapa (`rom:/native/maps/map_XXX.ctn`, deduplicado)**
   - Header `ctn_map_hdr_t` (`32 B`): `w_l1, h_l1, w_l2, h_l2, w_l3, h_l3`, contagens de metatiles `n_meta_l12`, `n_meta_l3`, `n_exits`, tamanhos de tilesets `sz_ts_l12`, `sz_ts_l3`, offsets alinhados a 16 B.
   - Seções contíguas em big-endian:
     - `tileset_l12` (CI4 pré-agrupado em páginas `64×64` ou atlas residentes para `render2d/`)
     - `tileset_l3` (CI4/CI8)
     - `palettes_rgba5551[16][16]` (pré-convertidas de BGR555 para TLUT N64 `RGBA5551`, bit alpha = 1 se cor ≠ 0)
     - `metatiles_l12[n_meta_l12]` (`4 × uint16_t` BE: `tile_idx, pal, prio, hflip, vflip` pré-empacotados)
     - `metatiles_l3[n_meta_l3]`
     - `layer1[w*h]`, `layer2[w*h]`, `layer3[w*h]`, `collision[w*h]` (bytes diretos, sem descompressão em runtime)
     - `exits[n_exits]` (`ctn_exit_t`: `x, y, w, h, dest_map, dest_x, dest_y, facing, flags`).
3. **Pacote de Atores (`rom:/native/actors/act_XXX.ctn` e `plyrchr.ctn`)**
   - Header `ctn_actor_hdr_t`: `n_frames`, `n_tiles`, `n_pals`, offsets alinhados a 16 B.
   - `frames[]` (`ctn_oam_frame_t` em BE) + `tiles_ci4[]` (4bpp N64, nibble-order corrigido offline para `FMT_CI4` sem swap em runtime!) + `palettes_rgba5551[]`.
4. **Pacote de Áudio e Eventos (`rom:/native/audio/*.ctn`, `events/*.ctn`, `strings/*.ctn`)**
   - Eventos/scripts e tabelas de diálogo extraídos e descomprimidos offline da `ROM.BIN` para interpretação nativa direta.

---

## 4. Lista Explícita do Desconhecido (a fechar nos marcos alvo)

1. **Sub-região exata de colisão / Z-plane dentro de `SUBMAP chunk[9]`**:
   - Em mapas com `len9` não múltiplo exato de `3` (ex.: `SUBMAP[5]` com `8.174 B`), a fronteira exata entre L1, L2, L3 e o mapa de atributos/colisão/Z-plane precisa ser validada contra `kok_aot.c` (`0x80141E00`+) antes de implementar colisão no **Marco N2**.
2. **Tabela completa de opcodes de scripts de evento (`$3C/F900` em `ROM.BIN`)**:
   - Apenas o ponteiro (`0x3CFCCC` -> `$88/E6E4` para `0x0002`) foi correlacionado; o conjunto completo de opcodes (diálogo, escolhas, flags, movimento roteirizado, spawn de atores, batalha) será fechado no **Marco N3**.
3. **Campos auxiliares de animação em `MONSTER.DAT` / `PLYRCHR.BIN` (`0x0000..0x7FFF`)**:
   - O layout de sub-sprites `16×16` (`tile_id`, `dx, dy`, flips) foi confirmado; os metadados de temporização/hitboxes/sequências de passos serão fechados no **Marco N3/N8**.
4. **Formato interno de sequências AKAO em `CROBGM.BIN` e SFX em `CTSE.SH`**:
   - A extração de amostras `CHRONO.VB` já está provada (`s_*.wav64`); a tabela completa de opcodes de sequência AKAO será fechada no **Marco N7**.
