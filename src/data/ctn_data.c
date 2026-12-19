#include "ctn_data.h"
#include "../platform/platform.h"
#include <libdragon.h>
#include <stdio.h>
#include <string.h>

bool ctn_load_manifest(ctn_manifest_t *out) {
    if (!out) return false;
    size_t cap = plat_arena_cap(ARENA_STATE);
    uint8_t *buf = (uint8_t *)plat_arena_alloc(ARENA_STATE, 16384U, 16U);
    if (!buf) return false;
    size_t rd = 0;
    if (!plat_read_file("rom:/native/manifest.ctn", buf, cap, &rd)) return false;
    if (rd < sizeof(ctn_manifest_hdr_t)) return false;
    const ctn_manifest_hdr_t *hdr = (const ctn_manifest_hdr_t *)buf;
    if (hdr->magic != CTN_MANIFEST_MAGIC || hdr->version != 1) return false;
    out->hdr = hdr;
    out->maps = (const ctn_map_index_t *)(buf + sizeof(ctn_manifest_hdr_t));
    return true;
}

bool ctn_load_map(uint16_t map_id, ctn_loaded_map_t *out) {
    if (!out) return false;
    plat_arena_reset(ARENA_MAP);
    plat_arena_reset(ARENA_ATLAS);

    char path[64];
    snprintf(path, sizeof(path), "rom:/native/maps/map_%03u.ctn", (unsigned)map_id);

    /* Read entire map file into ARENA_MAP (up to 64 KiB), leaving room for baked tiles */
    size_t map_cap = plat_arena_cap(ARENA_MAP);
    size_t raw_cap = (map_cap > 64U * 1024U) ? (64U * 1024U) : map_cap;
    uint8_t *raw = (uint8_t *)plat_arena_alloc(ARENA_MAP, raw_cap, 16U);
    if (!raw) return false;
    size_t rd = 0;
    if (!plat_read_file(path, raw, raw_cap, &rd)) return false;
    if (rd < sizeof(ctn_map_hdr_t)) return false;

    const ctn_map_hdr_t *hdr = (const ctn_map_hdr_t *)raw;
    if (hdr->magic != CTN_MAP_MAGIC || hdr->version != CTN_MAP_VERSION) return false;

    size_t pal_bytes = 8U * 16U * sizeof(uint16_t);
    size_t atl12_bytes = (size_t)hdr->n_pages_l12 * 2048U;
    size_t atl3_bytes  = (size_t)hdr->n_pages_l3  * 2048U;

    uint16_t *pal = (uint16_t *)plat_arena_alloc(ARENA_ATLAS, pal_bytes, 16U);
    uint8_t  *a12 = atl12_bytes ? (uint8_t *)plat_arena_alloc(ARENA_ATLAS, atl12_bytes, 16U) : NULL;
    uint8_t  *a3  = atl3_bytes  ? (uint8_t *)plat_arena_alloc(ARENA_ATLAS, atl3_bytes, 16U)  : NULL;
    if (!pal || (atl12_bytes && !a12) || (atl3_bytes && !a3)) return false;

    memcpy(pal, raw + hdr->off_pal, pal_bytes);
    data_cache_hit_writeback(pal, pal_bytes);
    if (atl12_bytes) {
        memcpy(a12, raw + hdr->off_atlas_l12, atl12_bytes);
        data_cache_hit_writeback(a12, atl12_bytes);
    }
    if (atl3_bytes) {
        memcpy(a3, raw + hdr->off_atlas_l3, atl3_bytes);
        data_cache_hit_writeback(a3, atl3_bytes);
    }

    memset(out, 0, sizeof(*out));
    out->hdr = hdr;
    out->map_id = hdr->map_id;
    out->vw = hdr->vw;
    out->vh = hdr->vh;
    out->n_pages_l12 = hdr->n_pages_l12;
    out->n_pages_l3  = hdr->n_pages_l3;
    out->n_meta_l12  = hdr->n_meta_l12;
    out->n_meta_l3   = hdr->n_meta_l3;
    out->n_exits     = hdr->n_exits;
    out->sx0         = hdr->sx0;
    out->sy0         = hdr->sy0;
    out->sx1         = hdr->sx1;
    out->sy1         = hdr->sy1;
    out->palettes_rgba5551 = pal;
    out->atlas_l12   = a12;
    out->atlas_l3    = a3;
    out->quads_l12   = (const uint16_t *)(raw + hdr->off_quads_l12);
    out->quads_l3    = (const uint16_t *)(raw + hdr->off_quads_l3);
    out->layer1      = (const uint16_t *)(raw + hdr->off_l1);
    out->layer2      = (const uint16_t *)(raw + hdr->off_l2);
    out->layer3      = raw + hdr->off_l3;
    out->collision   = (const uint16_t *)(raw + hdr->off_col);
    out->exits       = (const ctn_exit_t *)(raw + hdr->off_exits);
    return true;
}

