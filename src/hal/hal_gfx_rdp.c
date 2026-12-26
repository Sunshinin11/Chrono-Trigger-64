/* hal_gfx_rdp.c - desenhista do jogo: percorre a lista de primitivas do PlayStation (OT) direto na RAM e monta os comandos do RDP num
 * buffer proprio, executado de forma assincrona (rdpq_exec). O processador nunca espera o RDP terminar o quadro.
 *
 * Texturas: a VRAM do PSX (1024x512 meias-palavras) fica numa copia unica cujos blocos (64x16 meias-palavras) sao guardados ja na
 * ordem de texels do N64 (4 ou 8 bits), entao o RDP carrega cada sprite direto dela com LOAD_TILE, sem conversao por sprite.
 * Paletas: convertidas uma vez (BGR555 -> RGBA5551) e mantidas ate a linha da VRAM mudar. */
#include "hal.h"
#include "hal_native_rt.h"
#include "../ct_state.h"
#include <libdragon.h>
#include <stdlib.h>
#include <string.h>

hal_diag_t g_hal_diag;

#define CMD_BYTES   (128 * 1024)
#define POOL_BYTES  (64 * 1024)
#define LIKELY(x)   __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)

/* ------------------------------------------------------------------ estado do quadro */
static int       s_disp_mask = 1;
static uint8_t   s_clear_r, s_clear_g, s_clear_b;
static surface_t *s_cur_disp;
static uint32_t  s_draw_t0, s_last_draw_us, s_last_wait_us;
static int       s_oy = 0, s_cliph = 240;
static float     s_xscale = 1.25f;
static int       s_xm = 1280, s_dsdx = 819;      /* x*s_xm>>8 = quartos de pixel; passo S por pixel (s5.10) */
static uint32_t  s_frame = 2;                    /* numero do quadro em montagem */
static volatile int s_inflight;                  /* quadros enviados que o RDP ainda nao terminou */

void hal_gfx_set_xscale(float s) {
    s_xscale = s; s_xm = (int)(s * 1024.0f + 0.5f); s_dsdx = (int)(1024.0f / s);
}
/* DRAWENV: o campo usa 256x224 e os menus 320x240; as 224 linhas sao centradas nas 240 da saida */
void hal_gfx_set_drawenv(int cliph) { s_cliph = (cliph >= 64 && cliph <= 240) ? cliph : 240; s_oy = (240 - s_cliph) / 2; }
void hal_gfx_set_disp_mask(int enable) { s_disp_mask = enable; }
void hal_gfx_clear_screen(uint8_t r, uint8_t g, uint8_t b) { s_clear_r = r; s_clear_g = g; s_clear_b = b; }

static void rdp_done(void *arg) { display_show((surface_t *)arg); s_inflight--; }
static void rdp_wait_all(void) { if (s_inflight) rspq_wait(); }

/* ------------------------------------------------------------------ VRAM */
static uint16_t *s_vram;
enum { VF_RAW = 0, VF_4 = 1, VF_8 = 2 };
typedef struct { uint32_t frame; uint32_t fmt; } blk_t;
static blk_t    s_blk[32][16];                    /* [linha/16][coluna/64] */
static uint32_t s_pgen[512][4];                   /* geracao por linha e quarto de linha (para as paletas) */

#define M8  0x00FF00FF00FF00FFULL
#define M4  0x0F0F0F0F0F0F0F0FULL
static inline uint16_t hw_conv(uint16_t c, int fmt) {   /* involucao: serve para ir e voltar */
    if (fmt == VF_RAW) return c;
    c = (uint16_t)((c >> 8) | (c << 8));
    if (fmt == VF_4) c = (uint16_t)(((c >> 4) & 0x0F0F) | ((c & 0x0F0F) << 4));
    return c;
}
static inline int blk_fmt(int x, int y) { return (int)s_blk[y >> 4][x >> 6].fmt; }
static inline uint16_t vram_rd(int x, int y) { return hw_conv(s_vram[y * 1024 + x], blk_fmt(x, y)); }

static void blk_convert(int by, int bx, int to) {
    blk_t *b = &s_blk[by][bx];
    int sw8 = (b->fmt == VF_RAW) != (to == VF_RAW);           /* troca de bytes */
    int sw4 = (b->fmt == VF_4) != (to == VF_4);               /* troca de nibbles */
    for (int r = 0; r < 16; r++) {
        uint64_t *d = (uint64_t *)(s_vram + (by * 16 + r) * 1024 + bx * 64);
        for (int i = 0; i < 16; i++) {
            uint64_t v = d[i];
            if (sw8) v = ((v >> 8) & M8) | ((v & M8) << 8);
            if (sw4) v = ((v >> 4) & M4) | ((v & M4) << 4);
            d[i] = v;
        }
        data_cache_hit_writeback(d, 128);
    }
    b->fmt = (uint32_t)to;
}
/* garante o bloco no formato pedido; 0 = ja usado neste quadro em outro formato (o chamador copia para o anel) */
static inline int blk_need(int by, int bx, int fmt) {
    blk_t *b = &s_blk[by][bx];
    if (UNLIKELY(b->fmt != (uint32_t)fmt)) {
        if (b->frame == s_frame) return 0;
        if (b->frame + 1 >= s_frame) rdp_wait_all();
        blk_convert(by, bx, fmt);
    }
    b->frame = s_frame;
    return 1;
}
/* antes de escrever na VRAM: o quadro em desenho no RDP nao pode estar lendo a area */
static void vram_before_write(int x, int y, int w, int h) {
    if (s_inflight)
        for (int by = y >> 4; by <= (y + h - 1) >> 4; by++)
            for (int bx = x >> 6; bx <= (x + w - 1) >> 6; bx++)
                if (s_blk[by][bx].frame + 1 >= s_frame) { rdp_wait_all(); goto ok; }
ok:
    for (int r = y; r < y + h; r++) for (int q = x >> 8; q <= (x + w - 1) >> 8; q++) s_pgen[r][q]++;
}
static int vram_rect_ok(int x, int y, int w, int h) { return s_vram && w > 0 && h > 0 && x >= 0 && y >= 0 && x + w <= 1024 && y + h <= 512; }

static void vram_alloc(void) {
    if (s_vram) return;
    s_vram = (uint16_t *)malloc_uncached_aligned(16, 1024 * 512 * 2);
    assertf(s_vram, "sem memoria para a VRAM");
    s_vram = (uint16_t *)CachedAddr(s_vram);
    memset(s_vram, 0, 1024 * 512 * 2); data_cache_hit_writeback(s_vram, 1024 * 512 * 2);
}

/* grava uma linha (origem ja em meias-palavras do PSX, lidas por rd) */
static void vram_put_row(int x, int y, int w, const uint16_t *src) {
    uint16_t *d = s_vram + y * 1024 + x;
    int i = 0;
    while (i < w) {
        int fmt = blk_fmt(x + i, y), n = 64 - ((x + i) & 63); if (n > w - i) n = w - i;
        if (fmt == VF_RAW) memcpy(d + i, src + i, (size_t)n * 2);
        else for (int k = 0; k < n; k++) d[i + k] = hw_conv(src[i + k], fmt);
        i += n;
    }
    data_cache_hit_writeback(d, (unsigned long)w * 2);
}
void hal_gfx_load_vram(int x, int y, int w, int h, const uint8_t *src_le) {
    vram_alloc();
    if (!src_le || !vram_rect_ok(x, y, w, h)) return;
    vram_before_write(x, y, w, h);
    uint16_t ln[1024];
    for (int r = 0; r < h; r++, src_le += w * 2) {
        for (int i = 0; i < w; i++) ln[i] = ct_ld16_le(src_le + i * 2);
        vram_put_row(x, y + r, w, ln);
    }
    g_hal_diag.uploads_per_frame++;
}
/* origem na RAM do PSX em palavras nativas (meia-palavra do endereco a em [a^2]): sem copia intermediaria em ordem de bytes do PSX */
void hal_gfx_load_vram_ram(int x, int y, int w, int h, uint32_t addr) {
    vram_alloc();
    if (!vram_rect_ok(x, y, w, h)) return;
    vram_before_write(x, y, w, h);
    uint16_t ln[1024];
    const uint16_t *base = (const uint16_t *)g_ct_ram;
    uint32_t o = (addr & 0x1FFFFFU) >> 1;
    if (!((o | (uint32_t)w | (uint32_t)x) & 1U) && o + (uint32_t)w * (uint32_t)h <= 0x100000U) {      /* caso comum: duas meias-palavras por vez */
        const uint32_t *p = (const uint32_t *)(const void *)(base + o);
        for (int r = 0; r < h; r++) {
            uint32_t *d = (uint32_t *)(void *)(s_vram + (y + r) * 1024 + x), *d0 = d;
            for (int i = 0; i < w; ) {
                const int fmt = blk_fmt(x + i, y + r); int m = 64 - ((x + i) & 63); if (m > w - i) m = w - i;
                i += m; m >>= 1;
                if (fmt == VF_RAW) for (; m; m--) { const uint32_t v = *p++; *d++ = (v >> 16) | (v << 16); }
                else if (fmt == VF_8) for (; m; m--) { const uint32_t v = *p++; *d++ = (v >> 24) | ((v >> 8) & 0xFF00U) | ((v << 8) & 0xFF0000U) | (v << 24); }
                else for (; m; m--) { uint32_t v = *p++; v = (v >> 24) | ((v >> 8) & 0xFF00U) | ((v << 8) & 0xFF0000U) | (v << 24); *d++ = ((v >> 4) & 0x0F0F0F0FU) | ((v & 0x0F0F0F0FU) << 4); }
            }
            data_cache_hit_writeback(d0, (unsigned long)w * 2);
        }
        g_hal_diag.uploads_per_frame++; return;
    }
    for (int r = 0; r < h; r++) {
        for (int i = 0; i < w; i++) ln[i] = base[((o + (uint32_t)i) & 0xFFFFFU) ^ 1U];
        o += (uint32_t)w;
        vram_put_row(x, y + r, w, ln);
    }
    g_hal_diag.uploads_per_frame++;
}
void hal_gfx_fill_vram(int x, int y, int w, int h, uint16_t px) {      /* ClearImage */
    vram_alloc();
    if (!vram_rect_ok(x, y, w, h)) return;
    vram_before_write(x, y, w, h);
    for (int r = y; r < y + h; r++) {
        uint16_t *d = s_vram + r * 1024 + x;
        for (int i = 0; i < w; ) {
            const uint16_t c = hw_conv(px, blk_fmt(x + i, r)); int m = 64 - ((x + i) & 63); if (m > w - i) m = w - i;
            i += m;
            for (; m && ((uintptr_t)d & 7U); m--) *d++ = c;
            const uint64_t q = c * 0x0001000100010001ULL;
            for (; m >= 4; m -= 4, d += 4) *(uint64_t __attribute__((may_alias)) *)d = q;
            for (; m; m--) *d++ = c;
        }
        data_cache_hit_writeback(s_vram + r * 1024 + x, (unsigned long)w * 2);
    }
}
void hal_gfx_store_vram(int x, int y, int w, int h, uint8_t *dst_le) {
    if (!dst_le || !vram_rect_ok(x, y, w, h)) return;
    for (int r = 0; r < h; r++, dst_le += w * 2)
        for (int i = 0; i < w; i++) { uint16_t c = vram_rd(x + i, y + r); dst_le[i * 2] = (uint8_t)c; dst_le[i * 2 + 1] = (uint8_t)(c >> 8); }
}
void hal_gfx_move_vram(int sx, int sy, int w, int h, int dx, int dy) {
    if (!vram_rect_ok(sx, sy, w, h) || !vram_rect_ok(dx, dy, w, h)) return;
    vram_before_write(dx, dy, w, h);
    uint16_t ln[1024];
    for (int r = 0; r < h; r++) {
        for (int i = 0; i < w; i++) ln[i] = vram_rd(sx + i, sy + r);
        vram_put_row(dx, dy + r, w, ln);
    }
}

