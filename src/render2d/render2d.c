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

static void ensure_baked(const ctn_loaded_map_t *map) {
    if (g_baked.tiles && g_baked.map_ptr == map && g_baked.map_id == map->map_id) {
        return;
    }

    uint32_t max_tiles = (uint32_t)map->vw * (uint32_t)map->vh * 4U * 3U;
    r2d_baked_tile_t *buf = (r2d_baked_tile_t *)plat_arena_alloc(
        ARENA_MAP, (size_t)max_tiles * sizeof(r2d_baked_tile_t), 16U);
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
    int base_y = off_y + (int)sp->y;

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

static void draw_dialog_window_rdp(int box_y) {
    rdpq_set_mode_fill(RGBA32(215, 222, 235, 255));
    rdpq_fill_rectangle(16, box_y, 304, box_y + 68);
    rdpq_set_fill_color(RGBA32(24, 38, 96, 255));
    rdpq_fill_rectangle(18, box_y + 2, 302, box_y + 66);
    rdpq_set_fill_color(RGBA32(12, 20, 56, 255));
    rdpq_fill_rectangle(20, box_y + 4, 300, box_y + 64);
}

static void draw_dialog_text_cpu(surface_t *disp, const char *text, int box_y) {
    if (!text) return;
    graphics_set_color(graphics_make_color(245, 248, 255, 255), 0);
    int line = 0;
    int col = 0;
    char buf[40];
    const char *p = text;
    while (*p && *p != '\f' && line < 4) {
        if (*p == '\n') {
            buf[col] = '\0';
            graphics_draw_text(disp, 26, box_y + 10 + line * 13, buf);
            line++;
            col = 0;
            p++;
            continue;
        }
        if (col >= 33) {
            int split = col;
            while (split > 0 && buf[split - 1] != ' ') split--;
            if (split > 10) {
                buf[split - 1] = '\0';
                graphics_draw_text(disp, 26, box_y + 10 + line * 13, buf);
                line++;
                int rem = col - split;
                memmove(buf, buf + split, (size_t)rem);
                col = rem;
            } else {
                buf[col] = '\0';
                graphics_draw_text(disp, 26, box_y + 10 + line * 13, buf);
                line++;
                col = 0;
            }
            if (line >= 4) break;
        }
        buf[col++] = *p++;
    }
    if (col > 0 && line < 4) {
        buf[col] = '\0';
        graphics_draw_text(disp, 26, box_y + 10 + line * 13, buf);
    }
    graphics_set_color(graphics_make_color(255, 225, 110, 255), 0);
    graphics_draw_text(disp, 286, box_y + 52, "A");
}

void render2d_draw_scene_ex(const ctn_loaded_map_t *map,
                            int off_x,
                            int off_y,
                            const render2d_sprite_t *sprites,
                            uint16_t n_sprites,
                            const char *dialog_text,
                            uint8_t dialog_pos,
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

    int box_y = (dialog_pos == 1) ? 14 : 158;
    if (dialog_text && dialog_text[0]) {
        draw_dialog_window_rdp(box_y);
        stats->rdp_cmds += 3U;
    }

    rdpq_sync_pipe();
    if (dialog_text && dialog_text[0]) {
        rdpq_detach();
        rspq_wait();
        draw_dialog_text_cpu(disp, dialog_text, box_y);
        display_show(disp);
    } else {
        rdpq_detach_show();
    }
    stats->work_ticks = get_ticks() - t_work0;
    stats->rdp_cmds += 2U;
    stats->fb_addr = (uint32_t)(uintptr_t)disp->buffer;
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
