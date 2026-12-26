# Chrono Trigger para Nintendo 64

![Versão](https://img.shields.io/badge/vers%C3%A3o-1.0.0-c8102e) ![Plataforma](https://img.shields.io/badge/plataforma-Nintendo%2064-2b2b2b) ![SDK](https://img.shields.io/badge/SDK-libdragon-e03c31)

[Português](#português) | [English](#english)

| Título | Praça de Leene | Batalha |
|---|---|---|
| ![Título](docs/media/titulo_ptbr.png) | ![Praça de Leene](docs/media/praca_leene.png) | ![Batalha](docs/media/batalha.png) |

## Português

Port nativo de **Chrono Trigger** (PlayStation, *Final Fantasy Chronicles*) para o Nintendo 64. O código do jogo é convertido de MIPS para C no computador e roda direto no console, com a [libdragon](https://github.com/DragonMinded/libdragon).

> Este repositório não contém a ROM nem os arquivos do jogo. Para compilar, você precisa do seu próprio disco (USA Rev 1, `SLUS-01363`).

### O que tem na versão 1.0.0
- **Português e inglês**, trocados no menu do título: diálogos, menus, descrições e mensagens de batalha.
- 60 quadros por segundo na feira, na floresta, no mapa e nas batalhas medidas no ares64.
- Som refeito no RSP, com o eco e o envelope do PS1. Os agudos estridentes e os chiados saíram.
- Filmes em H.264, a 320x240, sem pular quadros.
- Corrigidos: a trava na tenda da feira, a tela de nomes demorada, a volta dos filmes no modo Extras e faixas de cor errada no menu.
- Jogo e idioma salvos no cartucho.

### Imagens

| Feira do Milênio | Mapa | Itens |
|---|---|---|
| ![Feira do Milênio](docs/media/feira_do_milenio.png) | ![Mapa](docs/media/mapa_mundi.png) | ![Itens](docs/media/menu_itens.png) |

![Diálogo em português](docs/media/dialogo_ptbr.png)

### Para jogar
- Nintendo 64 com **Expansion Pak** e um flashcart, ou o emulador [ares](https://ares-emu.net/).

| Controle | No jogo |
|---|---|
| Direcional ou analógico | Andar |
| A | Confirmar e falar |
| B | Cancelar e correr |
| C cima / C esquerda | Menu |
| C direita | Mapa |
| L / R | Trocar de página e fugir da batalha |
| Start | Pausar e pular filmes |

### Para compilar
Linux ou WSL2, com `python3` (`pip install lz4`), `ffmpeg`, `make` e a libdragon (branch `preview`, commit `39d0d609`) em `/opt/libdragon`.

```bash
git clone https://github.com/Sunshinin11/Chrono-Trigger-64.git
cd Chrono-Trigger-64
# uma vez, na pasta da libdragon: git apply tools/libdragon.patch && make install
python3 tools/build_romfs.py --bin "seu_disco.bin"
python3 tools/mips2native.py
make ct64_native.z64
```

### Verificador
`tools/verificador` roda o código convertido e o original lado a lado no computador, quadro a quadro. Ele passou pelos 448 mapas com botões sorteados, em inglês e em português, sem achar diferença criada pelo port.

### Limitações
- Exige o Expansion Pak.
- Os nomes de itens, técnicas e inimigos e os textos do modo Extras continuam em inglês.
- A galeria de fotos dos mapas (modo Extras) ficou de fora por falta de espaço na ROM.

O registro técnico completo está em [docs/HISTORICO.md](docs/HISTORICO.md).

---

## English

Native port of **Chrono Trigger** (PlayStation, *Final Fantasy Chronicles*) to the Nintendo 64. The game code is converted from MIPS to C ahead of time and runs natively on the console with [libdragon](https://github.com/DragonMinded/libdragon).

> No ROM or game files here. You need your own disc (USA Rev 1, `SLUS-01363`) to build it.

### Version 1.0.0
- **English and Brazilian Portuguese**, switched on the title menu.
- 60 frames per second in the fair, forest, world map and battles measured on ares64.
- Sound rebuilt on the RSP, with the PS1 echo and envelopes.
- H.264 movies at 320x240 with no skipped frames.
- Fixed: fair tent freeze, slow name screen, return from movies in Extras, wrong colour bands in the menu.
- Game and language saved on the cartridge.

### To play
Nintendo 64 with **Expansion Pak** and a flashcart, or the [ares](https://ares-emu.net/) emulator. A confirms, B cancels and runs, C-up opens the menu, C-right shows the map, L/R change page and escape from battles, Start pauses and skips movies.

### To build
See the commands [above](#para-compilar).

### Limitations
- Requires the Expansion Pak.
- In Portuguese, item, tech and enemy names and the Extras texts stay in English.
- The map photo gallery (Extras) was left out for lack of ROM space.

Full technical log: [docs/HISTORICO.en.md](docs/HISTORICO.en.md).
