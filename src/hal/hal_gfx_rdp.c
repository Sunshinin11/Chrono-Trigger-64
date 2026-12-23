#ifndef CT_LEAN_PAD
#define CT_LEAN_PAD 1   /* 1 = caminho enxuto tambem com stride preenchido (largura nao multipla de 8/16); 0 = referencia */
#endif
#ifndef CT_TEX_GENERIC
#define CT_TEX_GENERIC 0   /* 1 = usa rdpq_tex_upload da libdragon (referencia para comparar pixels) */
#endif
#ifndef CT_REPEAT
#define CT_REPEAT 1        /* 0 = sem fusao por repeticao (referencia para paridade) */
#endif
#ifndef CT_RECT_FLOAT
#define CT_RECT_FLOAT 0   /* 1 = retangulo pela libdragon (float/divisao), so para A/B de medicao */
#endif
#include "hal.h"
#include "../ct_state.h"
#include <libdragon.h>
#include <stdlib.h>
#include <string.h>

#define MAX_HAL_TPAGES 32
#define MAX_HAL_CLUTS  128
#define MAX_HAL_PRIMS  2048
/* O jogo desenha em 256 px de largura (resolucao SNES); o N64 sai em 320: estica em x por 1.25 */
/* O campo desenha numa area de 256 px (coordenadas do SNES) que a TV estica; telas feitas em 320 px (logo,
 * titulo) nao podem ser esticadas. A largura vem do comando E4 (area de desenho) no inicio de cada quadro. */
static float s_xscale = 1.25f;
#define HAL_XSCALE s_xscale
void hal_gfx_set_xscale(float s) { s_xscale = s; }
/* DRAWENV do jogo (PutDrawEnv): o campo usa area 256x224 (clip.h = 224) e menus 320x240. As linhas 0..clip.h-1 sao a imagem inteira
 * (medido: o mapa-mundi cobre ate 240-s linhas, s = rolagem 0..15, entao so a janela 0..223 esta sempre coberta; o resto e sobra de
 * tiles e antes aparecia como faixa preta irregular embaixo). A TV centra as 224 linhas nas 240: desloca (240-clip.h)/2 e recorta. */
static int s_oy = 0, s_cliph = 240;
void hal_gfx_set_drawenv(int cliph) { s_cliph = (cliph >= 64 && cliph <= 240) ? cliph : 240; s_oy = (240 - s_cliph) / 2; }

typedef enum {
    PRIM_SPRT = 0,
    PRIM_TILE = 1,
    PRIM_POLY = 2,
} hal_prim_type_t;

typedef struct {
    hal_prim_type_t type;
    int16_t  x, y, w, h;
    uint8_t  u, v;
    uint16_t tpage;
    uint16_t clut;
    uint8_t  r, g, b;
    uint8_t  semi_trans;
    int16_t  z_order;
    uint16_t seq;
    uint8_t  nv;
    int16_t  px[4], py[4];
    uint8_t  pc[4][3];
    uint8_t  tex;                 /* POLY_FT4 texturizado (girado) */
    uint8_t  pu[4], pv[4];
    uint8_t  rw, rh;              /* sprite de textura repetida: tamanho do bloco-base (0 = nao e repeticao); w,h = area total */
} hal_prim_t;

hal_diag_t g_hal_diag;

static hal_prim_t  s_prims[MAX_HAL_PRIMS];
static int         s_prim_count = 0;
static int         s_disp_mask = 1;
static uint8_t     s_clear_r = 0, s_clear_g = 0, s_clear_b = 0;
static surface_t  *s_cur_disp = NULL;
static rdpq_font_t *s_dbg_font = NULL;
static uint32_t    s_draw_t0 = 0;
static uint32_t    s_last_draw_us = 0;
static uint32_t    s_last_wait_us = 0;

static inline uint16_t bgr555_to_rgba5551(uint16_t c) {
    if (c == 0) return 0x0000;
    uint16_t r = (c & 0x001F);
    uint16_t g = (c >> 5) & 0x001F;
    uint16_t b = (c >> 10) & 0x001F;
    return (uint16_t)((r << 11) | (g << 6) | (b << 1) | 0x0001);
}

static uint16_t *s_vram;          /* imagem de VRAM de 1 MiB (dado), 1024x512 halfwords */
static uint8_t  *s_pool;          /* anel de texturas/paletas convertidas, por frame */
static uint32_t  s_pool_off;
#define POOL_SIZE (384 * 1024)
#define TC_ENTRIES 1024
#define TC_SLOT 256
typedef struct { uint64_t key; uint32_t gen; uint32_t frame; } tc_entry_t;
static uint32_t s_tc_frame = 1;
#ifdef CT_DIAG_RDP
static uint32_t g_nfill, g_tfill, g_trect, g_tup, g_nup, g_ntr, g_tpal, g_npal, g_tsp, g_nsp, g_nmerge, g_ttile, g_ntile, g_tpoly, g_npoly;
#define DIAG_NF g_nfill++
#define DIAG_NP g_npal++
#define DIAG_NPOLY g_npoly++
#define DIAG_QS g_nqsort++
#define DIAG_NTILE g_ntile++
static uint32_t g_nhit, g_nhitsw, g_nreuse, g_nqsort, s_seen_key[512], s_seen_frame[512];
#define g_nsp_inc() (g_nsp++)
#define g_nmerge_inc() (g_nmerge++)
#define DIAG_T(v) uint32_t v = TICKS_READ()
#define DIAG_ACC(acc, v) (acc += TICKS_READ() - (v))
#else
#define DIAG_NF (void)0
#define DIAG_NP (void)0
#define DIAG_NPOLY (void)0
#define DIAG_QS (void)0
#define DIAG_NTILE (void)0
#define g_nsp_inc() ((void)0)
#define g_nmerge_inc() ((void)0)
#define DIAG_T(v) (void)0
#define DIAG_ACC(acc, v) (void)0
#endif
static tc_entry_t s_tc[TC_ENTRIES];
static tc_entry_t s_tc2[64];             /* nivel 2: pedacos grandes (ate 2 KiB), ex.: janelas */
static uint8_t   *s_tc2_buf;
static uint8_t   *s_tc_buf;               /* TC_ENTRIES * TC_SLOT, memoria uncached */
static uint32_t   s_page_gen[32] = {1};   /* geracao por pagina de textura (64 hw x 256 linhas) */
static uint16_t  s_dirty_gen = 1; /* muda a cada LoadImage/MoveImage (so para o cache de configuracao de textura) */

/* Objetos de paleta nativos: CLUT do PSX (BGR555) convertida UMA vez para RGBA5551 do RDP (formato do TLUT) e mantida entre
 * quadros. Invalidada por escrita: cada LoadImage/MoveImage incrementa a geracao das linhas de VRAM que toca (s_row_gen);
 * o objeto guarda a geracao da linha da CLUT. A leitura de volta (StoreImage) continua na imagem s_vram. */
#define PAL_ENTRIES 128
typedef struct { uint32_t key; uint32_t rowgen; uint32_t frame; uint8_t stp; uint8_t a5; } pal_obj_t;
static int s_semi_a5;                     /* a5 (peso 0..31 da cor nova) da ultima paleta semi (sel >= 4) devolvida por pal_get */
static pal_obj_t s_pal[PAL_ENTRIES];
static uint16_t *s_pal_buf;               /* PAL_ENTRIES * 256 halfwords, memoria uncached */
static uint32_t  s_row_gen[512];

static void *pool_alloc(uint32_t n) {
    n = (n + 15U) & ~15U;
    if (s_pool_off + n > POOL_SIZE) return NULL;
    void *p = s_pool + s_pool_off;
    s_pool_off += n;
    return p;
}

static inline void bump_rows(int y, int h) { for (int r = y; r < y + h && r < 512; r++) s_row_gen[r]++; }

/* Devolve a paleta pronta para o TLUT. sel: -1 = toda, 0/1 = so as cores com bit STP igual a sel (as outras ficam transparentes).
 * *stp (opcional) = alguma cor (alem da 0) tem o bit STP. Objeto persistente; se o slot esta em uso neste quadro por outra
 * paleta (o RDP ainda pode le-lo), usa o anel do quadro sem registrar. */
