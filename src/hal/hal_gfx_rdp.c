#include "hal.h"
#include "../ct_state.h"
#include <libdragon.h>
#include <stdlib.h>
#include <string.h>

#define MAX_HAL_TPAGES 32
#define MAX_HAL_CLUTS  128
#define MAX_HAL_PRIMS  2048

typedef struct {
    bool     valid;
    bool     is_8bit;
    uint8_t *data;      /* 256*256 bytes (CI8) or 128*256 bytes (CI4, 2px/byte) */
    uint32_t pitch;
} hal_tpage_t;

typedef struct {
    int16_t  cx, cy;
    int16_t  w;
    bool     valid;
    uint16_t rgba5551[256] __attribute__((aligned(16)));
} hal_clut_t;

typedef enum {
    PRIM_SPRT = 0,
    PRIM_TILE = 1,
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
} hal_prim_t;

hal_diag_t g_hal_diag;

static hal_tpage_t s_tpages[MAX_HAL_TPAGES];
static hal_clut_t  s_cluts[MAX_HAL_CLUTS];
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

static int find_or_alloc_clut(int cx, int cy) {
    for (int i = 0; i < MAX_HAL_CLUTS; i++) {
        if (s_cluts[i].valid && s_cluts[i].cx == cx && s_cluts[i].cy == cy)
            return i;
    }
    for (int i = 0; i < MAX_HAL_CLUTS; i++) {
        if (!s_cluts[i].valid) {
            s_cluts[i].valid = true;
            s_cluts[i].cx = (int16_t)cx;
            s_cluts[i].cy = (int16_t)cy;
            return i;
        }
    }
    return 0;
}

static int find_clut(uint16_t clut_word) {
    int cx = (clut_word & 0x3F) * 16;
    int cy = (clut_word >> 6) & 0x1FF;
    for (int i = 0; i < MAX_HAL_CLUTS; i++) {
        if (s_cluts[i].valid && s_cluts[i].cx == cx && s_cluts[i].cy == cy)
            return i;
    }
    return -1;
}

void hal_gfx_init(void) {
    memset(s_tpages, 0, sizeof(s_tpages));
    memset(s_cluts, 0, sizeof(s_cluts));
    memset(&g_hal_diag, 0, sizeof(g_hal_diag));
    s_prim_count = 0;
    if (!s_dbg_font) {
        s_dbg_font = rdpq_font_load_builtin(FONT_BUILTIN_DEBUG_MONO);
        if (s_dbg_font) {
            rdpq_text_register_font(1, s_dbg_font);
        }
    }
}

void hal_gfx_set_disp_mask(int enable) {
    s_disp_mask = enable;
}

void hal_gfx_clear_screen(uint8_t r, uint8_t g, uint8_t b) {
    s_clear_r = r;
    s_clear_g = g;
    s_clear_b = b;
}

void hal_gfx_load_clut(int cx, int cy, int w, int h, const uint16_t *bgr555_le) {
    if (!bgr555_le || w <= 0 || h <= 0) return;
    const uint8_t *raw = (const uint8_t *)bgr555_le;
    for (int row = 0; row < h; row++) {
        int idx = find_or_alloc_clut(cx, cy + row);
        s_cluts[idx].w = (int16_t)w;
        int n = (w > 256) ? 256 : w;
        for (int i = 0; i < n; i++) {
            uint16_t c = ct_ld16_le(raw + (row * w + i) * 2);
            s_cluts[idx].rgba5551[i] = bgr555_to_rgba5551(c);
        }
        data_cache_hit_writeback_invalidate(s_cluts[idx].rgba5551, sizeof(s_cluts[idx].rgba5551));
    }
    g_hal_diag.uploads_per_frame++;
}

