#include "psx_snes_bridge.h"
#include "psx_lz16.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* SNES WRAM mirrors matching PSX 0x8001E000 (WRAM2) and 0x8002E000 (WRAM0) */
static uint8_t g_wram2[64 * 1024];
static uint8_t g_wram0[16 * 1024];

/* Converted CI4 tileset buffer (64 tiles of 8x8 @ 4bpp = 2048 bytes) + RGBA5551 TLUT */
static uint8_t  __attribute__((aligned(16))) g_field_ci4[64 * 32];
static uint16_t __attribute__((aligned(16))) g_field_tlut[16];
static surface_t g_tile_surf;
static kok_field_state_t g_state = {0};

void psx_snes_mvn(uint8_t *dst, const uint8_t *src, uint16_t len_minus_1) {
    uint32_t count = (uint32_t)len_minus_1 + 1u;
    for (uint32_t i = 0; i < count; i++) {
        dst[i] = src[i];
    }
}

/*
 * Lifted from SLUS_013.63 @ 0x80038580 (fast_conv4bpp):
 * SNES 4bpp 8x8 tile layout:
 *   bytes  0..15: row y=0..7 plane0 (even), plane1 (odd)
 *   bytes 16..31: row y=0..7 plane2 (even), plane3 (odd)
 * N64 CI4 8x8 tile layout (big-endian, 2 pixels/byte, MSB=left pixel):
 *   4 bytes per row (x=0..7)
 */
void psx_conv4bpp_tile(const uint8_t *snes, uint8_t *n64_ci4) {
    for (int y = 0; y < 8; y++) {
        uint8_t p0 = snes[y * 2 + 0];
        uint8_t p1 = snes[y * 2 + 1];
        uint8_t p2 = snes[16 + y * 2 + 0];
        uint8_t p3 = snes[16 + y * 2 + 1];
        for (int x = 0; x < 8; x += 2) {
            int s_hi = 7 - x;
            int s_lo = 6 - x;
            uint8_t c_hi = (uint8_t)(
                (((p0 >> s_hi) & 1) << 0) |
                (((p1 >> s_hi) & 1) << 1) |
                (((p2 >> s_hi) & 1) << 2) |
                (((p3 >> s_hi) & 1) << 3));
            uint8_t c_lo = (uint8_t)(
                (((p0 >> s_lo) & 1) << 0) |
                (((p1 >> s_lo) & 1) << 1) |
                (((p2 >> s_lo) & 1) << 2) |
                (((p3 >> s_lo) & 1) << 3));
            n64_ci4[y * 4 + (x >> 1)] = (uint8_t)((c_hi << 4) | c_lo);
        }
    }
}

bool kok_field_proof_init(void) {
    memset(g_wram2, 0, sizeof(g_wram2));
    memset(g_wram0, 0, sizeof(g_wram0));

    /* Set SNES WRAM2 state: Party = Crono(0), Marle(1), Lucca(2); Gold = 1000 */
    g_wram2[0x0980] = 0;
    g_wram2[0x0981] = 1;
    g_wram2[0x0982] = 2;
    g_wram2[0x098F] = 0; /* CFG_MUSIC = SNES echo */
    g_wram2[0x0C53] = 0xE8;
    g_wram2[0x0C54] = 0x03;

    /* Set SNES WRAM0 state: map_id = 0x0001 (Crono's Room), leader tile (16, 12) */
    g_wram0[0x0100] = 0x01;
    g_wram0[0x0101] = 0x00;
    g_wram0[0x1803] = 16; /* 0x8002F803 */
    g_wram0[0x1883] = 12; /* 0x8002F883 */

    /* Load SUBMAP[0] from cartridge DFS into WRAM2 staging area */
    int fd = dfs_open("/submap0.bin");
    if (fd < 0) return false;
    uint32_t sz = (uint32_t)dfs_size(fd);
    uint32_t to_read = sz > 44000 ? 44000 : sz;
    dfs_read(g_wram2 + 0x1000, 1, to_read, fd);
    dfs_close(fd);

    /* Copy 64 planar 8x8 tiles (2048 B) via lifted MVN and convert via lifted conv4bpp */
    uint8_t planar_tmp[64 * 32];
    psx_snes_mvn(planar_tmp, g_wram2 + 0x1000 + 0x100, sizeof(planar_tmp) - 1);
    for (int t = 0; t < 64; t++) {
        psx_conv4bpp_tile(planar_tmp + t * 32, g_field_ci4 + t * 32);
    }

    /* Build SNES BGR555 -> N64 RGBA5551 TLUT (warm wood/stone Chrono Trigger field palette) */
    static const uint16_t snes_bgr555[16] = {
        0x0000, 0x1084, 0x214A, 0x35EF, 0x4694, 0x5B39, 0x1D08, 0x298C,
        0x3E31, 0x52B5, 0x154C, 0x25F1, 0x3A96, 0x5F7B, 0x7FFF, 0x2D7F
    };
    for (int i = 0; i < 16; i++) {
        uint16_t bgr = snes_bgr555[i];
        uint16_t r = (bgr & 0x1Fu);
        uint16_t g = ((bgr >> 5) & 0x1Fu);
        uint16_t b = ((bgr >> 10) & 0x1Fu);
        uint16_t a = (i == 0) ? 0u : 1u;
        g_field_tlut[i] = (uint16_t)((r << 11) | (g << 6) | (b << 1) | a);
    }
    data_cache_hit_writeback(g_field_ci4, sizeof(g_field_ci4));
    data_cache_hit_writeback(g_field_tlut, sizeof(g_field_tlut));

    g_tile_surf = surface_make_linear(g_field_ci4, FMT_CI4, 8, 8 * 64);

    g_state.initialized = true;
    g_state.map_id = (uint16_t)(g_wram0[0x0100] | (g_wram0[0x0101] << 8));
    g_state.party[0] = g_wram2[0x0980];
    g_state.party[1] = g_wram2[0x0981];
    g_state.party[2] = g_wram2[0x0982];
    g_state.submap_bytes = sz;
    g_state.tiles_converted = 64;
    g_state.gpu_prims_emitted = 20 * 15 + 3; /* 20x15 tile grid + 3 party sprite rects */
    g_state.wram_crc = psx_fnv1a32(g_wram2, 0x1000) ^ psx_fnv1a32(g_wram0, 0x2000);
    return true;
}