/* ------------------------------------------------------------------ comandos do RDP */
static uint32_t *s_cmdbuf[2], *s_c, *s_cseg, *s_cend;
static uint8_t  *s_poolbuf[2], *s_pp, *s_pend;
static int       s_ib;
#define PUT(w) (*s_c++ = (uint32_t)(w))

/* estado do RDP no trecho atual */
static uint64_t s_som; static uint64_t s_comb; static uint32_t s_prim, s_fog, s_fill;
static int      s_pipe;                          /* algo desenhado desde o ultimo SYNC_PIPE */
static uint32_t s_tmbusy, s_tilebusy;            /* TMEM (16 blocos de textura + 16 paletas) e tiles em uso desde o ultimo SYNC */
static struct { int ok, hx, ty, n, h, m; } s_big;
static uint32_t s_tmkey[16], s_palser[16];       /* conteudo da TMEM */
static uint32_t s_tiledesc[8]; static uint32_t s_tilepal[8]; static int s_nexttile, s_lasttile;

static void seg_begin(void) {
    s_som = s_comb = ~0ULL; s_prim = s_fog = s_fill = 0xDEADBEEFu;
    s_pipe = 0; s_tmbusy = s_tilebusy = 0; s_nexttile = 0; s_lasttile = -1; s_big.ok = 0;
    memset(s_tmkey, 0xFF, sizeof s_tmkey); memset(s_palser, 0, sizeof s_palser); memset(s_tiledesc, 0, sizeof s_tiledesc);
    PUT(0xE7000000u); PUT(0); PUT(0xE6000000u); PUT(0); PUT(0xE8000000u); PUT(0);
    PUT(0xFD000000u | (2u << 19) | 1023u); PUT(PhysicalAddr(s_vram));                /* imagem de textura = a VRAM inteira, 16 bits */
    PUT(0xF9000000u); PUT(0x00000001u);                                               /* limiar do alpha compare */
    for (int t = 0; t < 7; t++) { PUT(0xF2000000u); PUT(((uint32_t)t << 24) | (0xFFCu << 12) | 0xFFCu); }
}
static void seg_flush(void) {
    if (s_c == s_cseg) return;
    PUT(0xE7000000u); PUT(0); PUT(0xE6000000u); PUT(0); PUT(0xE8000000u); PUT(0);
    unsigned long n = (unsigned long)((uint8_t *)s_c - (uint8_t *)s_cseg);
    data_cache_hit_writeback(s_cseg, n);
    rdpq_exec(s_cseg, (int)n);
    s_c = (uint32_t *)(((uintptr_t)s_c + 15) & ~(uintptr_t)15); s_cseg = s_c;        /* nunca dividir linha de cache entre trechos */
}
static __attribute__((noinline)) void cmd_full(void) {
    seg_flush(); rspq_wait();
    s_c = s_cseg = s_cmdbuf[s_ib]; seg_begin();
}
#define ROOM(words) do { if (UNLIKELY(s_c + (words) + 16 > s_cend)) cmd_full(); else if (UNLIKELY(s_c == s_cseg)) seg_begin(); } while (0)
static void *pool_get(uint32_t n) {
    n = (n + 15u) & ~15u;
    if (n > POOL_BYTES) return NULL;
    if (s_pp + n > s_pend) { if (s_c != s_cseg) seg_flush(); rspq_wait(); s_pp = s_poolbuf[s_ib]; }
    void *p = s_pp; s_pp += n; return p;
}

static inline void sync_pipe(void) { if (s_pipe) { PUT(0xE7000000u); PUT(0); s_pipe = 0; } }
static inline void set_som(uint64_t v) { if (v != s_som) { sync_pipe(); s_som = v; PUT(0xEF000000u | (uint32_t)(v >> 32)); PUT((uint32_t)v); } }
static inline void set_comb(uint64_t v) { if (v != s_comb) { sync_pipe(); s_comb = v; PUT(0xFC000000u | (uint32_t)(v >> 32)); PUT((uint32_t)v); } }
static inline void set_prim(uint32_t c) { if (c != s_prim) { sync_pipe(); s_prim = c; PUT(0xFA000000u); PUT(c); } }
static inline void set_fog(uint32_t c) { if (c != s_fog) { sync_pipe(); s_fog = c; PUT(0xF8000000u); PUT(c); } }

/* Semitransparencia do PSX (ABR 0..3). O misturador do RDP faz (P*a + M*(32-a))/32, sem soma saturada nem subtracao:
 *  ABR0 (B+F)/2: exato. ABR1 B+F e ABR3 B+F/4: (1-k)B + T, com T = F reescalado e k o menor peso que nao estoura.
 *  ABR2 B-F: B*(1-alfa), alfa = 2*media(F)/255. ids: 0 = opaco, 1..31 = peso constante, 40 = alfa do pixel. */
#define BLEND_ALPHA 40
#define CC(x) ((uint64_t)(x) & 0x00FFFFFFFFFFFFFFULL)
#define SOM_BASE   (SOM_CYCLE_1 | SOM_SAMPLE_POINT | SOM_TF0_RGB | SOM_TF1_RGB | SOM_RGBDITHER_NONE | SOM_ALPHADITHER_NONE | SOM_COVERAGE_DEST_ZAP)
#define BL_CONST   (RDPQ_BLENDER((IN_RGB, FOG_ALPHA, MEMORY_RGB, INV_MUX_ALPHA)) | SOM_BLENDING)
#define BL_ALPHA   (RDPQ_BLENDER((IN_RGB, IN_ALPHA, MEMORY_RGB, INV_MUX_ALPHA)) | SOM_BLENDING)
#define SOM_OF(x)  ((uint64_t)(x) & 0x00FFFFFFFFFF7FFFULL)
static const uint64_t K_COMB_TEX  = CC(RDPQ_COMBINER1((0, 0, 0, TEX0), (0, 0, 0, TEX0)));
static const uint64_t K_COMB_MOD  = CC(RDPQ_COMBINER1((TEX0, 0, PRIM, 0), (0, 0, 0, TEX0)));
static const uint64_t K_COMB_UP   = CC(RDPQ_COMBINER1((TEX0, 0, PRIM, TEX0), (0, 0, 0, TEX0)));
static const uint64_t K_COMB_FLAT = CC(RDPQ_COMBINER1((0, 0, 0, PRIM), (0, 0, 0, PRIM)));

static inline uint64_t blend_som(int id) { return id == 0 ? 0 : id == BLEND_ALPHA ? SOM_OF(BL_ALPHA) : SOM_OF(BL_CONST); }

/* ------------------------------------------------------------------ paletas */
typedef struct { uint32_t key, gen, frame, ser; uint8_t stp, opq, a5; } pal_t;
#define NP4 512
#define NP8 48
static pal_t s_p4[NP4], s_p8[NP8];
static uint16_t *s_pd4, *s_pd8; static uint32_t s_palseq;
static inline uint16_t rgba16(uint16_t c) { return c == 0 ? 0 : (uint16_t)(((c & 31) << 11) | (((c >> 5) & 31) << 6) | (((c >> 10) & 31) << 1) | 1); }

