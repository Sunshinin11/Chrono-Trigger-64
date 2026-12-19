#ifndef CT64_N2_SCENE_H
#define CT64_N2_SCENE_H

#include "../save/sram.h"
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
    uint32_t state_hash;
    int16_t  end_px;
    int16_t  end_py;
    int16_t  end_cam_x;
    int16_t  end_cam_y;
    uint16_t end_map_id;
    uint32_t arena_used[6];
    uint32_t arena_cap[6];
    uint32_t evt_ops_executed;
    uint32_t evt_ops_unhandled;
    uint8_t  evt_last_unhandled;
} n2_stats_t;

void n2_run_field(n2_stats_t *out);
void n2_run_field_from_save(const ct_save_slot_t *slot, n2_stats_t *out);

#endif
