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
| **Marco 2.5 (campo nativo, em andamento)** | `ct64_native`: o campo roda como código recompilado nativo, sem emulação de PSX/SNES em runtime. As chamadas PsyQ são mapeadas nativamente (OT, `LoadImage`/`StoreImage`/`MoveImage`, pad); a VRAM é uma imagem de dados e cada sprite é convertido para CI4/CI8 no RDP, esticado de 256 para 320 px. O quarto do Crono desenha completo (~50 ms/quadro no ares-64), com polígonos planos e gouraud (`POLY_F3/F4/G3/G4`) e semi-transparência por pixel. **Falta:** texto dos diálogos, modulação de cor, páginas de 15 bpp, áudio, FMV e save | **Em andamento** |
| **Fase 3** | Batalha (`BTL`) e menu de pausa (`MENU`) | Pendente |
| **Fase 4** | Áudio: mixer `libdragon`, músicas e efeitos + reverb | Pendente |
| **Fase 5** | FMVs: encoder offline + decodificador MPEG-1/ADPCM em tempo real + Theater | Pendente |
| **Fase 6** | Extras completos + desbloqueios em SRAM | Pendente |
| **Fase 7** | Jogo completo até o final, New Game+, build a partir de clone limpo | Pendente |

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
- `EXTRA_CFLAGS="-DCT_AUDIO_OFF"` — faz o tick do sequenciador AKAO retornar cedo enquanto o áudio não existe.
- `EXTRA_CFLAGS="-DCT_BOOT_FIELD"` — pula o FMV de abertura e entra no campo (mapa `0x0002`) depois do init normal, até o FMV existir no N64.
- `CT_DIAG_OT`, `CT_DIAG_UNRES`, `CT_DIAG_CALLS` — diagnósticos opcionais de chamadas e primitivas.

## Orçamento de ROM

Veja o detalhamento (tabela de 60 MiB, mapa de chamadas do PSX e layout da RAM de 8 MB) em [docs/PHASE0_AUDIT.md](docs/PHASE0_AUDIT.md).