static __attribute__((noinline)) void pal_build(pal_t *e, uint16_t *dst, int cx, int cy, int ncol, int sel) {
    int has = 0, opq = 0, a5 = 0; uint16_t src[256];
    for (int k = 0; k < ncol; k++) src[k] = vram_rd(cx + k, cy);
    if (sel >= 4) {
        int abr = sel - 3, m = 0;
        for (int k = 0; k < ncol; k++) {
            uint16_t c = src[k]; if (!(c & 0x8000) || !(c & 0x7FFF)) continue;
            int r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31, mx = r > g ? r : g; if (b > mx) mx = b;
            mx = (mx << 3) | (mx >> 2); if (abr == 3) mx >>= 2;
            if (mx > m) m = mx;
            has = 1;
        }
        a5 = (m * 32 + 254) / 255; if (a5 < 1) a5 = 1; if (a5 > 31) a5 = 31;
        for (int k = 0; k < ncol; k++) {
            uint16_t c = src[k];
            if (!(c & 0x8000) || !(c & 0x7FFF)) { dst[k] = 0; continue; }
            int r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
            r = (r << 3) | (r >> 2); g = (g << 3) | (g >> 2); b = (b << 3) | (b >> 2);
            if (abr == 2) { int al = (r + g + b) * 2 / 3; dst[k] = (uint16_t)(al > 255 ? 255 : al); continue; }      /* IA16 */
            if (abr == 3) { r >>= 2; g >>= 2; b >>= 2; }
            r = r * 32 / a5; g = g * 32 / a5; b = b * 32 / a5;
            if (r > 255) r = 255;
            if (g > 255) g = 255;
            if (b > 255) b = 255;
            dst[k] = (uint16_t)(((r >> 3) << 11) | ((g >> 3) << 6) | ((b >> 3) << 1) | 1);
        }
    } else {
        for (int k = 0; k < ncol; k++) {
            uint16_t c = src[k];
            if (c & 0x8000) has = 1; else if (c) opq = 1;
            dst[k] = (sel && ((c >> 15) & 1) != sel - 1) ? 0 : rgba16(c);
        }
    }
    data_cache_hit_writeback(dst, (unsigned long)ncol * 2);
    e->stp = (uint8_t)has; e->opq = (uint8_t)opq; e->a5 = (uint8_t)a5; e->ser = ++s_palseq;
}
/* sel: 0 = paleta inteira, 1/2 = so as cores com STP 0/1, 4..6 = STP com ABR 1..3 */
static inline pal_t *pal_get(uint32_t clut, int mode8, int sel, uint16_t **data) {
    int cx = (int)(clut & 0x3F) << 4, cy = (int)(clut >> 6) & 0x1FF;
    uint32_t key = 0x80000000u | ((uint32_t)sel << 16) | (clut & 0x7FFF);
    uint32_t gen = s_pgen[cy][cx >> 8];
    if (mode8) { cx &= 0x3F0; if (cx + 256 > 1024) return NULL; gen += s_pgen[cy][(cx + 255) >> 8] << 8; }
    pal_t *tab = mode8 ? s_p8 : s_p4;
    uint32_t h = mode8 ? ((clut ^ (clut >> 6)) + (uint32_t)sel * 7u) % NP8 : ((clut >> 6) * 5u ^ (clut & 63) ^ (uint32_t)sel * 129u) & (NP4 - 1);
    pal_t *e = &tab[h];
    if (LIKELY(e->key == key && e->gen == gen)) { e->frame = s_frame; *data = mode8 ? s_pd8 + (h << 8) : s_pd4 + (h << 4); return e; }
    pal_t *best = NULL; uint32_t bh = 0;
    for (int i = 0; i < 4; i++) {
        uint32_t j = h + (uint32_t)i; if (j >= (mode8 ? NP8 : NP4)) j = 0;
        pal_t *q = &tab[j];
        if (q->key == key && q->gen == gen) { q->frame = s_frame; *data = mode8 ? s_pd8 + (j << 8) : s_pd4 + (j << 4); return q; }
        if (!best || q->frame < best->frame) { best = q; bh = j; }
    }
    if (best->frame == s_frame) { seg_flush(); seg_begin(); rspq_wait(); }
    else if (best->frame + 1 >= s_frame) rdp_wait_all();
    best->key = key; best->gen = gen; best->frame = s_frame;
    *data = mode8 ? s_pd8 + (bh << 8) : s_pd4 + (bh << 4);
    pal_build(best, *data, cx, cy, mode8 ? 256 : 16, sel);
    return best;
}
/* deixa a paleta na TMEM; devolve o numero da paleta (0 para 8 bits) */
static int pal_tmem(const pal_t *e, const uint16_t *data, int mode8) {
    int slot = mode8 ? 0 : (int)(e->ser & 15);
    int tem = s_palser[slot] == e->ser;
    if (mode8) for (int i = 1; tem && i < 16; i++) tem = s_palser[i] == e->ser;   /* uma paleta de 16 cores pode ter entrado no meio da de 256 */
    if (LIKELY(tem)) return slot;
    if (mode8) for (int i = 0; i < 16; i++) s_palser[i] = e->ser; else s_palser[slot] = e->ser;
    uint32_t mask = mode8 ? 0xFFFF0000u : 1u << (16 + slot);
    if (s_tmbusy & mask) { PUT(0xE6000000u); PUT(0); s_tmbusy = 0; }
    PUT(0xE8000000u); PUT(0); s_tilebusy = 0;
    PUT(0xFD000000u | (2u << 19) | 255u); PUT(PhysicalAddr(data));
    PUT(0xF5000000u | (4u << 21) | (0x100u + (uint32_t)slot * 16u)); PUT(7u << 24);          /* tile I4, como a libdragon */
    PUT(0xF0000000u); PUT((7u << 24) | ((mode8 ? 255u : 15u) << 14));
    PUT(0xFD000000u | (2u << 19) | 1023u); PUT(PhysicalAddr(s_vram));
    return slot;
}

/* ------------------------------------------------------------------ retangulos */
static const surface_t *s_off_p;
static int s_tgt, s_tdx, s_tdy, s_sx1 = 1280, s_sy1 = 960, s_sy0;     /* alvo atual, deslocamento e limites (10.2) */

static inline void tex_rect(int tile, int fx0, int fy0, int fx1, int fy1, int s, int t, int dsdx, int dtdy) {
    if (fx0 < 0) { s += (-fx0 * dsdx) >> 7; fx0 = 0; }
    if (fy0 < 0) { t += (-fy0 * dtdy) >> 7; fy0 = 0; }
    if (fx1 > 4092) fx1 = 4092;
    if (fy1 > 4092) fy1 = 4092;
    PUT(0xE4000000u | ((uint32_t)fx1 << 12) | (uint32_t)fy1);
    PUT(((uint32_t)tile << 24) | ((uint32_t)fx0 << 12) | (uint32_t)fy0);
    PUT(((uint32_t)(s & 0xFFFF) << 16) | (uint32_t)(t & 0xFFFF));
    PUT(((uint32_t)(dsdx & 0xFFFF) << 16) | (uint32_t)(dtdy & 0xFFFF));
    s_pipe = 1;
}

/* carrega [hx, hx+n) x [ty, ty+h) da VRAM na TMEM e devolve o tile pronto para desenhar */
static int tex_load(int hx, int ty, int n, int h, int line, int mode8, int pal, uint32_t altimg, int altw) {
    int words = line * h, slot, miss = 1; uint32_t mask;
    if (words <= 16 && !altimg) {
        uint32_t key = ((uint32_t)ty << 23) | ((uint32_t)hx << 13) | ((uint32_t)(h - 1) << 9) | ((uint32_t)n << 1) | (uint32_t)mode8;
        slot = ((hx >> 2) ^ (ty >> 4) ^ (ty >> 3)) & 15; mask = 1u << slot;
        if (s_tmkey[slot] == key) miss = 0; else { s_tmkey[slot] = key; if (slot < s_big.ok) s_big.ok = 0; }
    } else {
        slot = 0; int ns = (words + 15) >> 4; mask = (1u << ns) - 1u;
        if (!altimg && s_big.ok && s_big.hx == hx && s_big.ty == ty && s_big.n == n && s_big.h == h && s_big.m == mode8) miss = 0;
        else {
            for (int i = 0; i < ns; i++) s_tmkey[i] = 0xFFFFFFFFu;
            s_big.ok = altimg ? 0 : ns; s_big.hx = hx; s_big.ty = ty; s_big.n = n; s_big.h = h; s_big.m = mode8;
        }
    }
    uint32_t desc = 0xF5000000u | (2u << 21) | ((uint32_t)mode8 << 19) | ((uint32_t)line << 9) | (uint32_t)(slot << 4);
    if (miss) {
        if (s_tmbusy & mask) { PUT(0xE6000000u); PUT(0); s_tmbusy = 0; }
        PUT(0xE8000000u); PUT(0); s_tilebusy = 0;
        if (altimg) { PUT(0xFD000000u | (2u << 19) | (uint32_t)(altw - 1)); PUT(altimg); hx = 0; ty = 0; }
        PUT(0xF5000000u | (2u << 19) | ((uint32_t)line << 9) | (uint32_t)(slot << 4)); PUT(7u << 24);
        PUT(0xF4000000u | ((uint32_t)hx << 14) | ((uint32_t)ty << 2));
        PUT((7u << 24) | ((uint32_t)(hx + n - 1) << 14) | ((uint32_t)(ty + h - 1) << 2));
        if (altimg) { PUT(0xFD000000u | (2u << 19) | 1023u); PUT(PhysicalAddr(s_vram)); }
    }
    s_tmbusy |= mask | (mode8 ? 0xFFFF0000u : 1u << (16 + pal));
    int k = s_lasttile;
    if (k >= 0 && s_tiledesc[k] == desc && s_tilepal[k] == (uint32_t)pal) { s_tilebusy |= 1u << k; return k; }
    k = s_nexttile; s_nexttile = k == 6 ? 0 : k + 1;
    if (s_tilebusy & (1u << k)) { PUT(0xE8000000u); PUT(0); s_tilebusy = 0; }
    PUT(desc); PUT(((uint32_t)k << 24) | ((uint32_t)pal << 20));
    s_tiledesc[k] = desc; s_tilepal[k] = (uint32_t)pal; s_tilebusy |= 1u << k; s_lasttile = k;
    return k;
}