static const uint16_t *pal_get(int cx, int cy, int mode, int sel, int *stp) {
    int ncol = mode ? 256 : 16;
    uint32_t key = 0x80000000u | ((uint32_t)(sel + 1) << 28) | ((uint32_t)cy << 12) | ((uint32_t)cx << 1) | (uint32_t)mode;
    pal_obj_t *e = &s_pal[(key * 2654435761u) >> 25];
    uint16_t *dst;
    if (s_pal_buf && e->key == key && e->rowgen == s_row_gen[cy]) { e->frame = s_tc_frame; if (stp) *stp = e->stp; s_semi_a5 = e->a5; return s_pal_buf + (e - s_pal) * 256; }
    int reg = s_pal_buf && e->frame != s_tc_frame;
    dst = reg ? s_pal_buf + (e - s_pal) * 256 : (uint16_t *)pool_alloc(ncol * 2);
    if (!dst) return NULL;
    const uint16_t *src = s_vram + cy * 1024 + cx;
    int has = 0, a5 = 0;
    if (sel >= 4) {
        /* ABR 1/2/3 so com os texels STP (preto STP = F 0: B+0, B-0, B+0/4 nao alteram o fundo -> transparente).
         * ABR1 (B+F) e ABR3 (B+F/4): o blender do RDP so faz (P*a + M*(32-a))/32 (sem soma saturada: B+F estoura e da a volta a 0),
         * entao desenha (1-k)B + T com T = F (ou F/4) e k = a5/32 o MENOR possivel que deixa T caber em 8 bits (k >= max(T)/255):
         * a paleta ja guarda T*32/a5 (sem estouro, erro de arredondamento <= 1 nivel de 8 bits). ABR2 (B-F): o RDP nao tem
         * coeficiente negativo; aproxima por B*(1-alfa) com alfa = 2*media(F)/255 (preto na cor, alfa por texel na paleta IA16). */
        int abr = sel - 3, m = 0;
        for (int k = 1; k < ncol; k++) {
            uint16_t c = src[k];
            if (!(c & 0x8000) || !(c & 0x7FFF)) continue;
            int r = (c & 31), g = (c >> 5) & 31, b = (c >> 10) & 31;
            int mx = r > g ? r : g; if (b > mx) mx = b;
            mx = (mx << 3) | (mx >> 2);
            if (abr == 3) mx >>= 2;
            if (mx > m) m = mx;
            has = 1;
        }
        a5 = (m * 32 + 254) / 255; if (a5 < 1) a5 = 1; if (a5 > 31) a5 = 31;
        for (int k = 0; k < ncol; k++) {
            uint16_t c = src[k];
            if (k == 0 || !(c & 0x8000) || !(c & 0x7FFF)) { dst[k] = 0; continue; }
            int r = (c & 31), g = (c >> 5) & 31, b = (c >> 10) & 31;
            r = (r << 3) | (r >> 2); g = (g << 3) | (g >> 2); b = (b << 3) | (b >> 2);
            if (abr == 2) { int al = (r + g + b) * 2 / 3; if (al > 255) al = 255; dst[k] = (uint16_t)al; continue; }   /* IA16: I=0, A */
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
        if (k && (c & 0x8000)) has = 1;
        dst[k] = (sel >= 0 && ((c >> 15) & 1) != sel) ? 0 : bgr555_to_rgba5551(c);
    }
    }
    if (reg) { e->key = key; e->rowgen = s_row_gen[cy]; e->frame = s_tc_frame; e->stp = (uint8_t)has; e->a5 = (uint8_t)a5; }
    if (stp) *stp = has;
    s_semi_a5 = a5;
    return dst;
}

static void bump_pages(int x, int y, int w, int h) {
    bump_rows(y, h);
    for (int py = y / 256; py <= (y + h - 1) / 256 && py < 2; py++)
        for (int px = x / 64; px <= (x + w - 1) / 64 && px < 16; px++) s_page_gen[py * 16 + px]++;
}

void hal_gfx_load_vram(int x, int y, int w, int h, const uint8_t *src_le) {
    if (!s_vram) s_vram = (uint16_t *)calloc(1024 * 512, 2);
    if (!s_vram || !src_le || w <= 0 || h <= 0 || x < 0 || y < 0 || x + w > 1024 || y + h > 512) { return; }
    for (int row = 0; row < h; row++) {
        uint16_t *d = s_vram + (y + row) * 1024 + x;
        const uint8_t *sr = src_le + (size_t)row * w * 2;
        for (int i = 0; i < w; i++) d[i] = ct_ld16_le(sr + i * 2);
    }
    s_dirty_gen++; bump_pages(x, y, w, h);
    g_hal_diag.uploads_per_frame++;
}

void hal_gfx_init(void) {
    if (!s_vram) s_vram = (uint16_t *)calloc(1024 * 512, 2);
    if (!s_pool) s_pool = (uint8_t *)malloc_uncached_aligned(16, POOL_SIZE);
    if (!s_tc_buf) s_tc_buf = (uint8_t *)malloc_uncached_aligned(16, TC_ENTRIES * TC_SLOT);
    if (!s_tc2_buf) s_tc2_buf = (uint8_t *)malloc_uncached_aligned(16, 64 * 2048);
    if (!s_pal_buf) s_pal_buf = (uint16_t *)malloc_uncached_aligned(16, PAL_ENTRIES * 512);
    memset(s_pal, 0, sizeof(s_pal));
    for (int i = 0; i < 32; i++) s_page_gen[i] = 1;
    memset(&g_hal_diag, 0, sizeof(g_hal_diag));
    s_prim_count = 0;
#ifdef CT_DIAG_HUD   /* HUD de depuracao: so desenvolvimento, desligado por padrao */
    if (!s_dbg_font) {
        s_dbg_font = rdpq_font_load_builtin(FONT_BUILTIN_DEBUG_MONO);
        if (s_dbg_font) {
            rdpq_text_register_font(1, s_dbg_font);
        }
    }
#endif
}

/* Cutscenes precisam de memoria: o anel de texturas e os caches (~768 KiB) sao devolvidos ao heap durante
 * o video e recriados depois; os caches sao invalidados (as chaves apontavam para buffers que se foram). */
#ifdef CT_DIAG_OVLHEAP
extern void *sbrk(long);
void hal_gfx_diag_ptrs(void) { debugf("[OVLHEAP] vram=%p pool=%p tc=%p tc2=%p pal=%p sbrk0=%lx\n", (void *)s_vram, (void *)s_pool, (void *)s_tc_buf, (void *)s_tc2_buf, (void *)s_pal_buf, (unsigned long)(uintptr_t)sbrk(0)); }
#endif
void hal_gfx_suspend(void) {
    rspq_wait();
    if (s_pool)    { free_uncached(s_pool);    s_pool = NULL; }
    if (s_tc_buf)  { free_uncached(s_tc_buf);  s_tc_buf = NULL; }
    if (s_tc2_buf) { free_uncached(s_tc2_buf); s_tc2_buf = NULL; }
    if (s_pal_buf) { free_uncached(s_pal_buf); s_pal_buf = NULL; }
}

void hal_gfx_resume(void) {
    s_pool = (uint8_t *)malloc_uncached_aligned(16, POOL_SIZE);
    s_tc_buf = (uint8_t *)malloc_uncached_aligned(16, TC_ENTRIES * TC_SLOT);
    s_tc2_buf = (uint8_t *)malloc_uncached_aligned(16, 64 * 2048);
    s_pal_buf = (uint16_t *)malloc_uncached_aligned(16, PAL_ENTRIES * 512);
    memset(s_tc, 0, sizeof(s_tc)); memset(s_tc2, 0, sizeof(s_tc2)); memset(s_pal, 0, sizeof(s_pal));
    s_dirty_gen++;
}

void hal_gfx_set_disp_mask(int enable) {
    s_disp_mask = enable;
}

void hal_gfx_clear_screen(uint8_t r, uint8_t g, uint8_t b) {
    s_clear_r = r;
    s_clear_g = g;
    s_clear_b = b;
}

void hal_gfx_store_vram(int x, int y, int w, int h, uint8_t *dst_le) {
    if (!s_vram || !dst_le || w <= 0 || h <= 0 || x < 0 || y < 0 || x + w > 1024 || y + h > 512) return;
    for (int row = 0; row < h; row++) {
        const uint16_t *sp = s_vram + (y + row) * 1024 + x;
        uint8_t *d = dst_le + (size_t)row * w * 2;
        for (int i = 0; i < w; i++) { d[i * 2] = (uint8_t)sp[i]; d[i * 2 + 1] = (uint8_t)(sp[i] >> 8); }
    }
}

void hal_gfx_move_vram(int sx, int sy, int w, int h, int dx, int dy) {
    if (!s_vram || w <= 0 || h <= 0 || sx < 0 || sy < 0 || dx < 0 || dy < 0 ||
        sx + w > 1024 || sy + h > 512 || dx + w > 1024 || dy + h > 512) return;
    for (int row = 0; row < h; row++)
        memmove(s_vram + (dy + row) * 1024 + dx, s_vram + (sy + row) * 1024 + sx, (size_t)w * 2);
    s_dirty_gen++; bump_pages(dx, dy, w, h);
}

void hal_gfx_begin_frame(void) {
    s_tc_frame++;
    { static int once=0; if(!once){once=1; heap_stats_t hs; sys_get_heap_stats(&hs); debugf("[HEAP] memsize=%d total=%d used=%d\n", get_memory_size(), hs.total, hs.used);} }
    if (!s_vram) s_vram = (uint16_t *)calloc(1024 * 512, 2);
    if (!s_pool) s_pool = (uint8_t *)malloc_uncached_aligned(16, POOL_SIZE);
    s_prim_count = 0;
    s_pool_off = 0;
    g_hal_diag.uploads_per_frame = 0;
}

