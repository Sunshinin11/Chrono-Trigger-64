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
static tc_entry_t s_tc[TC_ENTRIES];
static tc_entry_t s_tc2[64];             /* nivel 2: pedacos grandes (ate 2 KiB), ex.: janelas */
static uint8_t   *s_tc2_buf;
static uint8_t   *s_tc_buf;               /* TC_ENTRIES * TC_SLOT, memoria uncached */
static uint32_t   s_page_gen[32] = {1};   /* geracao por pagina de textura (64 hw x 256 linhas) */
static uint16_t  s_dirty_gen = 1; /* muda a cada LoadImage: invalida cache de paleta */

static void *pool_alloc(uint32_t n) {
    n = (n + 15U) & ~15U;
    if (s_pool_off + n > POOL_SIZE) return NULL;
    void *p = s_pool + s_pool_off;
    s_pool_off += n;
    return p;
}

static void bump_pages(int x, int y, int w, int h) {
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
    for (int i = 0; i < 32; i++) s_page_gen[i] = 1;
    memset(&g_hal_diag, 0, sizeof(g_hal_diag));
    s_prim_count = 0;
    if (!s_dbg_font) {
        s_dbg_font = rdpq_font_load_builtin(FONT_BUILTIN_DEBUG_MONO);
        if (s_dbg_font) {
            rdpq_text_register_font(1, s_dbg_font);
        }
    }
}

/* Cutscenes precisam de memoria: o anel de texturas e os caches (~768 KiB) sao devolvidos ao heap durante
 * o video e recriados depois; os caches sao invalidados (as chaves apontavam para buffers que se foram). */
void hal_gfx_suspend(void) {
    rspq_wait();
    if (s_pool)    { free_uncached(s_pool);    s_pool = NULL; }
    if (s_tc_buf)  { free_uncached(s_tc_buf);  s_tc_buf = NULL; }
    if (s_tc2_buf) { free_uncached(s_tc2_buf); s_tc2_buf = NULL; }
}

