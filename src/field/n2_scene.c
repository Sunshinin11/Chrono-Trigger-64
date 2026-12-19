#include "n2_scene.h"
#include "../platform/platform.h"
#include "../data/ctn_data.h"
#include "../event/event_vm.h"
#include "../render2d/render2d.h"

#include <libdragon.h>
#include <stdio.h>
#include <string.h>

enum {
    DIR_S = 0,
    DIR_N = 1,
    DIR_W = 2,
    DIR_E = 3,
};

static bool is_tile_solid(const ctn_loaded_map_t *map, int tx, int ty) {
    if (tx < 0 || tx >= (int)map->vw || ty < 0 || ty >= (int)map->vh) return true;
    if (!map->collision) return false;
    return (map->collision[ty * (int)map->vw + tx] & 0x80U) != 0;
}

static bool is_foot_blocked(const ctn_loaded_map_t *map, int px, int py) {
    const int x0 = (px - 5) >> 4;
    const int x1 = (px + 5) >> 4;
    const int y0 = (py - 5) >> 4;
    const int y1 = (py + 1) >> 4;
    return is_tile_solid(map, x0, y0) || is_tile_solid(map, x1, y0) ||
           is_tile_solid(map, x0, y1) || is_tile_solid(map, x1, y1);
}

static void find_spawn(const ctn_loaded_map_t *map, uint16_t map_id, int *out_px, int *out_py) {
    int tx = (map_id == 0x0002) ? 7 : 24;
    int ty = (map_id == 0x0002) ? 7 : 16;
    if (!is_tile_solid(map, tx, ty)) {
        *out_px = tx * 16 + 8;
        *out_py = ty * 16 + 8;
        return;
    }
    for (int y = 0; y < (int)map->vh; y++) {
        for (int x = 0; x < (int)map->vw; x++) {
            if (!is_tile_solid(map, x, y)) {
                *out_px = x * 16 + 8;
                *out_py = y * 16 + 8;
                return;
            }
        }
    }
    *out_px = 160;
    *out_py = 120;
}

static void compute_camera(const ctn_loaded_map_t *map, int px, int py,
                           int *out_cam_x, int *out_cam_y,
                           int *out_off_x, int *out_off_y) {
    int mw = (int)map->vw * 16;
    int mh = (int)map->vh * 16;
    int cx = 0, cy = 0;
    int ox = 0, oy = 0;

    if (mw <= 320) {
        ox = (320 - mw) / 2;
    } else {
        cx = px - 160;
        if (cx < 0) cx = 0;
        if (cx > mw - 320) cx = mw - 320;
        ox = -cx;
    }

    if (mh <= 240) {
        oy = (240 - mh) / 2;
    } else {
        cy = py - 120;
        if (cy < 0) cy = 0;
        if (cy > mh - 240) cy = mh - 240;
        oy = -cy;
    }

    *out_cam_x = cx;
    *out_cam_y = cy;
    *out_off_x = ox;
    *out_off_y = oy;
}

static uint32_t fnv1a_u32(uint32_t h, uint32_t v) {
    for (int i = 0; i < 4; i++) {
        h ^= (v & 0xFFU);
        h *= 0x01000193U;
        v >>= 8;
    }
    return h;
}

