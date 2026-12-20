#ifndef CT_NATIVE_RT_H
#define CT_NATIVE_RT_H

#include "../ct_state.h"
#include "hal.h"
#include <stdint.h>
#include <stddef.h>
#include <setjmp.h>

/* Native CPU register file (replaces psx_cpu_t, zero PSX_TICK_INSN) */
typedef struct {
    uint32_t r[32];
    uint32_t hi, lo;
} ct_regs_t;

extern ct_regs_t g_ct_regs;

/* Native memory regions (zero psx_ram, zero ^3 XOR) */
extern uint8_t g_ct_slus_bin[0x30000];   /* 0x80034500..0x800644FF (rodata/data from SLUS) */
extern uint8_t g_ct_stack[0x10000];      /* 0x801F0000..0x801FFFFF (native stack) */
extern uint8_t g_ct_scratch[0x400];      /* 0x1F800000..0x1F8003FF (SNES regs + scratchpad) */

static inline uint8_t *ct_ptr(uint32_t addr) {
    if (addr >= 0x8009FC00U && addr < 0x801EFC00U) {
        return &g_ct.ovl_data[addr - 0x8009FC00U];
    }
    if (addr >= 0x80060000U && addr < 0x8009FC00U) {
        return &g_ct.slus_data[addr - 0x80060000U];
    }
    if (addr >= 0x80010000U && addr < 0x80030000U) {
        return &g_ct.wram[addr - 0x80010000U];
    }
    if (addr >= 0x80030000U && addr < 0x80034500U) {
        return &g_ct.slus_low[addr - 0x80030000U];
    }
    if (addr >= 0x80034500U && addr < 0x80060000U) {
        return &g_ct_slus_bin[addr - 0x80034500U];
    }
    if (addr >= 0x801F0000U && addr < 0x80200000U) {
        return &g_ct_stack[addr - 0x801F0000U];
    }
    if (addr >= 0x1F800000U && addr < 0x1F800400U) {
        return &g_ct_scratch[addr & 0x3FFU];
    }
    return NULL;
}

static inline uint32_t ct_rd8(uint32_t addr) {
    if (addr == 0x1F8003D3U) return g_ct.p;
    const uint8_t *p = ct_ptr(addr);
    return p ? p[0] : 0;
}

static inline uint32_t ct_rd16(uint32_t addr) {
    const uint8_t *p = ct_ptr(addr);
    return p ? ct_ld16_le(p) : 0;
}

static inline uint32_t ct_rd32(uint32_t addr) {
    const uint8_t *p = ct_ptr(addr);
    return p ? ct_ld32_le(p) : 0;
}

static inline void ct_wr8(uint32_t addr, uint8_t v) {
    if (addr == 0x1F8003D3U) { g_ct.p = v; return; }
    uint8_t *p = ct_ptr(addr);
    if (p) p[0] = v;
}

static inline void ct_wr16(uint32_t addr, uint16_t v) {
    uint8_t *p = ct_ptr(addr);
    if (p) ct_st16_le(p, v);
}

static inline void ct_wr32(uint32_t addr, uint32_t v) {
    uint8_t *p = ct_ptr(addr);
    if (p) ct_st32_le(p, v);
}

static inline uint32_t ct_lwl(uint32_t cur, uint32_t addr) {
    uint32_t aligned = addr & ~3U;
    uint32_t w = ct_rd32(aligned);
    switch (addr & 3U) {
        case 0: return (cur & 0x00FFFFFFU) | (w << 24);
        case 1: return (cur & 0x0000FFFFU) | (w << 16);
        case 2: return (cur & 0x000000FFU) | (w << 8);
        default: return w;
    }
}

static inline uint32_t ct_lwr(uint32_t cur, uint32_t addr) {
    uint32_t aligned = addr & ~3U;
    uint32_t w = ct_rd32(aligned);
    switch (addr & 3U) {
        case 0: return w;
        case 1: return (cur & 0xFF000000U) | (w >> 8);
        case 2: return (cur & 0xFFFF0000U) | (w >> 16);
        default: return (cur & 0xFFFFFF00U) | (w >> 24);
    }
}

static inline void ct_swl(uint32_t addr, uint32_t val) {
    uint32_t aligned = addr & ~3U;
    uint32_t w = ct_rd32(aligned);
    switch (addr & 3U) {
        case 0: w = (w & 0xFFFFFF00U) | (val >> 24); break;
        case 1: w = (w & 0xFFFF0000U) | (val >> 16); break;
        case 2: w = (w & 0xFF000000U) | (val >> 8); break;
        case 3: w = val; break;
    }
    ct_wr32(aligned, w);
}

static inline void ct_swr(uint32_t addr, uint32_t val) {
    uint32_t aligned = addr & ~3U;
    uint32_t w = ct_rd32(aligned);
    switch (addr & 3U) {
        case 0: w = val; break;
        case 1: w = (w & 0x000000FFU) | (val << 8); break;
        case 2: w = (w & 0x0000FFFFU) | (val << 16); break;
        case 3: w = (w & 0x00FFFFFFU) | (val << 24); break;
    }
    ct_wr32(aligned, w);
}

/* Native PSX Hardware / Kernel Call Handlers */
void ct_native_call(uint32_t addr);
void ct_unresolved_call(uint32_t addr);
void ct_native_init(void);
void ct_native_boot_kok_field(void);
void ct_dev_enter_field(void);

/* jmpbuf support for setjmp/longjmp in KOK */
typedef struct {
    jmp_buf jb;
    ct_regs_t saved;
    uint32_t psx_addr;
    int in_use;
} ct_jmpbuf_t;

ct_jmpbuf_t *ct_get_jmpbuf(uint32_t psx_addr);
void ct_longjmp(uint32_t psx_addr, int val);

#endif /* CT_NATIVE_RT_H */
