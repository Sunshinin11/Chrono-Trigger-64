#include "render2d.h"
#include "../platform/platform.h"
#include <libdragon.h>
#include <stdbool.h>
#include <string.h>

typedef struct {
    uint8_t pass;
    uint8_t page;
    uint8_t pal;
    uint8_t is_l3;
    uint8_t s0;
    uint8_t t0;
    int16_t x0;
    int16_t y0;
} r2d_baked_tile_t;

static struct {
    const ctn_loaded_map_t *map_ptr;
    uint16_t map_id;
    int      off_x;
    int      off_y;
    r2d_baked_tile_t *tiles;
    uint32_t count;
} g_baked;

static void bake_layer_pass(const ctn_loaded_map_t *map,
                            const uint8_t *layer,
                            const uint16_t *quads,
                            uint16_t n_meta,
                            uint8_t n_pages,
                            uint8_t pass_idx,
                            uint8_t is_l3,
                            int want_prio,
                            int off_x,
                            int off_y,
                            r2d_baked_tile_t *out,
                            uint32_t *io_count,
                            uint32_t max_count) {
    if (!layer || !quads || n_pages == 0) return;

    int vw = (int)map->vw;
    int vh = (int)map->vh;

    for (uint8_t page = 0; page < n_pages; page++) {
        for (uint8_t pal = 0; pal < 8; pal++) {
            for (int ty = 0; ty < vh; ty++) {
                int by0 = off_y + ty * 16;
                if (by0 + 16 <= 0 || by0 >= 240) continue;
                for (int tx = 0; tx < vw; tx++) {
                    uint8_t mid = layer[ty * vw + tx];
                    if (mid == 0 || mid >= n_meta) continue;
                    int bx0 = off_x + tx * 16;
                    if (bx0 + 16 <= 0 || bx0 >= 320) continue;

                    const uint16_t *q = &quads[(size_t)mid * 4U];
                    for (int qi = 0; qi < 4; qi++) {
                        uint16_t desc = q[qi];
                        if (!CTN_QUAD_VALID(desc)) continue;
                        if ((int)CTN_QUAD_PRIO(desc) != want_prio) continue;
                        if (CTN_QUAD_PAGE(desc) != page || CTN_QUAD_PAL(desc) != pal) continue;
                        if (*io_count >= max_count) return;

                        uint16_t slot = CTN_QUAD_SLOT(desc);
                        r2d_baked_tile_t *t = &out[(*io_count)++];
                        t->pass  = pass_idx;
                        t->page  = page;
                        t->pal   = pal;
                        t->is_l3 = is_l3;
                        t->s0    = (uint8_t)((slot & 7U) * 8U);
                        t->t0    = (uint8_t)((slot >> 3) * 8U);
                        t->x0    = (int16_t)(bx0 + (qi & 1) * 8);
                        t->y0    = (int16_t)(by0 + (qi >> 1) * 8);
                    }
                }
            }
        }
    }
}

