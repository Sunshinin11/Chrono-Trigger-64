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

#endif
