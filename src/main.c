#include <libdragon.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "psx_lz16.h"
#include "psx_snes_bridge.h"
#include "sntp_player.h"
#include "psx_aot_rt.h"
#include "slus_aot.h"
#include "field/n1_scene.h"
#include "field/n2_scene.h"

void ct64_play_intro_logo(void);

typedef enum {
    SCR_TITLE = 0,
    SCR_N2_DIAG,
    SCR_N1_DIAG,
    SCR_MARCO24,
    SCR_MARCO23,
    SCR_FIELD_PROOF,
    SCR_EXTRAS,
    SCR_EXTRA_DETAIL,
    SCR_PROOFS,
} screen_t;

static psx_frame_census_t g_m23;
static psx_field_stats_t  g_m24;
static n1_stats_t         g_n1;
static n2_stats_t         g_n2;

static const char *k_title_items[] = {
    "N3: Native Field + NPCs + Events (60fps)",
    "N1: Native Crono's Room (60fps)",
    "Marco 2.4: Playable Field (KOK)",
    "Marco 2.3: KOK AOT First Frame",
    "Field RDP Proof (KOK + SUBMAP[0])",
    "Extras",
    "Spike Proofs & Benchmarks",
};
#define NUM_TITLE_ITEMS 7

static const char *k_extras_items[] = {
    "Theater (FMV Proof: OP 60s 15fps)",
    "Music Box (CROBGM SNTp Song 0)",
    "Art Gallery (Phase 6)",
    "Dojo (Phase 6)",
    "Bestiary (Phase 6)",
    "Item Encyclopedia (Phase 6)",
    "Ending Log (Phase 6)",
    "Treasure Atlas (Phase 6)",
};
#define NUM_EXTRAS_ITEMS 8

static const char *k_extras_notes[] = {
    "12 anime FMVs (13.66 min) -> 15fps RSP MPEG-1 + 16kHz mono VADPCM.",
    "102 CROBGM SNTp songs + 87 CHRONO.VB VADPCM samples (0.64 MiB total).",
    "PICCHARA.BIN & ENDPICS.BIN artwork -> 2.15 MiB compressed.",
    "Tech & combo reference from ROM.BIN / TECPICG.BIN.",
    "411 unique MONSTER.DAT records (deduped from 496) -> 7.42 MiB.",
    "Item table & icons from ROM.BIN / IMAI TIMs.",
    "13+ endings unlocked via SRAM persistent flags.",
    "350 unique CI4/CI8 maps from MAP_TIM.BIN -> 10.95 MiB.",
};

typedef struct {
    bool     ran;
    uint32_t rom_bytes;
    uint32_t unpacked_bytes;
    uint32_t fnv1a;
    double   dma_ms;
    double   lz16_ms;
    double   total_ms;
} ovl_bench_t;

typedef struct {
    bool   ran;
    int    frames;
    float  sec;
    float  fps;
} fmv_bench_t;

static ovl_bench_t g_ovl = {0};
static fmv_bench_t g_fmv = {0};

static void run_overlay_benchmark(void) {
    int fd = dfs_open("/kok.bin");
    if (fd < 0) return;

    uint32_t sz = (uint32_t)dfs_size(fd);
    uint32_t rom_addr = dfs_rom_addr("/kok.bin");
    dfs_close(fd);

    uint8_t *comp_buf = (uint8_t *)malloc_uncached_aligned(16, (sz + 15u) & ~15u);
    uint8_t *unpk_buf = (uint8_t *)malloc(600 * 1024);
    if (!comp_buf || !unpk_buf) {
        free(comp_buf);
        free(unpk_buf);
        return;
    }

    uint64_t t0 = get_ticks();
    dma_read_raw_async(comp_buf, rom_addr, (sz + 1u) & ~1u);
    dma_wait();
    uint64_t t1 = get_ticks();

    uint32_t out_sz = psx_lz16_decompress(comp_buf, sz, unpk_buf, 600 * 1024);
    uint64_t t2 = get_ticks();

    uint32_t hash = psx_fnv1a32(unpk_buf, out_sz);

    g_ovl.ran = true;
    g_ovl.rom_bytes = sz;
    g_ovl.unpacked_bytes = out_sz;
    g_ovl.fnv1a = hash;
    g_ovl.dma_ms = (double)(t1 - t0) * 1000.0 / (double)TICKS_PER_SECOND;
    g_ovl.lz16_ms = (double)(t2 - t1) * 1000.0 / (double)TICKS_PER_SECOND;
    g_ovl.total_ms = (double)(t2 - t0) * 1000.0 / (double)TICKS_PER_SECOND;

    debugf("[OVL PROOF] KOK.BIN DMA=%lu B in %.2f ms | LZ16->%lu B in %.2f ms | Tot=%.2f ms | FNV=0x%08lX\n",
           (unsigned long)sz, g_ovl.dma_ms, (unsigned long)out_sz, g_ovl.lz16_ms, g_ovl.total_ms, (unsigned long)hash);

    free_uncached(comp_buf);
    free(unpk_buf);
}

