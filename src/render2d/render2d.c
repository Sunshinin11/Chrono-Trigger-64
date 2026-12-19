#include "render2d.h"
#include "../platform/platform.h"
#include <libdragon.h>
#include <stdbool.h>
#include <string.h>

typedef struct {
    uint16_t meta; /* [pass:3][is_l3:1][page:5][pal:3] */
    uint8_t  s0;
    uint8_t  t0;
    int16_t  x0;
    int16_t  y0;
} r2d_baked_tile_t; /* 8 bytes */

#define R2D_META(pass, is_l3, page, pal) \
    ((uint16_t)((((pass) & 7U) << 9) | (((is_l3) & 1U) << 8) | (((page) & 0x1FU) << 3) | ((pal) & 7U)))
#define R2D_PASS(m)  (((m) >> 9) & 7U)
#define R2D_ISL3(m)  (((m) >> 8) & 1U)
#define R2D_PAGE(m)  (((m) >> 3) & 0x1FU)
#define R2D_PAL(m)   ((m) & 7U)

static struct {
    const ctn_loaded_map_t *map_ptr;
    uint16_t map_id;
    r2d_baked_tile_t *tiles;
    uint32_t count;
} g_baked;

static const ctn_loaded_ui_t *g_ui;
static const ctn_loaded_portraits_t *g_ports;

void render2d_set_ui_theme(const ctn_loaded_ui_t *ui) {
    g_ui = ui;
}

void render2d_set_portraits(const ctn_loaded_portraits_t *ports) {
    g_ports = ports;
}

static void bake_layer_pass(const ctn_loaded_map_t *map,
                            const uint16_t *layer16,
                            const uint8_t *layer8,
                            const uint16_t *quads,
                            uint16_t n_meta,
                            uint8_t n_pages,
                            uint8_t pass_idx,
                            uint8_t is_l3,
                            int want_prio,
                            r2d_baked_tile_t *out,
                            uint32_t *io_count,
                            uint32_t max_count) {
    if ((!layer16 && !layer8) || !quads || n_pages == 0) return;

    int vw = (int)map->vw;
    int vh = (int)map->vh;

    for (uint8_t page = 0; page < n_pages; page++) {
        for (uint8_t pal = 0; pal < 8; pal++) {
            for (int ty = 0; ty < vh; ty++) {
                int by0 = ty * 16;
                for (int tx = 0; tx < vw; tx++) {
                    uint16_t mid = layer16 ? layer16[ty * vw + tx] : (uint16_t)layer8[ty * vw + tx];
                    if (mid == 0 || mid >= n_meta) continue;
                    int bx0 = tx * 16;

                    const uint16_t *q = &quads[(size_t)mid * 4U];
                    for (int qi = 0; qi < 4; qi++) {
                        uint16_t desc = q[qi];
                        if (!CTN_QUAD_VALID(desc)) continue;
                        if ((int)CTN_QUAD_PRIO(desc) != want_prio) continue;
                        if (CTN_QUAD_PAGE(desc) != page || CTN_QUAD_PAL(desc) != pal) continue;
                        if (*io_count >= max_count) return;

                        uint16_t slot = CTN_QUAD_SLOT(desc);
                        r2d_baked_tile_t *t = &out[(*io_count)++];
                        t->meta = R2D_META(pass_idx, is_l3, page, pal);
                        t->s0   = (uint8_t)((slot & 7U) * 8U);
                        t->t0   = (uint8_t)((slot >> 3) * 8U);
                        t->x0   = (int16_t)(bx0 + (qi & 1) * 8);
                        t->y0   = (int16_t)(by0 + (qi >> 1) * 8);
                    }
                }
            }
        }
    }
}

void render2d_invalidate_baked(void) {
    g_baked.map_ptr = NULL;
    g_baked.count = 0;
}

