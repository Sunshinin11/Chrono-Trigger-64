/* Idioma dos textos: 0 = ingles (original), 1 = portugues do Brasil.
 * Os bancos de texto da ROM.BIN (64 KB, lidos em 0x80150000) tem uma versao em portugues em rom:/lang/pt (tools/traduz.py).
 * A fonte do jogo nao tem acentos: cada letra acentuada e a letra original, lida da VRAM do jogo, com o acento desenhado por cima. */
#include <libdragon.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "hal_native_rt.h"
#include "hal.h"
#include "ct_lang.h"

#define SRAM_IDIOMA 0x1F00
uint8_t ct_lang;

void ct_lang_init(void) {
    static uint8_t b[16] __attribute__((aligned(16)));
    if (sram_detect() <= 0) return;
    sram_read(b, SRAM_IDIOMA, 16);
    if (b[0] == 'I' && b[1] == 'D' && b[2] <= 1) ct_lang = b[2];
}
void ct_lang_set(uint8_t l) {
    static uint8_t b[16] __attribute__((aligned(16)));
    ct_lang = l; memset(b, 0, sizeof b); b[0] = 'I'; b[1] = 'D'; b[2] = l;
    if (sram_detect() > 0) sram_write(b, SRAM_IDIOMA, 16);
}

int ct_lang_load(const char *path, uint32_t dst, int32_t nsect, int32_t off) {
    if (!ct_lang || dst != 0x80150000U || nsect != 32 || (off & 31) || strcmp(path, "ROM.BIN")) return -1;
    char p[40]; snprintf(p, sizeof p, "/lang/pt/b%02x.bin", (unsigned)(off / 32));
    return hal_cd_load_rom(p, dst);
}

enum { AGUDO, GRAVE, CIRC, TIL, CED };
/* codigo do texto, letra base, acento, largura; mesma ordem de ACENTOS em tools/traduz.py */
/* menu e batalha: casa da letra (tools/traduz_fix.py, AC2), na ordem de A */
static const uint8_t CASA2[] = { 92, 0, 66, 0, 72, 93, 78, 80, 81, 0, 82, 73, 94, 0, 95, 0, 83, 0, 0, 0, 0, 0 };
static const struct { uint8_t cod; char base; uint8_t ac, larg; } A[] = {
    {0xDC,'a',AGUDO,7},{0xDD,'a',CIRC,7},{0xDE,'a',TIL,7},{0xDF,'a',GRAVE,7},{0xE8,'c',CED,6},{0xEA,'e',AGUDO,7},{0xEB,'e',CIRC,7},{0xEC,'i',AGUDO,4},
    {0xED,'o',AGUDO,7},{0xEE,'o',CIRC,7},{0xEF,'o',TIL,7},{0xF2,'u',AGUDO,7},{0xF3,'A',AGUDO,7},{0xF4,'A',TIL,7},{0xF5,'E',AGUDO,6},{0xF6,'E',CIRC,6},
    {0xF7,'I',AGUDO,5},{0xF8,'O',AGUDO,7},{0xF9,'O',CIRC,7},{0xFA,'C',CED,7},{0xFB,'U',AGUDO,7},{0xFC,'A',GRAVE,7},
};
static const char *const M[4][2] = { {"...33.", "..331."}, {".33...", "..33.."}, {"..33..", ".31133"}, {".33.31", "33133."} };