static void fmv_osd_cb(void *ctx, int frame_idx, float time_sec, fmv_control_t *ctrl) {
    (void)ctx;
    g_fmv.ran = true;
    g_fmv.frames = frame_idx + 1;
    g_fmv.sec = time_sec;
    if (time_sec > 0.05f) {
        g_fmv.fps = (float)g_fmv.frames / time_sec;
    }

    joypad_poll();
    joypad_buttons_t btn = joypad_get_buttons_pressed(JOYPAD_PORT_1);
    if (btn.start || btn.b) {
        ctrl->stop(ctrl);
    }
}

static void play_fmv_proof(void) {
    if (sntp_is_playing()) sntp_stop();

    g_fmv.ran = true;
    g_fmv.frames = 0;
    g_fmv.sec = 0.0f;
    g_fmv.fps = 0.0f;

    fmv_parms_t parms = {
        .audio_fn = "rom:/op_60s.wav64",
        .disable_display_init = true,
        .osd_callback = fmv_osd_cb,
        .audio_mixer_channel = 0,
    };
    fmv_play("rom:/op_60s.m1v", &parms);

    debugf("[FMV PROOF] 15fps frames=%d sec=%.2f fps=%.2f\n", g_fmv.frames, g_fmv.sec, g_fmv.fps);
}

static void pump_audio(void) {
    if (audio_can_write()) {
        short *buf = audio_write_begin();
        mixer_poll(buf, audio_get_buffer_length());
        audio_write_end();
    }
}

static void draw_header(surface_t *disp, const char *title) {
    graphics_fill_screen(disp, graphics_make_color(10, 14, 34, 255));
    graphics_draw_box(disp, 12, 10, 296, 22, graphics_make_color(28, 42, 92, 255));
    graphics_set_color(graphics_make_color(255, 220, 110, 255), 0);
    graphics_draw_text(disp, 20, 17, title);
    graphics_set_color(graphics_make_color(235, 240, 255, 255), 0);
}