static void ensure_baked(const ctn_loaded_map_t *map) {
    if (g_baked.tiles && g_baked.map_ptr == map && g_baked.map_id == map->map_id) {
        return;
    }

    uint32_t max_tiles = (uint32_t)map->vw * (uint32_t)map->vh * 4U * (map->n_pages_l3 ? 3U : 2U);
    r2d_baked_tile_t *buf = (g_baked.tiles && g_baked.map_id == map->map_id)
        ? g_baked.tiles
        : (r2d_baked_tile_t *)plat_arena_alloc(ARENA_MAP, (size_t)max_tiles * sizeof(r2d_baked_tile_t), 16U);
    if (!buf) return;

    uint32_t cnt = 0;
    /* CTViewer Mode 1 priority: L3(p0) -> L2(p0) -> L1(p0) -> L2(p1) -> L1(p1) -> Sprites -> L3(p1) */
    bake_layer_pass(map, NULL, map->layer3, map->quads_l3,  map->n_meta_l3,  map->n_pages_l3,  0, 1, 0, buf, &cnt, max_tiles);
    bake_layer_pass(map, map->layer2, NULL, map->quads_l12, map->n_meta_l12, map->n_pages_l12, 1, 0, 0, buf, &cnt, max_tiles);
    bake_layer_pass(map, map->layer1, NULL, map->quads_l12, map->n_meta_l12, map->n_pages_l12, 2, 0, 0, buf, &cnt, max_tiles);
    bake_layer_pass(map, map->layer2, NULL, map->quads_l12, map->n_meta_l12, map->n_pages_l12, 3, 0, 1, buf, &cnt, max_tiles);
    bake_layer_pass(map, map->layer1, NULL, map->quads_l12, map->n_meta_l12, map->n_pages_l12, 4, 0, 1, buf, &cnt, max_tiles);
    bake_layer_pass(map, NULL, map->layer3, map->quads_l3,  map->n_meta_l3,  map->n_pages_l3,  5, 1, 1, buf, &cnt, max_tiles);

    g_baked.map_ptr = map;
    g_baked.map_id  = map->map_id;
    g_baked.tiles   = buf;
    g_baked.count   = cnt;
}

static inline void draw_clipped_8x8(int x, int y, int s, int t, render2d_stats_t *stats) {
    int x1 = x + 8;
    int y1 = y + 8;
    if (x1 <= 0 || x >= 320 || y1 <= 0 || y >= 240) return;
    if (x < 0) { s += -x; x = 0; }
    if (y < 0) { t += -y; y = 0; }
    if (x1 > 320) x1 = 320;
    if (y1 > 240) y1 = 240;
    rdpq_texture_rectangle(TILE0, x, y, x1, y1, s, t);
    stats->tiles_drawn++;
    stats->rdp_cmds++;
}

static void draw_actor_sprite(const render2d_sprite_t *sp, int off_x, int off_y,
                              bool draw_top, bool draw_bot, render2d_stats_t *stats) {
    if (!sp || !sp->actor || !sp->actor->atlas || sp->frame >= sp->actor->n_frames) return;
    if (!draw_top && !draw_bot) return;
    const ctn_loaded_actor_t *act = sp->actor;
    const ctn_actor_frame_t *fr = &act->frames[sp->frame];

    if (act->pal_rgba5551) {
        rdpq_tex_upload_tlut(act->pal_rgba5551, 128, 16);
        stats->uploads++;
        stats->rdp_cmds++;
    }

    rdpq_set_mode_copy(true);
    rdpq_mode_tlut(TLUT_RGBA16);
    rdpq_mode_filter(FILTER_POINT);
    rdpq_mode_dithering(DITHER_NONE_NONE);
    stats->rdp_cmds += 4U;

    int cur_page = -1;
    int base_x = off_x + (int)sp->x;
    int base_y = off_y + (int)sp->y + 1; /* map_renderer.rs:349 (+1 vertical offset) */

    for (uint8_t i = 0; i < fr->n_quads; i++) {
        const ctn_actor_quad_t *q = &fr->quads[i];
        bool is_top = (q->page & 0x80U) != 0;
        if (is_top && !draw_top) continue;
        if (!is_top && !draw_bot) continue;
        int page = (int)(q->page & 0x7FU);
        if (page != cur_page) {
            cur_page = page;
            surface_t surf = surface_make(act->atlas + (size_t)cur_page * 2048U, FMT_CI4, 64, 64, 32);
            rdpq_texparms_t parms = { .palette = 8 };
            rdpq_tex_upload(TILE0, &surf, &parms);
            stats->uploads++;
            stats->rdp_cmds++;
        }
        int sx = ((int)(q->slot & 7U)) * 8;
        int sy = ((int)(q->slot >> 3)) * 8;
        draw_clipped_8x8(base_x + (int)q->dx, base_y + (int)q->dy, sx, sy, stats);
    }
}

