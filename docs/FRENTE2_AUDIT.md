# Frente 2 — auditoria estática da emulação restante (sobre 33963ab)

Levantamento por leitura de código, sem build/medição (toolchain em preparação). Nenhuma
mudança de código ainda — isto é mapa para a tradução nativa, não a tradução em si.

## 1. VRAM 1024×512 como imagem de dado

- `src/hal/hal_gfx_rdp.c:70` — `static uint16_t *s_vram;` comentado como "imagem de VRAM de
  1 MiB (dado), 1024x512 halfwords".
- `hal_gfx_rdp.c:158-170,217,226,236` — `LoadImage`/`StoreImage`/`MoveImage` (`s_vram + cy*1024+cx`
  etc.) continuam lendo/escrevendo essa imagem plana, formato PSX, antes de converter pra RDP.
- `hal_gfx_rdp.c:500,537,604,694` — o caminho de desenho de sprite ainda lê `s_vram` diretamente
  (textura fonte), com cache de objetos de textura/paleta por cima (já nativo, ver README linha
  107), mas a VRAM em si segue sendo o array de 1 MiB.

## 2. Percurso da Ordering Table

- `src/psx_aot_rt.c:1430` `render_otag_rdp()` — percorre a lista ligada em formato PSX dentro de
  `g_ct_ram`: `p = ot_addr & 0xFFFFFF; tag = psx_rd32(addr); len = tag>>24; ...` (linhas
  1487-1500), decodificando por código de primitiva (`0xE0..0xE5` = modos, `0x64..0x7C` = sprites)
  e desenhando direto no RDP por entrada.
- Ganchos: `stub_clear_otag` (`:1074`), `stub_draw_otag` (`:1734`) — registrados em
  `psx_register_fn(0x800534EC, stub_clear_otag)` / `psx_register_fn(0x800536BC, stub_draw_otag)`
  (`:2517-2518`), ou seja, toda vez que o código recompilado chama `ClearOTag`/`DrawOTag`, cai
  nesse interpretador de pacotes — não existe ainda uma lista de desenho nativa gerada em tempo
  de tradução.

## 3. RAM unificada com tradução de endereço

- `src/hal/hal_native_rt.h:20-21` — `g_ct_ram[0x200000]`, bloco único de 2 MiB.
- `ct_ptr()` (`:33-38`) — toda leitura/escrita do código recompilado passa por essa função:
  máscara `addr & 0xFFE00000 == 0x80000000` (branch previsto, `__builtin_expect`), senão cai no
  caminho frio do scratchpad/I/O.
- `ct_rd8/16/32` e `ct_wr8/16/32` (`:50-107`) — cada acesso de 16/32 bits ainda faz
  `__builtin_bswap32`/swap de 16 bits (PSX é MIPS little-endian, N64 é big-endian), mais o teste
  de alinhamento. README (linha 43) já mediu o custo: ~21,5k leituras + ~11k escritas por quadro,
  ~4-5 ms/quadro estimados (ares-64, contador `CT_DIAG_MEMCOUNT`, não validado em hardware real).
- **Correção após ler o gerador (`tools/mips2native.py:178-189`)**: cada opcode `lb/lh/lw/sb/sh/sw`
  do MIPS original vira, 1 para 1, uma chamada a `ct_rd*/ct_wr*` com `{R(rs)} + {simm}` — uma
  expressão de registrador em tempo de execução, não um endereço conhecido em tempo de geração.
  Não dá para "resolver o endereço no gerador" no caso geral. O branch KSEG0-vs-scratchpad em
  `ct_ptr()` já é previsto (`__builtin_expect(..., 1)`) e `ct_rd*/ct_wr*` são `static inline`
  (inlinam no ponto de chamada); o custo real e estrutural é o **byte-swap por acesso**
  (`__builtin_bswap32`/swap de 16 bits), decorrente do PSX ser MIPS little-endian e o N64
  big-endian — isso não é uma camada de emulação a remover, é a trava de formato entre as duas
  arquiteturas. Qualquer ganho aqui exigiria uma representação diferente de RAM (ex.: sombra já
  convertida para a ordem nativa) — mudança arquitetural maior, não um patch de uma linha, e só
  pode ser proposta com medição real (`ares-test`/`wram_hash` + tempo por quadro), nunca a partir
  de suposição.

## 4. SPU como dados, mistura na CPU

- `src/hal/hal_spu.c:16-20` — `g_spu_ram[0x80000]` (512 KiB), registradores também como dados.
- Cache de blocos ADPCM decodificados (`bcache_t`, `:71-104`) já é nativo/otimizado (README
  linha 42: -33% de custo), mas a representação de base (RAM do SPU, DMA por bloco de 16 bytes em
  `:237-249`) segue sendo o layout de hardware do PSX, mixado por software na CPU — não existe
  ainda um caminho de áudio nativo (canais libdragon / RSP) substituindo a estrutura.

## Ordem sugerida de ataque (native port, função a função, sem remake/emulação)

1. OT (item 2): decompor `render_otag_rdp` em desenho nativo por chamada, mantendo paridade visual
   (requer `ares-64`/`wram_hash` para provar). Maior ganho estrutural plausível (interpretador de
   pacotes -> chamadas diretas), sem depender de reprojetar o layout de RAM.
2. VRAM (item 1): depende de 1, já que o parser de OT é quem decide quando ler `s_vram`.
3. RAM (item 3): custo real é o byte-swap por acesso (ver acima), não o branch; qualquer proposta
   de redesenho precisa de medição antes de qualquer linha de código ser escrita — maior risco de
   virar "tiro no escuro" se atacado sem protótipo medido primeiro.
4. SPU (item 4): é a Frente 3, mantido aqui só como referência cruzada.

Nenhum item acima tem native code escrito ainda nesta auditoria — só mapeamento. Toda tradução
precisa ser medida em `ares-64` (`wram_hash`/tempo por quadro) antes de promover para a main;
build do toolchain MIPS e do `ares-test` headless em andamento (ver relatório da frente).

## Achado de infraestrutura — imagem de disco PSX ausente na nuvem

O clone deste repo na nuvem **não contém** `SLUS_013.63`/`KOK.BIN`/etc. (confirmado:
`.gitignore` linha 1 — "Game data, disc images, ROMs... NEVER commit" — e busca em todo o
filesystem não encontrou `.bin`/`.iso`/`.cue` do jogo). `tools/mips2native.py` e `mips2c.py`
leem esses arquivos de `build/extracted/GAME1|GAME2/*.BIN` para gerar `build/generated/slus_aot.c`
(alvo `aot` do Makefile) — sem eles, `make aot`/`make ct64.z64` não roda aqui, mesmo com o
toolchain MIPS pronto. Isto é separado do bloqueio de toolchain (binutils/gcc/newlib, que não
depende do disco) e não é algo que uma via alternativa de rede resolva — é um ativo protegido
por direito autoral que nunca fez parte do que foi pedido para subir à nuvem. Registrado como
evidência, não como bloqueio a contornar: build/medição de ROM completo (`wram_hash` real sobre
jogo completo) só é possível nesta sessão de nuvem se o disco for enviado, ou segue dependente da
máquina do usuário com `ares-64` local. Enquanto isso, o trabalho que NÃO depende do disco segue:
toolchain, `ares-test`, auditoria estática, harness, e qualquer verificação de compilação
isolada de arquivos HAL contra o toolchain MIPS (sintaxe/tipos, sem ROM completo).
