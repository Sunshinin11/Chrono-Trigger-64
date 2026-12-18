#include "n1_scene.h"
#include "../platform/platform.h"
#include "../data/ctn_data.h"
#include "../render2d/render2d.h"

#include <libdragon.h>
#include <stdio.h>
#include <string.h>

void n1_run_crono_room(n1_stats_t *out)
{
    memset(out, 0, sizeof(*out));
    plat_arenas_init();

    ctn_manifest_t man;
    ctn_loaded_map_t map;
    if (!ctn_load_manifest(&man) || !ctn_load_map(0x0002, &map)) {
        debugf("[N1] ERROR: failed to load manifest.ctn or map_002.ctn\n");
#ifdef N1_AUTO_TEST
        for (int i = 0; i < 70; i++) debugf("[FLUSH] 0123456789abcdef0123456789abcdef0123456789abcdef err%d\n", i);
#endif
        return;
    }

    int off_x = (320 - (int)map.vw * 16) / 2;
    int off_y = (240 - (int)map.vh * 16) / 2;

    uint32_t frames = 0;
    uint32_t over16 = 0;
    double sum_work_ms = 0.0;
    double sum_wall_ms = 0.0;
    double worst_ms = 0.0;
    render2d_stats_t last_stats;
    memset(&last_stats, 0, sizeof(last_stats));
    uint32_t fb_hash = 0;
    uint32_t vp_hash = 0x811C9DC5u;
    (void)vp_hash;
    uint32_t nonblack_px = 0;

    uint64_t t_run_start = plat_ticks_now();

    for (;;) {
        uint64_t t0 = plat_ticks_now();

        joypad_poll();
        joypad_buttons_t btn = joypad_get_buttons_pressed(JOYPAD_PORT_1);
        joypad_buttons_t held = joypad_get_buttons(JOYPAD_PORT_1);
        (void)btn;
        (void)held;

        render2d_draw_map_static(&map, off_x, off_y, &last_stats);
        frames++;

        uint64_t t1 = plat_ticks_now();
        double wall_ms = plat_ticks_to_ms(t1 - t0);
        double work_ms = plat_ticks_to_ms(last_stats.work_ticks);
        sum_wall_ms += wall_ms;
        sum_work_ms += work_ms;
        if (work_ms > worst_ms) worst_ms = work_ms;
        if (work_ms > 16.7) over16++;

        if (frames == 300) {
            rspq_wait();
            if (last_stats.fb_addr) {
                void *fb_ptr = (void *)(uintptr_t)last_stats.fb_addr;
                data_cache_hit_invalidate(fb_ptr, 320u * 240u * 2u);
                const uint16_t *fb = (const uint16_t *)fb_ptr;
                fb_hash = plat_fnv1a_32(fb, 320u * 240u * 2u);
                for (int y = 0; y < 224; y++) {
                    const uint8_t *row = (const uint8_t *)(fb + (off_y + y) * 320 + off_x);
                    for (int x = 0; x < 256 * 2; x++) {
                        vp_hash ^= row[x];
                        vp_hash *= 0x01000193u;
                    }
                }
                for (uint32_t p = 0; p < 320u * 240u; p++) {
                    if ((fb[p] & 0xFFFEu) != 0) nonblack_px++;
                }
            }
        }

#ifdef N1_AUTO_TEST
        if (frames >= 300) break;
#else
        if (btn.z || btn.b || btn.start || (held.l && held.r)) break;
#endif
    }

    double total_s = plat_ticks_to_ms(plat_ticks_now() - t_run_start) / 1000.0;
    if (total_s <= 0.0) total_s = 0.001;

    out->ok = true;
    out->frames = frames;
    out->logic_fps = (double)frames / total_s;
    out->draw_fps = (double)frames / total_s;
    out->avg_ms = frames ? (sum_work_ms / (double)frames) : 0.0;
    out->worst_ms = worst_ms;
    out->wall_avg_ms = frames ? (sum_wall_ms / (double)frames) : 0.0;
    out->over16 = over16;
    out->uploads = last_stats.uploads;
    out->rdp_cmds = last_stats.rdp_cmds;
    out->tiles_drawn = last_stats.tiles_drawn;
    out->fb_hash = fb_hash;
    out->nonblack_px = nonblack_px;

    for (int i = 0; i < ARENA_COUNT && i < 6; i++) {
        out->arena_used[i] = (uint32_t)plat_arena_used((plat_arena_id_t)i);
        out->arena_cap[i] = (uint32_t)plat_arena_cap((plat_arena_id_t)i);
    }

#ifdef N1_AUTO_TEST
    debugf("[N1] frames=%lu logic_fps=%.2f draw_fps=%.2f work_avg_ms=%.3f work_worst_ms=%.3f wall_avg_ms=%.3f over16=%lu\n",
           (unsigned long)out->frames, out->logic_fps, out->draw_fps,
           out->avg_ms, out->worst_ms, out->wall_avg_ms, (unsigned long)out->over16);
    debugf("[N1] uploads=%lu rdp_cmds=%lu tiles=%lu fb_hash=0x%08lX vp_hash=0x%08lX nonblack_px=%lu\n",
           (unsigned long)out->uploads, (unsigned long)out->rdp_cmds,
           (unsigned long)out->tiles_drawn, (unsigned long)out->fb_hash,
           (unsigned long)vp_hash, (unsigned long)out->nonblack_px);
    for (int i = 0; i < ARENA_COUNT && i < 6; i++) {
        debugf("[N1] arena %-10s used=%lu / cap=%lu\n",
               plat_arena_name((plat_arena_id_t)i),
               (unsigned long)out->arena_used[i],
               (unsigned long)out->arena_cap[i]);
    }
    for (int i = 0; i < 70; i++) {
        debugf("[FLUSH] 0123456789abcdef0123456789abcdef0123456789abcdef z%d\n", i);
    }
#endif
}