/* profundidade da busca de fusao: cai para 2 quando nao ha fusoes ha 48 sprites (cena de tiles/campo) e volta a 16 ao achar uma; a cada 8 chamadas ainda varre tudo para detectar o retorno. Fusao e so otimizacao. */
static int s_scan_miss;
void hal_gfx_draw_sprt(int16_t x, int16_t y, uint8_t u, uint8_t v,
                       int16_t w, int16_t h, uint16_t tpage, uint16_t clut,
                       uint8_t r, uint8_t g, uint8_t b, int semi_trans, int z_order) {
    if (s_prim_count >= MAX_HAL_PRIMS || w <= 0 || h <= 0) return;
    y = (int16_t)(y + s_oy);
    DIAG_T(t_sp); g_nsp_inc();
#ifdef CT_DIAG_MERGE
    { extern uint32_t g_ct_dbg_frames; static int n; if (g_ct_dbg_frames == 1100 && n++ >= 300 && n < 340) debugf("[SP] x=%d y=%d u=%d v=%d w=%d h=%d tp=%04X cl=%04X rgb=%d,%d,%d semi=%d\n", x, y, u, v, w, h, tpage, clut, r, g, b, semi_trans); }
#endif
    /* So em telas de 320 px (escala x = 1,0): com 1,25 o passo S truncado (819/1024) acumula e muda 1 texel por bloco (176 px diferentes medidos no campo), entao la nao funde. Repeticao: blocos identicos (mesmo u,v,tamanho 8/16/32) lado a lado ou empilhados viram UMA primitiva com a textura em
     * wrap no TMEM (o RDP repete o bloco; o jogo desenha janelas/fundos assim, bloco a bloco). So olha o ultimo prim (nada entre). */
    int rep_ok = (CT_REPEAT && s_xscale == 1.0f && (w == 8 || w == 16 || w == 32) && (h == 8 || h == 16 || h == 32));
    if (rep_ok && s_prim_count > 0) {
        hal_prim_t *q = &s_prims[s_prim_count - 1];
        if (q->type == PRIM_SPRT && q->rw == w && q->rh == h && q->u == u && q->v == v && q->tpage == tpage && q->clut == clut &&
            q->semi_trans == (uint8_t)semi_trans && q->r == r && q->g == g && q->b == b) {
            if (q->h == h && q->y == y && q->w < 320 && (q->x + q->w == x || x + w == q->x)) {
                if (x < q->x) q->x = x;
                q->w += w; g_nmerge_inc(); s_scan_miss = 0; DIAG_ACC(g_tsp, t_sp); return;
            }
            if (q->w == w && q->x == x && q->h < 224 && (q->y + q->h == y || y + h == q->y)) {
                if (y < q->y) q->y = y;
                q->h += h; g_nmerge_inc(); s_scan_miss = 0; DIAG_ACC(g_tsp, t_sp); return;
            }
        }
    }
    #ifdef CT_MERGE_FULL
    int depth = 16, found = 0;
#else
    int depth = (s_scan_miss >= 48 && (s_prim_count & 31)) ? 0 : 16, found = 0;
#endif
    {
        /* funde sprites vizinhos da mesma textura (o jogo desenha imagens grandes em blocos de 8x8).
         * Procura nos ultimos prims; so funde se nenhum prim entre o candidato e o novo cobre a area (ordem preservada). */
        int lo = s_prim_count - depth; if (lo < 0) lo = 0;
        for (int j = s_prim_count - 1; j >= lo; j--) {
            hal_prim_t *q = &s_prims[j];
            int hit = 0;
            if (q->type == PRIM_SPRT && q->tpage == tpage && q->clut == clut && q->semi_trans == (uint8_t)semi_trans && (q->rw == 0 || (q->w == q->rw && q->h == q->rh)) &&
                q->r == r && q->g == g && q->b == b) {
                if (q->h == h && q->y == y && q->x + q->w == x && q->v == v && q->u + q->w == u && q->u + q->w + w <= 256) {
                    hit = 1; q->w += w; q->rw = q->rh = 0;
                } else if (q->w == w && q->x == x && q->y + q->h == y && q->u == u && q->v + q->h == v && q->v + q->h + h <= 256) {
                    hit = 2; q->h += h; q->rw = q->rh = 0;
                }
            }
            if (hit) {
                /* a area crescida de q nao pode cobrir prims posteriores a j (que ficariam por baixo/ordem trocada) */
                int ok = 1;
                for (int k = j + 1; k < s_prim_count && ok; k++) {
                    const hal_prim_t *m = &s_prims[k];
                    int mw = (m->type == PRIM_POLY) ? 0 : m->w, mh = (m->type == PRIM_POLY) ? 0 : m->h;
                    if (m->type == PRIM_POLY) { ok = 0; break; }
                    if (m->x < x + w && m->x + mw > x && m->y < y + h && m->y + mh > y) ok = 0;
                }
                if (ok) { g_nmerge_inc(); s_scan_miss = 0; DIAG_ACC(g_tsp, t_sp); return; }
                if (hit == 1) q->w -= w; else q->h -= h;
                q->rw = (uint8_t)q->w; q->rh = (uint8_t)q->h; if (!CT_REPEAT || !(q->w == 8 || q->w == 16 || q->w == 32) || !(q->h == 8 || q->h == 16 || q->h == 32)) q->rw = q->rh = 0;
                break;
            }
        }
    }
    if (s_scan_miss < 1000) s_scan_miss++;
    (void)found;
    hal_prim_t *p = &s_prims[s_prim_count];
    p->type = PRIM_SPRT;
    p->x = x; p->y = y; p->w = w; p->h = h;
    p->u = u; p->v = v;
    p->tpage = tpage;
    p->clut = clut;
    p->r = r; p->g = g; p->b = b;
    p->semi_trans = (uint8_t)semi_trans;
    p->rw = rep_ok ? (uint8_t)w : 0; p->rh = rep_ok ? (uint8_t)h : 0;
    p->z_order = (int16_t)z_order;
    p->seq = (uint16_t)s_prim_count;
    s_prim_count++;
    DIAG_ACC(g_tsp, t_sp);
}

void hal_gfx_draw_tile(int16_t x, int16_t y, int16_t w, int16_t h,
                       uint8_t r, uint8_t g, uint8_t b, int semi_trans, int z_order) {
    if (s_prim_count >= MAX_HAL_PRIMS || w <= 0 || h <= 0) return;
    hal_prim_t *p = &s_prims[s_prim_count];
    p->type = PRIM_TILE;
    p->x = x; p->y = y + s_oy; p->w = w; p->h = h;
    p->u = 0; p->v = 0; p->tpage = (uint16_t)((unsigned)semi_trans >> 8); p->clut = 0;
    p->r = r; p->g = g; p->b = b;
    p->semi_trans = (uint8_t)(semi_trans & 1);
    p->z_order = (int16_t)z_order;
    p->seq = (uint16_t)s_prim_count;
    s_prim_count++;
}

void hal_gfx_draw_poly(int n, const int16_t *xy, const uint8_t *rgb, uint16_t tpage, int semi_trans, int z_order) {
    if (s_prim_count >= MAX_HAL_PRIMS || (n != 3 && n != 4)) return;
    hal_prim_t *p = &s_prims[s_prim_count];
    p->type = PRIM_POLY;
    p->tex = 0;
    p->nv = (uint8_t)n;
    for (int i = 0; i < n; i++) {
        p->px[i] = xy[i * 2]; p->py[i] = xy[i * 2 + 1] + s_oy;
        p->pc[i][0] = rgb[i * 3]; p->pc[i][1] = rgb[i * 3 + 1]; p->pc[i][2] = rgb[i * 3 + 2];
    }
    p->tpage = tpage;
    p->semi_trans = (uint8_t)semi_trans;
    p->z_order = (int16_t)z_order;
    p->seq = (uint16_t)s_prim_count;
    s_prim_count++;
}


void hal_gfx_draw_tquad(const int16_t *xy, const uint8_t *uv, uint16_t tpage, uint16_t clut, uint8_t r, uint8_t g, uint8_t b, int semi_trans, int z_order) {
    if (s_prim_count >= MAX_HAL_PRIMS) return;
    hal_prim_t *p = &s_prims[s_prim_count];
    p->type = PRIM_POLY; p->tex = 1; p->nv = 4;
    for (int i = 0; i < 4; i++) { p->px[i] = xy[i * 2]; p->py[i] = xy[i * 2 + 1] + s_oy; p->pu[i] = uv[i * 2]; p->pv[i] = uv[i * 2 + 1]; }
    p->r = r; p->g = g; p->b = b;
    p->tpage = tpage; p->clut = clut;
    p->semi_trans = (uint8_t)semi_trans;
    p->z_order = (int16_t)z_order;
    p->seq = (uint16_t)s_prim_count;
    s_prim_count++;
}

static int cmp_prim_z(const void *a, const void *b) {
    const hal_prim_t *pa = (const hal_prim_t *)a;
    const hal_prim_t *pb = (const hal_prim_t *)b;
    if (pa->z_order != pb->z_order) {
        return (pa->z_order - pb->z_order); /* ordem da OT: primeiro da lista desenha primeiro */
    }
    return (int)pa->seq - (int)pb->seq;
}