void hal_gfx_load_texpage(int vx, int vy, int w_halfwords, int h, const uint8_t *src) {
    if (!src || w_halfwords <= 0 || h <= 0) return;
    /* PSX VRAM is 1024 halfwords wide x 512 lines; texture page is 64 halfwords x 256 lines */
    int page_x = (vx / 64) & 0x0F;
    int page_y = (vy >= 256) ? 1 : 0;
    int page_id = page_y * 16 + page_x;
    if (page_id < 0 || page_id >= MAX_HAL_TPAGES) return;

    hal_tpage_t *tp = &s_tpages[page_id];
    if (!tp->valid) {
        /* Allocate 128 * 256 = 32 KiB for 4bpp/8bpp page storage */
        tp->data = (uint8_t *)malloc_uncached_aligned(16, 128 * 256);
        if (!tp->data) return;
        memset(tp->data, 0, 128 * 256);
        tp->pitch = 128;
        tp->valid = true;
    }

    int local_x = (vx % 64) * 2; /* in bytes */
    int local_y = vy % 256;
    int row_bytes = w_halfwords * 2;
    for (int row = 0; row < h && (local_y + row) < 256; row++) {
        int dst_off = (local_y + row) * 128 + local_x;
        int copy_bytes = row_bytes;
        if (local_x + copy_bytes > 128) copy_bytes = 128 - local_x;
        const uint8_t *srow = src + row * row_bytes;
        uint8_t *drow = tp->data + dst_off;
        for (int b = 0; b < copy_bytes; b++) {
            uint8_t v = srow[b];
            /* PSX 4bpp: low nibble is left pixel -> N64 CI4: high nibble is left pixel */
            drow[b] = (uint8_t)(((v & 0x0F) << 4) | (v >> 4));
        }
    }
    g_hal_diag.uploads_per_frame++;
}

void hal_gfx_begin_frame(void) {
    s_prim_count = 0;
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

static int cmp_prim_z(const void *a, const void *b) {
    const hal_prim_t *pa = (const hal_prim_t *)a;
    const hal_prim_t *pb = (const hal_prim_t *)b;
    if (pa->z_order != pb->z_order) {
        return (pb->z_order - pa->z_order); /* descending Z (back-to-front) */
    }
    return (int)pa->seq - (int)pb->seq;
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

    int cur_clut_idx = -1;
    int cur_mode = -1; /* 0 = tile, 1 = sprt */

    for (int i = 0; i < s_prim_count; i++) {
        const hal_prim_t *p = &s_prims[i];
        if (p->type == PRIM_TILE) {
            if (cur_mode != 0) {
                rdpq_set_mode_fill(RGBA32(p->r, p->g, p->b, 255));
                cur_mode = 0;
            } else {
                rdpq_set_fill_color(RGBA32(p->r, p->g, p->b, 255));
            }
            rdpq_fill_rectangle(p->x, p->y, p->x + p->w, p->y + p->h);
            continue;
        }

        int page_x = p->tpage & 0x0F;
        int page_y = (p->tpage >> 4) & 0x01;
        int page_id = page_y * 16 + page_x;
        hal_tpage_t *tp = &s_tpages[page_id];
        if (!tp->valid || !tp->data) continue;

        int cidx = find_clut(p->clut);
        if (cidx < 0) continue;

        if (cur_mode != 1) {
            rdpq_set_mode_standard();
            rdpq_mode_tlut(TLUT_RGBA16);
            rdpq_mode_alphacompare(1);
            cur_mode = 1;
        }

        if (cidx != cur_clut_idx) {
            rdpq_tex_upload_tlut(s_cluts[cidx].rgba5551, 0, 16);
            cur_clut_idx = cidx;
        }

        /* Upload sub-rect from CI4 page (256x256, 2px/byte -> nibble swap for N64 CI4) */
        surface_t surf = surface_make_linear(tp->data, FMT_CI4, 256, 256);
        rdpq_tex_upload_sub(TILE0, &surf, NULL, p->u, p->v, p->u + p->w, p->v + p->h);
        rdpq_texture_rectangle(TILE0, p->x, p->y, p->x + p->w, p->y + p->h, p->u, p->v);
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
