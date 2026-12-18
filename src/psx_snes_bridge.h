#ifndef PSX_SNES_BRIDGE_H
#define PSX_SNES_BRIDGE_H

#include <libdragon.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool     initialized;
    uint16_t map_id;
    uint8_t  party[3];
    uint32_t submap_bytes;
    uint32_t tiles_converted;
    uint32_t gpu_prims_emitted;
    uint32_t wram_crc;
} kok_field_state_t;

/**
 * Lifted SNES MVN block move (SLUS_013.63 @ 0x8003B404).
 */
void psx_snes_mvn(uint8_t *dst, const uint8_t *src, uint16_t len_minus_1);

/**
 * Lifted SNES 4bpp planar -> packed 4bpp CI4 tile converter (SLUS_013.63 @ 0x80038580).
 */
void psx_conv4bpp_tile(const uint8_t *snes_planar_32b, uint8_t *n64_ci4_32b);

/**
 * Initialize WRAM2/WRAM0 state, load SUBMAP[0] + FONT8.TIM, run conv4bpp,
 * and build static KOK field primitive list.
 */
bool kok_field_proof_init(void);

/**
 * Render the static KOK field scene through the N64 RDP (rdpq) and overlay WRAM verification.
 */
void kok_field_proof_render_rdp(surface_t *disp);

const kok_field_state_t *kok_field_proof_state(void);

#endif
