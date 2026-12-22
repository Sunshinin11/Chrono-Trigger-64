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
/* Memoria PSX (KSEG0, 2 MiB) em um bloco unico: WRAM do SNES = 0x80010000..0x8002FFFF; pilha em 0x801F0000.. */
#define CT_RAM_SIZE 0x200000U
extern uint8_t g_ct_ram[CT_RAM_SIZE] __attribute__((aligned(16)));
extern uint8_t g_ct_scratch[0x404];      /* 0x1F800000..0x1F8003FF (SNES regs + scratchpad), no mesmo formato de palavras nativas da RAM: byte do offset o em [o^3] */
#define CT_WRAM_PTR (&g_ct_ram[0x10000])

#ifdef CT_DIAG_MEMCOUNT
extern uint32_t g_ct_n_rd, g_ct_n_wr;
#define CT_MC_RD() (g_ct_n_rd++)
#define CT_MC_WR() (g_ct_n_wr++)
#else
#define CT_MC_RD() ((void)0)
#define CT_MC_WR() ((void)0)
#endif
/* RAM principal em "palavras nativas": a palavra de 32 bits do PSX (little-endian) fica guardada como uint32_t do host (big-endian),
 * entao lw/sw alinhados sao um acesso simples, sem bswap. O byte do endereco a esta em g_ct_ram[(a&mask)^3] e a meia palavra
 * em g_ct_ram[(a&mask)^2]. A scratchpad (g_ct_scratch) usa o mesmo formato (byte em [o^3]), para a pilha em scratchpad ter o mesmo acesso direto da pilha em RAM. */
#define CT_ISRAM(a) (((a) & 0x5FE00000U) == 0U)   /* RAM do PSX: KUSEG 0x00000000, KSEG0 0x80000000 e KSEG1 0xA0000000 (espelhos dos 2 MiB) */
#ifdef CT_DIAG_MAPW
void ct_diag_mapw(uint32_t addr, uint32_t v);
#define CT_MAPW(a, v) do { if ((a) == 0x8002E100U || (a) == 0x8002E101U || (a) == g_ct_regs.r[28]) ct_diag_mapw((a), (v)); } while (0)
#else
#define CT_MAPW(a, v) ((void)0)
#endif
static inline uint8_t  *ct_rb(uint32_t a) { return &g_ct_ram[(a & 0x1FFFFFU) ^ 3U]; }
static inline uint16_t *ct_rh(uint32_t a) { return (uint16_t *)&g_ct_ram[(a & 0x1FFFFFU) ^ 2U]; }
static inline uint32_t *ct_rw(uint32_t a) { return (uint32_t *)&g_ct_ram[a & 0x1FFFFCU]; }
/* scratchpad: offset valido (0..0x3FF) ou 0xFFFFFFFF; bytes em [o^3] */
static inline uint32_t ct_scr_off(uint32_t addr) { uint32_t o = addr - 0x1F800000U; return o < 0x400U ? o : 0xFFFFFFFFU; }
static inline uint32_t ct_scr_ld(uint32_t o, int n) { uint32_t v = 0; for (int i = 0; i < n; i++) v |= (uint32_t)g_ct_scratch[(o + (uint32_t)i) ^ 3U] << (8 * i); return v; }
static inline void ct_scr_st(uint32_t o, uint32_t v, int n) { for (int i = 0; i < n; i++) g_ct_scratch[(o + (uint32_t)i) ^ 3U] = (uint8_t)(v >> (8 * i)); }
/* Copias em massa na ordem de bytes do PSX (usadas por memcpy/CD/VRAM): ver hal_native_rt.c */
void ct_ram_write(uint32_t addr, const void *src, uint32_t n);   /* host (bytes PSX) -> RAM */
void ct_ram_read(void *dst, uint32_t addr, uint32_t n);          /* RAM -> host (bytes PSX) */
void ct_ram_move(uint32_t dst, uint32_t src, uint32_t n);        /* memmove dentro da RAM */
void ct_ram_fill(uint32_t dst, uint8_t c, uint32_t n);

/* I/O de hardware do PSX (SPU 0x1F801C00.., DMA 0x1F8010xx): hal_spu.c. Caminho frio: ct_ptr devolve NULL. */
void     ct_spu_init(void);
uint32_t ct_akao_ticks_due(void);
void     ct_spu_update(void);
void     ct_spu_submit(void);
void     ct_spu_silence(void);
void     ct_spu_resume(void);
void     ct_fmv_play(uint32_t id);
uint32_t ct_io_rd(uint32_t addr, int bytes);
void     ct_io_wr(uint32_t addr, uint32_t v, int bytes);