void hal_gfx_resume(void) {
    s_pool = (uint8_t *)malloc_uncached_aligned(16, POOL_SIZE);
    s_tc_buf = (uint8_t *)malloc_uncached_aligned(16, TC_ENTRIES * TC_SLOT);
    s_tc2_buf = (uint8_t *)malloc_uncached_aligned(16, 64 * 2048);
    memset(s_tc, 0, sizeof(s_tc)); memset(s_tc2, 0, sizeof(s_tc2));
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

void hal_gfx_draw_sprt(int16_t x, int16_t y, uint8_t u, uint8_t v,
                       int16_t w, int16_t h, uint16_t tpage, uint16_t clut,
                       uint8_t r, uint8_t g, uint8_t b, int semi_trans, int z_order) {
    if (s_prim_count >= MAX_HAL_PRIMS || w <= 0 || h <= 0) return;
    hal_prim_t *p = &s_prims[s_prim_count];
    p->type = PRIM_SPRT;
    p->x = x; p->y = y; p->w = w; p->h = h;
    p->u = u; p->v = v;
    p->tpage = tpage;
    p->clut = clut;
    p->r = r; p->g = g; p->b = b;
    p->semi_trans = (uint8_t)semi_trans;
    p->z_order = (int16_t)z_order;
    p->seq = (uint16_t)s_prim_count;
    s_prim_count++;
}

void hal_gfx_draw_tile(int16_t x, int16_t y, int16_t w, int16_t h,
                       uint8_t r, uint8_t g, uint8_t b, int semi_trans, int z_order) {
    if (s_prim_count >= MAX_HAL_PRIMS || w <= 0 || h <= 0) return;
    hal_prim_t *p = &s_prims[s_prim_count];
    p->type = PRIM_TILE;
    p->x = x; p->y = y; p->w = w; p->h = h;
    p->u = 0; p->v = 0; p->tpage = 0; p->clut = 0;
    p->r = r; p->g = g; p->b = b;
    p->semi_trans = (uint8_t)semi_trans;
    p->z_order = (int16_t)z_order;
    p->seq = (uint16_t)s_prim_count;
    s_prim_count++;
}

void hal_gfx_draw_poly(int n, const int16_t *xy, const uint8_t *rgb, uint16_t tpage, int semi_trans, int z_order) {
    if (s_prim_count >= MAX_HAL_PRIMS || (n != 3 && n != 4)) return;
    hal_prim_t *p = &s_prims[s_prim_count];
    p->type = PRIM_POLY;
    p->nv = (uint8_t)n;
    for (int i = 0; i < n; i++) {
        p->px[i] = xy[i * 2]; p->py[i] = xy[i * 2 + 1];
        p->pc[i][0] = rgb[i * 3]; p->pc[i][1] = rgb[i * 3 + 1]; p->pc[i][2] = rgb[i * 3 + 2];
    }
    p->tpage = tpage;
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


/* PSX semi-transparencia (ABR 0..3): aproximada com mistura constante no blender do RDP.
 * 0: 0.5B+0.5F  1: B+F (aprox. 0.5/0.5)  2: B-F (aprox. 0.5/0.5)  3: B+0.25F */
static void set_blend(int sel) {
    if (sel == 0) { rdpq_mode_blender(0); return; }
    int abr = sel - 1;
    uint8_t a = (abr == 3) ? 64 : 128;
    rdpq_set_fog_color(RGBA32(0, 0, 0, a));
    rdpq_mode_blender(RDPQ_BLENDER((IN_RGB, FOG_ALPHA, MEMORY_RGB, INV_MUX_ALPHA)));
}

void hal_gfx_end_frame(void) {
    uint32_t w0 = get_ticks_us();
    s_cur_disp = display_get();
    s_last_wait_us = get_ticks_us() - w0;
    s_draw_t0 = get_ticks_us();
    if (s_prim_count > 1) {
        qsort(s_prims, (size_t)s_prim_count, sizeof(hal_prim_t), cmp_prim_z);
    }
    rdpq_attach(s_cur_disp, NULL);

    if (!s_disp_mask) {
        rdpq_clear(RGBA32(0, 0, 0, 255));
        rdpq_detach_show();
        g_hal_diag.prims_per_frame = 0;
        return;
    }

    rdpq_clear(RGBA32(s_clear_r, s_clear_g, s_clear_b, 255));

    int cur_clut_idx = -1; uint16_t cur_clut_gen = 0;
    int cur_mode = -1; /* 0 = tile, 1 = sprt */
    int cur_blend = 0;
    int cur_mod = 0; uint32_t cur_modrgb = 0xFFFFFFFFu;

    for (int i = 0; i < s_prim_count; i++) {
        const hal_prim_t *p = &s_prims[i];
        if (p->type == PRIM_POLY) {
            if (cur_mode != 2) {
                rdpq_set_mode_standard();
                rdpq_mode_combiner(RDPQ_COMBINER_SHADE);
                cur_mode = 2; cur_blend = 0;
            }
            { int want = p->semi_trans ? 1 + ((p->tpage >> 5) & 3) : 0;
              if (want != cur_blend) { set_blend(want); cur_blend = want; } }
            float v[4][6];
            for (int k = 0; k < p->nv; k++) {
                v[k][0] = p->px[k] * HAL_XSCALE; v[k][1] = (float)p->py[k];
                v[k][2] = p->pc[k][0] / 255.0f; v[k][3] = p->pc[k][1] / 255.0f; v[k][4] = p->pc[k][2] / 255.0f; v[k][5] = 1.0f;
            }
            rdpq_triangle(&TRIFMT_SHADE, v[0], v[1], v[2]);
            if (p->nv == 4) rdpq_triangle(&TRIFMT_SHADE, v[1], v[2], v[3]);
            continue;
        }
        if (p->type == PRIM_TILE) {
            if (p->semi_trans) {
                rdpq_set_mode_standard();
                rdpq_mode_combiner(RDPQ_COMBINER_FLAT);
                rdpq_set_prim_color(RGBA32(p->r, p->g, p->b, 255));
                set_blend(1 + 0);
                cur_mode = -1; cur_blend = 0;
                rdpq_fill_rectangle(p->x * HAL_XSCALE, p->y, (p->x + p->w) * HAL_XSCALE, p->y + p->h);
                continue;
            }
            if (cur_mode != 0) {
                rdpq_set_mode_fill(RGBA32(p->r, p->g, p->b, 255));
                cur_mode = 0;
            } else {
                rdpq_set_fill_color(RGBA32(p->r, p->g, p->b, 255));
            }
            rdpq_fill_rectangle(p->x * HAL_XSCALE, p->y, (p->x + p->w) * HAL_XSCALE, p->y + p->h);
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
            cur_mode = 1; cur_blend = 0; cur_clut_idx = -1; cur_mod = 0;
        }
        int has_stp = 0;
        if (p->semi_trans) { const uint16_t *sp = s_vram + cy * 1024 + cx; for (int k = 1; k < ncol; k++) if (sp[k] & 0x8000) { has_stp = 1; break; } }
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
        int sel = has_stp ? pass : -1;
        { int want = (has_stp && pass == 1) ? 1 + ((p->tpage >> 5) & 3) : 0;
          if (want != cur_blend) { set_blend(want); cur_blend = want; } }
        int key = (cy << 12) | (cx << 1) | mode | ((sel + 1) << 28);
        if (key != cur_clut_idx || cur_clut_gen != s_dirty_gen) {
            uint16_t *pal = (uint16_t *)pool_alloc(ncol * 2);
            if (!pal) continue;
            const uint16_t *src = s_vram + cy * 1024 + cx;
            for (int k = 0; k < ncol; k++) pal[k] = (sel >= 0 && ((src[k] >> 15) & 1) != sel) ? 0 : bgr555_to_rgba5551(src[k]);
            rdpq_tex_upload_tlut(pal, 0, ncol);
            cur_clut_idx = key; cur_clut_gen = s_dirty_gen;
        }

        int maxw = mode ? 64 : 128;
        for (int ty = 0; ty < p->h; ty += 32) {
            int th = (p->h - ty) < 32 ? (p->h - ty) : 32;
            for (int tx = 0; tx < p->w; tx += maxw) {
                int tw = (p->w - tx) < maxw ? (p->w - tx) : maxw;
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
                if (need_fill) {
                for (int row = 0; row < th; row++) {
                    const uint16_t *vr = s_vram + (ty0 + ((sv + row) & 255)) * 1024 + tx0;
                    uint8_t *dr = buf + row * stride;
                    if (mode) {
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
                surface_t surf = surface_make(buf, mode ? FMT_CI8 : FMT_CI4, tw, th, stride);
                rdpq_tex_upload(TILE0, &surf, NULL);
                rdpq_texture_rectangle_scaled(TILE0, (p->x + tx) * HAL_XSCALE, p->y + ty, (p->x + tx + tw) * HAL_XSCALE, p->y + ty + th, 0, 0, tw, th);
            }
        }
        }
    }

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

    rspq_wait();
    s_last_draw_us = get_ticks_us() - s_draw_t0;
    rdpq_detach_show();
    g_hal_diag.prims_per_frame = (uint32_t)s_prim_count;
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
