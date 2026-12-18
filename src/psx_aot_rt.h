#ifndef PSX_AOT_RT_H
#define PSX_AOT_RT_H

#include <stdint.h>
#include <stdbool.h>
#include <setjmp.h>

#define PSX_RAM_SIZE  (2 * 1024 * 1024)
#define PSX_SPAD_SIZE 1024
#define PSX_VRAM_SIZE (1024 * 512 * 2)

typedef struct {
    uint32_t r[32];
    uint32_t hi;
    uint32_t lo;
    uint32_t pc;
} psx_cpu_t;

typedef void (*psx_fn_t)(psx_cpu_t *cpu);

extern uint8_t *psx_ram;
extern uint8_t  psx_spad[PSX_SPAD_SIZE];
extern uint16_t *psx_vram;

void psx_aot_init(void);
void psx_register_fn(uint32_t addr, psx_fn_t fn);
void psx_dispatch_call(psx_cpu_t *cpu, uint32_t target_pc);

uint8_t *psx_ptr(uint32_t addr);
uint8_t  psx_rd8(uint32_t addr);
uint16_t psx_rd16(uint32_t addr);
uint32_t psx_rd32(uint32_t addr);
void     psx_wr8(uint32_t addr, uint8_t v);
void     psx_wr16(uint32_t addr, uint16_t v);
void     psx_wr32(uint32_t addr, uint32_t v);

uint32_t psx_lwl(uint32_t rt, uint32_t addr);
uint32_t psx_lwr(uint32_t rt, uint32_t addr);
void     psx_swl(uint32_t addr, uint32_t rt);
void     psx_swr(uint32_t addr, uint32_t rt);

void PSX_SYSCALL(uint32_t pc);
void PSX_UNHANDLED_OP(uint32_t pc, uint32_t insn);

#ifdef PSX_HOST_TRACE
void psx_host_tick_insn(void);
#define PSX_TICK_INSN() psx_host_tick_insn()
#else
#define PSX_TICK_INSN() ((void)0)
#endif

uint32_t psx_get_unimpl_stub_count(void);
uint32_t psx_get_last_unimpl_stub(void);
uint32_t psx_get_otag_draw_count(void);

typedef struct {
    uint32_t addr;
    psx_cpu_t saved;
    jmp_buf jb;
} psx_jmpbuf_t;

psx_jmpbuf_t *psx_get_jmpbuf(uint32_t addr);

typedef struct {
    uint32_t otag_num;
    uint32_t ot_addr;
    uint32_t total_prims;
    uint32_t sprt_total, sprt_drawn, sprt_discarded;
    uint32_t tile_total, tile_drawn, tile_discarded;
    uint32_t poly_total, poly_drawn, poly_discarded;
    uint32_t line_total, line_drawn, line_discarded;
    uint32_t mode_count;
    uint32_t other_count;
    uint32_t discard_offscreen;
    uint32_t discard_zero_size;
    uint32_t discard_bad_tex;
    uint32_t discard_unsupported;
    uint32_t wram_fnv1a_128k;
    uint32_t wram_fnv1a_8k;
    double   boot_to_frame_ms;
    uint32_t min_free_bytes;
} psx_frame_census_t;

void psx_run_marco23_first_frame(psx_frame_census_t *out_census);

#endif
