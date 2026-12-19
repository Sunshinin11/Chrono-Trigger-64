#include <libdragon.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "platform/platform.h"
#include "data/ctn_data.h"
#include "save/sram.h"
#include "render2d/render2d.h"
#include "field/n2_scene.h"

void ct64_play_intro_logo(void);

static void play_rogo_screen(void) {
    ctn_loaded_rogo_t rogo;
    if (!ctn_load_rogo(&rogo)) return;

    for (int f = 0; f < 150; f++) {
        joypad_poll();
        joypad_buttons_t btn = joypad_get_buttons_pressed(JOYPAD_PORT_1);
        if (btn.start || btn.a) break;

        uint8_t fade = 0;
        if (f < 20) fade = (uint8_t)(((20 - f) * 255) / 20);
        else if (f > 130) fade = (uint8_t)(((f - 130) * 255) / 20);
        render2d_draw_rogo(&rogo, fade);
    }
}

static void fmv_skip_cb(void *ctx, int frame_idx, float time_sec, fmv_control_t *ctrl) {
    (void)ctx;
    if (frame_idx == 0 || frame_idx == 30 || frame_idx == 60) {
        debugf("[FMV] frame=%d time=%.2f\n", frame_idx, time_sec);
    }
    joypad_poll();
    joypad_buttons_t btn = joypad_get_buttons_pressed(JOYPAD_PORT_1);
    if (btn.start || btn.a || btn.b) {
        ctrl->stop(ctrl);
    }
}

static void play_opening_fmv(void) {
    debugf("[BOOT] fmv_start\n");
    fmv_parms_t parms = {
        .audio_fn = "rom:/fmv/op.wav64",
        .disable_display_init = true,
        .osd_callback = fmv_skip_cb,
        .audio_mixer_channel = 0,
    };
    fmv_play("rom:/fmv/op.m1v", &parms);
    debugf("[BOOT] fmv_done\n");
}

static void run_naming_screen(char out_name[8]) {
    static const char *k_grid[6] = {
        "ABCDEFGHIJ",
        "KLMNOPQRST",
        "UVWXYZabcd",
        "efghijklmn",
        "opqrstuvwx",
        "yz01234567"
    };
    strcpy(out_name, "Crono");
    int len = 5;
    int gx = 0, gy = 6; /* Start on OK */
    uint32_t frame = 0;
    uint8_t fade = 255;

    for (;;) {
        joypad_poll();
        joypad_buttons_t btn = joypad_get_buttons_pressed(JOYPAD_PORT_1);
        if (fade > 0) {
            fade = (fade > 16) ? (uint8_t)(fade - 16) : 0;
        } else {
            if (btn.d_left)  gx = (gx + 9) % 10;
            if (btn.d_right) gx = (gx + 1) % 10;
            if (btn.d_up)    gy = (gy + 6) % 7;
            if (btn.d_down)  gy = (gy + 1) % 7;
            if (btn.b && len > 0) {
                out_name[--len] = '\0';
            }
            if (btn.start) {
                if (len == 0) strcpy(out_name, "Crono");
                break;
            }
            if (btn.a) {
                if (gy < 6) {
                    if (len < 5) {
                        out_name[len++] = k_grid[gy][gx];
                        out_name[len] = '\0';
                    }
                } else {
                    if (gx < 5) {
                        if (len == 0) strcpy(out_name, "Crono");
                        break;
                    } else {
                        strcpy(out_name, "Crono");
                        len = 5;
                    }
                }
            }
        }
        render2d_draw_naming(out_name, gx, gy, (uint8_t)((frame >> 4) & 1U), fade);
        frame++;
    }

    for (int f = 1; f <= 16; f++) {
        render2d_draw_naming(out_name, gx, gy, (uint8_t)((frame >> 4) & 1U), (uint8_t)((f * 255) / 16));
    }
}

