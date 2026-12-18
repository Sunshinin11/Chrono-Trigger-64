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

void render2d_draw_map_static(const ctn_loaded_map_t *map, int off_x, int off_y, render2d_stats_t *stats);

#endif