static void spr15(int x, int y, int u, int v, int w, int h, uint32_t tpage, uint32_t rgb, int semi);

/* sprite: textura (u,v) wt x ht no retangulo x,y,w,h; fu/fv = espelhado */
static void sprite(int x, int y, int u, int v, int w, int h, int wt, int ht, int fu, int fv, uint32_t tpage, uint32_t clut, uint32_t rgb, int semi) {
    x += s_tdx; y += s_tdy;
    int fx0 = (x * s_xm) >> 8, fx1 = ((x + w) * s_xm) >> 8, fy0 = y << 2, fy1 = (y + h) << 2;
    if (fx1 <= 0 || fy1 <= s_sy0 || fx0 >= s_sx1 || fy0 >= s_sy1) return;
    int mode = (int)(tpage >> 7) & 3;
    if (UNLIKELY(mode > 1)) { spr15(x, y, u, v, w, h, tpage, rgb, semi); return; }
    if (UNLIKELY(u + wt > 256)) { int nw = 256 - u; if (w == wt) { w = nw; fx1 = ((x + w) * s_xm) >> 8; } wt = nw; }
    if (UNLIKELY(v + ht > 256)) { int nh = 256 - v; if (h == ht) { h = nh; fy1 = (y + h) << 2; } ht = nh; }
    if (UNLIKELY(wt <= 0 || ht <= 0)) return;
    ROOM(64);
    const int sh = mode ? 1 : 2, al = mode ? 1 : 3;
    int hx = (int)(tpage & 15) * 64 + (u >> sh), n = ((u & al) + wt + al) >> sh, ty = (int)((tpage >> 4) & 1) * 256 + v;
    if (UNLIKELY(hx + n > 1024)) return;
    const int line = (n + 3) >> 2, fmt = mode ? VF_8 : VF_4;
    uint32_t alt = 0;
    for (int by = ty >> 4; by <= (ty + ht - 1) >> 4; by++)
        for (int bx = hx >> 6; bx <= (hx + n - 1) >> 6; bx++) if (UNLIKELY(!blk_need(by, bx, fmt))) alt = 1;
    if (UNLIKELY(alt)) {
        uint32_t need = (uint32_t)(line * 8 * ht) * 2u + 512u;
        if (need > POOL_BYTES) return;
        if (s_pp + need > s_pend) { seg_flush(); rspq_wait(); s_pp = s_poolbuf[s_ib]; ROOM(64); }
    }
    uint16_t *pd, *pd2 = NULL; pal_t *pe = pal_get(clut, mode, 0, &pd), *pe2 = NULL;
    if (!pe) return;
    int passes = 1, sel = 0; const int abr = (int)(tpage >> 5) & 3;
    if (semi && pe->stp) { passes = pe->opq ? 2 : 1; sel = 1;
        pe2 = pal_get(clut, mode, abr == 0 ? 2 : 3 + abr, &pd2); if (!pe2) return;
        if (passes == 2) { pe = pal_get(clut, mode, 1, &pd); if (!pe) return; }
    }

    /* cor: 0x80 = neutra; acima disso clareia ate 2x */
    uint64_t comb = K_COMB_TEX;
    if ((rgb & 0xFFFFFF) != 0x808080) {
        int r = (int)(rgb & 255), g = (int)(rgb >> 8) & 255, b = (int)(rgb >> 16) & 255;
        if (r >= 128 && g >= 128 && b >= 128) { comb = K_COMB_UP; r = (r - 128) * 2; g = (g - 128) * 2; b = (b - 128) * 2; }
        else { comb = K_COMB_MOD; r *= 2; g *= 2; b *= 2; if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255; }
        set_prim(((uint32_t)r << 24) | ((uint32_t)g << 16) | ((uint32_t)b << 8) | 255u);
    }
    set_comb(comb);
    int dsdx = s_dsdx, dtdy = 1024;
    if (UNLIKELY(w != wt)) dsdx = (wt * 4096) / (fx1 - fx0);
    if (UNLIKELY(h != ht)) dtdy = (ht * 1024) / h;
    const int rows = 256 / line;
    for (int ps = 0; ps < passes; ps++) {
        int blend = 0, ia = 0; pal_t *e = pe; uint16_t *d = pd;
        if (sel) {
            if (ps == passes - 1) { e = pe2; d = pd2; blend = abr == 0 ? 16 : abr == 2 ? BLEND_ALPHA : e->a5; ia = abr == 2; }
        }
        if (blend && blend != BLEND_ALPHA) set_fog((uint32_t)blend * 8u);
        set_som(SOM_BASE | SOM_ALPHACOMPARE_THRESHOLD | (ia ? SOM_TLUT_IA16 : SOM_TLUT_RGBA16) | blend_som(blend));
        const int pal = pal_tmem(e, d, mode);
        for (int t0 = 0; t0 < ht; t0 += rows) {
            int th = ht - t0; if (th > rows) th = rows;
            uint32_t img = 0; int iw = 0;
            if (UNLIKELY(alt)) {
                iw = line * 4; uint16_t *q = (uint16_t *)pool_get((uint32_t)(iw * 2 * th)); if (!q) return;
                for (int r = 0; r < th; r++) for (int i = 0; i < n; i++) q[r * iw + i] = hw_conv(vram_rd(hx + i, ty + t0 + r), fmt);
                data_cache_hit_writeback(q, (unsigned long)(iw * 2 * th)); img = PhysicalAddr(q);
            }
            const int k = tex_load(hx, ty + t0, n, th, line, mode, pal, img, iw);
            int ry0 = fy0, ry1 = fy1, tt = fv ? (th << 5) - 1 : 0;
            if (ht > rows) {      /* bordas em linhas inteiras da tela, e a textura comeca na fracao certa: senao a emenda le fora do pedaco */
                const int a = fv ? ht - t0 - th : t0, l0 = (a * h + ht - 1) / ht, l1 = ((a + th) * h + ht - 1) / ht;
                if (l1 <= l0) continue;
                ry0 = fy0 + l0 * 4; ry1 = fy0 + l1 * 4;
                const int f = (l0 * ht * 32) / h - a * 32; tt = fv ? tt - f : f;
            }
            const int ss = ((u & al) << 5) + (fu ? (wt << 5) - 1 : 0);
            tex_rect(k, fx0, ry0, fx1, ry1, ss, tt, fu ? -dsdx : dsdx, fv ? -dtdy : dtdy);
            if (ht > rows && UNLIKELY(s_c + 80 > s_cend)) break;
        }
    }
}

/* Soma e subtracao exatas (ABR1/2/3) para areas sem textura: o misturador do RDP nao satura, mas o combinador sim. A propria imagem do
 * quadro e carregada como textura e somada a cor (ou subtraida) no combinador, com saturacao, como no PSX. */