#define CT_ACC_SLOW static inline
CT_ACC_SLOW uint32_t ct_rd8_slow(uint32_t addr) {
    CT_MC_RD();
    if (__builtin_expect(CT_ISRAM(addr), 1)) return *ct_rb(addr);
    if (addr == 0x1F8003D3U) return g_ct.p;
    uint32_t so = ct_scr_off(addr);
    return so != 0xFFFFFFFFU ? (uint32_t)g_ct_scratch[so ^ 3U] : ct_io_rd(addr, 1);
}

CT_ACC_SLOW uint32_t ct_rd16_slow(uint32_t addr) {
    CT_MC_RD();
    if (__builtin_expect(CT_ISRAM(addr), 1)) {
        if (__builtin_expect(!(addr & 1U), 1)) return *ct_rh(addr);
        return *ct_rb(addr) | ((uint32_t)*ct_rb(addr + 1U) << 8);
    }
    uint32_t so = ct_scr_off(addr);
    if (so == 0xFFFFFFFFU) return ct_io_rd(addr, 2);
    return ct_scr_ld(so, 2);
}

CT_ACC_SLOW uint32_t ct_rd32_slow(uint32_t addr) {
    CT_MC_RD();
    if (__builtin_expect(CT_ISRAM(addr), 1)) {
        if (__builtin_expect(!(addr & 3U), 1)) return *ct_rw(addr);
        return *ct_rb(addr) | ((uint32_t)*ct_rb(addr + 1U) << 8) | ((uint32_t)*ct_rb(addr + 2U) << 16) | ((uint32_t)*ct_rb(addr + 3U) << 24);
    }
    uint32_t so = ct_scr_off(addr);
    if (so == 0xFFFFFFFFU) return ct_io_rd(addr, 4);
    return ct_scr_ld(so, 4);
}

#ifdef CT_DIAG_STK
void ct_diag_stack(const char *tag, uint32_t addr, uint32_t v);
extern uint32_t g_stk_lo, g_stk_hi;
#endif
CT_ACC_SLOW void ct_wr8_slow(uint32_t addr, uint8_t v) {
    CT_MAPW(addr, v);
    CT_MC_WR();
#ifdef CT_DIAG_STK
    if (addr >= g_stk_lo && addr < g_stk_hi) ct_diag_stack("wr8", addr, v);
#endif
    if (__builtin_expect(CT_ISRAM(addr), 1)) { *ct_rb(addr) = v; return; }
    if (addr == 0x1F8003D3U) { g_ct.p = v; return; }
    uint32_t so = ct_scr_off(addr);
    if (so != 0xFFFFFFFFU) g_ct_scratch[so ^ 3U] = v; else ct_io_wr(addr, v, 1);
}

CT_ACC_SLOW void ct_wr16_slow(uint32_t addr, uint16_t v) {
    CT_MAPW(addr, v);
#ifdef CT_DIAG_STK
    if (addr >= g_stk_lo && addr < g_stk_hi) ct_diag_stack("wr16", addr, v);
#endif
    CT_MC_WR();
    if (__builtin_expect(CT_ISRAM(addr), 1)) {
        if (__builtin_expect(!(addr & 1U), 1)) { *ct_rh(addr) = v; return; }
        *ct_rb(addr) = (uint8_t)v; *ct_rb(addr + 1U) = (uint8_t)(v >> 8); return;
    }
    uint32_t so = ct_scr_off(addr);
    if (so == 0xFFFFFFFFU) { ct_io_wr(addr, v, 2); return; }
    ct_scr_st(so, v, 2);
}

CT_ACC_SLOW void ct_wr32_slow(uint32_t addr, uint32_t v) {
    CT_MAPW(addr, v);
    CT_MC_WR();
#ifdef CT_DIAG_STK
    if (addr >= g_stk_lo && addr < g_stk_hi) ct_diag_stack("wr32", addr, v);
#endif
    if (__builtin_expect(CT_ISRAM(addr), 1)) {
        if (__builtin_expect(!(addr & 3U), 1)) { *ct_rw(addr) = v; return; }
        *ct_rb(addr) = (uint8_t)v; *ct_rb(addr + 1U) = (uint8_t)(v >> 8); *ct_rb(addr + 2U) = (uint8_t)(v >> 16); *ct_rb(addr + 3U) = (uint8_t)(v >> 24); return;
    }
    uint32_t so = ct_scr_off(addr);
    if (so == 0xFFFFFFFFU) { ct_io_wr(addr, v, 4); return; }
    ct_scr_st(so, v, 4);
}