void ctn_reset_actors(void) {
    plat_arena_reset(ARENA_ACTORS);
}

bool ctn_load_actor(const char *rom_path, ctn_loaded_actor_t *out) {
    if (!rom_path || !out) return false;

    plat_arena_reset(ARENA_CACHE);
    size_t raw_max = 32U * 1024U;
    uint8_t *raw = (uint8_t *)plat_arena_alloc(ARENA_CACHE, raw_max, 16U);
    if (!raw) return false;

    size_t rd = 0;
    if (!plat_read_file(rom_path, raw, raw_max, &rd)) return false;
    if (rd < sizeof(ctn_actor_hdr_t)) return false;

    const ctn_actor_hdr_t *hdr = (const ctn_actor_hdr_t *)raw;
    if (hdr->magic != CTN_ACTOR_MAGIC || hdr->version != 1) return false;

    size_t pal_bytes = 16U * sizeof(uint16_t);
    size_t atl_bytes = (size_t)hdr->n_pages * 2048U;
    size_t frm_bytes = (size_t)hdr->n_frames * sizeof(ctn_actor_frame_t);
    uint16_t *pal = (uint16_t *)plat_arena_alloc(ARENA_ACTORS, pal_bytes, 16U);
    uint8_t  *atl = atl_bytes ? (uint8_t *)plat_arena_alloc(ARENA_ACTORS, atl_bytes, 16U) : NULL;
    ctn_actor_frame_t *frm = frm_bytes ? (ctn_actor_frame_t *)plat_arena_alloc(ARENA_ACTORS, frm_bytes, 16U) : NULL;
    if (!pal || (atl_bytes && !atl) || (frm_bytes && !frm)) return false;

    memcpy(pal, raw + hdr->off_pal, pal_bytes);
    data_cache_hit_writeback(pal, pal_bytes);
    if (atl_bytes) {
        memcpy(atl, raw + hdr->off_atlas, atl_bytes);
        data_cache_hit_writeback(atl, atl_bytes);
    }
    if (frm_bytes) {
        memcpy(frm, raw + hdr->off_frames, frm_bytes);
    }

    memset(out, 0, sizeof(*out));
    out->n_frames = hdr->n_frames;
    out->n_pages = hdr->n_pages;
    memcpy(out->anim_delays, hdr->pad, 8);
    out->pal_rgba5551 = pal;
    out->atlas = atl;
    out->frames = frm;
    return true;
}

bool ctn_load_event(uint16_t evt_id, ctn_loaded_event_t *out) {
    if (!out) return false;
    char path[64];
    snprintf(path, sizeof(path), "rom:/native/events/evt_%03u.ctn", (unsigned)evt_id);

    size_t raw_max = 64U * 1024U;
    uint8_t *raw = (uint8_t *)plat_arena_alloc(ARENA_MAP, raw_max, 16U);
    if (!raw) return false;

    size_t rd = 0;
    if (!plat_read_file(path, raw, raw_max, &rd)) return false;
    if (rd < sizeof(ctn_event_hdr_t)) return false;

    const ctn_event_hdr_t *hdr = (const ctn_event_hdr_t *)raw;
    if (hdr->magic != CTN_EVENT_MAGIC || hdr->version != 1) return false;

    memset(out, 0, sizeof(*out));
    out->n_actors       = hdr->n_actors;
    out->n_strings      = hdr->n_strings;
    out->script_len     = hdr->script_len;
    out->actor_handlers = (const uint16_t *)(raw + hdr->off_actors);
    out->script         = (const uint8_t *)(raw + hdr->off_script);
    out->str_offs       = (const uint32_t *)(raw + hdr->off_str_offs);
    out->strings        = (const char *)(raw + hdr->off_strings);
    return true;
}