static const uint64_t K_COMB_ADD = CC(RDPQ_COMBINER1((1, 0, PRIM, TEX0), (0, 0, 0, 1)));
static const uint64_t K_COMB_SUB = CC(RDPQ_COMBINER1((0, PRIM, PRIM_ALPHA, TEX0), (0, 0, 0, 1)));
static void rect_arith(int fx0, int fy0, int fx1, int fy1, int r, int g, int b, int abr) {
    const surface_t *fb = s_tgt ? s_off_p : s_cur_disp;
    int x0 = (fx0 + 2) >> 2, x1 = (fx1 + 2) >> 2, y0 = fy0 >> 2; const int y1 = fy1 >> 2;
    if (abr == 3) { r >>= 2; g >>= 2; b >>= 2; }
    if (x1 <= x0 || y1 <= y0 || !(r | g | b)) return;
    if (r > 128 || g > 128 || b > 128) {      /* o combinador so satura entre -128 e 383: acima disso da a volta (imagem em negativo) */
        const int r1 = r > 128 ? 128 : r, g1 = g > 128 ? 128 : g, b1 = b > 128 ? 128 : b, op = abr == 2 ? 2 : 1;
        rect_arith(fx0, fy0, fx1, fy1, r1, g1, b1, op); rect_arith(fx0, fy0, fx1, fy1, r - r1, g - g1, b - b1, op); return;
    }
    const int w = x1 - x0, line = (w * 2 + 7) >> 3, rows = 256 / line, stride = fb->stride >> 1;
    set_som(SOM_BASE); set_comb(abr == 2 ? K_COMB_SUB : K_COMB_ADD);
    set_prim(((uint32_t)r << 24) | ((uint32_t)g << 16) | ((uint32_t)b << 8) | 255u);
    memset(s_tmkey, 0xFF, sizeof s_tmkey); s_big.ok = 0;
    for (; y0 < y1; y0 += rows) {
        const int h = y1 - y0 < rows ? y1 - y0 : rows;
        ROOM(48); if (s_comb == ~0ULL) { set_som(SOM_BASE); set_comb(abr == 2 ? K_COMB_SUB : K_COMB_ADD); set_prim(((uint32_t)r << 24) | ((uint32_t)g << 16) | ((uint32_t)b << 8) | 255u); }
        PUT(0xE7000000u); PUT(0); PUT(0xE6000000u); PUT(0); PUT(0xE8000000u); PUT(0); s_pipe = 0; s_tmbusy = 0; s_tilebusy = 0;
        PUT(0xFD000000u | (2u << 19) | (uint32_t)(stride - 1)); PUT(PhysicalAddr(fb->buffer));
        PUT(0xF5000000u | (2u << 19) | ((uint32_t)line << 9)); PUT(7u << 24);
        PUT(0xF4000000u | ((uint32_t)x0 << 14) | ((uint32_t)y0 << 2)); PUT((7u << 24) | ((uint32_t)(x1 - 1) << 14) | ((uint32_t)(y0 + h - 1) << 2));
        PUT(0xFD000000u | (2u << 19) | 1023u); PUT(PhysicalAddr(s_vram));
        PUT(0xF5000000u | (2u << 19) | ((uint32_t)line << 9)); PUT(0u);
        s_tiledesc[0] = 0; if (s_lasttile == 0) s_lasttile = -1;
        tex_rect(0, x0 << 2, y0 << 2, x1 << 2, (y0 + h) << 2, 0, 0, 1024, 1024);
        s_tmbusy = 0xFFFFu; s_tilebusy = 1u;
    }
}

static void tile(int x, int y, int w, int h, uint32_t rgb, int semi, uint32_t tpage) {
    if (w <= 0 || h <= 0) return;
    x += s_tdx; y += s_tdy;
    int fx0 = (x * s_xm) >> 8, fx1 = ((x + w) * s_xm) >> 8, fy0 = y << 2, fy1 = (y + h) << 2;
    if (fx0 < 0) fx0 = 0;
    if (fy0 < 0) fy0 = 0;
    if (fx1 > s_sx1) fx1 = s_sx1;
    if (fy1 > s_sy1) fy1 = s_sy1;
    if (fx1 <= fx0 || fy1 <= fy0) return;
    ROOM(24);
    int r = (int)(rgb & 255), g = (int)(rgb >> 8) & 255, b = (int)(rgb >> 16) & 255;
    if (s_tgt && !semi && !(rgb & 0xFFFFFF)) {      /* preto puro fora da tela = transparente ao ser usado como textura (valor 0x0000) */
        set_som(SOM_CYCLE_FILL);
        if (s_fill != 0) { sync_pipe(); s_fill = 0; PUT(0xF7000000u); PUT(0); }
        PUT(0xF6000000u | ((uint32_t)(((fx1 >> 2) - 1) << 2) << 12) | (uint32_t)(((fy1 >> 2) - 1) << 2)); PUT(((uint32_t)(fx0 & ~3) << 12) | (uint32_t)(fy0 & ~3));
        s_pipe = 1; return;
    }
    int blend = 0, al = 255;
    if (semi) {
        const int abr = (int)(tpage >> 5) & 3;
        if (abr == 0) blend = 16;
        else { rect_arith(fx0, fy0, fx1, fy1, r, g, b, abr); return; }
        if (blend != BLEND_ALPHA) set_fog((uint32_t)blend * 8u);
    }
    set_som(SOM_BASE | blend_som(blend)); set_comb(K_COMB_FLAT);
    set_prim(((uint32_t)r << 24) | ((uint32_t)g << 16) | ((uint32_t)b << 8) | (uint32_t)al);
    PUT(0xF6000000u | ((uint32_t)fx1 << 12) | (uint32_t)fy1); PUT(((uint32_t)fx0 << 12) | (uint32_t)fy0);
    s_pipe = 1;
}

/* ------------------------------------------------------------------ casos raros pela rdpq: triangulos e texturas de 15 bits */
static void rdpq_leave(void) { seg_flush(); }          /* o proximo ROOM() recomeca o trecho e o estado */

static void set_blend_id(int id) {
    if (id == 0) { rdpq_mode_blender(0); return; }
    if (id == BLEND_ALPHA) { rdpq_mode_blender(RDPQ_BLENDER((IN_RGB, IN_ALPHA, MEMORY_RGB, INV_MUX_ALPHA))); return; }
    rdpq_set_fog_color(RGBA32(0, 0, 0, id * 8));
    rdpq_mode_blender(RDPQ_BLENDER((IN_RGB, FOG_ALPHA, MEMORY_RGB, INV_MUX_ALPHA)));
}

static surface_t s_off;                                 /* composicao fora da tela (portais do tempo) */
#define OFF_MAX 128
static int s_off_ok, s_offx, s_offy, s_offw, s_offh;

static void spr15(int x, int y, int u, int v, int w, int h, uint32_t tpage, uint32_t rgb, int semi) {
    int tx0 = (int)(tpage & 15) * 64, ty0 = (int)((tpage >> 4) & 1) * 256;
    if (s_c != s_cseg) rdpq_leave();
    rdpq_set_mode_standard();
    rdpq_mode_combiner(RDPQ_COMBINER1((TEX0, 0, PRIM, 0), (0, 0, 0, TEX0)));
    rdpq_mode_alphacompare(1);
    int r = (int)(rgb & 255) * 2, g = (int)((rgb >> 8) & 255) * 2, b = (int)((rgb >> 16) & 255) * 2;
    rdpq_set_prim_color(RGBA32(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b, 255));
    if (semi) set_blend_id(16);
    for (int ty = 0; ty < h; ty += 32) for (int tx = 0; tx < w; tx += 32) {
        int tw = w - tx < 32 ? w - tx : 32, th = h - ty < 32 ? h - ty : 32;
        int ox = tx0 + u + tx - s_offx, oy = ty0 + v + ty - s_offy;
        surface_t sf;
        if (s_off_ok && ox >= 0 && oy >= 0 && ox + tw <= s_offw && oy + th <= s_offh) sf = surface_make_sub(&s_off, ox, oy, tw, th);
        else {
            int st = (tw * 2 + 7) & ~7, any = 0; uint8_t *q = (uint8_t *)pool_get((uint32_t)(st * th)); if (!q) return;
            for (int j = 0; j < th; j++) { uint16_t *d = (uint16_t *)(q + j * st);
                for (int i = 0; i < tw; i++) { uint16_t c = vram_rd((tx0 + ((u + tx + i) & 255)) & 1023, ty0 + ((v + ty + j) & 255)); any |= c; d[i] = rgba16(c); } }
            if (!any) continue;
            data_cache_hit_writeback(q, (unsigned long)(st * th));
            sf = surface_make(q, FMT_RGBA16, (uint16_t)tw, (uint16_t)th, (uint16_t)st);
        }
        rdpq_tex_upload(TILE0, &sf, NULL);
        rdpq_texture_rectangle_scaled(TILE0, (x + tx) * s_xscale, y + ty, (x + tx + tw) * s_xscale, y + ty + th, 0, 0, tw, th);
    }
}

static void poly(int nv, const int16_t *xy, const uint8_t *pc, uint32_t tpage, int semi) {
    if (semi && ((tpage >> 5) & 3) && nv == 4 && xy[0] == xy[4] && xy[2] == xy[6] && xy[1] == xy[3] && xy[5] == xy[7] && !memcmp(pc, pc + 3, 3) && !memcmp(pc + 6, pc + 9, 3)) {
        /* degrade vertical (janelas): uma faixa exata por linha */
        const int H = xy[5] - xy[1]; uint32_t last = 0; int y0 = 0;
        for (int i = 0; i <= H; i++) {
            uint32_t c = ~0u;
            if (i < H) { c = 0; for (int k = 2; k >= 0; k--) c = (c << 8) | (uint32_t)((pc[k] + (pc[6 + k] - pc[k]) * i / H) & 0xF8); }
            if (i == 0) last = c;
            else if (c != last) { if (last) tile(xy[0], xy[1] + y0, xy[2] - xy[0], i - y0, last, 1, tpage); last = c; y0 = i; }
        }
        return;
    }
    if (s_c != s_cseg) rdpq_leave();
    rdpq_set_mode_standard(); rdpq_mode_combiner(RDPQ_COMBINER_SHADE);
    /* ABR1/3 (soma): o peso de cada vertice vai no alfa e a cor vai normalizada, para que cor zero = efeito zero (senao o fundo
     * escurece onde o degrade chega a zero: a emenda no meio das janelas de dialogo). */
    const int abr = (int)(tpage >> 5) & 3; int ma = 0, mxi = 0, mxv = 0;
    if (semi) {
        for (int k = 0; k < nv; k++) for (int c = 0; c < 3; c++) if (pc[k * 3 + c] > mxv) { mxv = pc[k * 3 + c]; mxi = k; }
        if (abr && !mxv) return;
        ma = abr == 0 ? 1 : abr == 2 ? 3 : 2;
        set_blend_id(ma == 1 ? 16 : BLEND_ALPHA);
    }
    float v[4][6];
    for (int k = 0; k < nv; k++) {
        const uint8_t *q = pc + k * 3;
        v[k][0] = (xy[k * 2] + s_tdx) * s_xscale; v[k][1] = (float)(xy[k * 2 + 1] + s_tdy);
        if (ma == 3) { float a = (q[0] + q[1] + q[2]) * (2.0f / 3.0f / 255.0f); v[k][2] = v[k][3] = v[k][4] = 0; v[k][5] = a > 1 ? 1 : a; }
        else if (ma == 2) {
            int m = q[0] > q[1] ? q[0] : q[1]; if (q[2] > m) m = q[2];
            const uint8_t *z = m ? q : pc + mxi * 3; float d = 1.0f / (float)(m ? m : mxv);
            v[k][2] = z[0] * d; v[k][3] = z[1] * d; v[k][4] = z[2] * d; v[k][5] = (float)m * (abr == 3 ? 0.25f / 255.0f : 1.0f / 255.0f);
        } else { v[k][2] = q[0] / 255.0f; v[k][3] = q[1] / 255.0f; v[k][4] = q[2] / 255.0f; v[k][5] = 1; }
    }
    rdpq_triangle(&TRIFMT_SHADE, v[0], v[1], v[2]);
    if (nv == 4) rdpq_triangle(&TRIFMT_SHADE, v[1], v[2], v[3]);
}

