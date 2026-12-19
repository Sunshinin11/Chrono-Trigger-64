#ifndef CT64_CTN_DATA_H
#define CT64_CTN_DATA_H

#include "ctn_format.h"
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    const ctn_manifest_hdr_t *hdr;
    const ctn_map_index_t    *maps;
} ctn_manifest_t;

typedef struct {
    const ctn_map_hdr_t *hdr;
    uint16_t             map_id;
    uint8_t              vw;
    uint8_t              vh;
    uint8_t              n_pages_l12;
    uint8_t              n_pages_l3;
    uint16_t             n_meta_l12;
    uint16_t             n_meta_l3;
    uint16_t             n_exits;
    uint8_t              sx0, sy0, sx1, sy1;
    uint16_t            *palettes_rgba5551; /* 8 * 16 colors = 128 u16s, 16B aligned */
    uint8_t             *atlas_l12;        /* n_pages_l12 * 2048 B, 16B aligned */
    uint8_t             *atlas_l3;         /* n_pages_l3  * 2048 B, 16B aligned */
    const uint16_t      *quads_l12;        /* n_meta_l12 * 4 u16s */
    const uint16_t      *quads_l3;         /* n_meta_l3  * 4 u16s */
    const uint16_t      *layer1;           /* vw * vh u16s (big-endian) */
    const uint16_t      *layer2;           /* vw * vh u16s (big-endian) */
    const uint8_t       *layer3;           /* vw * vh */
    const uint16_t      *collision;        /* vw * vh u16s: shapes 0..30 + prio + inverted */
    const ctn_exit_t    *exits;
} ctn_loaded_map_t;

typedef struct {
    uint8_t                  n_frames;
    uint8_t                  n_pages;
    uint8_t                  anim_delays[8]; /* original 1/60s frame delays from ROM.BIN 0x24FFE0 */
    uint16_t                *pal_rgba5551;   /* 16 u16s, 16B aligned */
    uint8_t                 *atlas;          /* n_pages * 2048 B, 16B aligned */
    const ctn_actor_frame_t *frames;         /* n_frames entries */
} ctn_loaded_actor_t;

typedef struct {
    uint16_t      *pal_rgba5551; /* 16 u16s, 16B aligned */
    uint8_t       *win_atlas;    /* 64x24 CI4 (768 B), 16B aligned */
    uint8_t       *cur_atlas;    /* 16x16 CI4 (128 B), 16B aligned */
    uint8_t       *font_atlas;   /* 128x108 CI4 (6912 B), 16B aligned */
    const uint8_t *widths;       /* 96 bytes for ASCII 32..127 */
    const uint8_t *glyph_idx;    /* 96 bytes for ASCII 32..127 (0xFF = space/missing) */
} ctn_loaded_ui_t;

typedef struct {
    uint16_t        n_actors;
    uint16_t        n_strings;
    uint32_t        script_len;
    const uint16_t *actor_handlers; /* n_actors * 16 u16s */
    const uint8_t  *script;         /* script_len bytes */
    const uint32_t *str_offs;       /* n_strings u32s */
    const char     *strings;        /* null-terminated decoded strings */
} ctn_loaded_event_t;

bool ctn_load_manifest(ctn_manifest_t *out);
bool ctn_load_map(uint16_t map_id, ctn_loaded_map_t *out);
void ctn_reset_actors(void);
typedef struct {
    uint16_t  width;
    uint16_t  height;
    uint16_t *pal_rgba5551; /* 256 u16s, 16B aligned */
    uint8_t  *pixels;       /* width * height CI8, 16B aligned */
} ctn_loaded_rogo_t;

typedef struct {
    uint16_t  n_portraits;
    uint16_t *pal_rgba5551; /* 7 * 16 u16s, 16B aligned */
    uint8_t  *pixels;       /* 7 * 288 B (24x24 CI4), 16B aligned */
} ctn_loaded_portraits_t;

bool ctn_load_actor(const char *rom_path, ctn_loaded_actor_t *out);
bool ctn_load_event(uint16_t evt_id, ctn_loaded_event_t *out);
bool ctn_load_ui_theme(ctn_loaded_ui_t *out);
bool ctn_load_rogo(ctn_loaded_rogo_t *out);
bool ctn_load_portraits(ctn_loaded_portraits_t *out);

#endif
