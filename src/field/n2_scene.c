#include "n2_scene.h"
#include "../platform/platform.h"
#include "../data/ctn_data.h"
#include "../event/event_vm.h"
#include "../render2d/render2d.h"
#include "../menu/menu.h"

#include <libdragon.h>
#include <stdio.h>
#include <string.h>

enum {
    DIR_S = 0,
    DIR_N = 1,
    DIR_W = 2,
    DIR_E = 3,
};

static bool is_pixel_solid(const ctn_loaded_map_t *map, int px, int py) {
    int tx = px >> 4;
    int ty = py >> 4;
    if (tx < 0 || tx >= (int)map->vw || ty < 0 || ty >= (int)map->vh) return true;
    if (!map->collision) return false;
    uint16_t cb = map->collision[ty * (int)map->vw + tx];
    uint8_t shape = (uint8_t)(cb & 0x1FU);
    bool inv = (cb & 0x0100U) != 0;
    int lx = px & 15;
    int ly = py & 15;
    bool solid = false;

    switch (shape) {
        case 0:  solid = false; break;
        case 1:  solid = true; break;
        case 2:  solid = (lx + ly) < 16; break;                  /* Corner45NW */
        case 3:  solid = ((15 - lx) + ly) < 16; break;           /* Corner45NE */
        case 4:  solid = (lx + (15 - ly)) < 16; break;           /* Corner45SW */
        case 5:  solid = ((15 - lx) + (15 - ly)) < 16; break;    /* Corner45SE */
        case 6:  solid = (lx + 2 * ly) < 16; break;              /* Corner30NW */
        case 7:  solid = ((15 - lx) + 2 * ly) < 16; break;       /* Corner30NE */
        case 8:  solid = (lx + 2 * (15 - ly)) < 16; break;       /* Corner30SW */
        case 9:  solid = ((15 - lx) + 2 * (15 - ly)) < 16; break;/* Corner30SE */
        case 10: solid = (2 * lx + ly) < 16; break;              /* Corner22NW */
        case 11: solid = (2 * (15 - lx) + ly) < 16; break;       /* Corner22NE */
        case 12: solid = (2 * lx + (15 - ly)) < 16; break;       /* Corner22SW */
        case 13: solid = (2 * (15 - lx) + (15 - ly)) < 16; break;/* Corner22SE */
        case 14: case 18: solid = (lx + ly) < 24; break;         /* Corner75NW */
        case 15: case 19: solid = ((15 - lx) + ly) < 24; break;  /* Corner75NE */
        case 16: case 20: solid = (lx + (15 - ly)) < 24; break;  /* Corner75SW */
        case 17: case 21: solid = ((15 - lx) + (15 - ly)) < 24; break; /* Corner75SE */
        case 22: case 23: solid = false; break;                  /* StairsSWNE / StairsSENW */
        case 24: solid = (lx < 8); break;                        /* LeftHalf */
        case 25: solid = (ly < 8); break;                        /* TopHalf */
        case 26: solid = (lx < 8 && ly >= 8); break;             /* SW */
        case 27: solid = (lx >= 8 && ly >= 8); break;            /* SE */
        case 28: solid = (lx >= 8 && ly < 8); break;             /* NE */
        case 29: solid = (lx < 8 && ly < 8); break;              /* NW */
        case 30: solid = false; break;                           /* Ladder */
        default: solid = false; break;
    }
    if (inv && shape >= 2U && shape <= 29U && shape != 22U && shape != 23U) {
        solid = !solid;
    }
    return solid;
}

static uint8_t get_col_shape(const ctn_loaded_map_t *map, int px, int py) {
    if (!map->collision || px < 0 || py < 0) return 1U;
    int tx = px >> 4;
    int ty = py >> 4;
    if (tx >= (int)map->vw || ty >= (int)map->vh) return 1U;
    return (uint8_t)(map->collision[ty * (int)map->vw + tx] & 0x001FU);
}

static bool is_foot_blocked(const ctn_loaded_map_t *map, int px, int py) {
    /* Original 16x16 foot-anchored hitbox: (x-8, y-16, x+8, y) [gamestate_scene.rs:265] */
    return is_pixel_solid(map, px - 8, py - 16) ||
           is_pixel_solid(map, px,     py - 16) ||
           is_pixel_solid(map, px + 7, py - 16) ||
           is_pixel_solid(map, px - 8, py - 8)  ||
           is_pixel_solid(map, px + 7, py - 8)  ||
           is_pixel_solid(map, px - 8, py - 1)  ||
           is_pixel_solid(map, px,     py - 1)  ||
           is_pixel_solid(map, px + 7, py - 1);
}