/* quadrilatero texturizado girado (pendulo do titulo, golpes): blocos que cabem na TMEM, 2 triangulos cada */
static void tquad(const int16_t *xy, const uint8_t *uv, uint32_t tpage, uint32_t clut, uint32_t rgb, int semi) {
    int mode = (int)(tpage >> 7) & 3; if (mode > 1) return;
    int u0 = uv[0], v0 = uv[1], u1 = uv[2], v1 = uv[5], fu = 0, fv = 0;
    if (u1 < u0) { int t = u0; u0 = u1; u1 = t; fu = 1; }
    if (v1 < v0) { int t = v0; v0 = v1; v1 = t; fv = 1; }
    int W = u1 - u0 + (u1 == 255), H = v1 - v0 + (v1 == 255); if (W <= 0 || H <= 0) return;
    if (s_c != s_cseg) rdpq_leave();
    int fmt = mode ? VF_8 : VF_4, sh = mode ? 1 : 2, px = 1 << sh, tx0 = (int)(tpage & 15) * 64, ty0 = (int)((tpage >> 4) & 1) * 256;
    uint16_t *pd; pal_t *pe = pal_get(clut, mode, 0, &pd); if (!pe) return;
    s_c = s_cseg;    /* pal_get pode ter aberto um trecho vazio */
    const int abr = (int)(tpage >> 5) & 3; int two = semi && pe->stp;
    rdpq_set_mode_standard(); 
    if ((rgb & 0xFFFFFF) != 0x808080) {
        int r = (int)(rgb & 255) * 2, g = (int)((rgb >> 8) & 255) * 2, b = (int)((rgb >> 16) & 255) * 2;
        rdpq_mode_combiner(RDPQ_COMBINER1((TEX0, 0, PRIM, 0), (0, 0, 0, TEX0)));
        rdpq_set_prim_color(RGBA32(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b, 255));
    } else rdpq_mode_combiner(RDPQ_COMBINER_TEX);
    rdpq_mode_alphacompare(1);
    /* cada pedaco leva 1 texel de sobra dos vizinhos: na emenda a amostra pode cair um passo fora do pedaco */
    const int tw = mode ? 56 : 120, th = 30;
    int direto = (tx0 + (u1 >> sh)) < 1024;
    for (int by = (ty0 + v0) >> 4; direto && by <= (ty0 + v0 + H - 1) >> 4; by++)
        for (int bx = (tx0 + (u0 >> sh)) >> 6; bx <= (tx0 + (u1 >> sh)) >> 6; bx++) if (!blk_need(by, bx, fmt)) { direto = 0; break; }
    for (int ps = 0; ps <= two; ps++) {
        pal_t *e = pe; uint16_t *d = pd; int bl = 0;
        if (two) { e = pal_get(clut, mode, ps ? (abr == 0 ? 2 : 3 + abr) : 1, &d); s_c = s_cseg; if (!e) return; if (ps) bl = abr == 0 ? 16 : abr == 2 ? BLEND_ALPHA : e->a5; }
        set_blend_id(bl); rdpq_mode_tlut(bl == BLEND_ALPHA ? TLUT_IA16 : TLUT_RGBA16);
        rdpq_tex_upload_tlut(d, 0, mode ? 256 : 16);
        if (direto) rdpq_set_texture_image_raw(0, PhysicalAddr(s_vram), FMT_RGBA16, 1024, 512);
        for (int j = 0; j < H; j += th) for (int i = 0; i < W; i += tw) {
            int cw = W - i < tw ? W - i : tw, ch = H - j < th ? H - j : th, l = i > 0, su = u0 + i - l, sv = v0 + j - 1, rr = ch + 2;
            int lw = l + cw + (i + cw < W), hx = su >> sh, n = ((su & (px - 1)) + lw + px - 1) >> sh, st = (n * 2 + 7) & ~7;
            if (direto) {       /* VRAM ja no formato: a RDP le de la, sem copia */
                const int r0 = sv < v0 ? 1 : 0, r1 = sv + rr > v0 + H ? 1 : 0;
                rdpq_set_tile(TILE7, FMT_RGBA16, 0, st, NULL);
                rdpq_load_tile(TILE7, tx0 + hx, ty0 + sv + r0, tx0 + hx + n, ty0 + sv + rr - r1);
                rdpq_set_tile(TILE0, mode ? FMT_CI8 : FMT_CI4, 0, st, &(rdpq_tileparms_t){ .s.clamp = true, .t.clamp = true });
                rdpq_set_tile_size(TILE0, hx << sh, sv + r0, (hx + n) << sh, sv + rr - r1);
            } else {
            uint16_t *q = (uint16_t *)pool_get((uint32_t)(st * rr)); if (!q) return;
            for (int r = 0; r < rr; r++) {
                int sy = sv + r; if (sy < v0) sy = v0; if (sy > v0 + H - 1) sy = v0 + H - 1;
                uint16_t *o = q + r * (st >> 1); const int yy = ty0 + (sy & 255);
                for (int k = 0; k < n; ) {
                    const int xx = (tx0 + hx + k) & 1023, bf = blk_fmt(xx, yy); int m = 64 - (xx & 63); if (m > n - k) m = n - k;
                    const uint16_t *i_ = s_vram + yy * 1024 + xx;
                    if (bf == fmt) memcpy(o + k, i_, (size_t)m * 2); else for (int z = 0; z < m; z++) o[k + z] = hw_conv(hw_conv(i_[z], bf), fmt);
                    k += m;
                }
            }
            data_cache_hit_writeback(q, (unsigned long)(st * rr));
            surface_t sf = surface_make(q, mode ? FMT_CI8 : FMT_CI4, (uint16_t)(n << sh), (uint16_t)rr, (uint16_t)st);
            rdpq_tex_upload(TILE0, &sf, NULL);
            }
            float a0 = (float)i / W, a1 = (float)(i + cw) / W, b0 = (float)j / H, b1 = (float)(j + ch) / H, f = (float)((su & (px - 1)) + l);
            if (fu) { a0 = 1 - a0; a1 = 1 - a1; }
            if (fv) { b0 = 1 - b0; b1 = 1 - b1; }
            float c[4][2] = {{a0, b0}, {a1, b0}, {a0, b1}, {a1, b1}}, ff = direto ? (float)(u0 + i) : f, tt0 = direto ? (float)(v0 + j) : 1.0f, tc[4][2] = {{ff, tt0}, {ff + cw, tt0}, {ff, tt0 + ch}, {ff + cw, tt0 + ch}}, vv[4][5];
            for (int k = 0; k < 4; k++) {
                float aa = c[k][0], bb = c[k][1];
                float X = (1 - bb) * ((1 - aa) * xy[0] + aa * xy[2]) + bb * ((1 - aa) * xy[4] + aa * xy[6]);
                float Y = (1 - bb) * ((1 - aa) * xy[1] + aa * xy[3]) + bb * ((1 - aa) * xy[5] + aa * xy[7]);
                vv[k][0] = (X + s_tdx) * s_xscale; vv[k][1] = Y + s_tdy; vv[k][2] = tc[k][0]; vv[k][3] = tc[k][1]; vv[k][4] = 1;
            }
            rdpq_triangle(&TRIFMT_TEX, vv[0], vv[1], vv[2]); rdpq_triangle(&TRIFMT_TEX, vv[1], vv[2], vv[3]);
        }
    }
}