static void ensure_baked(const ctn_loaded_map_t *map, int off_x, int off_y) {
    if (g_baked.tiles && g_baked.map_ptr == map && g_baked.map_id == map->map_id &&
        g_baked.off_x == off_x && g_baked.off_y == off_y) {
        return;
    }

    uint32_t max_tiles = (uint32_t)map->vw * (uint32_t)map->vh * 4U * 3U;
    r2d_baked_tile_t *buf = (r2d_baked_tile_t *)plat_arena_alloc(
        ARENA_MAP, (size_t)max_tiles * sizeof(r2d_baked_tile_t), 16U);
    if (!buf) return;

    uint32_t cnt = 0;
    /* SNES Mode 1 priority: BG2(L2) prio 0 -> BG1(L1) prio 0 -> BG2(L2) prio 1 -> BG1(L1) prio 1 -> L3 */
    bake_layer_pass(map, map->layer2, map->quads_l12, map->n_meta_l12, map->n_pages_l12, 0, 0, 0, off_x, off_y, buf, &cnt, max_tiles);
    bake_layer_pass(map, map->layer1, map->quads_l12, map->n_meta_l12, map->n_pages_l12, 1, 0, 0, off_x, off_y, buf, &cnt, max_tiles);
    bake_layer_pass(map, map->layer2, map->quads_l12, map->n_meta_l12, map->n_pages_l12, 2, 0, 1, off_x, off_y, buf, &cnt, max_tiles);
    bake_layer_pass(map, map->layer1, map->quads_l12, map->n_meta_l12, map->n_pages_l12, 3, 0, 1, off_x, off_y, buf, &cnt, max_tiles);
    bake_layer_pass(map, map->layer3, map->quads_l3,  map->n_meta_l3,  map->n_pages_l3,  4, 1, 0, off_x, off_y, buf, &cnt, max_tiles);
    bake_layer_pass(map, map->layer3, map->quads_l3,  map->n_meta_l3,  map->n_pages_l3,  5, 1, 1, off_x, off_y, buf, &cnt, max_tiles);

    g_baked.map_ptr = map;
    g_baked.map_id  = map->map_id;
    g_baked.off_x   = off_x;
    g_baked.off_y   = off_y;
    g_baked.tiles   = buf;
    g_baked.count   = cnt;
}

void render2d_draw_map_static(const ctn_loaded_map_t *map, int off_x, int off_y, render2d_stats_t *stats) {
    render2d_stats_t local;
    if (!stats) stats = &local;
    memset(stats, 0, sizeof(*stats));
    if (!map) return;

    ensure_baked(map, off_x, off_y);
    if (!g_baked.tiles) return;

    display_context_t disp = display_get();
    if (!disp) return;

    uint64_t t_work0 = get_ticks();
    rdpq_attach(disp, NULL);
    rdpq_clear(RGBA32(0, 0, 0, 255));
    stats->rdp_cmds += 2U;

    /* Upload all 8 RGBA5551 palettes (128 colors = 256 B) to TMEM TLUT slots 0..7 once */
    rdpq_tex_upload_tlut(map->palettes_rgba5551, 0, 128);
    stats->uploads++;
    stats->rdp_cmds++;

    int cur_pass = -1;
    int cur_key  = -1;

    for (uint32_t i = 0; i < g_baked.count; i++) {
        const r2d_baked_tile_t *t = &g_baked.tiles[i];
        if ((int)t->pass != cur_pass) {
            cur_pass = (int)t->pass;
            bool transparent = (cur_pass != 0);
            rdpq_set_mode_copy(transparent);
            rdpq_mode_tlut(TLUT_RGBA16);
            rdpq_mode_filter(FILTER_POINT);
            rdpq_mode_dithering(DITHER_NONE_NONE);
            stats->rdp_cmds += 4U;
            cur_key = -1;
        }

        int key = ((int)t->is_l3 << 8) | ((int)t->page << 3) | (int)t->pal;
        if (key != cur_key) {
            cur_key = key;
            uint8_t *atlas = t->is_l3 ? map->atlas_l3 : map->atlas_l12;
            surface_t surf = surface_make(atlas + (size_t)t->page * 2048U, FMT_CI4, 64, 64, 32);
            rdpq_texparms_t parms = { .palette = t->pal };
            rdpq_tex_upload(TILE0, &surf, &parms);
            stats->uploads++;
            stats->rdp_cmds++;
        }

        rdpq_texture_rectangle(TILE0, t->x0, t->y0, t->x0 + 8, t->y0 + 8, t->s0, t->t0);
        stats->tiles_drawn++;
        stats->rdp_cmds++;
    }

    rdpq_sync_pipe();
    rdpq_detach_show();
    stats->work_ticks = get_ticks() - t_work0;
    stats->rdp_cmds += 2U;
    stats->fb_addr = (uint32_t)(uintptr_t)disp->buffer;
}