/* PSX semi-transparencia (ABR 0..3). O blender do RDP (forcado, 1 ciclo, hardware real = angrylion) calcula
 * (P*a5 + M*(32-a5)) >> 5 por canal (a5 0..31; 8 bits sem saturar: soma > 255 da a volta). Nao existe B+F saturado nem B-F.
 *  ABR0 B/2+F/2: exato (a5 = 16).  ABR1 B+F e ABR3 B+F/4: (1-k)B + T, T = F (ou F/4) pre-escalado por 1/k, k = a5/32 o menor que
 *  nao estoura (erro vs. exato: k*B por baixo, k = max(T)/255; B+F saturado em branco vira B*(1-k)+F).  ABR2 B-F: B*(1-alfa),
 *  alfa = min(1, 2*F/255) (erro <= F). Os ids de blend: 0 = sem mistura, 1..31 = mistura constante a5 (alfa da cor de neblina),
 *  40 = alfa do pixel (combiner) como peso da cor (ABR2). */
#define BLEND_ALPHA 40
static void set_blend_id(int id) {
    if (id == 0) { rdpq_mode_blender(0); return; }
    if (id == BLEND_ALPHA) { rdpq_mode_blender(RDPQ_BLENDER((IN_RGB, IN_ALPHA, MEMORY_RGB, INV_MUX_ALPHA))); return; }
    rdpq_set_fog_color(RGBA32(0, 0, 0, id * 8));
    rdpq_mode_blender(RDPQ_BLENDER((IN_RGB, FOG_ALPHA, MEMORY_RGB, INV_MUX_ALPHA)));
}

/* Primitiva sem textura (flat/gouraud/tile) com ABR 0..3 e cor maxima mx (0..255, maior canal de qualquer vertice).
 * Devolve 0 se a primitiva nao altera nada (B+0, B-0, B+0/4); senao liga o blend e devolve em *mul o fator a aplicar nas
 * cores (ABR1/3: 32/(a5) [/4 no ABR3]) e em *ia = 1 se a cor deve ir a preto com o alfa = 2*media (ABR2). */
static int semi_flat_setup(int abr, int mx, float *mul, int *ia) {
    *mul = 1.0f; *ia = 0;
    if (abr == 0) { set_blend_id(16); return 1; }
    if (mx <= 0) return 0;
    if (abr == 2) { *ia = 1; set_blend_id(BLEND_ALPHA); return 1; }
    int t = abr == 3 ? (mx >> 2) : mx;
    if (t <= 0) return 0;
    int a5 = (t * 32 + 254) / 255; if (a5 < 1) a5 = 1; if (a5 > 31) a5 = 31;
    *mul = (abr == 3 ? 0.25f : 1.0f) * 32.0f / (float)a5;
    set_blend_id(a5);
    return 1;
}

/* Funde sprites adjacentes da mesma textura (imagens grandes desenhadas em blocos de 8x8). Preserva a ordem:
 * so funde se nenhum prim entre os dois cobre a area do que seria absorvido. */
__attribute__((unused)) static void merge_sprites(void) {
    int n = s_prim_count;
    for (int i = 1; i < n; i++) {
        hal_prim_t *p = &s_prims[i];
        if (p->type != PRIM_SPRT || p->w <= 0) continue;
        int lo = i - 24; if (lo < 0) lo = 0;
        for (int j = i - 1; j >= lo; j--) {
            hal_prim_t *q = &s_prims[j];
            if (q->type != PRIM_SPRT || q->w <= 0) continue;
            if (q->tpage != p->tpage || q->clut != p->clut || q->semi_trans != p->semi_trans || q->r != p->r || q->g != p->g || q->b != p->b) continue;
            int hz = (q->h == p->h && q->y == p->y && q->x + q->w == p->x && q->v == p->v && q->u + q->w == p->u && q->u + q->w + p->w <= 256);
            int vt = (q->w == p->w && q->x == p->x && q->y + q->h == p->y && q->u == p->u && q->v + q->h == p->v && q->v + q->h + p->h <= 256);
#ifdef CT_DIAG_MERGE
            { extern uint32_t g_ct_dbg_frames; static int dn; if (g_ct_dbg_frames == 1100 && i < 3 && dn++ < 6) debugf("[MG] i=%d j=%d hz=%d vt=%d\n", i, j, hz, vt); }
#endif
            if (!hz && !vt) continue;
            int ok = 1;
            for (int k = j + 1; k < i && ok; k++) {
                const hal_prim_t *m = &s_prims[k];
                if (m->w <= 0 && m->type != PRIM_POLY) continue;
                if (m->type == PRIM_POLY) { ok = 0; break; }
                if (m->x < p->x + p->w && m->x + m->w > p->x && m->y < p->y + p->h && m->y + m->h > p->y) ok = 0;
            }
            if (!ok) continue;
            if (hz) q->w += p->w; else q->h += p->h;
            p->w = 0;
            break;
        }
    }
    int o = 0;
    for (int i = 0; i < n; i++) if (s_prims[i].type == PRIM_POLY || s_prims[i].w > 0) s_prims[o++] = s_prims[i];
    s_prim_count = o;
}