/* ------------------------------------------------------------------ alvo de desenho */
static void target_main(void) {
    if (s_tgt) { rdpq_leave(); rdpq_detach(); s_tgt = 0; }
    s_tdx = 0; s_tdy = s_oy; s_sx1 = 1280; s_sy0 = s_oy << 2; s_sy1 = (s_oy + s_cliph) << 2;
}
static int target_off(int ax, int ay, int ox, int oy, int w, int h) {
    if (w > OFF_MAX || h > OFF_MAX || w <= 0 || h <= 0) return 0;
    if (!s_off.buffer) { s_off = surface_alloc(FMT_RGBA16, OFF_MAX, OFF_MAX); if (!s_off.buffer) return 0; }
    s_off_p = &s_off;
    if (!s_tgt) { rdpq_leave(); rdpq_attach(&s_off, NULL); s_tgt = 1; }
    rdpq_set_scissor(0, 0, w, h);
    s_offx = ax; s_offy = ay; s_offw = w; s_offh = h; s_off_ok = 1;
    s_tdx = ox - ax; s_tdy = oy - ay; s_sx1 = w << 2; s_sy0 = 0; s_sy1 = h << 2;
    hal_gfx_set_xscale(1.0f);
    return 1;
}

/* Caminho rapido: sprite de 4 bits, 8x8/16x16, sem escala, cor neutra e paleta sem semitransparencia (chao, paredes, letras: quase tudo).
 * A paleta ja resolvida para o par (clut, semi) fica em s_fc; o estado do RDP so e conferido quando algo fora daqui o mudou. */
typedef struct { uint32_t key, ser; pal_t *e; } fclut_t;
static fclut_t s_fc[64];
static int fast_clut(uint32_t clut, int semi, fclut_t *f) {     /* 1 = pode ir pelo caminho rapido */
    uint16_t *d; pal_t *e = pal_get(clut, 0, 0, &d);
    if (!e || (semi && e->stp)) { f->key = 0; return 0; }
    pal_tmem(e, d, 0);
    f->key = 0x80000000u | (clut << 1) | (uint32_t)semi; f->ser = e->ser; f->e = e;
    return 1;
}
static inline __attribute__((always_inline)) int sprite_fast(uint32_t xy, uint32_t uvc, int wh, uint32_t tpage, int semi) {
    const int x = (int)(int16_t)xy + s_tdx, y = (int)(int16_t)(xy >> 16) + s_tdy;
    int fx0 = (x * s_xm) >> 8, fy0 = y << 2; const int fx1 = ((x + wh) * s_xm) >> 8, fy1 = fy0 + (wh << 2);
    if (fx1 <= 0 || fy1 <= s_sy0 || fx0 >= s_sx1 || fy0 >= s_sy1) return 1;
    const int u = (int)(uvc & 255), v = (int)(uvc >> 8) & 255;
    if ((tpage & 0x180) || (u & 3) || u + wh > 256 || v + wh > 256) return 0;
    const int hx = (int)(tpage & 15) * 64 + (u >> 2), ty = (int)(tpage & 16) * 16 + v, by = ty >> 4;
    ROOM(48);
    blk_t *b = &s_blk[by][hx >> 6];
    if (UNLIKELY(b->fmt != VF_4)) return 0;
    b->frame = s_frame;
    if (((ty + wh - 1) >> 4) != by) { b = &s_blk[by + 1][hx >> 6]; if (UNLIKELY(b->fmt != VF_4)) return 0; b->frame = s_frame; }
    const uint32_t clut = uvc >> 16, key = 0x80000000u | (clut << 1) | (uint32_t)semi;
    fclut_t *f = &s_fc[(clut ^ (clut >> 6)) & 63];
    if (UNLIKELY(f->key != key || s_palser[f->ser & 15] != f->ser)) { if (!fast_clut(clut, semi, f)) return 0; }
    const uint64_t som = SOM_BASE | SOM_ALPHACOMPARE_THRESHOLD | SOM_TLUT_RGBA16;
    if (UNLIKELY(s_som != som)) set_som(som);
    if (UNLIKELY(s_comb != K_COMB_TEX)) set_comb(K_COMB_TEX);
    const int pal = (int)(f->ser & 15), n = wh >> 2;
    const uint32_t tk = ((uint32_t)ty << 23) | ((uint32_t)hx << 13) | ((uint32_t)(wh - 1) << 9) | ((uint32_t)n << 1);
    const int slot = ((hx >> 2) ^ by ^ (ty >> 3)) & 15;
    const uint32_t desc = 0xF5000000u | (2u << 21) | (1u << 9) | (uint32_t)(slot << 4);
    uint32_t *c = s_c;
    if (s_tmkey[slot] != tk) {
        s_tmkey[slot] = tk; if (slot < s_big.ok) s_big.ok = 0;
        if (s_tmbusy & (1u << slot)) { *c++ = 0xE6000000u; *c++ = 0; s_tmbusy = 0; }
        *c++ = 0xE8000000u; *c++ = 0; s_tilebusy = 0;
        *c++ = 0xF5000000u | (2u << 19) | (1u << 9) | (uint32_t)(slot << 4); *c++ = 7u << 24;
        *c++ = 0xF4000000u | ((uint32_t)hx << 14) | ((uint32_t)ty << 2);
        *c++ = (7u << 24) | ((uint32_t)(hx + n - 1) << 14) | ((uint32_t)(ty + wh - 1) << 2);
    }
    s_tmbusy |= (1u << slot) | (1u << (16 + pal));
    int k = s_lasttile;
    if (k < 0 || s_tiledesc[k] != desc || s_tilepal[k] != (uint32_t)pal) {
        k = s_nexttile; s_nexttile = k == 6 ? 0 : k + 1;
        if (s_tilebusy & (1u << k)) { *c++ = 0xE8000000u; *c++ = 0; s_tilebusy = 0; }
        *c++ = desc; *c++ = ((uint32_t)k << 24) | ((uint32_t)pal << 20);
        s_tiledesc[k] = desc; s_tilepal[k] = (uint32_t)pal; s_lasttile = k;
    }
    s_tilebusy |= 1u << k;
    int s = 0, t = 0;
    if (fx0 < 0) { s = (-fx0 * s_dsdx) >> 7; fx0 = 0; }
    if (fy0 < 0) { t = (-fy0) << 3; fy0 = 0; }
    c[0] = 0xE4000000u | ((uint32_t)fx1 << 12) | (uint32_t)fy1;
    c[1] = ((uint32_t)k << 24) | ((uint32_t)fx0 << 12) | (uint32_t)fy0;
    c[2] = ((uint32_t)s << 16) | (uint32_t)t;
    c[3] = ((uint32_t)s_dsdx << 16) | 1024u;
    s_c = c + 4; s_pipe = 1;
    return 1;
}

/* ------------------------------------------------------------------ percurso da OT */
#define SX(w) ((int)(int16_t)(w))
#define SY(w) ((int)(int16_t)((w) >> 16))

