#include <libdragon.h>
#include <stdbool.h>
#include <stdint.h>
#include "platform/platform.h"
#include "data/ctn_data.h"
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
        .audio_fn = "rom:/op_60s.wav64",
        .disable_display_init = true,
        .osd_callback = fmv_skip_cb,
        .audio_mixer_channel = 0,
    };
    fmv_play("rom:/op_60s.m1v", &parms);
    debugf("[BOOT] fmv_done\n");
}

static void run_title_screen(void) {
    ctn_loaded_ui_t ui;
    if (!ctn_load_ui_theme(&ui)) return;
    render2d_set_ui_theme(&ui);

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
                    /* Fade out into New Game (Crono's Room, storyline 0) */
                    for (int f = 1; f <= 16; f++) {
                        render2d_draw_title(sel, false, (uint8_t)((frame >> 4) & 1U), (uint8_t)((f * 255) / 16));
                    }
                    return;
                }
            }
        }

        render2d_draw_title(sel, false, (uint8_t)((frame >> 4) & 1U), fade);
        frame++;
    }
}

int main(void) {
    debug_init_isviewer();
    display_init(RESOLUTION_320x240, DEPTH_16_BPP, 2, GAMMA_NONE, FILTERS_DISABLED);
    rdpq_init();
    dfs_init(DFS_DEFAULT_LOCATION);
    joypad_init();

    /* 1. N64brew / libdragon logo */
    ct64_play_intro_logo();
    debugf("[BOOT] intro_done\n");

    audio_init(22050, 4);
    mixer_init(16);
    video_register_codec(&mpeg1_codec);
    plat_arenas_init();

    /* 2. Original Squaresoft ROGO.TIM + Opening Anime FMV + Title Screen */
    play_rogo_screen();
    debugf("[BOOT] rogo_done\n");
    play_opening_fmv();
    debugf("[BOOT] title_enter\n");
    run_title_screen();

    /* 3. Start New Game from Crono's Room (0x0002, storyline 0) */
    n2_stats_t stats;
    n2_run_field(&stats);

    while (1) {}
    return 0;
}
