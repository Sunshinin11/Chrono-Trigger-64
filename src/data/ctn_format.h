#ifndef CT64_CTN_FORMAT_H
#define CT64_CTN_FORMAT_H

#include <stdint.h>

#define CTN_MANIFEST_MAGIC 0x43544E30U /* "CTN0" */
#define CTN_MAP_MAGIC      0x43544D30U /* "CTM0" */
#define CTN_ACTOR_MAGIC    0x43544130U /* "CTA0" */
#define CTN_MAP_VERSION    3U

/* Big-endian manifest header (14 bytes) */
typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t num_maps;
    uint16_t num_chars;
    uint32_t reserved;
} ctn_manifest_hdr_t;

/* Big-endian per-map manifest entry (16 bytes) */
typedef struct __attribute__((packed)) {
    uint16_t map_pak_id;
    uint16_t actr_pak_id;
    uint16_t pal_id;
    uint16_t evt_id;
    uint8_t  bound_x0;
    uint8_t  bound_y0;
    uint8_t  bound_x1;
    uint8_t  bound_y1;
    uint8_t  music_id;
    uint8_t  flags;
    uint16_t reserved;
} ctn_map_index_t;

/* Big-endian map package header (64 bytes) */
typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t map_id;
    uint8_t  vw;
    uint8_t  vh;
    uint8_t  n_pages_l12;
    uint8_t  n_pages_l3;
    uint16_t n_meta_l12;
    uint16_t n_meta_l3;
    uint16_t n_exits;
    uint16_t reserved;
    uint32_t off_pal;
    uint32_t off_atlas_l12;
    uint32_t off_atlas_l3;
    uint32_t off_quads_l12;
    uint32_t off_quads_l3;
    uint32_t off_l1;
    uint32_t off_l2;
    uint32_t off_l3;
    uint32_t off_exits;
    uint32_t off_col; /* vw * vh bytes: bit 7 (0x80) = solid, bit 6 (0x40) = z-plane */
    uint8_t  sx0;     /* scroll_mask left (0x80 = full map) */
    uint8_t  sy0;
    uint8_t  sx1;
    uint8_t  sy1;
} ctn_map_hdr_t;

/* Big-endian actor package header (32 bytes) */
typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint8_t  n_frames;
    uint8_t  n_pages;
    uint32_t off_pal;
    uint32_t off_atlas;
    uint32_t off_frames;
    uint8_t  pad[12];
} ctn_actor_hdr_t;

typedef struct __attribute__((packed)) {
    int8_t  dx;
    int8_t  dy;
    uint8_t slot;
    uint8_t page;
} ctn_actor_quad_t;

typedef struct __attribute__((packed)) {
    uint8_t          n_quads;
    uint8_t          pad[3];
    ctn_actor_quad_t quads[16];
} ctn_actor_frame_t;

typedef struct __attribute__((packed)) {
    uint8_t  x;
    uint8_t  y;
    uint8_t  w;
    uint8_t  h;
    uint16_t dest_map;
    uint8_t  dest_x;
    uint8_t  dest_y;
} ctn_exit_t;

/* Packed 16-bit quadrant descriptor in quads_l12/quads_l3:
 * [page_id:5][pal:3][prio:1][slot:6][valid:1] */
#define CTN_QUAD_VALID(q)   ((q) & 0x0001U)
#define CTN_QUAD_SLOT(q)    (((q) >> 1) & 0x3FU)
#define CTN_QUAD_PRIO(q)    (((q) >> 7) & 0x01U)
#define CTN_QUAD_PAL(q)     (((q) >> 8) & 0x07U)
#define CTN_QUAD_PAGE(q)    (((q) >> 11) & 0x1FU)

#define CTN_EVENT_MAGIC 0x43544530U /* "CTE0" */
#define CTN_UI_MAGIC    0x43545530U /* "CTU0" */
#define CTN_ROGO_MAGIC  0x43545230U /* "CTR0" */
#define CTN_PORT_MAGIC  0x43545030U /* "CTP0" */

/* Big-endian event package header (32 bytes) */
typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t n_actors;
    uint16_t n_strings;
    uint16_t reserved;
    uint32_t script_len;
    uint32_t off_actors;
    uint32_t off_script;
    uint32_t off_str_offs;
    uint32_t off_strings;
} ctn_event_hdr_t;

/* Big-endian UI theme & font package header (32 bytes) */
typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t flags;
    uint32_t off_pal;
    uint32_t off_win;
    uint32_t off_cur;
    uint32_t off_font;
    uint32_t off_widths;
    uint32_t reserved;
} ctn_ui_hdr_t;

/* Big-endian ROGO.TIM package header (16 bytes) */
typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t width;
    uint16_t height;
    uint16_t reserved;
    uint32_t off_pal;
    uint32_t off_pix;
} ctn_rogo_hdr_t;

/* Big-endian party portraits package header (16 bytes) */
typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t n_portraits;
    uint32_t off_pal;
    uint32_t off_pix;
} ctn_port_hdr_t;

#endif