/* Codigo gerado dos modulos medidos (CT_ACC_SHARED, ver tools/mips2native.py SHARED_MODS): UMA copia dos acessos completos (hal_native_rt.c), chamada de qualquer overlay. Antes cada pedaco do
 * overlay tinha a sua copia (8 no KOK): 8x mais linhas quentes no icache. O resto (HAL, -O2) continua com o acesso completo em linha. */
#if defined(CT_GEN_CODE) && defined(CT_ACC_SHARED)
uint32_t ct_rd8_g(uint32_t a);  uint32_t ct_rd16_g(uint32_t a);  uint32_t ct_rd32_g(uint32_t a);
void ct_wr8_g(uint32_t a, uint8_t v);  void ct_wr16_g(uint32_t a, uint16_t v);  void ct_wr32_g(uint32_t a, uint32_t v);
#define ct_rd8(a)  ct_rd8_g(a)
#define ct_rd16(a) ct_rd16_g(a)
#define ct_rd32(a) ct_rd32_g(a)
#define ct_wr8(a, v)  ct_wr8_g((a), (v))
#define ct_wr16(a, v) ct_wr16_g((a), (v))
#define ct_wr32(a, v) ct_wr32_g((a), (v))
#else
#define ct_rd8(a)  ct_rd8_slow(a)
#define ct_rd16(a) ct_rd16_slow(a)
#define ct_rd32(a) ct_rd32_slow(a)
#define ct_wr8(a, v)  ct_wr8_slow((a), (v))
#define ct_wr16(a, v) ct_wr16_slow((a), (v))
#define ct_wr32(a, v) ct_wr32_slow((a), (v))
#endif

static inline uint32_t ct_lwl(uint32_t cur, uint32_t addr) {
    uint32_t aligned = addr & ~3U;
    uint32_t w = ct_rd32_slow(aligned);
    switch (addr & 3U) {
        case 0: return (cur & 0x00FFFFFFU) | (w << 24);
        case 1: return (cur & 0x0000FFFFU) | (w << 16);
        case 2: return (cur & 0x000000FFU) | (w << 8);
        default: return w;
    }
}

static inline uint32_t ct_lwr(uint32_t cur, uint32_t addr) {
    uint32_t aligned = addr & ~3U;
    uint32_t w = ct_rd32_slow(aligned);
    switch (addr & 3U) {
        case 0: return w;
        case 1: return (cur & 0xFF000000U) | (w >> 8);
        case 2: return (cur & 0xFFFF0000U) | (w >> 16);
        default: return (cur & 0xFFFFFF00U) | (w >> 24);
    }
}

static inline void ct_swl(uint32_t addr, uint32_t val) {
    uint32_t aligned = addr & ~3U;
    uint32_t w = ct_rd32_slow(aligned);
    switch (addr & 3U) {
        case 0: w = (w & 0xFFFFFF00U) | (val >> 24); break;
        case 1: w = (w & 0xFFFF0000U) | (val >> 16); break;
        case 2: w = (w & 0xFF000000U) | (val >> 8); break;
        case 3: w = val; break;
    }
    ct_wr32_slow(aligned, w);
}

static inline void ct_swr(uint32_t addr, uint32_t val) {
    uint32_t aligned = addr & ~3U;
    uint32_t w = ct_rd32_slow(aligned);
    switch (addr & 3U) {
        case 0: w = val; break;
        case 1: w = (w & 0x000000FFU) | (val << 8); break;
        case 2: w = (w & 0x0000FFFFU) | (val << 16); break;
        case 3: w = (w & 0x00FFFFFFU) | (val << 24); break;
    }
    ct_wr32_slow(aligned, w);
}


/* Quadro de pilha: o gerador (tools/mips2native.py, sp_fast) troca os acessos sp+K de uma funcao por ponteiro+K. A base vale para
 * a faixa [sp+lo, sp+hi) da funcao; RAM (KUSEG/KSEG0/KSEG1, 2 MiB) ou scratchpad (abaixo de 0x3D0, onde fica o byte do P do SNES).
 * Pilha fora disso nunca acontece no jogo; se acontecer, para com mensagem (nao ha caminho lento). */