/* StoreImage de 3x1 na area da fonte (960,400), celulas de 12x12: devolve a linha da letra acentuada em 'row' (ordem do PSX) */
int ct_lang_glifo(int x, int y, uint8_t *row) {
    const int bat = g_ct_pending_ovl == CT_OVL_BTL, ox = bat ? 576 : 960, oy = bat ? 192 : 400;   /* a batalha usa a copia das letras em (576,192) */
    if (x < ox || x > ox + 62 || y < oy || y >= oy + 72) return 0;
    const int c = (x - ox) / 3 + (y - oy) / 12 * 21 + 0x80, l = (y - oy) % 12, menu = g_ct_pending_ovl == CT_OVL_MENU || g_ct_pending_ovl == CT_OVL_BTL;
    if (!menu && y < 448) return 0;
    for (unsigned i = 0; i < sizeof A / sizeof A[0]; i++) {
        if (menu ? CASA2[i] + 0x80 != c || !CASA2[i] : A[i].cod != c) continue;
        const int b = A[i].base >= 'a' ? A[i].base - 'a' + 26 : A[i].base - 'A', maiu = A[i].base < 'a', bx = ox + b % 21 * 3, by = oy + b / 21 * 12;
        int lb = l;   /* maiusculas com acento em cima: a letra encolhe duas linhas */
        static const int8_t enc[12] = { -1, -1, 0, 1, 3, 4, 6, 7, 8, 9, 10, 11 };
        if (A[i].ac != CED) { if (maiu) lb = enc[l]; else if (l < 2) lb = -1; }
        if (lb >= 0) hal_gfx_store_vram(bx, by + lb, 3, 1, row); else memset(row, 0, 6);
        const char *m = NULL;
        if (A[i].ac == CED) { if (l == 8) m = "..33.."; else if (l == 9) m = ".331.."; else if (l == 10) m = "..11.."; }
        else if (l < 2) m = M[A[i].ac][l];
        if (m) for (int k = 0; k < 6; k++) if (m[k] != '.') { const int kk = (A[i].base == 'i' || A[i].base == 'I') && k > 0 ? k - 1 : k, s = (kk & 1) * 4; row[kk >> 1] = (uint8_t)((row[kk >> 1] & ~(15 << s)) | ((m[k] - '0') << s)); }
        if (!menu && ct_rd8(0x80119358U) == 7 && ct_rd8(0x80119358U + 22) == 11) ct_wr8(0x80119358U + (uint32_t)(c - 0x80), A[i].larg);   /* tabela de larguras do campo */
        return 1;
    }
    return 0;
}

/* Troca com o titulo na tela: no modulo e na imagem das letras (que o jogo mantem na RAM) grava so os bytes que diferem entre as duas
 * versoes, entao as variaveis do jogo ficam como estao. */
uint32_t ct_lang_fonte;   /* onde o jogo leu imai/read0.tim */
static int troca(const char *arq, int novo, uint32_t dst) {
    static const char *const id[2] = { "en", "pt" };
    char p[48]; uint32_t ta = 0, tb = 0; int ok = 0;
    snprintf(p, sizeof p, "/lang/%s/%s", id[!novo], arq); uint8_t *a = hal_cd_le(p, &ta);
    snprintf(p, sizeof p, "/lang/%s/%s", id[novo], arq); uint8_t *b = hal_cd_le(p, &tb);
    if (a && b && ta == tb) { ok = 1; for (uint32_t i = 0; i < ta; i++) if (a[i] != b[i] && ct_rd8(dst + i) == a[i]) ct_wr8(dst + i, b[i]); }
    free(a); free(b); return ok;
}
void ct_lang_troca(void) {
    const int novo = !ct_lang;
    if (!troca("game2/mc_read.bin", novo, 0x8009FC00U)) return;
    if (ct_lang_fonte && troca("imai/read0.tim", novo, ct_lang_fonte)) hal_gfx_load_vram_ram(896, 256, 64, 64, ct_lang_fonte + 0x40U);   /* mesmo envio do MC_READ */
    ct_lang_set((uint8_t)novo);
}

/* Menu e batalha: o jogo descomprime o modulo e o bloco de dados na RAM; quando o bloco original aparece la, entram as trocas de
 * rom:/lang/pt/{menu,btl}.fix (tools/traduz_fix.py). Chamada a cada VSync: fora disso custa uma comparacao. */
static uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
void ct_lang_vsync(void) {
    static uint32_t ea[2], ev[2], ma[2], mv[2]; static int8_t tem[2];   /* palavra do bloco de dados e palavra do modulo */
    if (!ct_lang) return;
    const int k = g_ct_pending_ovl == CT_OVL_MENU ? 0 : g_ct_pending_ovl == CT_OVL_BTL ? 1 : -1;
    if (k < 0 || tem[k] < 0 || (tem[k] && (ct_rd32(ea[k]) != ev[k] || ct_rd32(ma[k]) != mv[k]))) return;
    uint32_t n; uint8_t *b = hal_cd_le(k ? "/lang/pt/btl.fix" : "/lang/pt/menu.fix", &n);
    if (!b || be32(b) != 0x43544658U) { free(b); if (!tem[k]) tem[k] = -1; return; }
    ea[k] = be32(b + 4); ev[k] = be32(b + 8); ma[k] = be32(b + 16); mv[k] = be32(b + 20); tem[k] = 1;
    if (ct_rd32(ea[k]) == ev[k] && ct_rd32(ma[k]) == mv[k]) {
        const uint8_t *p = b + 24;
        for (uint32_t i = be32(b + 12); i; i--) { const uint32_t a = be32(p), l = be32(p + 4); p += 8; for (uint32_t q = 0; q < l; q++) ct_wr8(a + q, p[q]); p += (l + 3U) & ~3U; }
        debugf("[IDIOMA] trocas do modulo %d aplicadas\n", k);
    }
    free(b);
}