void n2_run_field(n2_stats_t *out) {
    memset(out, 0, sizeof(*out));
    plat_arenas_init();

    ctn_manifest_t man;
    ctn_loaded_actor_t crono;
    ctn_loaded_map_t map;
    ctn_loaded_event_t evt;
    static evt_vm_t vm;
    uint16_t map_id = 0x0002;

    ctn_reset_actors();
    if (!ctn_load_manifest(&man) ||
        !ctn_load_actor("rom:/native/actors/plyrchr.ctn", &crono) ||
        !ctn_load_map(map_id, &map)) {
        debugf("[N2] ERROR: failed to load manifest/plyrchr/map_002\n");
#ifdef N2_AUTO_TEST
        for (int i = 0; i < 70; i++) debugf("[FLUSH] n2_err_%d\n", i);
#endif
        return;
    }

    uint16_t evt_id = (map_id < man.hdr->num_maps) ? man.maps[map_id].evt_id : 0;
    if (ctn_load_event(evt_id, &evt)) {
        evt_vm_init(&vm, &evt, 6);
    } else {
        evt_vm_init(&vm, NULL, 6);
    }

    int px = 0, py = 0;
    find_spawn(&map, map_id, &px, &py);
    int dir = DIR_S;
    uint32_t walk_ticks = 0;

    uint32_t frames = 0;
    uint32_t over16 = 0;
    double sum_work_ms = 0.0;
    double sum_wall_ms = 0.0;
    double worst_ms = 0.0;
    render2d_stats_t last_stats;
    memset(&last_stats, 0, sizeof(last_stats));
    uint32_t fb_hash = 0;
    uint32_t state_hash = 0x811C9DC5U;
    int cam_x = 0, cam_y = 0, off_x = 0, off_y = 0;

    uint64_t t_run_start = plat_ticks_now();

    for (;;) {
        uint64_t t0 = plat_ticks_now();

        joypad_poll();
        joypad_buttons_t btn  = joypad_get_buttons_pressed(JOYPAD_PORT_1);
        joypad_buttons_t held = joypad_get_buttons(JOYPAD_PORT_1);
        joypad_inputs_t  inp  = joypad_get_inputs(JOYPAD_PORT_1);

        int dx = 0, dy = 0;
        bool switch_map = false;

#ifdef N2_AUTO_TEST
        if (frames < 120) {
            /* Map 0x0002: walk W, S, E, N */
            if (frames < 30)       dx = -2;
            else if (frames < 60)  dy = 2;
            else if (frames < 90)  dx = 2;
            else                   dy = -2;
        } else {
            if (frames == 120) switch_map = true;
            uint32_t f2 = frames - 120;
            /* Map 0x0005: walk S, W, N, E across Leene Square */
            if (f2 < 45)       dy = 2;
            else if (f2 < 90)  dx = -2;
            else if (f2 < 135) dy = -2;
            else               dx = 2;
        }
#else
        if (held.d_left  || inp.stick_x < -24) dx = -2;
        if (held.d_right || inp.stick_x >  24) dx =  2;
        if (held.d_up    || inp.stick_y >  24) dy = -2;
        if (held.d_down  || inp.stick_y < -24) dy =  2;
        if (btn.l || btn.r) switch_map = true;
#endif

        if (switch_map) {
            map_id = (map_id == 0x0002) ? 0x0005 : 0x0002;
            ctn_reset_actors();
            if (!ctn_load_actor("rom:/native/actors/plyrchr.ctn", &crono) ||
                !ctn_load_map(map_id, &map)) break;
            evt_id = (map_id < man.hdr->num_maps) ? man.maps[map_id].evt_id : 0;
            if (ctn_load_event(evt_id, &evt)) {
                evt_vm_init(&vm, &evt, 6);
            } else {
                evt_vm_init(&vm, NULL, 6);
            }
            find_spawn(&map, map_id, &px, &py);
            dir = DIR_S;
            walk_ticks = 0;
        }

        (void)held;
        (void)inp;
        bool press_a = btn.a != 0;
#ifdef N2_AUTO_TEST
        press_a = false;
#endif
        evt_vm_tick(&vm, px, py, (uint8_t)dir, press_a);

        if (!vm.dialog_active) {
            if (press_a) {
                evt_vm_interact(&vm, px, py, (uint8_t)dir);
            }
            if (dx != 0 || dy != 0) {
                if (dy > 0) dir = DIR_S;
                else if (dy < 0) dir = DIR_N;
                else if (dx < 0) dir = DIR_W;
                else if (dx > 0) dir = DIR_E;

                if (dx != 0 && !is_foot_blocked(&map, px + dx, py) &&
                    (!evt_vm_is_blocked(&vm, px + dx, py) || evt_vm_is_blocked(&vm, px, py))) px += dx;
                if (dy != 0 && !is_foot_blocked(&map, px, py + dy) &&
                    (!evt_vm_is_blocked(&vm, px, py + dy) || evt_vm_is_blocked(&vm, px, py))) py += dy;
                walk_ticks++;
            } else {
                walk_ticks = 0;
            }
        } else {
            walk_ticks = 0;
        }

        compute_camera(&map, px, py, &cam_x, &cam_y, &off_x, &off_y);

        render2d_sprite_t sprites[32];
        uint16_t n_sprites = 0;
        sprites[n_sprites++] = (render2d_sprite_t){
            .actor = &crono,
            .x = (int16_t)px,
            .y = (int16_t)py,
            .frame = (uint8_t)(dir * 2 + ((walk_ticks >> 3) & 1U)),
        };
        for (int ai = 0; ai < EVT_MAX_ACTORS && n_sprites < 32; ai++) {
            const evt_actor_t *ea = &vm.actors[ai];
            if (!ea->used || !ea->visible || !ea->sprite) continue;
            sprites[n_sprites++] = (render2d_sprite_t){
                .actor = ea->sprite,
                .x = ea->x,
                .y = ea->y,
                .frame = (uint8_t)(ea->facing * 2U + (ea->anim_frame & 1U)),
            };
        }

        const char *dlg = vm.dialog_active && vm.dialog_text ? (vm.dialog_text + vm.dialog_page_off) : NULL;
        render2d_draw_scene_ex(&map, off_x, off_y, sprites, n_sprites, dlg, vm.dialog_pos, &last_stats);
        frames++;

        state_hash = fnv1a_u32(state_hash, (uint32_t)map_id);
        state_hash = fnv1a_u32(state_hash, (uint32_t)px);
        state_hash = fnv1a_u32(state_hash, (uint32_t)py);
        state_hash = fnv1a_u32(state_hash, (uint32_t)dir);
        state_hash = fnv1a_u32(state_hash, (uint32_t)cam_x);
        state_hash = fnv1a_u32(state_hash, (uint32_t)cam_y);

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
                data_cache_hit_invalidate(fb_ptr, 320U * 240U * 2u);
                fb_hash = plat_fnv1a_32(fb_ptr, 320U * 240U * 2U);
            }
        }

