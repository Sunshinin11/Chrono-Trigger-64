# Chrono Trigger N64 (port de PSX / Final Fantasy Chronicles)

Português (Brasil) | [English](README.md)

Port nativo de **Chrono Trigger** (PlayStation / *Final Fantasy Chronicles*, `SLUS-01363` USA Rev 1) para Nintendo 64, feito por recompilação estática AOT (MIPS para C) e um runtime nativo em `libdragon` + RDP/RSP, mirando hardware N64 real.

> **Nenhum dado do jogo no repositório.** Imagens de disco, dumps de BIOS, assets extraídos, C gerado pelo AOT (`build/generated/`), FMVs, saves e ROMs compiladas (`.z64`) são excluídos pelo `.gitignore`. Tudo é extraído e gerado localmente a partir da sua própria cópia legal do `SLUS-01363`.

## Requisitos

- **Console Nintendo 64 ou emulador** (`ares` v147/v148+; para testes e medições usamos o [ares-64](https://github.com/AXDOOMER/ares-64)) com **Expansion Pak (8 MB de RAM)** obrigatório
- **Cartucho**: ROM de até 64 MB (teto de trabalho de `60 MiB`), **SRAM 256K** para saves e desbloqueios dos Extras
- **Disco fornecido por você**: cópia legal de *Final Fantasy Chronicles: Chrono Trigger* (`SLUS-01363` USA Rev 1, faixa 01 `.bin`) colocada em `ROM/`
- **Toolchain**:
  - `libdragon` (branch `preview`, commit `39d0d6096130836a65710da6730290701d060272`), `LIBDRAGON_PREVIEW=2`
  - `mips64-elf-gcc` 16.2.0 (`N64_INST`, padrão `/opt/libdragon`; sobrescreva pela variável de ambiente)
  - Python 3 (extração do disco, tradução AOT e verificação da ROM)

## Estado atual

| Marco | O que provou | Status |
|---|---|---|
| **Fase 0** | Auditoria completa do disco e da arquitetura, mapa de chamadas PSX, deduplicação de assets e orçamento de 60 MiB de ROM / 8 MiB de RAM ([docs/PHASE0_AUDIT.md](docs/PHASE0_AUDIT.md)) | **Feito** |
| **Fase 1** | Esqueleto de boot N64, leitura DFS do cartucho, extrator local, tela de título e shell dos Extras | **Feito** |
| **Marco 2.1 e 2.2** | Tradutor AOT estático (`tools/mips2c.py`) para `SLUS`, `KOK`, `KAZ`, `MOVIE`, `MC_READ` com **0 opcodes não tratados**, mais a ponte SNES e stubs de sistema PSX ([docs/MARCO2_1_AOT_REPORT.md](docs/MARCO2_1_AOT_REPORT.md)) | **Feito** |
| **Marco 2.3 e 2.4** | Primeiro quadro real do campo via Ordering Table no RDP e loop jogável no quarto do Crono, com controle N64 → pad SNES ([docs/MARCO2_4_PROFILE.md](docs/MARCO2_4_PROFILE.md)) | **Feito** |
| **Marco 2.5 (campo nativo, em andamento)** | `ct64_native`: a lógica do jogo roda como código recompilado estaticamente (sem interpretador de CPU). Ainda NÃO está livre das camadas de hardware do PSX (veja "Nativo vs. camada de PSX" abaixo). As chamadas PsyQ são mapeadas por endereço (OT, `LoadImage`/`StoreImage`/`MoveImage`, pad); a VRAM é uma imagem de dados e cada sprite é convertido para CI4/CI8 no RDP, esticado de 256 para 320 px. O quarto do Crono desenha completo (~50 ms/quadro no ares-64), com polígonos planos e gouraud (`POLY_F3/F4/G3/G4`) e semi-transparência por pixel. A RAM do PSX é uma imagem única (`g_ct_ram`), e há modulação de cor e cache de texturas de dois níveis. O título, o menu do memory card e o NEW GAME já rodam nativos (cartão simulado vazio, `VSyncCallback` devolve o callback anterior, sementes de tabela de salto do MENU no `mips2native.py`); a semi-transparência sem textura aproxima ABR1/2/3 (caixa/logo). **Bugs conhecidos em aberto:** o pêndulo do título sai fora de posição (os vértices já vêm assim do código recompilado do jogo), a tela de nome mostra teclado kana, a animação de abertura do card mostra um bloco mais claro por alguns quadros. **Falta:** texto dos diálogos, páginas de 15 bpp e save | **Em andamento** |
| **Fase 3** | Batalha (`BTL`) e menu de pausa (`MENU`) | Pendente |
| **Fase 4** | Áudio: a `libspu` do próprio jogo e o sequenciador AKAO rodam como código nativo; registradores e RAM do SPU são dados comuns, o DMA é uma cópia e um mixer nativo de 24 vozes (`libdragon`) decodifica ADPCM do PSX com ADSR e pitch. A música do campo toca. **Falta:** reverb, ruído/FM, XA, validar efeitos sonoros, conferir o andamento de ouvido (o AKAO roda a 60 Hz, `CT_AKAO_HZ`) | **Em andamento** |
| **Fase 5** | FMVs: `tools/convert_fmv.py` converte `MOVIE/*.STR` em MPEG-1 + Opus (offline, nunca vai para o repositório); o player do `libdragon` decodifica no RSP/RDP. O gancho fica na função de tocar filme do `MOVIE.BIN` (`0x800A0C50`); O pulo com Start está desativado por enquanto (o filme era cortado em ~3 s no ares). Verificado no ares-64 headless (angrylion): decodificação, áudio e volta ao jogo funcionam, mas o blit YUV aparece com listras em colunas alternadas ali (o `fmv_play` original do `libdragon` mostra o mesmo), então falta conferir em outro renderizador ou no hardware real. Theater pendente | **Em andamento** |
| **Fase 6** | Extras completos + desbloqueios em SRAM | Pendente |
| **Fase 7** | Jogo completo até o final, New Game+, build a partir de clone limpo | Pendente |

## Nativo vs. camada de PSX (`ct64_native`, auditado em 21/12/2026)

**Nativo:** o código do jogo do `SLUS` e dos overlays (`KOK`, `MINIGAME`, `MENU`, `MOVIE`, `MC_READ`, `KAZ`) é traduzido antes da compilação para C (`tools/mips2native.py`) e roda como código MIPS no VR4300; não há interpretador de CPU. Os overlays são DSOs do N64 carregados da ROM. Os FMVs são MPEG-1 decodificados pela libdragon; a saída de áudio passa pelo mixer da libdragon.

**Ainda é camada de hardware do PSX (não nativo):**
- **GPU / VRAM:** uma imagem de VRAM 1024x512 (`s_vram`, `hal_gfx_rdp.c`) fica na RAM, a Ordering Table do jogo é percorrida em tempo de execução (`ot_submit_and_draw`) e cada primitiva do PSX é convertida em comandos do RDP, com texturas e CLUTs refeitas a partir da VRAM (com cache). Medido no campo: percurso da OT ~5 ms + montagem dos comandos do RDP ~18 ms por quadro.
- **Memória:** a RAM do PSX é uma imagem única de 2 MiB (`g_ct_ram`); todo load/store do jogo passa por tradução de endereço do PSX (`ct_ptr`/`ct_rd*`/`ct_wr*`), e chamadas indiretas são despachadas por endereço do PSX (`ct_indirect_dispatch`, `ct_ovl_swap`).
- **Áudio / SPU:** registradores e 512 KiB de RAM do SPU são dados comuns (`hal_spu.c`); um mixer na CPU decodifica ADPCM do PSX com ADSR/pitch para 24 vozes (`ct_spu_update`). Medido no ares-64 (headless, não é hardware real): 5 vozes 21,7 -> 14,3 ms, 7 vozes 28,6 -> 19,2 ms por quadro após um cache de blocos ADPCM decodificados (chave = endereço no SPU + histórico do filtro, invalidado por escrita na RAM do SPU; saída idêntica). Meta de 1,0 ms/quadro NÃO atingida: reamostragem+mistura (~10 ms) agora domina. Uma variante com o mixer no RSP (`-DCT_SPU_RSPMIX`, mixer libdragon alimentado pelo envelope da voz) mediu 16-30 ms no ares-64, não melhor, então fica desligada; custo em hardware real não medido. Mudança de áudio não validada de ouvido.
- **Custo da tradução de endereço (medido, ares-64 headless, sala do campo, `-DCT_DIAG_MEMCOUNT`):** ~21,5 mil leituras e ~11 mil escritas de RAM por quadro passam por `ct_rd*`/`ct_wr*`. Um microbenchmark (`ct_membench`) numa janela de 16 KB deu ~16,3 ticks por `ct_rd32` contra ~9,5 numa leitura nativa direta; a tradução soma então cerca de 4-5 ms por quadro nessa estimativa (indicativo: ares-64, com contadores ligados, não é hardware real). Ainda não removida: exige um modelo de memória com endianness nativa, uma mudança grande.
- Corte no upload de texturas (agente 3): o sprite agora configura o tile do RDP com os mesmos comandos de baixo nível do `texload_block_*` (LOAD_BLOCK, só quando stride == largura em bytes e stride <= 80 B) em vez do `rdpq_tex_upload` genérico: laço de `hal_gfx_end_frame` 13,2 -> 10,2 ms, uploads 5,15 -> ~3,6 ms (225/quadro), cena de campo com 374 prims no ares-64 headless; quadro abaixo do HUD de debug idêntico pixel a pixel ao caminho genérico (`-DCT_TEX_GENERIC=1`). Custo em hardware real não medido. A configuração de tile/tamanho passa a ser cacheada entre uploads (laço 10,2 -> 9,5 ms, 225 uploads em 3,1 ms). Medido e descartado: ordenar prims por textura (só 179 texturas distintas em 225 uploads, <1 ms de ganho, exigiria prova de sobreposição); upload de paleta custa ~0,4 ms. Paridade conferida em 6 quadros de campo e 3 quadros estáticos do título (quadros animados do título diferem só pela fase da animação, não pelo desenho).
- **PsyQ / BIOS:** cerca de 70 rotinas da biblioteca são reproduzidas por endereço em `ct_native_call` (`hal_native_rt.c`), incluindo cartão de memória simulado vazio e leitura de CD servida pelo sistema de arquivos da ROM.
- **Controle:** o controle do N64 é convertido para a máscara no estilo SNES que o código do jogo lê da RAM.

A ponte SNES antiga e o runtime AOT anterior (`psx_aot_rt`, `sntp_player`) pertencem ao alvo legado `ct64.z64` e não são linkados no `ct64_native` (conferido nos símbolos do ELF). Remover as camadas acima é o plano; até lá este port é **recompilado, não livre de camadas de emulação do PSX**.

## Como compilar

1. **Coloque a imagem do seu disco** em `ROM/`.
2. **Extraia os assets locais e gere os fontes C do AOT**:
   ```bash
   python tools/extract_disc.py
   python tools/mips2c.py
   ```
3. **Compile a ROM**:
   ```bash
   make N64_INST=/caminho/para/libdragon
   ```
   `N64_INST` tem como padrão `/opt/libdragon`.

### Flags de desenvolvimento (todas desligadas por padrão)

Para o alvo do campo nativo (`make ct64_native.z64`):

- `FIELD_ONLY=1` — deixa os overlays de minigame de fora (trocados por stubs vazios gerados, ver `tools/gen_field_stubs.py`) para liberar RAM para a imagem de VRAM. Só para desenvolvimento.
- `EXTRA_CFLAGS="-DCT_AUDIO_OFF"` — faz o tick do sequenciador AKAO retornar cedo (silencia a música).
- `EXTRA_CFLAGS="-DCT_AKAO_HZ=N"` — taxa do tick do AKAO (padrão 60).
- `EXTRA_CFLAGS="-DCT_BOOT_MAP=0xNNNN"` — mapa em que o `CT_BOOT_FIELD` entra (padrão `0x0002`).
- `EXTRA_CFLAGS="-DCT_DEV_FMV_SECS=N"` — corta toda cutscene depois de N segundos (só testes).
- `EXTRA_CFLAGS="-DCT_BOOT_FIELD"` — pula o FMV de abertura e entra no campo (mapa `0x0002`) depois do init normal, (pula o FMV de abertura).
- `CT_DIAG_OT`, `CT_DIAG_UNRES`, `CT_DIAG_CALLS`, `CT_DIAG_SPU`, `CT_DIAG_PRIM` — diagnósticos opcionais de chamadas, primitivas e SPU.
- `CT_DIAG_FNPROF`, `CT_DIAG_RDP`, `CT_DIAG_SLOW`, `CT_DIAG_MODE`, `CT_DIAG_NOMIX` — profilers opcionais (tempo próprio por função, tempos de RDP/mixer, chamadas lentas, trocas de modo). O custo da tela de título é dominado pelo mixer do SPU (rodadas do mixer libdragon) e por ~1000 sprites 8x8 por quadro.
- `CT_DEV_AUTOPAD=N` — só desenvolvimento: aperta Start+A por 20 quadros a cada 120 depois de N quadros desenhados (testes headless depois do título).
- Os overlays nativos (KOK, MINIGAME, MENU, MOVIE, MC_READ) são DSOs em `romfs/novl/`, carregados da ROM só enquanto ativos (`ct_ovl_swap`, disparado pelos próprios carregamentos de arquivo do jogo): só um ocupa a RAM por vez, o que libera ~2,6 MB de heap para FMV/áudio/texturas. As vozes do SPU são mixadas na CPU direto no buffer de áudio (sem canais do mixer libdragon).

Cutscenes: rode `python3 tools/convert_fmv.py` (precisa de `ffmpeg` e `audioconv64`) antes do `make`; ele gera `build/romfs/movie/` a partir do seu próprio disco extraído. Nada do disco é commitado.

## Orçamento de ROM

Veja o detalhamento (tabela de 60 MiB, mapa de chamadas do PSX e layout da RAM de 8 MB) em [docs/PHASE0_AUDIT.md](docs/PHASE0_AUDIT.md).
- Os 9 destinos PsyQ não resolvidos agora têm implementação nativa em `ct_native_call`, cada um com o endereço de origem no SLUS: faixa/offset de exibição do GPU (0x8004A52C, 0x8004A8CC), estado da fila de CD (0x8004B958), volume e bits de mix CD/EXT do SPU (0x80057B0C, 0x80057BCC → SPUCNT/registradores); o init de hardware de GPU/CD (0x8004A8FC, 0x8005124C, 0x80050FC8, 0x8004B4CC) é substituído no ponto da chamada (DFS/RDP), não ignorado em silêncio.
- Chamadas PsyQ diretas (sem despacho por endereço), lote 1: ClearOTag, AddPrim, SetDrawArea, GetTPage, SetSemiTrans viraram funções `ct_psyq_*` emitidas pelo `mips2native.py` (tabela `DIRECT_PSYQ`); endereço de origem em cada comentário. Paridade de `wram_hash` contra o build anterior: idêntica nos quadros 60–300 (execução curta e ociosa; paridade no campo pendente).
- Chamadas PsyQ diretas, lote 2 (36 serviços: libc/BIOS mem*/str*, CD/cartão/GPU/transferências de VRAM): o código gerado chama `ct_psyq_<endereço>()` (tabela `tools/psyq_direct.txt`). Paridade (campo via boot de desenvolvimento, ares-64): `wram_hash` idêntico ao build com a chave por 1500 quadros; quadro médio 39,9 → 39,3 ms (ares-64, indicativo). Tentado e revertido: acesso à RAM relativo a sp/gp sem checagens de faixa (sem ganho mensurável nos primeiros 300 quadros e a execução travou depois). Obs.: os stubs de configuração da GTE (0x800574CC..0x8005756C) ficam vazios porque o código do jogo não tem nenhuma instrução cop2 (verificado).
- Chamadas PsyQ diretas, lote 3 (mais 35 endereços, 418 pontos de chamada: serviços de GPU no estilo DrawSync/SetDispMask, PutDispEnv/PutDrawEnv, SetDefDrawEnv/SetDefDispEnv, GetClut, SetShadeTex/SetPolyFT4/SetPolyG4/SetSprt/SetTile/SetDrawMode, setaddr/termPrim, rsin/rcos, OpenTIM/ReadTIM, GetSp): novo `src/hal/hal_psyq_direct.c` (endereço de origem em cada comentário), chamado direto pelo código gerado (`tools/psyq_direct.txt`). Os serviços da família `DrawSync` devolvem 0 porque o desenho do quadro é síncrono dentro do `DrawOTag` no N64 (não há fila de GPU para esperar): é uma não-espera deliberada, não uma GPU de PSX. Paridade (ares-64, campo via boot de desenvolvimento): `wram_hash` idêntico ao build anterior em 1440 quadros (24 pontos); quadro médio 37,02 -> 34,29 ms (ares-64, indicativo; não é hardware real). Ainda despachados por endereço: VSync (59 pontos, dono do ritmo de quadros), LoadImage/ClearImage/MoveImage (VRAM), DrawOTag, cd_load, malloc/free, serviços de SPU/CD/pad e 51 destinos PsyQ ainda não resolvidos (registrados por `CT_DIAG_UNRES`).
- Cartão de memória (nativo, SRAM): a libmcrd do jogo (SLUS `0x8004B958..0x8004E4FF`, que fala com a camada de cartão da BIOS do PSX e com a ISR do cartão) deixou de ser um stub de "sem cartão". `src/hal/hal_mcard.c` implementa a API que os overlays MC_* realmente chamam (Exist/Accept/Open/Close/ReadData/WriteData/ReadFile/WriteFile/GetDirentry/CreateFile/Format/Sync, endereços de origem nos comentários; os rótulos antigos neste repositório estavam errados: `0x8004BA08` é Exist (comando 1), `0x8004BD8C` Accept (2), `0x8004C268` ReadData (5), `0x8004C4D0` WriteData (6), `0x8004C734`/`0x8004C954` ReadFile/WriteFile (3/4), `0x8004C09C` Open, `0x8004C224` Close, `0x8004CB74` GetDirentry, `0x8004CF00` CreateFile, `0x8004CFFC` Format, `0x8004CDE4` Sync) sobre um cartão virtual guardado nos 32 KB de SRAM do cartucho em formato nativo (cabeçalho `CTMC` + tabela de 3 arquivos + três blocos de 8 KB; NÃO é uma imagem de cartão de 128 KB do PSX, então saves de PSX não são importáveis). `MC_WRITE.BIN` e `MC_SYSTM.BIN` (UI de salvar e checagem/formatação do cartão) nunca tinham entrado no build nativo; agora são overlays nativos (`novl/mc_write.dso`, `mc_systm.dso`, ROM +426 KB). Ainda emulado/não verificado: o cartão é um modelo em nível de função, não código da libmcrd traduzido; todo comando termina na hora (cartões reais demoram); a ISR/camada de BIOS do cartão não existe. Verificado (ares-64): um autoteste de desenvolvimento (`-DCT_DEV_MCTEST`) cria um arquivo, grava 1 KB, descarta o cache da tabela, relê a tabela da SRAM e compara 1024 bytes (0 diferenças), lista por curinga; o menu do título (NEW GAME / SLOT 1 / SLOT 2) e a tela do MC_READ rodam sem travar. NÃO verificado: persistência entre religamentos (o ares-test headless não mantém a SRAM entre execuções; precisa do console ou de emulador com interface) e um save real no jogo pelo `MC_WRITE` (nenhum roteiro de botões chega a um ponto de save ainda).
