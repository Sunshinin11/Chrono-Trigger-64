#ifndef CT64_RENDER2D_H
#define CT64_RENDER2D_H

#include "../data/ctn_data.h"
#include <stdint.h>

typedef struct {
    uint32_t uploads;
    uint32_t rdp_cmds;
    uint32_t tiles_drawn;
    uint32_t fb_addr;
    uint64_t work_ticks;
} render2d_stats_t;

typedef struct {
    const ctn_loaded_actor_t *actor;
    int16_t x;
    int16_t y;
    uint8_t frame;
} render2d_sprite_t;

typedef struct {
    const char *text;
    uint8_t     pos;          /* 0=bottom, 1=top */
    uint16_t    max_chars;    /* 0xFFFF = show all */
    uint8_t     vis_pct;      /* 0..100 window open/close */
    bool        show_cursor;  /* waiting indicator */
    uint8_t     cursor_phase; /* animation phase */
    int8_t      choice_sel;   /* -1 = none, 0..1 = active choice */
    uint8_t     choice_lines[2];
} render2d_dialog_t;

void render2d_set_ui_theme(const ctn_loaded_ui_t *ui);
void render2d_invalidate_baked(void);
void render2d_set_portraits(const ctn_loaded_portraits_t *ports);
void render2d_draw_rogo(const ctn_loaded_rogo_t *rogo, uint8_t fade_alpha);
void render2d_draw_title(int sel, bool has_save, uint32_t frame, uint8_t fade_alpha);
void render2d_draw_naming(const char *name, int grid_x, int grid_y, uint8_t cursor_phase, uint8_t fade_alpha);
void render2d_draw_save_slots(int sel, const bool *slot_valid, const char (*slot_names)[8],
                              const uint16_t *slot_maps, const uint8_t *slot_lvs,
                              uint8_t cursor_phase, uint8_t fade_alpha);
void render2d_draw_menu_overlay(int sel, const char *body, uint8_t cursor_phase);
void render2d_draw_map_static(const ctn_loaded_map_t *map, int off_x, int off_y, render2d_stats_t *stats);
void render2d_draw_scene(const ctn_loaded_map_t *map,
                         int off_x,
                         int off_y,
                         const render2d_sprite_t *sprite,
                         render2d_stats_t *stats);
void render2d_draw_scene_ex(const ctn_loaded_map_t *map,
                            int off_x,
                            int off_y,
                            const render2d_sprite_t *sprites,
                            uint16_t n_sprites,
                            const char *dialog_text,
                            uint8_t dialog_pos,
                            render2d_stats_t *stats);
void render2d_draw_scene_v2(const ctn_loaded_map_t *map,
                            int off_x,
                            int off_y,
                            const render2d_sprite_t *sprites,
                            uint16_t n_sprites,
                            const render2d_dialog_t *dlg,
                            uint8_t fade_alpha,
                            render2d_stats_t *stats);

#endif