typedef uint32_t __attribute__((may_alias)) ct_u32a;
typedef uint16_t __attribute__((may_alias)) ct_u16a;
typedef uint8_t  __attribute__((may_alias)) ct_u8a;
uint8_t *ct_sp_base_cold(uint32_t sp, int32_t lo, int32_t hi, uint32_t fn);
static inline __attribute__((always_inline)) uint8_t *ct_sp_base(uint32_t sp, int32_t lo, int32_t hi, uint32_t fn) {
    uint32_t o = sp & 0x1FFFFFU;
    if (__builtin_expect((sp & 0x5FE00003U) == 0U && (uint32_t)(o + (uint32_t)lo) <= (uint32_t)(0x200000 - (hi - lo)), 1)) return g_ct_ram + o;
    return ct_sp_base_cold(sp, lo, hi, fn);
}
#define CT_SPR32(b, K) (*(const ct_u32a *)((b) + (K)))
#define CT_SPR16(b, K) ((uint32_t)*(const ct_u16a *)((b) + (K)))
#define CT_SPR8(b, K)  ((uint32_t)*(const ct_u8a *)((b) + (K)))
#define CT_SPW32(b, K, v) (*(ct_u32a *)((b) + (K)) = (v))
#define CT_SPW16(b, K, v) (*(ct_u16a *)((b) + (K)) = (v))
#define CT_SPW8(b, K, v)  (*(ct_u8a *)((b) + (K)) = (v))

/* Native PSX Hardware / Kernel Call Handlers */
void ct_native_call(uint32_t addr);
void ct_ovl_swap_if_pending(void);
void ct_psyq_8003FE10(void);
void ct_psyq_800492EC(void);
void ct_psyq_8004AAFC(void);
void ct_psyq_8004AB0C(void);
void ct_psyq_8004AB1C(void);
void ct_psyq_8004AB3C(void);
void ct_psyq_8004AB4C(void);
void ct_psyq_8004AB5C(void);
void ct_psyq_8004AB9C(void);
void ct_psyq_8004B4CC(void);
void ct_psyq_8004B958(void);
void ct_psyq_80050E0C(void);
void ct_psyq_80050FC8(void);
void ct_psyq_8005124C(void);
void ct_psyq_800515B8(void);
void ct_psyq_800518AC(void);
void ct_psyq_80053030(void);
void ct_psyq_8005324C(void);
void ct_psyq_800533D4(void);
void ct_psyq_80053434(void);
void ct_psyq_ClearOTag(void);
void ct_psyq_AddPrim(void);
void ct_psyq_SetDrawArea(void);
void ct_psyq_GetTPage(void);
void ct_psyq_SetSemiTrans(void);
void ct_unresolved_call(uint32_t addr);
void ct_cmp_trace(uint32_t a0, uint32_t a1);
void ct_endclamp(uint32_t a0, uint32_t a1);
void ct_rom_trace(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t s4, uint32_t ra);   /* CT_DIAG_CMP */
void ct_loop_tick(uint32_t pc);   /* CT_DIAG_LOOP: PC dos desvios para tras mais executados */
void ct_native_init(void);
void ct_native_boot_kok_field(void);
void ct_dev_enter_field(void);
void ct_dev_log_mode(void);
#ifdef CT_DIAG_FNPROF
typedef struct { uint32_t addr, t0; } ct_prof_guard_t;
ct_prof_guard_t ct_prof_enter(uint32_t addr);
void ct_prof_leave(ct_prof_guard_t *g);
void ct_prof_dump(void);
#endif

/* jmpbuf support for setjmp/longjmp in KOK */
typedef struct {
    jmp_buf jb;
    ct_regs_t saved;
    uint32_t psx_addr;
    int in_use;
} ct_jmpbuf_t;

ct_jmpbuf_t *ct_get_jmpbuf(uint32_t psx_addr);
void ct_longjmp(uint32_t psx_addr, int val);


/* Variantes sem CT_ISRAM: o gerador (tools/mips2native.py, prove_ram_accesses) so as emite quando o endereco e uma constante provada em RAM. */
static inline uint32_t ct_rd8u(uint32_t a){return *ct_rb(a);}
static inline uint32_t ct_rd16u(uint32_t a){return (a&1U)?(*ct_rb(a)|((uint32_t)*ct_rb(a+1U)<<8)):*ct_rh(a);}
static inline uint32_t ct_rd32u(uint32_t a){return (a&3U)?ct_rd32(a):*ct_rw(a);}
static inline void ct_wr8u(uint32_t a,uint8_t v){CT_MAPW(a, v);*ct_rb(a)=v;}
static inline void ct_wr16u(uint32_t a,uint16_t v){CT_MAPW(a, v);if(a&1U){*ct_rb(a)=(uint8_t)v;*ct_rb(a+1U)=(uint8_t)(v>>8);}else *ct_rh(a)=v;}
static inline void ct_wr32u(uint32_t a,uint32_t v){CT_MAPW(a, v);if(a&3U)ct_wr32(a,v);else *ct_rw(a)=v;}
#endif /* CT_NATIVE_RT_H */