static void draw_sprites_pass(const ctn_loaded_map_t *map,
                              const render2d_sprite_t *sprites,
                              uint16_t n_sprites,
                              int off_x, int off_y,
                              uint8_t target_prio,
                              render2d_stats_t *stats) {
    if (!sprites || n_sprites == 0) return;
    uint8_t order[32];
    uint16_t cnt = n_sprites < 32U ? n_sprites : 32U;
    for (uint16_t i = 0; i < cnt; i++) order[i] = (uint8_t)i;
    for (uint16_t i = 1; i < cnt; i++) {
        uint8_t k = order[i];
        int16_t ky = sprites[k].y;
        int j = (int)i - 1;
        while (j >= 0 && sprites[order[j]].y > ky) {
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = k;
    }

    for (uint16_t i = 0; i < cnt; i++) {
        const render2d_sprite_t *sp = &sprites[order[i]];
        if (!sp->actor || !sp->actor->atlas) continue;
        int sx = off_x + (int)sp->x;
        int sy = off_y + (int)sp->y;
        if (sx < -32 || sx >= 352 || sy < -32 || sy >= 272) continue;

        uint8_t p_top = 2U;
        uint8_t p_bot = 2U;
        if (map->collision) {
            int tx = (int)sp->x >> 4;
            int ty = (int)sp->y >> 4;
            if (tx >= 0 && tx < (int)map->vw && ty >= 0 && ty < (int)map->vh) {
                uint16_t cb = map->collision[ty * (int)map->vw + tx];
                if (cb & 0x0020U) p_top = 3U;
                if (cb & 0x0040U) p_bot = 3U;
            }
        }
        draw_actor_sprite(sp, off_x, off_y, p_top == target_prio, p_bot == target_prio, stats);
    }
}

static void draw_ui_window_box_rdp(const ctn_loaded_ui_t *ui, int box_x, int box_y, int tw, int th, int vis_h, render2d_stats_t *stats) {
    if (!ui || !ui->win_atlas || vis_h <= 0 || tw < 2 || th < 2) return;
    const int full_h = th * 8;
    int y_start = box_y + (full_h - vis_h) / 2;
    int y_end   = y_start + vis_h;

    rdpq_tex_upload_tlut(ui->pal_rgba5551, 144, 16);
    stats->uploads++;
    stats->rdp_cmds++;

    rdpq_set_mode_copy(true);
    rdpq_mode_tlut(TLUT_RGBA16);
    rdpq_mode_filter(FILTER_POINT);
    rdpq_mode_dithering(DITHER_NONE_NONE);
    stats->rdp_cmds += 4U;

    surface_t wsurf = surface_make(ui->win_atlas, FMT_CI4, 64, 24, 32);
    rdpq_texparms_t parms = { .palette = 9 };
    rdpq_tex_upload(TILE0, &wsurf, &parms);
    stats->uploads++;
    stats->rdp_cmds++;

    for (int ty = 0; ty < th; ty++) {
        int dy0 = box_y + ty * 8;
        int dy1 = dy0 + 8;
        if (dy1 <= y_start || dy0 >= y_end) continue;
        int cy0 = (dy0 < y_start) ? y_start : dy0;
        int cy1 = (dy1 > y_end)   ? y_end   : dy1;
        int t_clip = cy0 - dy0;
        for (int tx = 0; tx < tw; tx++) {
            uint8_t tile;
            if (ty == 0) {
                tile = (tx == 0) ? 0 : (tx == tw - 1) ? 3 : (uint8_t)(1 + (tx & 1));
            } else if (ty == th - 1) {
                tile = (tx == 0) ? 8 : (tx == tw - 1) ? 11 : (uint8_t)(9 + (tx & 1));
            } else if (tx == 0) {
                tile = (uint8_t)(4 + ((ty & 1) * 2));
            } else if (tx == tw - 1) {
                tile = (uint8_t)(5 + ((ty & 1) * 2));
            } else {
                tile = (uint8_t)(12 + (tx & 3) + ((ty & 1) << 2));
            }
            int s0 = (int)(tile & 7U) * 8;
            int t0 = (int)(tile >> 3) * 8 + t_clip;
            rdpq_texture_rectangle(TILE0, box_x + tx * 8, cy0, box_x + tx * 8 + 8, cy1, s0, t0);
            stats->rdp_cmds++;
        }
    }
}

static void draw_ui_window_rdp(const ctn_loaded_ui_t *ui, int box_x, int box_y, int vis_h, render2d_stats_t *stats) {
    draw_ui_window_box_rdp(ui, box_x, box_y, 32, 10, vis_h, stats);
}

static void draw_portrait_rdp(const ctn_loaded_portraits_t *ports, uint8_t idx, int x, int y, render2d_stats_t *stats) {
    if (!ports || !ports->pixels || idx >= ports->n_portraits) return;
    rdpq_tex_upload_tlut(ports->pal_rgba5551 + (size_t)idx * 16U, 160, 16);
    rdpq_set_mode_copy(true);
    rdpq_mode_tlut(TLUT_RGBA16);
    rdpq_mode_filter(FILTER_POINT);
    rdpq_mode_dithering(DITHER_NONE_NONE);
    surface_t psurf = surface_make(ports->pixels + (size_t)idx * 288U, FMT_CI4, 24, 24, 12);
    rdpq_texparms_t parms = { .palette = 10 };
    rdpq_tex_upload(TILE0, &psurf, &parms);
    rdpq_texture_rectangle(TILE0, x, y, x + 24, y + 24, 0, 0);
    stats->uploads += 2U;
    stats->rdp_cmds += 7U;
}

static void draw_ui_text_rdp(const ctn_loaded_ui_t *ui, const char *text, int box_x, int box_y, uint16_t max_chars, render2d_stats_t *stats) {
    if (!ui || !ui->font_atlas || !text || !text[0] || max_chars == 0) return;

    int cur_band = -1;
    rdpq_texparms_t parms = { .palette = 9 };

    const int x_origin = box_x + 12;
    const int x_limit  = box_x + 244;
    int x = x_origin;
    int y = box_y + 10;
    int line = 0;
    uint16_t shown = 0;

    const char *p = text;
    while (*p && *p != '\f' && line < 4 && shown < max_chars) {
        if (*p == '\n') {
            line++;
            x = x_origin;
            y = box_y + 10 + line * 16;
            p++;
            shown++;
            continue;
        }
        /* Word-wrap check at word start */
        if (*p != ' ') {
            const char *w = p;
            int ww = 0;
            while (*w && *w != ' ' && *w != '\n' && *w != '\f') {
                uint8_t uc = (uint8_t)*w;
                ww += (uc >= 32U && uc < 128U) ? (int)ui->widths[uc - 32U] : 4;
                w++;
            }
            if (x > x_origin && x + ww > x_limit) {
                line++;
                x = x_origin;
                y = box_y + 10 + line * 16;
                if (line >= 4) break;
            }
        }
        uint8_t uc = (uint8_t)*p++;
        shown++;
        if (uc < 32U || uc >= 128U) continue;
        uint8_t gi = ui->glyph_idx[uc - 32U];
        uint8_t adv = ui->widths[uc - 32U];
        if (gi != 0xFFU) {
            int row = (int)(gi / 10U);
            int band = row >> 1; /* 2 glyph rows per band: 128x24 CI4 = 1536 B <= 2048 B TMEM */
            if (band != cur_band) {
                cur_band = band;
                int bh = (band == 4) ? 12 : 24;
                surface_t fsurf = surface_make(ui->font_atlas + (size_t)band * 24U * 64U, FMT_CI4, 128, bh, 64);
                rdpq_tex_upload(TILE0, &fsurf, &parms);
                stats->uploads++;
                stats->rdp_cmds++;
            }
            int s0 = (int)(gi % 10U) * 12;
            int t0 = (row & 1) * 12;
            rdpq_texture_rectangle(TILE0, x, y, x + 12, y + 12, s0, t0);
            stats->rdp_cmds++;
        }
        x += (int)adv;
    }
}

static void draw_ui_cursor_rdp(const ctn_loaded_ui_t *ui, int x, int y, render2d_stats_t *stats) {
    if (!ui || !ui->cur_atlas) return;
    surface_t csurf = surface_make(ui->cur_atlas, FMT_CI4, 16, 16, 8);
    rdpq_texparms_t parms = { .palette = 9 };
    rdpq_tex_upload(TILE0, &csurf, &parms);
    stats->uploads++;
    stats->rdp_cmds++;
    rdpq_texture_rectangle(TILE0, x, y, x + 16, y + 16, 0, 0);
    stats->rdp_cmds++;
}

static void draw_fade_overlay_rdp(uint8_t fade_alpha, render2d_stats_t *stats) {
    if (fade_alpha == 0U) return;
    if (fade_alpha >= 250U) {
        rdpq_set_mode_fill(RGBA32(0, 0, 0, 255));
        rdpq_fill_rectangle(0, 0, 320, 240);
        stats->rdp_cmds += 2U;
        return;
    }
    rdpq_set_mode_standard();
    rdpq_mode_combiner(RDPQ_COMBINER_FLAT);
    rdpq_mode_blender(RDPQ_BLENDER_MULTIPLY);
    rdpq_set_prim_color(RGBA32(0, 0, 0, fade_alpha));
    rdpq_fill_rectangle(0, 0, 320, 240);
    stats->rdp_cmds += 5U;
}

void render2d_draw_rogo(const ctn_loaded_rogo_t *rogo, uint8_t fade_alpha) {
    if (!rogo || !rogo->pixels || !rogo->pal_rgba5551) return;
    display_context_t disp = display_get();
    if (!disp) return;

    rdpq_attach(disp, NULL);
    rdpq_clear(RGBA32(255, 255, 255, 255));
    rdpq_tex_upload_tlut(rogo->pal_rgba5551, 0, 256);

    rdpq_set_mode_copy(false);
    rdpq_mode_tlut(TLUT_RGBA16);
    rdpq_mode_filter(FILTER_POINT);
    rdpq_mode_dithering(DITHER_NONE_NONE);

    surface_t full = surface_make(rogo->pixels, FMT_CI8, rogo->width, rogo->height, rogo->width);
    for (int ty = 0; ty < (int)rogo->height; ty += 32) {
        int h = (ty + 32 <= (int)rogo->height) ? 32 : ((int)rogo->height - ty);
        for (int tx = 0; tx < (int)rogo->width; tx += 64) {
            int w = (tx + 64 <= (int)rogo->width) ? 64 : ((int)rogo->width - tx);
            surface_t sub = surface_make_sub(&full, tx, ty, w, h);
            rdpq_tex_upload(TILE0, &sub, NULL);
            rdpq_texture_rectangle(TILE0, tx, ty, tx + w, ty + h, 0, 0);
        }
    }

    render2d_stats_t dummy = {0};
    draw_fade_overlay_rdp(fade_alpha, &dummy);
    rdpq_sync_pipe();
    rdpq_detach_show();
}

void render2d_draw_title(int sel, bool has_save, uint32_t frame, uint8_t fade_alpha) {
    /* Exact sine table from K_NEW3.BIN 0xDC80 for pendulum oscillation */
    static const int8_t k_pendulum_sin[24] = {
        6, 6, 5, 5, 4, 3, 2, 1, 0, -1, -2, -3,
        -4, -5, -5, -6, -6, -6, -5, -5, -4, -3, -2, -1
    };
    display_context_t disp = display_get();
    if (!disp) return;

    rdpq_attach(disp, NULL);
    rdpq_clear(RGBA32(0, 0, 0, 255));

    /* Swinging pendulum */
    int swing = (int)k_pendulum_sin[(frame >> 2) % 24U] * 3;
    rdpq_set_mode_fill(RGBA32(180, 150, 70, 255));
    rdpq_fill_rectangle(159 + swing / 2, 16, 161 + swing / 2, 52);
    rdpq_set_fill_color(RGBA32(240, 208, 96, 255));
    rdpq_fill_rectangle(153 + swing, 50, 167 + swing, 64);

    if (g_ui && g_ui->win_atlas && g_ui->font_atlas) {
        render2d_stats_t dummy = {0};
        uint8_t cursor_phase = (uint8_t)((frame >> 4) & 1U);
        draw_ui_window_box_rdp(g_ui, 64, 128, 24, 9, 72, &dummy);
        draw_ui_text_rdp(g_ui, "CHRONO TRIGGER", 96, 76, 16, &dummy);
        draw_ui_text_rdp(g_ui, has_save ? "NEW GAME\nCONTINUE" : "NEW GAME\nCONTINUE (EMPTY)", 108, 134, 64, &dummy);
        int cy = 144 + (sel ? 16 : 0) + ((cursor_phase & 1U) ? 1 : 0);
        draw_ui_cursor_rdp(g_ui, 100, cy, &dummy);
        draw_fade_overlay_rdp(fade_alpha, &dummy);
    }

    rdpq_sync_pipe();
    rdpq_detach_show();
}

void render2d_draw_naming(const char *name, int grid_x, int grid_y, uint8_t cursor_phase, uint8_t fade_alpha) {
    static const char *k_rows[6] = {
        "A B C D E F G H I J",
        "K L M N O P Q R S T",
        "U V W X Y Z a b c d",
        "e f g h i j k l m n",
        "o p q r s t u v w x",
        "y z 0 1 2 3 4 5 6 7"
    };
    display_context_t disp = display_get();
    if (!disp) return;

    rdpq_attach(disp, NULL);
    rdpq_clear(RGBA32(0, 0, 0, 255));

    if (g_ui && g_ui->win_atlas && g_ui->font_atlas) {
        render2d_stats_t dummy = {0};
        draw_ui_window_box_rdp(g_ui, 32, 16, 32, 7, 56, &dummy);
        if (g_ports) {
            draw_portrait_rdp(g_ports, 0, 48, 30, &dummy);
        }
        draw_ui_text_rdp(g_ui, "NAME:", 80, 24, 16, &dummy);
        draw_ui_text_rdp(g_ui, name ? name : "Crono", 128, 24, 16, &dummy);
        draw_ui_text_rdp(g_ui, "A:Add  B:Del  Start:OK", 80, 42, 32, &dummy);

        draw_ui_window_box_rdp(g_ui, 32, 76, 32, 18, 144, &dummy);
        for (int r = 0; r < 6; r++) {
            draw_ui_text_rdp(g_ui, k_rows[r], 48, 82 + r * 18, 32, &dummy);
        }
        draw_ui_text_rdp(g_ui, "OK        DEFAULT", 48, 192, 32, &dummy);

        int cx = (grid_y < 6) ? (44 + grid_x * 18) : (grid_x < 5 ? 44 : 116);
        int cy = (grid_y < 6) ? (88 + grid_y * 18) : 198;
        draw_ui_cursor_rdp(g_ui, cx, cy + ((cursor_phase & 1U) ? 1 : 0), &dummy);
        draw_fade_overlay_rdp(fade_alpha, &dummy);
    }

    rdpq_sync_pipe();
    rdpq_detach_show();
}

void render2d_draw_save_slots(int sel, const bool *slot_valid, const char (*slot_names)[8],
                              const uint16_t *slot_maps, const uint8_t *slot_lvs,
                              uint8_t cursor_phase, uint8_t fade_alpha) {
    display_context_t disp = display_get();
    if (!disp) return;

    rdpq_attach(disp, NULL);
    rdpq_clear(RGBA32(0, 0, 0, 255));

    if (g_ui && g_ui->win_atlas && g_ui->font_atlas) {
        render2d_stats_t dummy = {0};
        draw_ui_window_box_rdp(g_ui, 32, 24, 32, 22, 176, &dummy);
        draw_ui_text_rdp(g_ui, "SELECT FILE", 48, 28, 32, &dummy);
        for (int i = 0; i < 3; i++) {
            char line[48];
            if (slot_valid && slot_valid[i]) {
                snprintf(line, sizeof(line), "%d. %s  LV %u  MAP %u",
                         i + 1, slot_names[i], (unsigned)slot_lvs[i], (unsigned)slot_maps[i]);
            } else {
                snprintf(line, sizeof(line), "%d. --- EMPTY ---", i + 1);
            }
            draw_ui_text_rdp(g_ui, line, 60, 56 + i * 36, 48, &dummy);
        }
        draw_ui_text_rdp(g_ui, "B: Back", 48, 172, 16, &dummy);
        draw_ui_cursor_rdp(g_ui, 44, 62 + sel * 36 + ((cursor_phase & 1U) ? 1 : 0), &dummy);
        draw_fade_overlay_rdp(fade_alpha, &dummy);
    }

    rdpq_sync_pipe();
    rdpq_detach_show();
}

void render2d_draw_menu_overlay(int sel, const char *body, uint8_t cursor_phase) {
    display_context_t disp = display_get();
    if (!disp) return;

    rdpq_attach(disp, NULL);
    rdpq_clear(RGBA32(0, 0, 0, 255));

    if (g_ui && g_ui->win_atlas && g_ui->font_atlas) {
        render2d_stats_t dummy = {0};
        /* Left party/info window (25x26 = 200x208) */
        draw_ui_window_box_rdp(g_ui, 16, 16, 25, 26, 208, &dummy);
        if (g_ports) {
            draw_portrait_rdp(g_ports, 0, 28, 28, &dummy);
        }
        if (body && body[0]) {
            draw_ui_text_rdp(g_ui, body, 16, 56, 255, &dummy);
        }

        /* Right command window (12x20 = 96x160) */
        draw_ui_window_box_rdp(g_ui, 216, 16, 11, 18, 144, &dummy);
        draw_ui_text_rdp(g_ui, "Items\nTechs\nEquip\nStatus\nOrder\nConfig\nSave", 220, 22, 128, &dummy);
        if (sel >= 0 && sel < 7) {
            draw_ui_cursor_rdp(g_ui, 214, 30 + sel * 16 + ((cursor_phase & 1U) ? 1 : 0), &dummy);
        }
    }

    rdpq_sync_pipe();
    rdpq_detach_show();
}

void render2d_draw_scene_v2(const ctn_loaded_map_t *map,
                            int off_x,
                            int off_y,
                            const render2d_sprite_t *sprites,
                            uint16_t n_sprites,
                            const render2d_dialog_t *dlg,
                            uint8_t fade_alpha,
                            render2d_stats_t *stats) {
    render2d_stats_t local;
    if (!stats) stats = &local;
    memset(stats, 0, sizeof(*stats));
    if (!map) return;

    ensure_baked(map);
    if (!g_baked.tiles) return;

    display_context_t disp = display_get();
    if (!disp) return;

    uint64_t t_work0 = get_ticks();
    rdpq_attach(disp, NULL);
    rdpq_clear(RGBA32(0, 0, 0, 255));
    stats->rdp_cmds += 2U;

    /* Upload all 8 map palettes (0..127) */
    rdpq_tex_upload_tlut(map->palettes_rgba5551, 0, 128);
    stats->uploads++;
    stats->rdp_cmds++;

    int cur_pass = -1;
    int cur_key  = -1;
    bool drew_p2 = false;
    bool drew_p3 = false;

    for (uint32_t i = 0; i < g_baked.count; i++) {
        const r2d_baked_tile_t *t = &g_baked.tiles[i];
        int x = off_x + (int)t->x0;
        int y = off_y + (int)t->y0;
        if (x + 8 <= 0 || x >= 320 || y + 8 <= 0 || y >= 240) continue;

        uint32_t t_pass = R2D_PASS(t->meta);
        if (!drew_p2 && t_pass >= 3U && n_sprites > 0) {
            draw_sprites_pass(map, sprites, n_sprites, off_x, off_y, 2U, stats);
            drew_p2 = true;
            cur_pass = -1;
            cur_key  = -1;
        }
        if (!drew_p3 && t_pass >= 5U && n_sprites > 0) {
            if (!drew_p2) {
                draw_sprites_pass(map, sprites, n_sprites, off_x, off_y, 2U, stats);
                drew_p2 = true;
            }
            draw_sprites_pass(map, sprites, n_sprites, off_x, off_y, 3U, stats);
            drew_p3 = true;
            cur_pass = -1;
            cur_key  = -1;
        }

        if ((int)t_pass != cur_pass) {
            cur_pass = (int)t_pass;
            rdpq_set_mode_copy(true);
            rdpq_mode_tlut(TLUT_RGBA16);
            rdpq_mode_filter(FILTER_POINT);
            rdpq_mode_dithering(DITHER_NONE_NONE);
            stats->rdp_cmds += 4U;
            cur_key = -1;
        }

        int key = (int)(t->meta & 0x01FFU);
        if (key != cur_key) {
            cur_key = key;
            uint8_t *atlas = R2D_ISL3(t->meta) ? map->atlas_l3 : map->atlas_l12;
            surface_t surf = surface_make(atlas + (size_t)R2D_PAGE(t->meta) * 2048U, FMT_CI4, 64, 64, 32);
            rdpq_texparms_t parms = { .palette = (uint8_t)R2D_PAL(t->meta) };
            rdpq_tex_upload(TILE0, &surf, &parms);
            stats->uploads++;
            stats->rdp_cmds++;
        }

        draw_clipped_8x8(x, y, (int)t->s0, (int)t->t0, stats);
    }

    if (!drew_p2 && n_sprites > 0) {
        draw_sprites_pass(map, sprites, n_sprites, off_x, off_y, 2U, stats);
    }
    if (!drew_p3 && n_sprites > 0) {
        draw_sprites_pass(map, sprites, n_sprites, off_x, off_y, 3U, stats);
    }

    draw_fade_overlay_rdp(fade_alpha, stats);

    if (dlg && dlg->vis_pct > 0U && g_ui) {
        int box_x = 32; /* 256px window centered on 320px */
        int box_y = (dlg->pos == 1) ? 8 : 152;
        int vis_h = ((int)dlg->vis_pct * 80) / 100;
        draw_ui_window_rdp(g_ui, box_x, box_y, vis_h, stats);
        if (dlg->vis_pct >= 100U && dlg->text && dlg->text[0]) {
            draw_ui_text_rdp(g_ui, dlg->text, box_x, box_y, dlg->max_chars, stats);
            if (dlg->show_cursor) {
                if (dlg->choice_sel >= 0 && dlg->choice_sel < 2) {
                    int cy = box_y + 10 + (int)dlg->choice_lines[dlg->choice_sel] * 16;
                    draw_ui_cursor_rdp(g_ui, box_x + 4, cy, stats);
                } else {
                    int bob = (dlg->cursor_phase & 1U) ? 1 : 0;
                    draw_ui_cursor_rdp(g_ui, box_x + 232, box_y + 58 + bob, stats);
                }
            }
        }
    }

    rdpq_sync_pipe();
    rdpq_detach_show();
    stats->work_ticks = get_ticks() - t_work0;
    stats->rdp_cmds += 2U;
    stats->fb_addr = (uint32_t)(uintptr_t)disp->buffer;
}

void render2d_draw_scene_ex(const ctn_loaded_map_t *map,
                            int off_x,
                            int off_y,
                            const render2d_sprite_t *sprites,
                            uint16_t n_sprites,
                            const char *dialog_text,
                            uint8_t dialog_pos,
                            render2d_stats_t *stats) {
    render2d_dialog_t dlg;
    memset(&dlg, 0, sizeof(dlg));
    if (dialog_text && dialog_text[0]) {
        dlg.text = dialog_text;
        dlg.pos = dialog_pos;
        dlg.max_chars = 0xFFFFU;
        dlg.vis_pct = 100U;
        dlg.show_cursor = true;
    }
    render2d_draw_scene_v2(map, off_x, off_y, sprites, n_sprites,
                           (dialog_text && dialog_text[0]) ? &dlg : NULL, 0U, stats);
}

void render2d_draw_scene(const ctn_loaded_map_t *map,
                         int off_x,
                         int off_y,
                         const render2d_sprite_t *sprite,
                         render2d_stats_t *stats) {
    render2d_draw_scene_ex(map, off_x, off_y, sprite, sprite ? 1U : 0U, NULL, 0U, stats);
}

void render2d_draw_map_static(const ctn_loaded_map_t *map, int off_x, int off_y, render2d_stats_t *stats) {
    render2d_draw_scene(map, off_x, off_y, NULL, stats);
}
