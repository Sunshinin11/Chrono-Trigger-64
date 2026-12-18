#ifndef CT64_N1_SCENE_H
#define CT64_N1_SCENE_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool     ok;
    uint32_t frames;
    double   logic_fps;
    double   draw_fps;
    double   avg_ms;
    double   worst_ms;
    double   wall_avg_ms;
    uint32_t over16;
    uint32_t uploads;
    uint32_t rdp_cmds;
    uint32_t tiles_drawn;
    uint32_t fb_hash;
    uint32_t nonblack_px;
    uint32_t arena_used[6];
    uint32_t arena_cap[6];
} n1_stats_t;

void n1_run_crono_room(n1_stats_t *out);

#endif
