#ifndef PSX_AOT_RT_H
#define PSX_AOT_RT_H

#include <stdint.h>
#include <stdbool.h>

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

uint32_t psx_get_unimpl_stub_count(void);
uint32_t psx_get_last_unimpl_stub(void);
uint32_t psx_get_otag_draw_count(void);

#endif