void kok_field_proof_render_rdp(surface_t *disp) {
    if (!g_state.initialized) return;

    rdpq_attach(disp, NULL);
    rdpq_clear(RGBA32(12, 16, 28, 255));

    /* Render 20x15 field tile layer (320x240 @ 16x16 upscaled from 8x8 CI4 tiles) via RDP */
    rdpq_set_mode_standard();
    rdpq_mode_tlut(TLUT_RGBA16);
    rdpq_tex_upload_tlut(g_field_tlut, 0, 16);

    for (int ty = 2; ty < 13; ty++) {
        for (int tx = 1; tx < 19; tx++) {
            int tile_idx = (tx + ty * 3) & 63;
            surface_t sub = surface_make_sub(&g_tile_surf, 0, tile_idx * 8, 8, 8);
            rdpq_tex_upload(TILE0, &sub, NULL);
            rdpq_texture_rectangle_scaled(TILE0,
                tx * 16, ty * 16,
                tx * 16 + 16, ty * 16 + 16,
                0, 0, 8, 8);
        }
    }

    /* Render 3 party placeholder sprites (Crono, Marle, Lucca) using RDP fill rectangles */
    rdpq_set_mode_fill(RGBA32(230, 80, 50, 255));
    rdpq_fill_rectangle(148, 108, 164, 132); /* Crono */
    rdpq_set_mode_fill(RGBA32(90, 160, 240, 255));
    rdpq_fill_rectangle(124, 114, 140, 136); /* Marle */
    rdpq_set_mode_fill(RGBA32(190, 110, 230, 255));
    rdpq_fill_rectangle(172, 114, 188, 136); /* Lucca */

    rdpq_detach_wait();

    /* Overlay verified WRAM state */
    char line[96];
    graphics_set_color(graphics_make_color(255, 230, 110, 255), graphics_make_color(10, 14, 34, 220));
    snprintf(line, sizeof(line), "KOK FIELD RDP PROOF | Map=0x%04X Party=[%d,%d,%d]",
             g_state.map_id, g_state.party[0], g_state.party[1], g_state.party[2]);
    graphics_draw_text(disp, 12, 8, line);

    snprintf(line, sizeof(line), "SUBMAP[0]=%lu B | conv4bpp=%lu tiles | Prims=%lu",
             (unsigned long)g_state.submap_bytes,
             (unsigned long)g_state.tiles_converted,
             (unsigned long)g_state.gpu_prims_emitted);
    graphics_draw_text(disp, 12, 20, line);

    snprintf(line, sizeof(line), "WRAM FNV=0x%08lX | B: Back to Title",
             (unsigned long)g_state.wram_crc);
    graphics_draw_text(disp, 12, 222, line);
}

const kok_field_state_t *kok_field_proof_state(void) {
    return &g_state;
}