int main(void) {
    debug_init_isviewer();
    display_init(RESOLUTION_320x240, DEPTH_16_BPP, 2, GAMMA_NONE, FILTERS_DISABLED);
    rdpq_init();
    dfs_init(DFS_DEFAULT_LOCATION);
    joypad_init();
#if !defined(N2_AUTO_TEST) && !defined(N1_AUTO_TEST) && !defined(N3_AUTO_TEST)
    ct64_play_intro_logo();
#endif
    audio_init(22050, 4);
    mixer_init(16);
    video_register_codec(&mpeg1_codec);

#ifdef N2_AUTO_TEST
    n2_run_field(&g_n2);
#elif defined(N1_AUTO_TEST)
    n1_run_crono_room(&g_n1);
#else
    run_overlay_benchmark();
#endif

#ifdef BLOCO1_OVL_PROOF
    psx_run_bloco1_ovl_proof();
#endif
#ifdef M24_AUTO_WALK
    psx_run_marco24_field(&g_m24);
#endif
    /* Lazy-load sntp_init (2.1 MiB) and psx_aot_init (3.0 MiB) on demand
     * so 8 MiB Expansion Pak has >2 MiB free RAM during Marco 2.3. */

    screen_t screen = SCR_TITLE;
#ifdef N2_AUTO_TEST
    screen = SCR_N2_DIAG;
#elif defined(N1_AUTO_TEST)
    screen = SCR_N1_DIAG;
#endif
    int title_sel = 0;
    int extras_sel = 0;

    while (1) {
        sntp_tick_60hz();
        pump_audio();
        joypad_poll();
        joypad_buttons_t btn = joypad_get_buttons_pressed(JOYPAD_PORT_1);

        if (screen == SCR_TITLE) {
            if (btn.d_up)   title_sel = (title_sel + NUM_TITLE_ITEMS - 1) % NUM_TITLE_ITEMS;
            if (btn.d_down) title_sel = (title_sel + 1) % NUM_TITLE_ITEMS;
            if (btn.a || btn.start) {
                if (title_sel == 0) {
                    if (sntp_is_playing()) sntp_stop();
                    n2_run_field(&g_n2);
                    screen = SCR_N2_DIAG;
                }
                else if (title_sel == 1) {
                    if (sntp_is_playing()) sntp_stop();
                    n1_run_crono_room(&g_n1);
                    screen = SCR_N1_DIAG;
                }
                else if (title_sel == 2) {
                    if (sntp_is_playing()) sntp_stop();
                    psx_run_marco24_field(&g_m24);
                    screen = SCR_MARCO24;
                }
                else if (title_sel == 3) {
                    if (sntp_is_playing()) sntp_stop();
                    psx_run_marco23_first_frame(&g_m23);
                    screen = SCR_MARCO23;
                }
                else if (title_sel == 4) {
                    static int kfp_loaded = 0;
                    if (!kfp_loaded) { kok_field_proof_init(); kfp_loaded = 1; }
                    screen = SCR_FIELD_PROOF;
                }
                else if (title_sel == 5) screen = SCR_EXTRAS;
                else if (title_sel == 6) screen = SCR_PROOFS;
            }
        } else if (screen == SCR_N2_DIAG) {
            if (btn.b || btn.start) screen = SCR_TITLE;
            else if (btn.a) n2_run_field(&g_n2);
        } else if (screen == SCR_N1_DIAG) {
            if (btn.b || btn.start) screen = SCR_TITLE;
            else if (btn.a) n1_run_crono_room(&g_n1);
        } else if (screen == SCR_MARCO24) {
            if (btn.b || btn.start) screen = SCR_TITLE;
            else if (btn.r || btn.c_down) g_frameskip_enabled = !g_frameskip_enabled;
            else if (btn.a) psx_run_marco24_field(&g_m24);
        } else if (screen == SCR_MARCO23) {
            static int m23_stats = 0;
            if (g_m23.error_code != 0) m23_stats = 1;
            if (btn.b || btn.start) {
                m23_stats = 0;
                screen = SCR_TITLE;
            } else if (btn.a && g_m23.error_code == 0) {
                m23_stats = !m23_stats;
                if (!m23_stats) {
                    psx_redraw_marco23_frame(&g_m23);
                }
            }
            if (!m23_stats) {
                wait_ms(16);
                continue;
            }
        } else if (screen == SCR_FIELD_PROOF) {
            if (btn.b || btn.start) screen = SCR_TITLE;
        } else if (screen == SCR_EXTRAS) {
            if (btn.d_up)   extras_sel = (extras_sel + NUM_EXTRAS_ITEMS - 1) % NUM_EXTRAS_ITEMS;
            if (btn.d_down) extras_sel = (extras_sel + 1) % NUM_EXTRAS_ITEMS;
            if (btn.b) screen = SCR_TITLE;
            if (btn.a || btn.start) {
                if (extras_sel == 0) {
                    play_fmv_proof();
                } else if (extras_sel == 1) {
                    static int sntp_loaded = 0;
                    if (!sntp_loaded) { sntp_init("rom:/crobgm_s0.bin"); sntp_loaded = 1; }
                    if (sntp_is_playing()) sntp_stop();
                    else sntp_start();
                } else {
                    screen = SCR_EXTRA_DETAIL;
                }
            }
        } else if (screen == SCR_EXTRA_DETAIL || screen == SCR_PROOFS) {
            if (btn.b || btn.start) {
                screen = (screen == SCR_EXTRA_DETAIL) ? SCR_EXTRAS : SCR_TITLE;
            }
            if (screen == SCR_PROOFS && btn.a) {
                run_overlay_benchmark();
            }
        }

        surface_t *disp = display_get();
        char line[96];

        if (screen == SCR_N2_DIAG) {
            draw_header(disp, "N2 - NATIVE FIELD + CRONO (60FPS)");
            if (!g_n2.ok) {
                graphics_draw_text(disp, 16, 44, "Failed to load N2 native assets");
            } else {
                snprintf(line, sizeof(line), "Frames: %lu  Over16.7ms: %lu",
                         (unsigned long)g_n2.frames, (unsigned long)g_n2.over16);
                graphics_draw_text(disp, 16, 38, line);
                snprintf(line, sizeof(line), "Logic: %.2f fps  Draw: %.2f fps",
                         g_n2.logic_fps, g_n2.draw_fps);
                graphics_draw_text(disp, 16, 54, line);
                snprintf(line, sizeof(line), "Avg: %.3f ms  Worst: %.3f ms",
                         g_n2.avg_ms, g_n2.worst_ms);
                graphics_draw_text(disp, 16, 70, line);
                snprintf(line, sizeof(line), "Uploads: %lu  Cmds: %lu  Tiles: %lu",
                         (unsigned long)g_n2.uploads, (unsigned long)g_n2.rdp_cmds,
                         (unsigned long)g_n2.tiles_drawn);
                graphics_draw_text(disp, 16, 86, line);
                snprintf(line, sizeof(line), "State: 0x%08lX  FB: 0x%08lX",
                         (unsigned long)g_n2.state_hash, (unsigned long)g_n2.fb_hash);
                graphics_draw_text(disp, 16, 102, line);
                snprintf(line, sizeof(line), "End: Map=%u XY=(%d,%d) Cam=(%d,%d)",
                         (unsigned)g_n2.end_map_id, (int)g_n2.end_px, (int)g_n2.end_py,
                         (int)g_n2.end_cam_x, (int)g_n2.end_cam_y);
                graphics_draw_text(disp, 16, 118, line);
                snprintf(line, sizeof(line), "Arenas: S=%luK M=%luK A=%luK Act=%luK",
                         (unsigned long)(g_n2.arena_used[0] / 1024),
                         (unsigned long)(g_n2.arena_used[1] / 1024),
                         (unsigned long)(g_n2.arena_used[2] / 1024),
                         (unsigned long)(g_n2.arena_used[3] / 1024));
                graphics_draw_text(disp, 16, 136, line);
                snprintf(line, sizeof(line), "EvtOps: %lu  Unimpl: %lu (0x%02X)",
                         (unsigned long)g_n2.evt_ops_executed,
                         (unsigned long)g_n2.evt_ops_unhandled,
                         (unsigned)g_n2.evt_last_unhandled);
                graphics_draw_text(disp, 16, 152, line);
                graphics_draw_text(disp, 16, 170, "D-Pad/Stick: Move  A: Talk  L/R: Map");
            }
            graphics_draw_text(disp, 16, 212, "A: Re-run   B/Start: Title");
        } else if (screen == SCR_N1_DIAG) {
            draw_header(disp, "N1 - NATIVE CRONO'S ROOM (60FPS)");
            if (!g_n1.ok) {
                graphics_draw_text(disp, 16, 44, "Failed to load native/manifest.ctn");
            } else {
                snprintf(line, sizeof(line), "Frames: %lu  Over16.7ms: %lu",
                         (unsigned long)g_n1.frames, (unsigned long)g_n1.over16);
                graphics_draw_text(disp, 16, 38, line);
                snprintf(line, sizeof(line), "Logic: %.2f fps  Draw: %.2f fps",
                         g_n1.logic_fps, g_n1.draw_fps);
                graphics_draw_text(disp, 16, 54, line);
                snprintf(line, sizeof(line), "Avg: %.3f ms  Worst: %.3f ms",
                         g_n1.avg_ms, g_n1.worst_ms);
                graphics_draw_text(disp, 16, 70, line);
                snprintf(line, sizeof(line), "Uploads: %lu  RDP Cmds: %lu",
                         (unsigned long)g_n1.uploads, (unsigned long)g_n1.rdp_cmds);
                graphics_draw_text(disp, 16, 86, line);
                snprintf(line, sizeof(line), "Tiles: %lu  FB: 0x%08lX",
                         (unsigned long)g_n1.tiles_drawn, (unsigned long)g_n1.fb_hash);
                graphics_draw_text(disp, 16, 102, line);
                snprintf(line, sizeof(line), "Arenas: S=%luK M=%luK A=%luK",
                         (unsigned long)(g_n1.arena_used[0] / 1024),
                         (unsigned long)(g_n1.arena_used[1] / 1024),
                         (unsigned long)(g_n1.arena_used[2] / 1024));
                graphics_draw_text(disp, 16, 122, line);
                snprintf(line, sizeof(line), "        Act=%luK C=%luK D=%luK",
                         (unsigned long)(g_n1.arena_used[3] / 1024),
                         (unsigned long)(g_n1.arena_used[4] / 1024),
                         (unsigned long)(g_n1.arena_used[5] / 1024));
                graphics_draw_text(disp, 16, 138, line);
            }
            graphics_draw_text(disp, 16, 212, "A: Re-run   B/Start: Title");
        } else if (screen == SCR_MARCO24) {
            if (g_m24.error_code != 0) {
                graphics_fill_screen(disp, graphics_make_color(36, 8, 8, 255));
                graphics_draw_box(disp, 12, 10, 296, 22, graphics_make_color(120, 20, 20, 255));
                graphics_set_color(graphics_make_color(255, 220, 110, 255), 0);
                graphics_draw_text(disp, 16, 17, "MARCO 2.4 - FIELD ERROR");
                graphics_set_color(graphics_make_color(255, 240, 240, 255), 0);
                snprintf(line, sizeof(line), "Stage: %.30s", g_m24.stage_name);
                graphics_draw_text(disp, 16, 42, line);
                snprintf(line, sizeof(line), "Err(%d): %.28s", g_m24.error_code, g_m24.error_msg);
                graphics_draw_text(disp, 16, 58, line);
                snprintf(line, sizeof(line), "LastFn: 0x%08lX", (unsigned long)g_m24.last_fn);
                graphics_draw_text(disp, 16, 76, line);
                snprintf(line, sizeof(line), "LastRA: 0x%08lX", (unsigned long)g_m24.last_ra);
                graphics_draw_text(disp, 16, 92, line);
                snprintf(line, sizeof(line), "Frames: %lu  Free: %lu B",
                         (unsigned long)g_m24.frames, (unsigned long)g_m24.min_free_bytes);
                graphics_draw_text(disp, 16, 110, line);
            } else {
                draw_header(disp, "MARCO 2.4 - FIELD DIAGNOSTICS");
                snprintf(line, sizeof(line), "Frameskip: %s (R: Toggle)",
                         g_frameskip_enabled ? "ON " : "OFF");
                graphics_draw_text(disp, 16, 38, line);
                snprintf(line, sizeof(line), "Logic: %.2f fps  Draw: %.2f fps",
                         g_m24.logic_fps, g_m24.draw_fps);
                graphics_draw_text(disp, 16, 54, line);
                snprintf(line, sizeof(line), "Draw Avg: %.2f ms  Worst: %.2f ms",
                         g_m24.avg_draw_ms, g_m24.worst_draw_ms);
                graphics_draw_text(disp, 16, 70, line);
                snprintf(line, sizeof(line), "Skip Avg: %.2f ms  Worst: %.2f ms",
                         g_m24.avg_skip_ms, g_m24.worst_skip_ms);
                graphics_draw_text(disp, 16, 86, line);
                snprintf(line, sizeof(line), "Skip: %lu/%lu  Free: %lu B",
                         (unsigned long)g_m24.skip_frames, (unsigned long)g_m24.frames,
                         (unsigned long)g_m24.min_free_bytes);
                graphics_draw_text(disp, 16, 102, line);
                snprintf(line, sizeof(line), "Map: 0x%04X -> 0x%04X  XY:(%u,%u)",
                         g_m24.initial_map_id, g_m24.current_map_id,
                         g_m24.player_x, g_m24.player_y);
                graphics_draw_text(disp, 16, 118, line);
                snprintf(line, sizeof(line), "Trans: %s %.24s",
                         g_m24.transition_detected ? "YES" : "NO",
                         g_m24.transition_info);
                graphics_draw_text(disp, 16, 134, line);
                snprintf(line, sizeof(line), "Unimpl: %lu  Last: 0x%08lX",
                         (unsigned long)g_m24.unimpl_count, (unsigned long)g_m24.last_unimpl);
                graphics_draw_text(disp, 16, 150, line);
                graphics_draw_text(disp, 16, 174, "In field: Z or L+R to exit");
            }
            graphics_draw_text(disp, 16, 212, "A: Run Field  R: Skip  B/Start: Title");
        } else if (screen == SCR_MARCO23) {
            if (g_m23.error_code != 0) {
                graphics_fill_screen(disp, graphics_make_color(36, 8, 8, 255));
                graphics_draw_box(disp, 12, 10, 296, 22, graphics_make_color(120, 20, 20, 255));
                graphics_set_color(graphics_make_color(255, 220, 110, 255), 0);
                graphics_draw_text(disp, 16, 17, "MARCO 2.3 - WATCHDOG / ERROR");
                graphics_set_color(graphics_make_color(255, 240, 240, 255), 0);
                snprintf(line, sizeof(line), "Stage: %.30s", g_m23.stage_name);
                graphics_draw_text(disp, 16, 42, line);
                snprintf(line, sizeof(line), "Err(%d): %.28s", g_m23.error_code, g_m23.error_msg);
                graphics_draw_text(disp, 16, 58, line);
                snprintf(line, sizeof(line), "LastFn: 0x%08lX", (unsigned long)g_m23.last_fn);
                graphics_draw_text(disp, 16, 76, line);
                snprintf(line, sizeof(line), "LastRA: 0x%08lX", (unsigned long)g_m23.last_ra);
                graphics_draw_text(disp, 16, 92, line);
                snprintf(line, sizeof(line), "Stub: 0x%08lX (Unimpl: %lu)",
                         (unsigned long)psx_get_last_unimpl_stub(),
                         (unsigned long)psx_get_unimpl_stub_count());
                graphics_draw_text(disp, 16, 108, line);
                snprintf(line, sizeof(line), "Blocks: %lu  Disp: %lu",
                         (unsigned long)g_m23.insn_blocks,
                         (unsigned long)g_m23.dispatch_cnt);
                graphics_draw_text(disp, 16, 126, line);
                snprintf(line, sizeof(line), "OTs: %lu  Time: %.1f ms",
                         (unsigned long)psx_get_otag_draw_count(),
                         g_m23.boot_to_frame_ms);
                graphics_draw_text(disp, 16, 142, line);
                snprintf(line, sizeof(line), "FreeRAM: %lu B",
                         (unsigned long)g_m23.min_free_bytes);
                graphics_draw_text(disp, 16, 158, line);
                graphics_draw_text(disp, 16, 212, "B/Start: Back to Title");
            } else {
                draw_header(disp, "MARCO 2.3 - FIELD FRAME CENSUS");
            snprintf(line, sizeof(line), "OT #%lu @ 0x%08lX | Prims: %lu",
                     (unsigned long)g_m23.otag_num, (unsigned long)g_m23.ot_addr, (unsigned long)g_m23.total_prims);
            graphics_draw_text(disp, 16, 42, line);
            snprintf(line, sizeof(line), "SPRT: %lu/%lu (%lu disc)",
                     (unsigned long)g_m23.sprt_drawn, (unsigned long)g_m23.sprt_total, (unsigned long)g_m23.sprt_discarded);
            graphics_draw_text(disp, 16, 58, line);
            snprintf(line, sizeof(line), "TILE: %lu/%lu  POLY: %lu/%lu",
                     (unsigned long)g_m23.tile_drawn, (unsigned long)g_m23.tile_total,
                     (unsigned long)g_m23.poly_drawn, (unsigned long)g_m23.poly_total);
            graphics_draw_text(disp, 16, 74, line);
            snprintf(line, sizeof(line), "LINE: %lu/%lu  MODE: %lu  OTH: %lu",
                     (unsigned long)g_m23.line_drawn, (unsigned long)g_m23.line_total,
                     (unsigned long)g_m23.mode_count, (unsigned long)g_m23.other_count);
            graphics_draw_text(disp, 16, 90, line);
            snprintf(line, sizeof(line), "Disc: off=%lu zero=%lu tex=%lu uns=%lu",
                     (unsigned long)g_m23.discard_offscreen, (unsigned long)g_m23.discard_zero_size,
                     (unsigned long)g_m23.discard_bad_tex, (unsigned long)g_m23.discard_unsupported);
            graphics_draw_text(disp, 16, 106, line);
            snprintf(line, sizeof(line), "WRAM128: 0x%08lX  Unimpl: %lu",
                     (unsigned long)g_m23.wram_fnv1a_128k, (unsigned long)psx_get_unimpl_stub_count());
            graphics_draw_text(disp, 16, 124, line);
            snprintf(line, sizeof(line), "WRAM8  : 0x%08lX",
                     (unsigned long)g_m23.wram_fnv1a_8k);
            graphics_draw_text(disp, 16, 140, line);
            snprintf(line, sizeof(line), "Boot->Frame: %.2f ms",
                     g_m23.boot_to_frame_ms);
            graphics_draw_text(disp, 16, 158, line);
            snprintf(line, sizeof(line), "MinFreeRAM: %lu B",
                     (unsigned long)g_m23.min_free_bytes);
            graphics_draw_text(disp, 16, 174, line);
            graphics_draw_text(disp, 16, 212, "A: Back to Frame   B/Start: Title");
            }
        } else if (screen == SCR_FIELD_PROOF) {
            kok_field_proof_render_rdp(disp);
        } else if (screen == SCR_TITLE) {
            draw_header(disp, "CHRONO TRIGGER 64 (SLUS-01363)");
            graphics_draw_text(disp, 20, 42, "Phase 1+Spike - Native N64 Port");
            snprintf(line, sizeof(line), "Expansion Pak: %s (%lu MiB)",
                     is_memory_expanded() ? "OK" : "MISSING",
                     (unsigned long)(get_memory_size() / (1024 * 1024)));
            graphics_draw_text(disp, 20, 56, line);

            for (int i = 0; i < NUM_TITLE_ITEMS; i++) {
                int y = 92 + i * 20;
                if (i == title_sel) {
                    graphics_set_color(graphics_make_color(255, 230, 100, 255), 0);
                    snprintf(line, sizeof(line), "> %s", k_title_items[i]);
                } else {
                    graphics_set_color(graphics_make_color(210, 220, 240, 255), 0);
                    snprintf(line, sizeof(line), "  %s", k_title_items[i]);
                }
                graphics_draw_text(disp, 20, y, line);
            }
            graphics_set_color(graphics_make_color(150, 170, 200, 255), 0);
            graphics_draw_text(disp, 20, 212, "D-Pad: Move   A/Start: Select");
        } else if (screen == SCR_EXTRAS) {
            draw_header(disp, "EXTRAS MENU (PSX SLUS-01363)");
            for (int i = 0; i < NUM_EXTRAS_ITEMS; i++) {
                int y = 44 + i * 18;
                if (i == extras_sel) {
                    graphics_set_color(graphics_make_color(255, 230, 100, 255), 0);
                    snprintf(line, sizeof(line), "> %s", k_extras_items[i]);
                } else {
                    graphics_set_color(graphics_make_color(210, 220, 240, 255), 0);
                    snprintf(line, sizeof(line), "  %s", k_extras_items[i]);
                }
                graphics_draw_text(disp, 20, y, line);
            }
            graphics_set_color(graphics_make_color(120, 240, 160, 255), 0);
            if (sntp_is_playing()) {
                snprintf(line, sizeof(line), "SNTp Seq: PLAYING (tick %lu | %lu+%lu B)",
                         (unsigned long)sntp_get_tick_count(),
                         (unsigned long)sntp_get_song_bytes(),
                         (unsigned long)sntp_get_inst_bytes());
            } else {
                snprintf(line, sizeof(line), "SNTp Seq: Stopped (Song0=%lu B, Inst=%lu B)",
                         (unsigned long)sntp_get_song_bytes(),
                         (unsigned long)sntp_get_inst_bytes());
            }
            graphics_draw_text(disp, 16, 196, line);
            graphics_set_color(graphics_make_color(150, 170, 200, 255), 0);
            graphics_draw_text(disp, 20, 214, "A: Open/Play   B: Back to Title");
        } else if (screen == SCR_EXTRA_DETAIL) {
            draw_header(disp, k_extras_items[extras_sel]);
            graphics_draw_text(disp, 20, 60, "Phase 1 Navigable Shell (Phase 6 target):");
            graphics_draw_text(disp, 20, 82, k_extras_notes[extras_sel]);
            graphics_draw_text(disp, 20, 212, "B: Back to Extras");
        } else if (screen == SCR_PROOFS) {
            draw_header(disp, "SPIKE PROOFS & BENCHMARKS");
            struct mallinfo mi = mallinfo();
            const kok_field_state_t *ks = kok_field_proof_state();
            snprintf(line, sizeof(line), "RAM: %lu MiB | Heap Used: %lu KB | WRAM: 0x%08lX",
                     (unsigned long)(get_memory_size() / (1024 * 1024)),
                     (unsigned long)(mi.uordblks / 1024),
                     (unsigned long)ks->wram_crc);
            graphics_draw_text(disp, 14, 42, line);

            graphics_draw_text(disp, 14, 64, "[1] Overlay DMA + Lifted LZ16 (KOK.BIN):");
            snprintf(line, sizeof(line), "  %lu B -> %lu B | FNV 0x%08lX",
                     (unsigned long)g_ovl.rom_bytes,
                     (unsigned long)g_ovl.unpacked_bytes,
                     (unsigned long)g_ovl.fnv1a);
            graphics_draw_text(disp, 14, 78, line);
            snprintf(line, sizeof(line), "  DMA: %.2f ms | LZ16: %.2f ms | Tot: %.2f ms",
                     g_ovl.dma_ms, g_ovl.lz16_ms, g_ovl.total_ms);
            graphics_draw_text(disp, 14, 92, line);

            graphics_draw_text(disp, 14, 114, "[2] FMV 15fps (OP.STR 60s MPEG-1 + VADPCM):");
            snprintf(line, sizeof(line), "  1.22 + 0.47 = 1.70 MiB/min (23.17 MiB/13.66m)");
            graphics_draw_text(disp, 14, 128, line);
            if (g_fmv.ran) {
                snprintf(line, sizeof(line), "  Last Run: %d frames in %.1fs (%.1f fps)",
                         g_fmv.frames, g_fmv.sec, g_fmv.fps);
            } else {
                snprintf(line, sizeof(line), "  Run Extras -> Theater to measure FPS");
            }
            graphics_draw_text(disp, 14, 142, line);

            graphics_draw_text(disp, 14, 164, "[3] Audio SNTp Seq (CROBGM Song0 + CHRONO.VB):");
            snprintf(line, sizeof(line), "  Song0=%lu B + 4 Inst=%lu B (Full VB: 0.37 MiB)",
                     (unsigned long)sntp_get_song_bytes(),
                     (unsigned long)sntp_get_inst_bytes());
            graphics_draw_text(disp, 14, 178, line);

            graphics_set_color(graphics_make_color(150, 170, 200, 255), 0);
            graphics_draw_text(disp, 14, 212, "A: Re-run OVL Bench   B: Back");
        }

        display_show(disp);
        pump_audio();
    }
    return 0;
}