static bool run_continue_screen(ct_save_slot_t *out_slot) {
    bool valid[3] = {false, false, false};
    char names[3][8];
    uint16_t maps[3] = {0, 0, 0};
    uint8_t lvs[3] = {1, 1, 1};
    ct_save_slot_t slots[3];

    for (int i = 0; i < 3; i++) {
        valid[i] = ct_sram_load_slot(i, &slots[i]);
        if (valid[i]) {
            memcpy(names[i], slots[i].char_names[0], 8);
            maps[i] = slots[i].map_id;
            lvs[i] = slots[i].char_lv[0];
        } else {
            names[i][0] = '\0';
        }
    }

    int sel = 0;
    uint32_t frame = 0;
    for (;;) {
        joypad_poll();
        joypad_buttons_t btn = joypad_get_buttons_pressed(JOYPAD_PORT_1);
        if (btn.d_up)   sel = (sel + 2) % 3;
        if (btn.d_down) sel = (sel + 1) % 3;
        if (btn.b) return false;
        if ((btn.a || btn.start) && valid[sel]) {
            *out_slot = slots[sel];
            return true;
        }
        render2d_draw_save_slots(sel, valid, names, maps, lvs, (uint8_t)((frame >> 4) & 1U), 0);
        frame++;
    }
}

static void run_title_and_start(ct_save_slot_t *out_slot) {
    ctn_loaded_ui_t ui;
    ctn_loaded_portraits_t ports;
    if (!ctn_load_ui_theme(&ui)) return;
    render2d_set_ui_theme(&ui);
    if (ctn_load_portraits(&ports)) {
        render2d_set_portraits(&ports);
    }

    bool has_save = ct_sram_has_any_save();
    debugf("[TITLE] enter has_save=%d\n", has_save ? 1 : 0);
    int sel = 0;
    uint32_t frame = 0;
    uint8_t fade = 255;

    for (;;) {
        joypad_poll();
        joypad_buttons_t btn = joypad_get_buttons_pressed(JOYPAD_PORT_1);

        if (fade > 0) {
            fade = (fade > 16) ? (uint8_t)(fade - 16) : 0;
        } else {
            if (btn.d_up || btn.d_down) {
                sel ^= 1;
            }
            if (btn.start || btn.a) {
                if (sel == 0) {
                    for (int f = 1; f <= 16; f++) {
                        render2d_draw_title(sel, has_save, frame, (uint8_t)((f * 255) / 16));
                    }
                    char crono_name[8];
                    run_naming_screen(crono_name);
                    ct_save_slot_init_new_game(out_slot, crono_name);
                    return;
                } else if (sel == 1 && has_save) {
                    if (run_continue_screen(out_slot)) {
                        return;
                    }
                }
            }
        }

        render2d_draw_title(sel, has_save, frame, fade);
        frame++;
    }
}

int main(void) {
    debug_init_isviewer();
    display_init(RESOLUTION_320x240, DEPTH_16_BPP, 2, GAMMA_NONE, FILTERS_DISABLED);
    rdpq_init();
    dfs_init(DFS_DEFAULT_LOCATION);
    joypad_init();
    ct_sram_init();

    /* 1. N64brew / libdragon logo */
    ct64_play_intro_logo();
    debugf("[BOOT] intro_done\n");

    audio_init(22050, 4);
    mixer_init(16);
    video_register_codec(&mpeg1_codec);
    plat_arenas_init();

    /* 2. Original Squaresoft ROGO.TIM + Opening Anime FMV + Animated Title + Naming/Continue */
    play_rogo_screen();
    debugf("[BOOT] rogo_done\n");
    play_opening_fmv();
    debugf("[BOOT] title_enter\n");

    ct_save_slot_t start_slot;
    run_title_and_start(&start_slot);

    /* 3. Enter game world from New Game or SRAM Continue slot */
    n2_stats_t stats;
    n2_run_field_from_save(&start_slot, &stats);

    while (1) {}
    return 0;
}