static bool is_tile_solid(const ctn_loaded_map_t *map, int tx, int ty) {
    return is_pixel_solid(map, tx * 16 + 8, ty * 16 + 8);
}

static void find_spawn(const ctn_loaded_map_t *map, const evt_vm_t *vm,
                       int *out_px, int *out_py, int *out_dir) {
    if (vm && vm->pc_spawn_set && !is_foot_blocked(map, vm->pc_spawn_x, vm->pc_spawn_y)) {
        *out_px = vm->pc_spawn_x;
        *out_py = vm->pc_spawn_y;
        *out_dir = (int)vm->pc_spawn_facing;
        return;
    }
    for (int y = 0; y < (int)map->vh; y++) {
        for (int x = 0; x < (int)map->vw; x++) {
            int cx = x * 16 + 8;
            int cy = y * 16 + 15;
            if (!is_tile_solid(map, x, y) && !is_foot_blocked(map, cx, cy)) {
                *out_px = cx;
                *out_py = cy;
                *out_dir = DIR_S;
                return;
            }
        }
    }
    *out_px = 160;
    *out_py = 120;
    *out_dir = DIR_S;
}

static void compute_camera(const ctn_loaded_map_t *map, const evt_vm_t *vm, int px, int py,
                           int *out_cam_x, int *out_cam_y,
                           int *out_off_x, int *out_off_y) {
    int mw = (int)map->vw * 16;
    int mh = (int)map->vh * 16;
    int cx = 0, cy = 0;
    int ox = 0, oy = 0;
    int target_x = (vm && vm->cam_override) ? (int)vm->cam_target_x : px;
    int target_y = (vm && vm->cam_override) ? (int)vm->cam_target_y : (py - 26); /* gamestate_scene.rs:108 */

    if (mw <= 320) {
        ox = (320 - mw) / 2;
    } else {
        cx = target_x - 160;
        if (cx < 0) cx = 0;
        if (cx > mw - 320) cx = mw - 320;
        ox = -cx;
    }

    if (mh <= 240) {
        oy = (240 - mh) / 2;
    } else {
        cy = target_y - 120;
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

void n2_run_field_from_save(const ct_save_slot_t *save_slot, n2_stats_t *out) {
    memset(out, 0, sizeof(*out));
    plat_arenas_init();

    ctn_manifest_t man;
    ctn_loaded_actor_t crono;
    ctn_loaded_map_t map;
    ctn_loaded_event_t evt;
    ctn_loaded_ui_t ui;
    ctn_loaded_portraits_t ports;
    static evt_vm_t vm;
    ct_save_slot_t live_state;
    if (save_slot && save_slot->magic == CT_SAVE_MAGIC) {
        live_state = *save_slot;
    } else {
        ct_save_slot_init_new_game(&live_state, "Crono");
    }
    uint16_t map_id = live_state.map_id;
    uint8_t init_storyline = live_state.storyline;

    ctn_reset_actors();
    if (!ctn_load_ui_theme(&ui) ||
        !ctn_load_manifest(&man) ||
        !ctn_load_actor("rom:/native/actors/plyrchr.ctn", &crono) ||
        !ctn_load_map(map_id, &map)) {
        debugf("[N2] ERROR: failed to load ui/manifest/plyrchr/map\n");
        return;
    }
    render2d_set_ui_theme(&ui);
    if (ctn_load_portraits(&ports)) {
        render2d_set_portraits(&ports);
    }

    uint16_t evt_id = (map_id < man.hdr->num_maps) ? man.maps[map_id].evt_id : 0;
    uint8_t init_globals[EVT_GLOBAL_MEM_SZ];
    memset(init_globals, 0, sizeof(init_globals));
    if (save_slot && save_slot->magic == CT_SAVE_MAGIC) {
        memcpy(init_globals, save_slot->global_mem, sizeof(init_globals));
        init_globals[0] = save_slot->storyline;
    } else {
        init_globals[0] = init_storyline;
    }
    if (map_id < 496U && ctn_load_event(evt_id, &evt)) {
        evt_vm_init_ex(&vm, &evt, &map, init_globals);
    } else {
        evt_vm_init_ex(&vm, NULL, &map, init_globals);
    }
    vm.fade_target = 15U; /* default full brightness unless 0xF0 sets otherwise */

    int px = 0, py = 0, dir = DIR_S;
    if (save_slot && save_slot->magic == CT_SAVE_MAGIC && (save_slot->px != 0 || save_slot->py != 0)) {
        px = save_slot->px;
        py = save_slot->py;
        dir = save_slot->dir;
    } else {
        find_spawn(&map, &vm, &px, &py, &dir);
    }
    int32_t px_fp = (int32_t)px << 8;
    int32_t py_fp = (int32_t)py << 8;
    uint8_t anim_frame = 0;
    uint8_t anim_timer = 0;
    uint8_t cur_fade_alpha = 0;
    uint8_t tb_vis_pct = 0;
    uint16_t tb_chars = 0;
    const char *tb_last_page = NULL;
    uint32_t exit_cooldown = 0;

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
        (void)inp;
        (void)exit_cooldown;

        int32_t vx = 0, vy = 0;
        /* Base walk speed = (1.0 / 18.0) * 16.0 px/tick = 227.55 in 8.8 fixed point; B = 2x dash */
        const int32_t base_spd = held.b ? 455 : 227;

        if (held.d_left  || inp.stick_x < -24) vx = -base_spd;
        if (held.d_right || inp.stick_x >  24) vx =  base_spd;
        if (held.d_up    || inp.stick_y >  24) vy = -base_spd;
        if (held.d_down  || inp.stick_y < -24) vy =  base_spd;

        /* Check door/exit trigger using ROM.BIN 0x250000 exits (no manual bridge) */
        if (exit_cooldown > 0) {
            exit_cooldown--;
        } else if (!vm.dialog_active && map.exits && map.n_exits > 0) {
            int ptx = px >> 4;
            int pty = py >> 4;
            for (uint16_t ei = 0; ei < map.n_exits; ei++) {
                const ctn_exit_t *ex = &map.exits[ei];
                if (ptx >= (int)ex->x && ptx < (int)ex->x + (int)ex->w &&
                    pty >= (int)ex->y && pty < (int)ex->y + (int)ex->h) {
                    uint16_t dst_packed = ex->dest_map;
                    uint16_t dst_map = dst_packed & 0x01FFU;
                    if (dst_map >= man.hdr->num_maps && dst_map != 496U) continue;
                    int shift_x = (dst_packed & 0x0800U) ? -8 : 0;
                    int shift_y = (dst_packed & 0x1000U) ? -8 : 0;
                    uint8_t f_bits = (uint8_t)((dst_packed >> 9) & 0x03U);
                    int dst_dir = (f_bits == 0) ? DIR_N : (f_bits == 1) ? DIR_S : (f_bits == 2) ? DIR_W : DIR_E;
                    int dst_tx = (int)ex->dest_x;
                    int dst_ty = (int)ex->dest_y;

                    /* Fade out to black */
                    for (int f = 1; f <= 8; f++) {
                        uint8_t fa = (uint8_t)((f * 255) / 8);
                        render2d_draw_scene_v2(&map, off_x, off_y, NULL, 0, NULL, fa, NULL);
                    }
                    ctn_reset_actors();
                    if (ctn_load_actor("rom:/native/actors/plyrchr.ctn", &crono) &&
                        ctn_load_map(dst_map, &map)) {
                        map_id = dst_map;
                        evt_id = (map_id < man.hdr->num_maps) ? man.maps[map_id].evt_id : 0;
                        if (map_id < 496U && ctn_load_event(evt_id, &evt)) evt_vm_init_ex(&vm, &evt, &map, vm.global_mem);
                        else evt_vm_init_ex(&vm, NULL, &map, vm.global_mem);
                        vm.fade_target = 15U;
                        cur_fade_alpha = 255U;
                        if (map_id == 496U) {
                            /* Scene -> World Map exits store 8x8 world coords */
                            px = dst_tx * 8 + 4;
                            py = dst_ty * 8 + 7;
                        } else {
                            px = (dst_tx - (int)map.sx0) * 16 + 8 + shift_x;
                            py = (dst_ty - (int)map.sy0) * 16 + 15 + shift_y;
                        }
                        if (px < 8) px = 8;
                        if (py < 16) py = 16;
                        if (px >= (int)map.vw * 16 - 8) px = (int)map.vw * 16 - 8;
                        if (py >= (int)map.vh * 16 - 1) py = (int)map.vh * 16 - 1;
                        px_fp = (int32_t)px << 8;
                        py_fp = (int32_t)py << 8;
                        dir = dst_dir;
                        anim_frame = 0;
                        anim_timer = 0;
                        exit_cooldown = 20;
                        render2d_invalidate_baked();
                    }
                    break;
                }
            }
        }

        bool press_a = btn.a != 0;
        bool cutscene_locked = evt_vm_is_cutscene_locked(&vm);

        if (!cutscene_locked && vm.pc_actor >= 0 && vm.actors[vm.pc_actor].used) {
            vm.actors[vm.pc_actor].x = (int16_t)px;
            vm.actors[vm.pc_actor].y = (int16_t)py;
            vm.actors[vm.pc_actor].facing = (uint8_t)dir;
        }

        evt_vm_tick_ex(&vm, px, py, (uint8_t)dir, press_a, btn.d_up != 0, btn.d_down != 0);

        if (vm.map_tiles_dirty) {
            render2d_invalidate_baked();
            vm.map_tiles_dirty = false;
        }

        if (vm.pending_map_change) {
            uint16_t dst_map = vm.next_map;
            uint8_t dst_tx = vm.next_tx;
            uint8_t dst_ty = vm.next_ty;
            uint8_t dst_dir = vm.next_dir;
            bool instant = vm.next_instant;
            vm.pending_map_change = false;
            if (!instant) {
                for (int f = 1; f <= 8; f++) {
                    render2d_draw_scene_v2(&map, off_x, off_y, NULL, 0, NULL, (uint8_t)((f * 255) / 8), NULL);
                }
            }
            ctn_reset_actors();
            if (ctn_load_actor("rom:/native/actors/plyrchr.ctn", &crono) &&
                ctn_load_map(dst_map, &map)) {
                map_id = dst_map;
                evt_id = (map_id < man.hdr->num_maps) ? man.maps[map_id].evt_id : 0;
                if (map_id < 496U && ctn_load_event(evt_id, &evt)) evt_vm_init_ex(&vm, &evt, &map, vm.global_mem);
                else evt_vm_init_ex(&vm, NULL, &map, vm.global_mem);
                vm.fade_target = 15U;
                cur_fade_alpha = instant ? 0U : 255U;
                if (map_id == 496U) {
                    px = dst_tx * 8 + 4;
                    py = dst_ty * 8 + 7;
                } else {
                    px = (dst_tx - (int)map.sx0) * 16 + 8;
                    py = (dst_ty - (int)map.sy0) * 16 + 15;
                }
                px_fp = (int32_t)px << 8;
                py_fp = (int32_t)py << 8;
                dir = dst_dir;
                anim_frame = 0;
                anim_timer = 0;
                exit_cooldown = 20;
                render2d_invalidate_baked();
            }
        }

        cutscene_locked = evt_vm_is_cutscene_locked(&vm);
        if (cutscene_locked && vm.pc_actor >= 0 && vm.actors[vm.pc_actor].used) {
            px = vm.actors[vm.pc_actor].x;
            py = vm.actors[vm.pc_actor].y;
            px_fp = (int32_t)px << 8;
            py_fp = (int32_t)py << 8;
            dir = vm.actors[vm.pc_actor].facing;
            anim_frame = vm.actors[vm.pc_actor].anim_frame;
        } else if (!cutscene_locked) {
            if (press_a) {
                evt_vm_interact(&vm, px, py, (uint8_t)dir);
            }
            if (vx != 0 || vy != 0) {
                if (vy > 0) dir = DIR_S;
                else if (vy < 0) dir = DIR_N;
                else if (vx < 0) dir = DIR_W;
                else if (vx > 0) dir = DIR_E;

                /* Stair diagonal assist (shapes 22 = SW-NE, 23 = SE-NW) */
                uint8_t shape = get_col_shape(&map, px, py);
                if (shape == 22U && vx != 0) vy -= vx;
                else if (shape == 23U && vx != 0) vy += vx;

                int32_t nxp = px_fp + vx;
                int nx = (int)(nxp >> 8);
                if (vx != 0 && (nx == px || (!is_foot_blocked(&map, nx, py) &&
                    evt_vm_can_move(&vm, px, py, nx, py)))) {
                    px_fp = nxp;
                    px = nx;
                }

                int32_t nyp = py_fp + vy;
                int ny = (int)(nyp >> 8);
                if (vy != 0 && (ny == py || (!is_foot_blocked(&map, px, ny) &&
                    evt_vm_can_move(&vm, px, py, px, ny)))) {
                    py_fp = nyp;
                    py = ny;
                }

                uint8_t anim_delay = crono.anim_delays[1] ? crono.anim_delays[1] : 8U;
                anim_timer++;
                if (anim_timer >= anim_delay) {
                    anim_timer = 0;
                    anim_frame ^= 1U;
                }
            } else {
                anim_frame = 0;
                anim_timer = 0;
            }
        } else {
            anim_frame = 0;
            anim_timer = 0;
        }

        compute_camera(&map, &vm, px, py, &cam_x, &cam_y, &off_x, &off_y);

        /* ScreenFade 0xF0 smooth ramp */
        uint8_t target_alpha = (uint8_t)((15U - (vm.fade_target & 0x0FU)) * 17U);
        if (cur_fade_alpha < target_alpha) {
            uint8_t step = 32U;
            cur_fade_alpha = (cur_fade_alpha + step > target_alpha) ? target_alpha : (uint8_t)(cur_fade_alpha + step);
        } else if (cur_fade_alpha > target_alpha) {
            uint8_t step = 32U;
            cur_fade_alpha = (cur_fade_alpha < step + target_alpha) ? target_alpha : (uint8_t)(cur_fade_alpha - step);
        }

        /* TextBox state machine: 10% open/tick, 60 chars/s typing */
        render2d_dialog_t dlg_state;
        memset(&dlg_state, 0, sizeof(dlg_state));
        const char *dlg = (vm.dialog_active && vm.dialog_text) ? (vm.dialog_text + vm.dialog_page_off) : NULL;
        if (dlg && dlg[0]) {
            if (tb_vis_pct < 100U) {
                tb_vis_pct = (tb_vis_pct + 15U >= 100U) ? 100U : (uint8_t)(tb_vis_pct + 15U);
            }
            if (dlg != tb_last_page) {
                tb_last_page = dlg;
                tb_chars = 0;
            }
            uint16_t page_len = 0;
            while (dlg[page_len] && dlg[page_len] != '\f') page_len++;
            if (tb_vis_pct >= 100U && tb_chars < page_len) {
                tb_chars++;
            }
            dlg_state.text = dlg;
            dlg_state.pos = vm.dialog_pos;
            dlg_state.vis_pct = tb_vis_pct;
            dlg_state.max_chars = tb_chars;
            dlg_state.show_cursor = (tb_vis_pct >= 100U && tb_chars >= page_len);
            dlg_state.cursor_phase = (uint8_t)((frames >> 4) & 1U);
            dlg_state.choice_sel = vm.dialog_has_choice ? (int8_t)vm.dialog_choice_sel : -1;
            dlg_state.choice_lines[0] = vm.dialog_choice_lines[0];
            dlg_state.choice_lines[1] = vm.dialog_choice_lines[1];
        } else {
            tb_vis_pct = 0;
            tb_chars = 0;
            tb_last_page = NULL;
        }

        render2d_sprite_t sprites[32];
        uint16_t n_sprites = 0;
        sprites[n_sprites++] = (render2d_sprite_t){
            .actor = &crono,
            .x = (int16_t)px,
            .y = (int16_t)py,
            .frame = (uint8_t)(dir * 2 + (anim_frame & 1U)),
        };
        for (int ai = 0; ai < EVT_MAX_ACTORS && n_sprites < 32; ai++) {
            const evt_actor_t *ea = &vm.actors[ai];
            if (!ea->used || !ea->visible || !ea->sprite || ea->is_pc) continue;
            sprites[n_sprites++] = (render2d_sprite_t){
                .actor = ea->sprite,
                .x = ea->x,
                .y = ea->y,
                .frame = (uint8_t)(ea->facing * 2U + (ea->anim_frame & 1U)),
            };
        }

        render2d_draw_scene_v2(&map, off_x, off_y, sprites, n_sprites,
                               (dlg_state.vis_pct > 0U) ? &dlg_state : NULL,
                               cur_fade_alpha, &last_stats);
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

        /* Start opens Pause Menu when player has control */
        if (!cutscene_locked && btn.start) {
            live_state.map_id = map_id;
            live_state.px = (int16_t)px;
            live_state.py = (int16_t)py;
            live_state.dir = (uint8_t)dir;
            live_state.storyline = vm.global_mem[0];
            live_state.play_seconds += frames / 60U;
            memcpy(live_state.global_mem, vm.global_mem, sizeof(live_state.global_mem));
            ct_menu_run(MENU_UI_PAUSE, &live_state, (map_id >= 496U));
        }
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

void n2_run_field(n2_stats_t *out) {
    n2_run_field_from_save(NULL, out);
}