bool ctn_load_ui_theme(ctn_loaded_ui_t *out) {
    if (!out) return false;
    plat_arena_reset(ARENA_CACHE);
    size_t raw_max = 16U * 1024U;
    uint8_t *raw = (uint8_t *)plat_arena_alloc(ARENA_CACHE, raw_max, 16U);
    if (!raw) return false;

    size_t rd = 0;
    if (!plat_read_file("rom:/native/ui_theme.ctn", raw, raw_max, &rd)) return false;
    if (rd < sizeof(ctn_ui_hdr_t)) return false;

    const ctn_ui_hdr_t *hdr = (const ctn_ui_hdr_t *)raw;
    if (hdr->magic != CTN_UI_MAGIC || hdr->version != 1) return false;

    size_t pal_bytes    = 16U * sizeof(uint16_t);
    size_t win_bytes    = 768U;   /* 64x24 CI4 */
    size_t cur_bytes    = 128U;   /* 16x16 CI4 */
    size_t font_bytes   = 6912U;  /* 128x108 CI4 */
    size_t tables_bytes = 192U;   /* 96 widths + 96 glyph_idx */

    uint16_t *pal    = (uint16_t *)plat_arena_alloc(ARENA_STATE, pal_bytes, 16U);
    uint8_t  *win    = (uint8_t *)plat_arena_alloc(ARENA_STATE, win_bytes, 16U);
    uint8_t  *cur    = (uint8_t *)plat_arena_alloc(ARENA_STATE, cur_bytes, 16U);
    uint8_t  *font   = (uint8_t *)plat_arena_alloc(ARENA_STATE, font_bytes, 16U);
    uint8_t  *tables = (uint8_t *)plat_arena_alloc(ARENA_STATE, tables_bytes, 16U);
    if (!pal || !win || !cur || !font || !tables) return false;

    memcpy(pal,    raw + hdr->off_pal,    pal_bytes);
    memcpy(win,    raw + hdr->off_win,    win_bytes);
    memcpy(cur,    raw + hdr->off_cur,    cur_bytes);
    memcpy(font,   raw + hdr->off_font,   font_bytes);
    memcpy(tables, raw + hdr->off_widths, tables_bytes);

    data_cache_hit_writeback(pal,  pal_bytes);
    data_cache_hit_writeback(win,  win_bytes);
    data_cache_hit_writeback(cur,  cur_bytes);
    data_cache_hit_writeback(font, font_bytes);

    memset(out, 0, sizeof(*out));
    out->pal_rgba5551 = pal;
    out->win_atlas    = win;
    out->cur_atlas    = cur;
    out->font_atlas   = font;
    out->widths       = tables;
    out->glyph_idx    = tables + 96;
    return true;
}

bool ctn_load_rogo(ctn_loaded_rogo_t *out) {
    if (!out) return false;
    plat_arena_reset(ARENA_CACHE);
    size_t raw_max = 80U * 1024U;
    uint8_t *raw = (uint8_t *)plat_arena_alloc(ARENA_CACHE, raw_max, 16U);
    if (!raw) return false;

    size_t rd = 0;
    if (!plat_read_file("rom:/native/rogo.ctn", raw, raw_max, &rd)) return false;
    if (rd < sizeof(ctn_rogo_hdr_t)) return false;

    const ctn_rogo_hdr_t *hdr = (const ctn_rogo_hdr_t *)raw;
    if (hdr->magic != CTN_ROGO_MAGIC || hdr->version != 1) return false;

    size_t pal_bytes = 256U * sizeof(uint16_t);
    size_t pix_bytes = (size_t)hdr->width * (size_t)hdr->height;
    uint16_t *pal = (uint16_t *)plat_arena_alloc(ARENA_CACHE, pal_bytes, 16U);
    uint8_t  *pix = (uint8_t *)plat_arena_alloc(ARENA_CACHE, pix_bytes, 16U);
    if (!pal || !pix) return false;

    memcpy(pal, raw + hdr->off_pal, pal_bytes);
    memcpy(pix, raw + hdr->off_pix, pix_bytes);
    data_cache_hit_writeback(pal, pal_bytes);
    data_cache_hit_writeback(pix, pix_bytes);

    out->width = hdr->width;
    out->height = hdr->height;
    out->pal_rgba5551 = pal;
    out->pixels = pix;
    return true;
}

bool ctn_load_portraits(ctn_loaded_portraits_t *out) {
    if (!out) return false;
    plat_arena_reset(ARENA_CACHE);
    size_t raw_max = 4096U;
    uint8_t *raw = (uint8_t *)plat_arena_alloc(ARENA_CACHE, raw_max, 16U);
    if (!raw) return false;

    size_t rd = 0;
    if (!plat_read_file("rom:/native/portraits.ctn", raw, raw_max, &rd)) return false;
    if (rd < sizeof(ctn_port_hdr_t)) return false;

    const ctn_port_hdr_t *hdr = (const ctn_port_hdr_t *)raw;
    if (hdr->magic != CTN_PORT_MAGIC || hdr->version != 1) return false;

    size_t pal_bytes = (size_t)hdr->n_portraits * 16U * sizeof(uint16_t);
    size_t pix_bytes = (size_t)hdr->n_portraits * 288U;
    uint16_t *pal = (uint16_t *)plat_arena_alloc(ARENA_STATE, pal_bytes, 16U);
    uint8_t  *pix = (uint8_t *)plat_arena_alloc(ARENA_STATE, pix_bytes, 16U);
    if (!pal || !pix) return false;

    memcpy(pal, raw + hdr->off_pal, pal_bytes);
    memcpy(pix, raw + hdr->off_pix, pix_bytes);
    data_cache_hit_writeback(pal, pal_bytes);
    data_cache_hit_writeback(pix, pix_bytes);

    out->n_portraits = hdr->n_portraits;
    out->pal_rgba5551 = pal;
    out->pixels = pix;
    return true;
}
