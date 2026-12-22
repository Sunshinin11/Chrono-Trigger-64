#ifndef CT_STATE_H
#define CT_STATE_H

#include <stdint.h>
#include <stdbool.h>

/*
 * Native Chrono Trigger N64 State (zero psx_ram / zero psx_vram / zero CPUState).
 * Maps the original PSX SLUS_013.63 + KOK.BIN state into native N64 memory.
 */

#define CT_WRAM_SIZE        0x020000U  /* SNES WRAM $7E:0000..$7F:FFFF (128 KiB) */
#define CT_SLUS_DATA_SIZE   0x040000U  /* SLUS BSS / globals (0x80060000..0x8009FC00) */
#define CT_OVL_MEM_SIZE     0x150000U  /* Active overlay data + map buffers (0x8009FC00..0x801EFBFF) */

typedef struct {
    /* SNES 65c816 bridge registers (PSX scratchpad 0x1F8003xx) */
    uint16_t a;
    uint16_t x;
    uint16_t y;
    uint16_t dp;
    uint8_t  p;   /* N V M X D I Z C */
    uint8_t  db;

    /* A memoria PSX (0x80000000..0x801FFFFF) fica em g_ct_ram (um bloco unico de 2 MiB, ver hal_native_rt.h);
     * a WRAM do SNES e a janela 0x80010000..0x8002FFFF dentro dele. */

    /* Frame / timing / diagnostic counters */
    uint32_t vblank_count;
    uint32_t frame_count;
    uint32_t current_map_id;
    uint32_t wram_hash;
} ct_state_t;

/* Overlay ativo (selecionado pelo despacho indireto gerado em ct_indirect_dispatch.c) */
typedef enum { CT_OVL_NONE = 0, CT_OVL_KOK, CT_OVL_MINIGAME, CT_OVL_MOVIE, CT_OVL_MC_READ, CT_OVL_MENU, CT_OVL_KAZ, CT_OVL_MC_WRITE, CT_OVL_MC_SYSTM, CT_OVL_WARP, CT_OVL_OMAKE, CT_OVL_STAFF, CT_OVL_SYSDEMO, CT_OVL_BTL } ct_ovl_id_t;
extern uint8_t g_ct_active_ovl, g_ct_pending_ovl;
void ct_ovl_swap(void);
void ct_ovl_swap_if_pending(void);

extern ct_state_t g_ct;

/* Inline SNES bridge helpers (replaces SLUS 0x8003A610..0x8003B600 dispatches) */
static inline uint16_t ct_ld16_le(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline void ct_st16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
}

static inline uint32_t ct_ld32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void ct_st32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

/* SLUS 0x8003A778: SEC */
static inline void ct_snes_sec(void) { g_ct.p |= 0x01; }
/* SLUS 0x8003A794: CLC */
static inline void ct_snes_clc(void) { g_ct.p &= (uint8_t)~0x01; }

/* SLUS 0x8003B150: CMP8 */
static inline void ct_snes_cmp8(uint8_t a, uint8_t b) {
    uint16_t res = (uint16_t)a + (uint16_t)(~b & 0xFF) + 1;
    uint8_t p = g_ct.p & 0x7C;
    p |= (uint8_t)((res & 0x100) >> 8); /* C */
    p |= (uint8_t)(res & 0x80);         /* N */
    if ((res & 0xFF) == 0) p |= 0x02;   /* Z */
    g_ct.p = p;
}

#endif /* CT_STATE_H */