#ifdef N2_AUTO_TEST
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
    out->state_hash = state_hash;
    out->end_px = (int16_t)px;
    out->end_py = (int16_t)py;
    out->end_cam_x = (int16_t)cam_x;
    out->end_cam_y = (int16_t)cam_y;
    out->end_map_id = map_id;
    out->evt_ops_executed = vm.ops_executed;
    out->evt_ops_unhandled = vm.ops_unhandled;
    out->evt_last_unhandled = vm.last_unhandled_op;
    for (int i = 0; i < ARENA_COUNT; i++) {
        out->arena_used[i] = (uint32_t)plat_arena_used((plat_arena_id_t)i);
        out->arena_cap[i]  = (uint32_t)plat_arena_cap((plat_arena_id_t)i);
    }

#ifdef N2_AUTO_TEST
    debugf("[N2] frames=%lu logic_fps=%.2f draw_fps=%.2f work_avg_ms=%.3f work_worst_ms=%.3f wall_avg_ms=%.3f over16=%lu uploads=%lu cmds=%lu tiles=%lu fb_hash=0x%08lX state_hash=0x%08lX end=(map=%u,px=%d,py=%d,cam=%d,%d) evt_ops=%lu unimpl=%lu last_unimpl=0x%02X\n",
           (unsigned long)out->frames,
           out->logic_fps, out->draw_fps,
           out->avg_ms, out->worst_ms, out->wall_avg_ms,
           (unsigned long)out->over16,
           (unsigned long)out->uploads,
           (unsigned long)out->rdp_cmds,
           (unsigned long)out->tiles_drawn,
           (unsigned long)out->fb_hash,
           (unsigned long)out->state_hash,
           (unsigned)out->end_map_id,
           (int)out->end_px, (int)out->end_py,
           (int)out->end_cam_x, (int)out->end_cam_y,
           (unsigned long)out->evt_ops_executed,
           (unsigned long)out->evt_ops_unhandled,
           (unsigned)out->evt_last_unhandled);
    debugf("[N2_ARENAS] state=%lu/%lu map=%lu/%lu atlas=%lu/%lu actors=%lu/%lu cache=%lu/%lu diag=%lu/%lu\n",
           (unsigned long)out->arena_used[0], (unsigned long)out->arena_cap[0],
           (unsigned long)out->arena_used[1], (unsigned long)out->arena_cap[1],
           (unsigned long)out->arena_used[2], (unsigned long)out->arena_cap[2],
           (unsigned long)out->arena_used[3], (unsigned long)out->arena_cap[3],
           (unsigned long)out->arena_used[4], (unsigned long)out->arena_cap[4],
           (unsigned long)out->arena_used[5], (unsigned long)out->arena_cap[5]);
    for (int i = 0; i < 65; i++) {
        debugf("[FLUSH] 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef %02d\n", i);
    }
#endif
}