void hal_gfx_draw_ot(uint32_t ot) {
    static uint32_t s_tpage;
    uint32_t w0 = get_ticks_us();
    while (s_inflight > 1) rspq_flush();            /* os buffers do quadro -2 precisam estar livres */
    s_cur_disp = display_get();
    s_draw_t0 = get_ticks_us(); s_last_wait_us = s_draw_t0 - w0;
    vram_alloc();
    s_frame++; memset(s_fc, 0, sizeof s_fc); s_ib ^= 1; s_off_ok = 0; s_tgt = 0;
    s_c = s_cseg = s_cmdbuf[s_ib]; s_cend = s_c + CMD_BYTES / 4; s_pp = s_poolbuf[s_ib]; s_pend = s_pp + POOL_BYTES;
    rdpq_attach(s_cur_disp, NULL);
    int n = 0;
    if (!s_disp_mask) rdpq_clear(RGBA32(0, 0, 0, 255));
    else {
        rdpq_clear(RGBA32(s_clear_r, s_clear_g, s_clear_b, 255));
        rdpq_set_scissor(0, s_oy, 320, s_oy + s_cliph);
        target_main();
        const uint8_t *ram = g_ct_ram;
        uint32_t cur = ot, tpage = s_tpage; int hide = 0, safety = 8192;
        while ((cur & 0xFFFFFF) != 0xFFFFFF && cur && --safety) {
            const uint32_t *p = (const uint32_t *)(ram + (cur & 0x1FFFFC));
            uint32_t tag = p[0], len = tag >> 24;
            cur = tag & 0xFFFFFF;
            __builtin_prefetch(ram + (cur & 0x1FFFFC));
            if (!len) continue;
            uint32_t w = p[1], code = w >> 24; const int semi = (int)(code >> 1) & 1;
            if (code >= 0xE0) {
                if (code == 0xE1) tpage = w & 0xFFFF;
                else if (code == 0xE3) {
                    /* SetDrawEnv: E3 E4 E5 E1 E2 E6 [60 cor, xy, wh] */
                    int ax = (int)(w & 0x3FF), ay = (int)(w >> 10) & 0x3FF; uint32_t e4 = p[2];
                    hide = ax >= 256;
                    if ((e4 >> 24) == 0xE4) {
                        int x2 = (int)(e4 & 0x3FF), y2 = (int)(e4 >> 10) & 0x3FF;
                        if (hide) {
                            uint32_t e5 = len >= 3 ? p[3] : 0;
                            hide = !target_off(ax, ay, (int32_t)(e5 << 21) >> 21, (int32_t)(e5 << 10) >> 21, x2 - ax + 1, y2 - ay + 1);
                        } else { target_main(); hal_gfx_set_xscale(x2 >= 299 ? 1.0f : 320.0f / (float)(x2 + 1)); }
                    }
                    if (len >= 4) tpage = p[4] & 0xFFFF;
                    if (len >= 9 && !hide) tile(SX(p[8]), SY(p[8]), SX(p[9]), SY(p[9]), p[7], 0, 0);
                }
                continue;
            }
            if (hide) continue;
            n++;
            switch (code & 0xFC) {
            case 0x64: case 0x74: case 0x7C: {
                int sw, shh;
                if ((w & 0xFFFFFF) == 0x808080 || (code & 1)) {
                    if ((code & 0xFC) == 0x7C || ((code & 0xFC) == 0x64 && p[4] == 0x00100010u)) { if (sprite_fast(p[2], p[3], 16, tpage, semi)) break; }
                    else if ((code & 0xFC) == 0x74 || p[4] == 0x00080008u) { if (sprite_fast(p[2], p[3], 8, tpage, semi)) break; }
                }
                if ((code & 0xFC) == 0x64) { sw = SX(p[4]); shh = SY(p[4]); } else sw = shh = (code & 0xFC) == 0x7C ? 16 : 8;
                if (sw > 0 && shh > 0)
                    sprite(SX(p[2]), SY(p[2]), (int)(p[3] & 255), (int)(p[3] >> 8) & 255, sw, shh, sw, shh, 0, 0, tpage, p[3] >> 16, (code & 1) ? 0x808080u : w, semi);
                break; }
            case 0x60: tile(SX(p[2]), SY(p[2]), SX(p[3]), SY(p[3]), w, semi, tpage); break;
            case 0x68: tile(SX(p[2]), SY(p[2]), 1, 1, w, semi, tpage); break;
            case 0x70: tile(SX(p[2]), SY(p[2]), 8, 8, w, semi, tpage); break;
            case 0x78: tile(SX(p[2]), SY(p[2]), 16, 16, w, semi, tpage); break;
            case 0x2C: {
                /* POLY_FT4: retangulo alinhado (com espelho/escala) ou quadrilatero girado. Tambem define a pagina atual (GP0) */
                int x0 = SX(p[2]), y0 = SY(p[2]), x1 = SX(p[4]), y1 = SY(p[4]), x2 = SX(p[6]), y2 = SY(p[6]), x3 = SX(p[8]), y3 = SY(p[8]);
                uint32_t tp = p[5] >> 16, rgb = (code & 1) ? 0x808080u : w;
                int u0 = (int)(p[3] & 255), v0 = (int)(p[3] >> 8) & 255, u1 = (int)(p[5] & 255), v1 = (int)(p[5] >> 8) & 255, u2 = (int)(p[7] & 255), v2 = (int)(p[7] >> 8) & 255;
                if (x0 == x2 && x1 == x3 && y0 == y1 && y2 == y3 && x1 != x0 && y2 != y0 && u0 == u2 && v0 == v1) {
                    int W = x1 - x0, H = y2 - y0, du = u1 - u0, dv = v2 - v0;
                    if (W < 0) { x0 = x1; W = -W; int t = u0; u0 = u1; u1 = t; du = -du; }
                    if (H < 0) { y0 = y2; H = -H; int t = v0; v0 = v2; v2 = t; dv = -dv; }
                    int fu = du < 0, fv = dv < 0, wt = fu ? -du : du, ht = fv ? -dv : dv, u = fu ? u1 : u0, v = fv ? v2 : v0;
                    if (wt == W - 1 || (!fu && u + wt == 255)) wt++;                 /* canto direito inclusivo */
                    if (ht == H - 1 || (!fv && v + ht == 255)) ht++;
                    if (fu && wt == W && (fu ? -du : du) == W) u++;         /* espelhado: amostra u0-1 .. u1 */
                    if (fv && ht == H && (fv ? -dv : dv) == H) v++;
                    if (wt > 0 && ht > 0) sprite(x0, y0, u, v, W, H, wt, ht, fu, fv, tp, p[3] >> 16, rgb, semi);
                } else {
                    int16_t xy[8] = { (int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1, (int16_t)x2, (int16_t)y2, (int16_t)x3, (int16_t)y3 };
                    uint8_t uv[8] = { (uint8_t)u0, (uint8_t)v0, (uint8_t)u1, (uint8_t)v1, (uint8_t)u2, (uint8_t)v2, 0, 0 };
                    tquad(xy, uv, tp, p[3] >> 16, rgb, semi);
                }
                break; }
            case 0x20: case 0x28: case 0x30: case 0x38: {
                int go = (code & 0x10) != 0, nv = (code & 8) ? 4 : 3; int16_t xy[8]; uint8_t c[12];
                for (int k = 0; k < nv; k++) {
                    uint32_t cw = go ? p[1 + 2 * k] : w, pw = go ? p[2 + 2 * k] : p[2 + k];
                    c[k * 3] = (uint8_t)cw; c[k * 3 + 1] = (uint8_t)(cw >> 8); c[k * 3 + 2] = (uint8_t)(cw >> 16);
                    xy[k * 2] = (int16_t)pw; xy[k * 2 + 1] = (int16_t)(pw >> 16);
                }
                poly(nv, xy, c, tpage, semi);
                break; }
            default: break;
            }
        }
        s_tpage = tpage;
        if (s_tgt) { rdpq_leave(); rdpq_detach(); s_tgt = 0; }
        rdpq_leave();
    }
    s_inflight++;
    rdpq_detach_cb(rdp_done, s_cur_disp);
    rspq_flush();
    s_last_draw_us = get_ticks_us() - s_draw_t0;
    g_hal_diag.prims_per_frame = (uint32_t)n;
}

/* ------------------------------------------------------------------ vida util */
static void bufs_alloc(void) {
    for (int i = 0; i < 2; i++) {
        if (!s_cmdbuf[i]) s_cmdbuf[i] = (uint32_t *)CachedAddr(malloc_uncached_aligned(16, CMD_BYTES));
        if (!s_poolbuf[i]) s_poolbuf[i] = (uint8_t *)CachedAddr(malloc_uncached_aligned(16, POOL_BYTES));
    }
    if (!s_pd4) s_pd4 = (uint16_t *)CachedAddr(malloc_uncached_aligned(16, NP4 * 32));
    if (!s_pd8) s_pd8 = (uint16_t *)CachedAddr(malloc_uncached_aligned(16, NP8 * 512));
    memset(s_p4, 0, sizeof s_p4); memset(s_p8, 0, sizeof s_p8);
}
void hal_gfx_init(void) { vram_alloc(); bufs_alloc(); memset(&g_hal_diag, 0, sizeof g_hal_diag); }
/* os videos precisam de memoria: devolve os buffers ao heap e recria depois */
void hal_gfx_suspend(void) {
    rspq_wait();
    for (int i = 0; i < 2; i++) {
        if (s_cmdbuf[i]) { free_uncached(UncachedAddr(s_cmdbuf[i])); s_cmdbuf[i] = NULL; }
        if (s_poolbuf[i]) { free_uncached(UncachedAddr(s_poolbuf[i])); s_poolbuf[i] = NULL; }
    }
    if (s_pd4) { free_uncached(UncachedAddr(s_pd4)); s_pd4 = NULL; }
    if (s_pd8) { free_uncached(UncachedAddr(s_pd8)); s_pd8 = NULL; }
    if (s_off.buffer) { surface_free(&s_off); memset(&s_off, 0, sizeof s_off); }
}
void hal_gfx_resume(void) { bufs_alloc(); }

uint32_t hal_gfx_last_draw_us(void) { return s_last_draw_us; }
uint32_t hal_gfx_last_wait_us(void) { return s_last_wait_us; }
uint32_t hal_vsync(int mode) { (void)mode; g_ct.vblank_count++; return g_ct.vblank_count; }

void hal_diag_update(uint32_t logic_us, uint32_t draw_us) {
    uint32_t total_us = logic_us + draw_us;
    g_hal_diag.frames++;
    g_hal_diag.logic_us = logic_us;
    g_hal_diag.draw_us = draw_us;
    g_hal_diag.total_us = total_us;
    g_hal_diag.sum_total_us += total_us;
    g_hal_diag.win_logic_us += logic_us;
    g_hal_diag.win_draw_us += draw_us;
    if (total_us > g_hal_diag.worst_us) {
        g_hal_diag.worst_us = total_us;
    }
    if (total_us > 16700) {
        g_hal_diag.over16_count++;
    }
}

void hal_diag_print(void) {
    if (g_hal_diag.frames == 0) return;
    uint32_t avg_us = (uint32_t)(g_hal_diag.sum_total_us / g_hal_diag.frames);
    debugf("[WIN] f=%lu logic=%.2f draw=%.2f sum=%.2f\n", (unsigned long)g_hal_diag.frames,
           g_hal_diag.win_logic_us / 60000.0, g_hal_diag.win_draw_us / 60000.0, (g_hal_diag.win_logic_us + g_hal_diag.win_draw_us) / 60000.0);
    g_hal_diag.win_logic_us = g_hal_diag.win_draw_us = 0;
    debugf("[NATIVE_DIAG] frames=%lu avg=%.2fms worst=%.2fms over16=%lu logic=%.2fms draw=%.2fms prims=%lu uploads=%lu wram_hash=%08lX\n",
           (unsigned long)g_hal_diag.frames,
           avg_us / 1000.0,
           g_hal_diag.worst_us / 1000.0,
           (unsigned long)g_hal_diag.over16_count,
           g_hal_diag.logic_us / 1000.0,
           g_hal_diag.draw_us / 1000.0,
           (unsigned long)g_hal_diag.prims_per_frame,
           (unsigned long)g_hal_diag.uploads_per_frame,
           (unsigned long)g_hal_diag.wram_hash);
}
