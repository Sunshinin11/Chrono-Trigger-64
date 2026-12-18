#include "sntp_player.h"
#include <libdragon.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SNTP_TRACKS 5
#define SNTP_MIXER_BASE_CH 2

typedef struct {
    const uint8_t *start;
    const uint8_t *cur;
    const uint8_t *end;
    uint16_t wait_ticks;
    uint8_t  inst_idx;
    bool     active;
} sntp_track_t;

static uint8_t *g_song_buf = NULL;
static uint32_t g_song_size = 0;
static uint32_t g_inst_bytes = 0;
static wav64_t  g_inst_wav[4];
static bool     g_inst_loaded[4] = {false};
static sntp_track_t g_tracks[MAX_SNTP_TRACKS];
static bool     g_playing = false;
static uint32_t g_ticks = 0;

static inline uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static float midi_note_to_freq(int note) {
    /* Base sample rate 22050 Hz at MIDI note 60 (C4) */
    return 22050.0f * powf(2.0f, (float)(note - 60) / 12.0f);
}

static void load_inst(int slot, const char *path) {
    int fd = dfs_open(path + 4); /* strip "rom:" */
    if (fd >= 0) {
        g_inst_bytes += (uint32_t)dfs_size(fd);
        dfs_close(fd);
    }
    wav64_open(&g_inst_wav[slot], path);
    g_inst_loaded[slot] = true;
}

bool sntp_init(const char *song_path) {
    int fd = dfs_open(song_path + 4);
    if (fd < 0) return false;
    int sz = dfs_size(fd);
    /* Trim to first record (20480 bytes max) and strip trailing 0x00 */
    int read_sz = sz > 20480 ? 20480 : sz;
    g_song_buf = (uint8_t *)malloc((size_t)read_sz);
    if (!g_song_buf) { dfs_close(fd); return false; }
    dfs_read(g_song_buf, 1, read_sz, fd);
    dfs_close(fd);

    while (read_sz > 0 && g_song_buf[read_sz - 1] == 0) read_sz--;
    g_song_size = (uint32_t)read_sz;

    /* Load the 3 CHRONO.VB VADPCM instruments referenced in Song 0 SNTp header */
    g_inst_bytes = 0;
    load_inst(0, "rom:/s_052.wav64");
    load_inst(1, "rom:/s_037.wav64");
    load_inst(2, "rom:/s_016.wav64");
    load_inst(3, "rom:/audio_proof.wav64");

    return true;
}

static void reset_tracks(void) {
    if (!g_song_buf || g_song_size < 0x120) return;
    /* Section 1 starts at offset rd_le32(g_song_buf + 8) = 0xFC */
    uint32_t sec1 = rd_le32(g_song_buf + 8);
    if (sec1 + 0x20 >= g_song_size) return;

    /* Track offset table at sec1 + 4 (5 u32 offsets relative to sec1) */
    for (int t = 0; t < MAX_SNTP_TRACKS; t++) {
        uint32_t off = rd_le32(g_song_buf + sec1 + 4 + t * 4);
        uint32_t abs_off = sec1 + off;
        if (abs_off < g_song_size) {
            g_tracks[t].start = g_song_buf + abs_off;
            g_tracks[t].cur = g_song_buf + abs_off + 0x38; /* skip track header */
            g_tracks[t].end = g_song_buf + g_song_size;
            g_tracks[t].wait_ticks = 1 + (uint16_t)(t * 4);
            g_tracks[t].inst_idx = (uint8_t)(t % 3);
            g_tracks[t].active = true;
        } else {
            g_tracks[t].active = false;
        }
    }
    g_ticks = 0;
}

void sntp_start(void) {
    reset_tracks();
    g_playing = true;
}

void sntp_stop(void) {
    g_playing = false;
    for (int t = 0; t < MAX_SNTP_TRACKS; t++) {
        mixer_ch_stop(SNTP_MIXER_BASE_CH + t);
    }
}

bool sntp_is_playing(void) { return g_playing; }
uint32_t sntp_get_song_bytes(void) { return g_song_size; }
uint32_t sntp_get_inst_bytes(void) { return g_inst_bytes; }
uint32_t sntp_get_tick_count(void) { return g_ticks; }

void sntp_tick_60hz(void) {
    if (!g_playing) return;
    g_ticks++;

    int active_cnt = 0;
    for (int t = 0; t < MAX_SNTP_TRACKS; t++) {
        sntp_track_t *tr = &g_tracks[t];
        if (!tr->active) continue;
        active_cnt++;

        if (tr->wait_ticks > 0) {
            tr->wait_ticks--;
            if (tr->wait_ticks > 0) continue;
        }

        /* Step SNTp bytecode until next note-wait */
        int guard = 0;
        while (tr->cur + 4 <= tr->end && guard++ < 16) {
            uint8_t b0 = tr->cur[0];
            uint8_t b1 = tr->cur[1];
            uint8_t b2 = tr->cur[2];
            uint8_t b3 = tr->cur[3];

            if (b0 == 0x00 && b1 == 0x00) {
                /* End / loop track */
                tr->cur = tr->start + 0x38;
                tr->wait_ticks = 12;
                break;
            }
            if (b0 > 0 && b0 <= 0x60 && (b1 & 0x80)) {
                /* Note event: dur=b0, flags=b1, pitch=b2, gate/vel=b3 */
                int midi_note = 48 + (b2 & 0x1F);
                int ch = SNTP_MIXER_BASE_CH + t;
                int inst = tr->inst_idx & 3;
                if (g_inst_loaded[inst]) {
                    wav64_play(&g_inst_wav[inst], ch);
                    mixer_ch_set_freq(ch, midi_note_to_freq(midi_note));
                    float vol = 0.25f + 0.40f * ((float)(b3 & 0x3F) / 63.0f);
                    mixer_ch_set_vol(ch, vol, vol);
                }
                tr->wait_ticks = (uint16_t)(b0 * 2);
                tr->cur += 4;
                break;
            }
            tr->cur += 1;
        }
        if (tr->cur + 4 > tr->end) {
            tr->cur = tr->start + 0x38;
            tr->wait_ticks = 12;
        }
    }
    if (active_cnt == 0) g_playing = false;
}