void hal_gfx_end_frame(void) {
    uint32_t w0 = get_ticks_us();
    s_cur_disp = display_get();
    s_last_wait_us = get_ticks_us() - w0;
    s_draw_t0 = get_ticks_us();
    if (s_prim_count > 1) {
        int sorted = 1;
        for (int i = 1; i < s_prim_count; i++) if (cmp_prim_z(&s_prims[i - 1], &s_prims[i]) > 0) { sorted = 0; break; }
        if (!sorted) { DIAG_QS; } if (!sorted) qsort(s_prims, (size_t)s_prim_count, sizeof(hal_prim_t), cmp_prim_z);
#ifdef CT_DIAG_MERGE
        { extern uint32_t g_ct_dbg_frames; if (g_ct_dbg_frames == 1100) { int cs=0,cp=0,ct=0; for (int i = 0; i < s_prim_count; i++) { if (s_prims[i].type==PRIM_SPRT) cs++; else if (s_prims[i].type==PRIM_POLY) cp++; else ct++; }
            debugf("[MG] before: sprt=%d poly=%d tile=%d\n", cs, cp, ct);
            for (int i = 0; i < 24 && i < s_prim_count; i++) { const hal_prim_t *m=&s_prims[i]; debugf("[MG] t=%d x=%d y=%d w=%d h=%d u=%d v=%d tp=%04X cl=%04X z=%d\n", m->type, m->x, m->y, m->w, m->h, m->u, m->v, m->tpage, m->clut, m->z_order); } } }
#endif
#ifdef CT_DIAG_MERGE
        { extern uint32_t g_ct_dbg_frames; if (g_ct_dbg_frames == 1100) debugf("[MG] after: %d\n", s_prim_count); }
#endif
    }
#if CT_REPEAT
    if (s_prim_count > 1) {
        /* linhas de repeticao vizinhas (mesmo bloco, mesmo x e largura) viram uma area unica */
        int o = 0;
        for (int i = 0; i < s_prim_count; i++) {
            const hal_prim_t *pp = &s_prims[i];
            if (o > 0 && pp->type == PRIM_SPRT && pp->rw) {
                hal_prim_t *q = &s_prims[o - 1];
                if (q->type == PRIM_SPRT && q->rw == pp->rw && q->rh == pp->rh && q->u == pp->u && q->v == pp->v && q->tpage == pp->tpage &&
                    q->clut == pp->clut && q->semi_trans == pp->semi_trans && q->r == pp->r && q->g == pp->g && q->b == pp->b &&
                    q->x == pp->x && q->w == pp->w && q->h + pp->h <= 224 && (q->y + q->h == pp->y || pp->y + pp->h == q->y)) {
                    if (pp->y < q->y) q->y = pp->y;
                    q->h += pp->h; g_nmerge_inc(); continue;
                }
            }
            if (o != i) s_prims[o] = s_prims[i];
            o++;
        }
        s_prim_count = o;
    }
#endif
    rdpq_attach(s_cur_disp, NULL);

    if (!s_disp_mask) {
        rdpq_clear(RGBA32(0, 0, 0, 255));
        rdpq_detach_show();
        g_hal_diag.prims_per_frame = 0;
        return;
    }

#ifdef CT_DIAG_RDP
    uint32_t t_loop0 = TICKS_READ();
#endif
    rdpq_clear(RGBA32(s_clear_r, s_clear_g, s_clear_b, 255));
    rdpq_set_scissor(0, s_oy, 320, s_oy + s_cliph);

    int cur_clut_idx = -1;
    int cur_mode = -1; /* 0 = tile, 1 = sprt */
    int cur_blend = 0, cur_tlut = 0, cur_a5 = 0;
    int cur_mod = 0; uint32_t cur_modrgb = 0xFFFFFFFFu;
    const uint8_t *last_buf = NULL; int last_tw = 0, last_th = 0, last_mode = -1; int cfg_mode = -1, cfg_stride = 0, cfg_tw = 0, cfg_th = 0;
    const uint8_t *sl_buf[2] = {NULL, NULL}; int sl_tw[2] = {0,0}, sl_th[2] = {0,0}, sl_mode[2] = {0,0}, sl_big0 = 0, cur_slot = 0, cfg_slot = 0;   /* dois lugares de TMEM (0 e 1024) para texturas pequenas */   /* textura ja no TMEM */

    for (int i = 0; i < s_prim_count; i++) {
        const hal_prim_t *p = &s_prims[i];
        if (p->type == PRIM_POLY && p->tex) {
            /* POLY_FT4 girado: blocos de textura que cabem na TMEM, cada um como 2 triangulos texturizados */
            int tx0 = (p->tpage & 0x0F) * 64, ty0 = ((p->tpage >> 4) & 1) * 256;
            int mode = (p->tpage >> 7) & 3;
            if (mode > 1 || !s_vram || !s_pool) continue;
            int cx = (p->clut & 0x3F) * 16, cy = (p->clut >> 6) & 0x1FF;
            int ncol = mode ? 256 : 16;
            if (cx + ncol > 1024) continue;
            int U0 = p->pu[0], V0 = p->pv[0];
            int W = p->pu[1] - U0, H = p->pv[2] - V0;
            if (p->pu[1] == 255) W++;
            if (p->pv[2] == 255) H++;
            if (W <= 0 || H <= 0) continue;
            rdpq_set_mode_standard();
            rdpq_mode_combiner(RDPQ_COMBINER_TEX);
            rdpq_mode_tlut(TLUT_RGBA16);
            rdpq_mode_alphacompare(1);
            cur_mode = -1; cur_blend = 0; cur_tlut = 0; cur_clut_idx = -1; cur_mod = 0; last_buf = NULL; cfg_mode = -1; sl_buf[0] = sl_buf[1] = NULL;
            int has_stp = 0;
            if (p->semi_trans) pal_get(cx, cy, mode, -1, &has_stp);
            int npass = has_stp ? 2 : 1;
            for (int pass = 0; pass < npass; pass++) {
                const int abr = (p->tpage >> 5) & 3;
                int sel = has_stp ? (pass == 0 ? 0 : (abr == 0 ? 1 : 3 + abr)) : -1;
                const uint16_t *pal = pal_get(cx, cy, mode, sel, NULL);
                if (!pal) continue;
                { int want = (has_stp && pass == 1) ? (abr == 0 ? 16 : abr == 2 ? BLEND_ALPHA : s_semi_a5) : 0;
                  set_blend_id(want); cur_blend = want;
                  rdpq_mode_tlut(want == BLEND_ALPHA ? TLUT_IA16 : TLUT_RGBA16); }
                rdpq_tex_upload_tlut((uint16_t *)pal, 0, ncol); cfg_mode = -1;
                int maxw = mode ? 64 : 128;
                for (int ty = 0; ty < H; ty += 32) {
                    int th = (H - ty) < 32 ? (H - ty) : 32;
                    for (int tx = 0; tx < W; tx += maxw) {
                        int tw = (W - tx) < maxw ? (W - tx) : maxw;
                        int su = U0 + tx, sv = V0 + ty;
                        if (su >= 256 || sv >= 256) continue;
                        if (su + tw > 256) tw = 256 - su;
                        if (sv + th > 256) th = 256 - sv;
                        int stride = mode ? ((tw + 7) & ~7) : (((tw + 1) / 2 + 7) & ~7);
                        uint8_t *buf = (uint8_t *)pool_alloc((uint32_t)stride * th);
                        if (!buf) continue;
                        for (int row = 0; row < th; row++) {
                            const uint16_t *vr = s_vram + (ty0 + ((sv + row) & 255)) * 1024 + tx0;
                            uint8_t *dr = buf + row * stride;
                            if (mode) { for (int i = 0; i < tw; i++) { int px = su + i; dr[i] = (uint8_t)(vr[(px >> 1) & 127] >> ((px & 1) * 8)); } }
                            else { for (int i = 0; i < tw; i += 2) { int px = su + i; uint8_t n0 = (vr[(px >> 2) & 63] >> ((px & 3) * 4)) & 0xF; int px1 = px + 1; uint8_t n1 = (i + 1 < tw) ? ((vr[(px1 >> 2) & 63] >> ((px1 & 3) * 4)) & 0xF) : 0; dr[i >> 1] = (uint8_t)((n0 << 4) | n1); } }
                        }
                        surface_t surf = surface_make(buf, mode ? FMT_CI8 : FMT_CI4, tw, th, stride);
                        rdpq_tex_upload(TILE0, &surf, NULL);
                        float a0 = (float)tx / W, a1 = (float)(tx + tw) / W, b0 = (float)ty / H, b1 = (float)(ty + th) / H;
                        float c[4][2] = {{a0, b0}, {a1, b0}, {a0, b1}, {a1, b1}};
                        float tc[4][2] = {{0, 0}, {(float)tw, 0}, {0, (float)th}, {(float)tw, (float)th}};
                        float v[4][5];
                        for (int k = 0; k < 4; k++) {
                            float aa = c[k][0], bb = c[k][1];
                            float x = (1 - bb) * ((1 - aa) * p->px[0] + aa * p->px[1]) + bb * ((1 - aa) * p->px[2] + aa * p->px[3]);
                            float y = (1 - bb) * ((1 - aa) * p->py[0] + aa * p->py[1]) + bb * ((1 - aa) * p->py[2] + aa * p->py[3]);
                            v[k][0] = x * HAL_XSCALE; v[k][1] = y; v[k][2] = tc[k][0]; v[k][3] = tc[k][1]; v[k][4] = 1.0f;
                        }
                        rdpq_triangle(&TRIFMT_TEX, v[0], v[1], v[2]);
                        rdpq_triangle(&TRIFMT_TEX, v[1], v[2], v[3]);
                    }
                }
            }
            rdpq_mode_tlut(TLUT_RGBA16); cur_tlut = 0;
            continue;
        }
        if (p->type == PRIM_POLY) {
            DIAG_T(t_poly);
            if (cur_mode != 2) {
                rdpq_set_mode_standard();
                rdpq_mode_combiner(RDPQ_COMBINER_SHADE);
                cur_mode = 2; cur_blend = 0; cur_tlut = 0;
            }
            float cmul = 1.0f; int ia = 0;
            if (p->semi_trans) {
                int mx = 0;
                for (int k = 0; k < p->nv; k++) for (int c = 0; c < 3; c++) if (p->pc[k][c] > mx) mx = p->pc[k][c];
                if (!semi_flat_setup((p->tpage >> 5) & 3, mx, &cmul, &ia)) continue;
                cur_blend = -1;
            } else if (cur_blend) { set_blend_id(0); cur_blend = 0; }
            float v[4][6];
            for (int k = 0; k < p->nv; k++) {
                v[k][0] = p->px[k] * HAL_XSCALE; v[k][1] = (float)p->py[k];
                if (ia) {
                    float al = (p->pc[k][0] + p->pc[k][1] + p->pc[k][2]) * 2.0f / 3.0f / 255.0f;
                    v[k][2] = v[k][3] = v[k][4] = 0.0f; v[k][5] = al > 1.0f ? 1.0f : al;
                } else {
                    for (int c = 0; c < 3; c++) { float f = p->pc[k][c] * cmul / 255.0f; v[k][2 + c] = f > 1.0f ? 1.0f : f; }
                    v[k][5] = 1.0f;
                }
            }
            rdpq_triangle(&TRIFMT_SHADE, v[0], v[1], v[2]);
            if (p->nv == 4) rdpq_triangle(&TRIFMT_SHADE, v[1], v[2], v[3]);
            DIAG_ACC(g_tpoly, t_poly); DIAG_NPOLY;
            continue;
        }
        if (p->type == PRIM_TILE) {
            DIAG_T(t_tile); DIAG_NTILE;
            if (p->semi_trans) {
                rdpq_set_mode_standard();
                rdpq_mode_combiner(RDPQ_COMBINER_FLAT);
                cur_mode = -1; cur_blend = 0; cur_tlut = 0;
                int mx = p->r > p->g ? p->r : p->g; if (p->b > mx) mx = p->b;
                float cm; int ia;
                if (!semi_flat_setup((p->tpage >> 5) & 3, mx, &cm, &ia)) continue;
                if (ia) { int al = (p->r + p->g + p->b) * 2 / 3; rdpq_set_prim_color(RGBA32(0, 0, 0, al > 255 ? 255 : al)); }
                else { int rr = (int)(p->r * cm + 0.5f), gg = (int)(p->g * cm + 0.5f), bb = (int)(p->b * cm + 0.5f); rdpq_set_prim_color(RGBA32(rr > 255 ? 255 : rr, gg > 255 ? 255 : gg, bb > 255 ? 255 : bb, 255)); }
                rdpq_fill_rectangle(p->x * HAL_XSCALE, p->y, (p->x + p->w) * HAL_XSCALE, p->y + p->h);
                DIAG_ACC(g_ttile, t_tile);
                continue;
            }
            if (cur_mode != 0) {
                rdpq_set_mode_fill(RGBA32(p->r, p->g, p->b, 255));
                cur_mode = 0;
            } else {
                rdpq_set_fill_color(RGBA32(p->r, p->g, p->b, 255));
            }
            rdpq_fill_rectangle(p->x * HAL_XSCALE, p->y, (p->x + p->w) * HAL_XSCALE, p->y + p->h);
            DIAG_ACC(g_ttile, t_tile);
            continue;
        }
        if (!s_vram || !s_pool) { continue; }
        int tx0 = (p->tpage & 0x0F) * 64;                 /* halfwords */
        int ty0 = ((p->tpage >> 4) & 1) * 256;
        int mode = (p->tpage >> 7) & 3;                   /* 0=4bpp 1=8bpp 2=15bpp */
        if (mode > 1) { continue; }                           /* 15bpp: fase futura */
        int cx = (p->clut & 0x3F) * 16, cy = (p->clut >> 6) & 0x1FF;
        int ncol = mode ? 256 : 16;
        if (cx + ncol > 1024) { continue; }

        if (cur_mode != 1) {
            rdpq_set_mode_standard();
            rdpq_mode_combiner(RDPQ_COMBINER_TEX);
            rdpq_mode_tlut(TLUT_RGBA16);
            rdpq_mode_alphacompare(1);
            cur_mode = 1; cur_blend = 0; cur_tlut = 0; cur_clut_idx = -1; cur_mod = 0; last_buf = NULL; cfg_mode = -1; sl_buf[0] = sl_buf[1] = NULL;
        }
        int has_stp = 0;
        if (p->semi_trans) pal_get(cx, cy, mode, -1, &has_stp);
        { int want_mod = (p->r != 128 || p->g != 128 || p->b != 128);
          if (want_mod != cur_mod) {
              rdpq_mode_combiner(want_mod ? RDPQ_COMBINER1((TEX0, 0, PRIM, 0), (TEX0, 0, PRIM, 0)) : RDPQ_COMBINER_TEX);
              cur_mod = want_mod; cur_modrgb = 0xFFFFFFFFu;
          }
          if (want_mod) {
              uint32_t rgb = ((uint32_t)p->r << 16) | ((uint32_t)p->g << 8) | p->b;
              if (rgb != cur_modrgb) {
                  int mr = p->r * 2, mg = p->g * 2, mb = p->b * 2; /* 128 = neutro; >128 satura em 1x (RDP nao multiplica por 2) */
                  rdpq_set_prim_color(RGBA32(mr > 255 ? 255 : mr, mg > 255 ? 255 : mg, mb > 255 ? 255 : mb, 255));
                  cur_modrgb = rgb;
              }
          } }
        int npass = has_stp ? 2 : 1;
        for (int pass = 0; pass < npass; pass++) {
        const int abr = (p->tpage >> 5) & 3;
        int sel = has_stp ? (pass == 0 ? 0 : (abr == 0 ? 1 : 3 + abr)) : -1;
        int key = (cy << 12) | (cx << 1) | mode | ((sel + 1) << 28);
        if (key != cur_clut_idx) {
            DIAG_T(t_p); DIAG_NP;
            const uint16_t *pal = pal_get(cx, cy, mode, sel, NULL);
            if (!pal) continue;
            cur_a5 = s_semi_a5;
            rdpq_tex_upload_tlut((uint16_t *)pal, 0, ncol); cfg_mode = -1;
            cur_clut_idx = key;
            DIAG_ACC(g_tpal, t_p);
        }
        { int want = (has_stp && pass == 1) ? (abr == 0 ? 16 : abr == 2 ? BLEND_ALPHA : cur_a5) : 0;
          if (want != cur_blend) { set_blend_id(want); cur_blend = want; }
          int tl = (want == BLEND_ALPHA);
          if (tl != cur_tlut) { rdpq_mode_tlut(tl ? TLUT_IA16 : TLUT_RGBA16); cur_tlut = tl; } }

        int maxw = mode ? 64 : 128;
        const int rep = (p->rw && (p->w > p->rw || p->h > p->rh));   /* bloco-base so uma vez; o RDP repete (wrap) pela area toda */
        const int pw = rep ? p->rw : p->w, ph = rep ? p->rh : p->h;
        for (int ty = 0; ty < ph; ty += 32) {
            int th = (ph - ty) < 32 ? (ph - ty) : 32;
            for (int tx = 0; tx < pw; tx += maxw) {
                int tw = (pw - tx) < maxw ? (pw - tx) : maxw;
                int su = p->u + tx, sv = p->v + ty;
                if (su >= 256 || sv >= 256) continue;
                if (su + tw > 256) tw = 256 - su;
                if (sv + th > 256) th = 256 - sv;
                int stride = mode ? ((tw + 7) & ~7) : (((tw + 1) / 2 + 7) & ~7);
                uint8_t *buf = NULL; int need_fill = 1;
                int pg = ((p->tpage >> 4) & 1) * 16 + (p->tpage & 15);
                if (s_tc_buf && (uint32_t)stride * th <= TC_SLOT) {
                    uint64_t ckey = (uint64_t)pg | ((uint64_t)mode << 5) | ((uint64_t)su << 6) | ((uint64_t)sv << 14) | ((uint64_t)tw << 22) | ((uint64_t)(th - 1) << 30) | (1ULL << 40);
                    uint32_t idx = (uint32_t)(((uint32_t)ckey ^ (uint32_t)(ckey >> 29)) * 2654435761u) >> 22;   /* 10 bits */
                    tc_entry_t *e = &s_tc[idx];
                    buf = s_tc_buf + idx * TC_SLOT;
                    if (e->key == ckey && e->gen == s_page_gen[pg]) { need_fill = 0; e->frame = s_tc_frame; }
                    else if (e->frame == s_tc_frame) {
                        /* slot em uso neste quadro por outra textura: o RDP ainda pode ler; usa o anel do quadro */
                        buf = (uint8_t *)pool_alloc((uint32_t)stride * th);
                        if (!buf) continue;
                    }
                    else { e->key = ckey; e->gen = s_page_gen[pg]; e->frame = s_tc_frame; }
                } else if (s_tc2_buf && (uint32_t)stride * th <= 2048) {
                    uint64_t ckey = (uint64_t)pg | ((uint64_t)mode << 5) | ((uint64_t)su << 6) | ((uint64_t)sv << 14) | ((uint64_t)tw << 22) | ((uint64_t)(th - 1) << 30) | (1ULL << 40);
                    uint32_t idx = (uint32_t)(((uint32_t)ckey ^ (uint32_t)(ckey >> 29)) * 2654435761u) >> 26;   /* 6 bits */
                    tc_entry_t *e = &s_tc2[idx];
                    buf = s_tc2_buf + idx * 2048;
                    if (e->key == ckey && e->gen == s_page_gen[pg]) { need_fill = 0; e->frame = s_tc_frame; }
                    else if (e->frame == s_tc_frame) {
                        buf = (uint8_t *)pool_alloc((uint32_t)stride * th);
                        if (!buf) continue;
                    }
                    else { e->key = ckey; e->gen = s_page_gen[pg]; e->frame = s_tc_frame; }
                } else {
                    buf = (uint8_t *)pool_alloc((uint32_t)stride * th);
                    if (!buf) continue;
                }
                DIAG_T(t_a);
                if (need_fill) { DIAG_NF;
                for (int row = 0; row < th; row++) {
                    const uint16_t *vr = s_vram + (ty0 + ((sv + row) & 255)) * 1024 + tx0;
                    uint8_t *dr = buf + row * stride;
                    if (mode && !(su & 1) && !(tw & 1)) {
                        /* caminho rapido: halfword -> 2 bytes (LE do PSX) */
                        const uint16_t *hp = vr + (su >> 1);
                        for (int i = 0; i < tw; i += 2) { uint16_t hw = *hp++; dr[i] = (uint8_t)hw; dr[i + 1] = (uint8_t)(hw >> 8); }
                    } else if (!mode && !(su & 3) && !(tw & 3)) {
                        const uint16_t *hp = vr + (su >> 2);
                        for (int i = 0; i < tw; i += 4) {
                            uint16_t hw = *hp++;
                            dr[i >> 1] = (uint8_t)(((hw & 0xF) << 4) | ((hw >> 4) & 0xF));
                            dr[(i >> 1) + 1] = (uint8_t)((((hw >> 8) & 0xF) << 4) | (hw >> 12));
                        }
                    } else if (mode) {
                        for (int i = 0; i < tw; i++) {
                            int px = su + i;
                            dr[i] = (uint8_t)(vr[(px >> 1) & 127] >> ((px & 1) * 8));
                        }
                    } else {
                        for (int i = 0; i < tw; i += 2) {
                            int px = su + i;
                            uint16_t hw = vr[(px >> 2) & 63];
                            uint8_t n0 = (hw >> ((px & 3) * 4)) & 0xF;
                            int px1 = px + 1;
                            uint8_t n1 = (i + 1 < tw) ? ((vr[(px1 >> 2) & 63] >> ((px1 & 3) * 4)) & 0xF) : 0;
                            dr[i >> 1] = (uint8_t)((n0 << 4) | n1);
                        }
                    }
                }
                }
                DIAG_ACC(g_tfill, t_a);
                DIAG_T(t_b);
                if (need_fill) { if (sl_buf[0] == buf) sl_buf[0] = NULL; if (sl_buf[1] == buf) sl_buf[1] = NULL; }
                const int lean = !rep && !CT_TEX_GENERIC && (CT_LEAN_PAD || (mode ? tw : (tw >> 1)) == stride) && stride <= 80 && stride * th <= 2048;
                const int small = lean && stride * th <= 1024;
                int hit = -1;
                if (lean && !need_fill) for (int i = 0; i < 2; i++) if (sl_buf[i] == buf && sl_tw[i] == tw && sl_th[i] == th && sl_mode[i] == mode) hit = i;
                if (hit >= 0) {
#ifdef CT_DIAG_RDP
                    g_nhit++; if (hit != cur_slot) g_nhitsw++;
#endif
                    if (hit != cur_slot || cfg_slot != hit || cfg_mode != mode || cfg_stride != stride) {
                        if (hit != cur_slot || cfg_slot != hit) {   /* so troca a definicao do tile para o outro lugar; o dado ja esta la */
                            rdpq_set_tile(TILE0, mode ? FMT_CI8 : FMT_CI4, hit * 1024, stride, NULL);
                            rdpq_set_tile_size_fx(TILE0, 0, 0, tw * 4, th * 4);
                            cfg_slot = hit; cfg_tw = tw; cfg_th = th; cfg_mode = mode; cfg_stride = stride;
                        }
                    } else if (cfg_tw != tw || cfg_th != th) { rdpq_set_tile_size_fx(TILE0, 0, 0, tw * 4, th * 4); cfg_tw = tw; cfg_th = th; }
                    cur_slot = hit;
                } else if (need_fill || rep || buf != last_buf || tw != last_tw || th != last_th || mode != last_mode || lean) {
                    DIAG_T(t_u);
                    if (rep) {
                        sl_buf[0] = sl_buf[1] = NULL; cur_slot = 0;
                        surface_t surf = surface_make(buf, mode ? FMT_CI8 : FMT_CI4, tw, th, stride);
                        rdpq_texparms_t tp = { .s = { .repeats = REPEAT_INFINITE }, .t = { .repeats = REPEAT_INFINITE } };
                        rdpq_tex_upload(TILE0, &surf, &tp); cfg_mode = -1;
                    } else if (lean) {
                        /* caminho enxuto = o mesmo que texload_block_{4,8}bpp da libdragon, sem a camada generica */
                        #ifdef CT_TMEM_ONE
                        int s = 0;
#else
                        int s = small ? (cur_slot ^ 1) : 0;
#endif
                        if (s == 1 && sl_big0) sl_buf[0] = NULL;
                        if (!small) sl_buf[1] = NULL;
                        sl_buf[s] = buf; sl_tw[s] = tw; sl_th[s] = th; sl_mode[s] = mode;
                        if (s == 0) sl_big0 = !small;
                        cur_slot = s;
                        uint32_t nt = (uint32_t)tw * th; (void)nt;
                        const uint32_t ntx = ((uint32_t)stride * th) >> 1;   /* texels RGBA16 = bytes/2 (com stride == largura util e o mesmo valor de antes) */
                        rdpq_set_texture_image_raw(0, PhysicalAddr(buf), FMT_RGBA16, stride >> 1, th);
                        if (cfg_mode != mode || cfg_stride != stride || cfg_slot != s) {
                            rdpq_set_tile(TILE1, FMT_RGBA16, s * 1024, 0, NULL);
                            rdpq_set_tile(TILE0, mode ? FMT_CI8 : FMT_CI4, s * 1024, stride, NULL);
                            cfg_mode = mode; cfg_stride = stride; cfg_slot = s; cfg_tw = cfg_th = 0;
                        }
                        rdpq_load_block(TILE1, 0, 0, ntx, stride);
                        if (cfg_tw != tw || cfg_th != th) { rdpq_set_tile_size_fx(TILE0, 0, 0, tw * 4, th * 4); cfg_tw = tw; cfg_th = th; }
                    } else {
                        sl_buf[0] = sl_buf[1] = NULL; cur_slot = 0;
                        surface_t surf = surface_make(buf, mode ? FMT_CI8 : FMT_CI4, tw, th, stride);
                        rdpq_tex_upload(TILE0, &surf, NULL); cfg_mode = -1;
                    }
#ifdef CT_DIAG_RDP
                    g_tup += TICKS_READ() - t_u; g_nup++;
#endif
                    last_buf = (need_fill || rep) ? NULL : buf; last_tw = tw; last_th = th; last_mode = mode;
                }
                if (rep) {
                    /* area inteira numa so chamada: S/T andam 1 texel por pixel (x escalado), o wrap do tile repete o bloco */
                    int32_t bw4 = (int32_t)(p->rw * HAL_XSCALE * 4);
                    int32_t fx0 = (int32_t)(p->x * HAL_XSCALE * 4), fx1 = (int32_t)((p->x + p->w) * HAL_XSCALE * 4);
                    int32_t fy0 = p->y * 4, fy1 = (p->y + p->h) * 4;
                    int32_t dsdx = ((p->rw * 32) << 7) / bw4;
                    int32_t bias = (dsdx * bw4 < p->rw * 1024) ? 3 : 0;   /* compensa a truncacao de dsdx (<= 3/32 texel em ate 320 px) */
                    if (fx0 >= 0 && fy0 >= 0 && fx1 > fx0 && fy1 > fy0 && fx1 < 4095 && fy1 < 4095)
                        __rdpq_texture_rectangle_raw_fx(TILE0, (uint16_t)fx0, (uint16_t)fy0, (uint16_t)fx1, (uint16_t)fy1, (uint16_t)bias, 0, (int16_t)dsdx, 1024);
                    else   /* parte fora da tela: bloco a bloco pelo caminho com recorte da libdragon */
                        for (int by = 0; by < p->h; by += p->rh)
                            for (int bx = 0; bx < p->w; bx += p->rw)
                                rdpq_texture_rectangle_scaled(TILE0, (p->x + bx) * HAL_XSCALE, p->y + by, (p->x + bx + p->rw) * HAL_XSCALE, p->y + by + p->rh, 0, 0, p->rw, p->rh);
                }
                else
                {   /* retangulo texturizado em ponto fixo (10.2): mesmos inteiros que rdpq_texture_rectangle_scaled gera, sem float/divisao por retangulo */
                    int32_t fx0 = (int32_t)((p->x + tx) * HAL_XSCALE * 4), fx1 = (int32_t)((p->x + tx + tw) * HAL_XSCALE * 4);
                    int32_t fy0 = (p->y + ty) * 4, fy1 = (p->y + ty + th) * 4;
                    if (!CT_RECT_FLOAT && fx0 >= 0 && fy0 >= 0 && fx1 > fx0 && fy1 > fy0 && fx1 < 4095 && fy1 < 4095)
                        __rdpq_texture_rectangle_raw_fx(TILE0, (uint16_t)fx0, (uint16_t)fy0, (uint16_t)fx1, (uint16_t)fy1, 0, 0,
                                                        (int16_t)(((tw * 32) << 7) / (fx1 - fx0)), 1024);
                    else
                        rdpq_texture_rectangle_scaled(TILE0, (p->x + tx) * HAL_XSCALE, p->y + ty, (p->x + tx + tw) * HAL_XSCALE, p->y + ty + th, 0, 0, tw, th);
                }
                DIAG_ACC(g_trect, t_b);
#ifdef CT_DIAG_RDP
                g_ntr++;
#endif
            }
        }
        }
    }

#ifndef CT_DIAG_SEMIN
#define CT_DIAG_SEMIN 1
#endif
#ifndef CT_DIAG_SEMIS
#define CT_DIAG_SEMIS 1
#endif
#ifdef CT_DIAG_SEMI   /* dev: despeja as primitivas semitransparentes (e todas as grandes) do quadro CT_DIAG_SEMI */
    if (g_hal_diag.frames >= CT_DIAG_SEMI && g_hal_diag.frames < CT_DIAG_SEMI + CT_DIAG_SEMIN && (g_hal_diag.frames % CT_DIAG_SEMIS) == 0) {
        { int my = -9999, mn = 9999, c = 0; for (int i = 0; i < s_prim_count; i++) { const hal_prim_t *q = &s_prims[i]; if (q->type == PRIM_POLY) continue; c++; if (q->y + q->h > my) my = q->y + q->h; if (q->y < mn) mn = q->y;
            if (q->y + q->h > 200 && q->y + q->h <= 232) debugf("[BAND] i=%d type=%d x=%d y=%d w=%d h=%d tp=%04X\n", i, (int)q->type, q->x, q->y, q->w, q->h, q->tpage); }
          debugf("[BAND] F=%lu nprims=%d nonpoly=%d miny=%d maxbottom=%d\n", (unsigned long)g_hal_diag.frames, s_prim_count, c, mn, my); }
        for (int i = 0; i < s_prim_count; i++) { const hal_prim_t *q = &s_prims[i];
            if (q->semi_trans || (q->type != PRIM_POLY && q->w >= 64) )
                debugf("[SEMI] i=%d type=%d x=%d y=%d w=%d h=%d tp=%04X abr=%d cl=%04X rgb=%d,%d,%d semi=%d z=%d tex=%d\n", i, (int)q->type, q->x, q->y, q->w, q->h, q->tpage, (q->tpage >> 5) & 3, q->clut, q->r, q->g, q->b, q->semi_trans, q->z_order, (int)q->tex); }
        { static uint16_t seen[64]; static int ns; for (int i = 0; i < s_prim_count; i++) { const hal_prim_t *q = &s_prims[i]; if (!q->semi_trans || q->type == PRIM_POLY || !s_vram) continue; int dup = 0; for (int k = 0; k < ns; k++) if (seen[k] == q->clut) dup = 1; if (dup || ns >= 64) continue; seen[ns++] = q->clut;
            int cx = (q->clut & 0x3F) * 16, cy = (q->clut >> 6) & 0x1FF; int mode = (q->tpage >> 7) & 3; int n = mode ? 32 : 16;
            debugf("[PAL] cl=%04X abr=%d mode=%d:", q->clut, (q->tpage >> 5) & 3, mode); for (int k = 0; k < n; k++) debugf(" %04X", s_vram[cy * 1024 + cx + k]); debugf("\n"); } }
        for (int i = 0; i < s_prim_count; i++) { const hal_prim_t *q = &s_prims[i]; if (q->type == PRIM_POLY && q->semi_trans) debugf("[PV] i=%d nv=%d abr=%d tex=%d v=(%d,%d:%d,%d,%d)(%d,%d:%d,%d,%d)(%d,%d:%d,%d,%d)(%d,%d:%d,%d,%d)\n", i, q->nv, (q->tpage >> 5) & 3, (int)q->tex, (int)q->px[0], (int)q->py[0], q->pc[0][0], q->pc[0][1], q->pc[0][2], (int)q->px[1], (int)q->py[1], q->pc[1][0], q->pc[1][1], q->pc[1][2], (int)q->px[2], (int)q->py[2], q->pc[2][0], q->pc[2][1], q->pc[2][2], (int)q->px[3], (int)q->py[3], q->pc[3][0], q->pc[3][1], q->pc[3][2]); }
    }
#endif
#ifdef CT_DIAG_BOX   /* dev: despeja TODAS as primitivas que tocam a faixa y 0..CT_DIAG_BOXY no quadro CT_DIAG_BOX (caixa de dialogo) */
    static int box_done, box_n; int box_hit = 0;
    if (!box_done && g_hal_diag.frames >= CT_DIAG_BOX) for (int i = 0; i < s_prim_count; i++) { const hal_prim_t *q = &s_prims[i]; if (q->type == PRIM_POLY && q->nv >= 3 && q->px[1] - q->px[0] > 150 && !q->semi_trans && q->py[0] < 100) box_hit = 1; }
    if (box_hit && ++box_n >= 1) { box_done = 1; debugf("[BOX] frame=%lu\n", (unsigned long)g_hal_diag.frames);
        for (int i = 0; i < s_prim_count; i++) { const hal_prim_t *q = &s_prims[i];
            if (q->type == PRIM_POLY) { int ymin = 9999; for (int k = 0; k < q->nv; k++) if (q->py[k] < ymin) ymin = q->py[k]; if (ymin > CT_DIAG_BOXY) continue;
                debugf("[BOX] i=%d POLY nv=%d tex=%d semi=%d tp=%04X cl=%04X z=%d v=(%d,%d:%d,%d,%d)(%d,%d:%d,%d,%d)(%d,%d:%d,%d,%d)(%d,%d:%d,%d,%d)\n", i, q->nv, q->tex, q->semi_trans, q->tpage, q->clut, q->z_order, q->px[0], q->py[0], q->pc[0][0], q->pc[0][1], q->pc[0][2], q->px[1], q->py[1], q->pc[1][0], q->pc[1][1], q->pc[1][2], q->px[2], q->py[2], q->pc[2][0], q->pc[2][1], q->pc[2][2], q->nv > 3 ? q->px[3] : 0, q->nv > 3 ? q->py[3] : 0, q->nv > 3 ? q->pc[3][0] : 0, q->nv > 3 ? q->pc[3][1] : 0, q->nv > 3 ? q->pc[3][2] : 0);
            } else if (q->y <= CT_DIAG_BOXY)
                debugf("[BOX] i=%d %s x=%d y=%d w=%d h=%d uv=%d,%d tp=%04X cl=%04X rgb=%d,%d,%d semi=%d z=%d rw=%d\n", i, q->type == PRIM_TILE ? "TILE" : "SPRT", q->x, q->y, q->w, q->h, q->u, q->v, q->tpage, q->clut, q->r, q->g, q->b, q->semi_trans, q->z_order, q->rw);
        }
    }
#endif
#ifdef CT_DIAG_ABRSTAT   /* dev: lista cada combinacao (tipo, tex, ABR, STP na paleta) vista pela 1a vez, com o quadro */
    { static uint8_t seen[3][2][4][2]; for (int i = 0; i < s_prim_count; i++) { const hal_prim_t *q = &s_prims[i]; if (!q->semi_trans) continue;
        int stp = 0, cxx = (q->clut & 0x3F) * 16, cyy = (q->clut >> 6) & 0x1FF, md = (q->tpage >> 7) & 3;
        int tx = q->type == PRIM_POLY ? (q->tex ? 1 : 0) : (q->type == PRIM_TILE ? 0 : 1);
        if (tx && md < 2 && s_vram) for (int k = 1; k < (md ? 256 : 16); k++) if (s_vram[cyy * 1024 + cxx + k] & 0x8000) stp = 1;
        int ty = q->type == PRIM_POLY ? 2 : (q->type == PRIM_TILE ? 1 : 0), ab = (q->tpage >> 5) & 3;
        if (!seen[ty][tx][ab][stp]) { seen[ty][tx][ab][stp] = 1; debugf("[ABRSTAT] F=%lu type=%d tex=%d abr=%d stp=%d tp=%04X cl=%04X rgb=%d,%d,%d\n", (unsigned long)g_hal_diag.frames, ty, tx, ab, stp, q->tpage, q->clut, q->r, q->g, q->b); } } }
#endif
    if (s_dbg_font && g_hal_diag.frames > 0) {
        uint32_t avg_us = (uint32_t)(g_hal_diag.sum_total_us / g_hal_diag.frames);
        rdpq_text_printf(NULL, 1, 8, 16,
            "KOK NATIVE F=%lu avg=%.2fms worst=%.2fms o16=%lu\nL=%.2f D=%.2f P=%d U=%lu",
            (unsigned long)g_hal_diag.frames,
            avg_us / 1000.0,
            g_hal_diag.worst_us / 1000.0,
            (unsigned long)g_hal_diag.over16_count,
            g_hal_diag.logic_us / 1000.0,
            g_hal_diag.draw_us / 1000.0,
            s_prim_count,
            (unsigned long)g_hal_diag.uploads_per_frame);
    }

#ifdef CT_DIAG_RDP
    { uint32_t t0 = TICKS_READ(); rspq_wait(); uint32_t dt = (TICKS_READ() - t0) / 47; static uint32_t k; if ((++k % 120) == 0) debugf("[RDPWAIT] loop=%lu us wait=%lu us prims=%d fills=%lu tfill=%lu us trect=%lu us upl=%lu us nupl=%lu nrect=%lu pal=%lu us npal=%lu sp=%lu us nsp=%lu nmerge=%lu tile=%lu us n=%lu poly=%lu us n=%lu reuse=%lu qsort=%lu hit=%lu hitsw=%lu\n", (unsigned long)((t0 - t_loop0) / 47), (unsigned long)dt, s_prim_count, (unsigned long)g_nfill, (unsigned long)(g_tfill/47), (unsigned long)(g_trect/47), (unsigned long)(g_tup/47), (unsigned long)g_nup, (unsigned long)g_ntr, (unsigned long)(g_tpal/47), (unsigned long)g_npal, (unsigned long)(g_tsp/47), (unsigned long)g_nsp, (unsigned long)g_nmerge, (unsigned long)(g_ttile/47), (unsigned long)g_ntile, (unsigned long)(g_tpoly/47), (unsigned long)g_npoly, (unsigned long)g_nreuse, (unsigned long)g_nqsort, (unsigned long)g_nhit, (unsigned long)g_nhitsw); } g_nfill = g_tfill = g_trect = g_tup = g_nup = g_ntr = g_tpal = g_npal = g_tsp = g_nsp = g_nmerge = g_ttile = g_ntile = g_tpoly = g_npoly = g_nreuse = g_nqsort = g_nhit = g_nhitsw = 0;
#else
    rspq_wait();
#endif
    s_last_draw_us = get_ticks_us() - s_draw_t0;
    rdpq_detach_show();
    g_hal_diag.prims_per_frame = (uint32_t)s_prim_count;
#ifdef CT_DEV_FREEZE
    {   /* so medicao de paridade: em quadros fixos do jogo, segura a imagem 20 s para capturar o MESMO quadro em duas builds */
        static const uint32_t pts[] = { CT_DEV_FREEZE }; static unsigned k;
        if (k < sizeof(pts) / sizeof(pts[0]) && g_hal_diag.frames >= pts[k]) { k++; uint32_t t = get_ticks_ms(); while (get_ticks_ms() - t < 20000) { } }
    }
#endif
}

uint32_t hal_gfx_last_draw_us(void) {
    return s_last_draw_us;
}

uint32_t hal_gfx_last_wait_us(void) {
    return s_last_wait_us;
}

uint32_t hal_vsync(int mode) {
    (void)mode;
    g_ct.vblank_count++;
    return g_ct.vblank_count;
}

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
