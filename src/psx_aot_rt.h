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
extern uint32_t g_prof_rd_cnt;
extern uint32_t g_prof_wr_cnt;

typedef enum {
    PSX_MOD_NONE = 0,
    PSX_MOD_SLUS,
    PSX_MOD_STUB,
    PSX_MOD_KOK,
    PSX_MOD_KAZ,
    PSX_MOD_BTL,
    PSX_MOD_MENU,
    PSX_MOD_MOVIE,
    PSX_MOD_MC_READ,
    PSX_MOD_MINIGAME,
    PSX_MOD_COUNT
} psx_mod_id_t;

void psx_aot_init(void);
void psx_register_fn(uint32_t addr, psx_fn_t fn);
void psx_register_module_fn(psx_mod_id_t mod, uint32_t addr, psx_fn_t fn);
void psx_unregister_module(psx_mod_id_t mod);
void psx_switch_overlay(psx_mod_id_t ovl);
psx_mod_id_t psx_get_active_overlay(void);
psx_mod_id_t psx_lookup_module(uint32_t addr);
const char *psx_mod_name(psx_mod_id_t mod);
void psx_set_ovl_trace(int enable);
void psx_run_bloco1_ovl_proof(void);
void psx_dispatch_call(psx_cpu_t *cpu, uint32_t target_pc);

uint8_t *psx_ptr(uint32_t addr);
uint8_t  psx_rd8(uint32_t addr);
uint16_t psx_rd16(uint32_t addr);
uint32_t psx_rd32(uint32_t addr);
void     psx_wr8(uint32_t addr, uint8_t v);
void     psx_wr16(uint32_t addr, uint16_t v);
void     psx_wr32(uint32_t addr, uint32_t v);

#if defined(PSX_FAST_INLINE) || defined(PSX_FAST_INLINE_SEL) || defined(PSX_FAST_INLINE_ALL)
uint8_t  psx_rd8_slow(uint32_t addr);
uint16_t psx_rd16_slow(uint32_t addr);
uint32_t psx_rd32_slow(uint32_t addr);
void     psx_wr8_slow(uint32_t addr, uint8_t v);
void     psx_wr16_slow(uint32_t addr, uint16_t v);
void     psx_wr32_slow(uint32_t addr, uint32_t v);
#ifdef M24_DEEP_PROF
extern uint32_t g_deep_rd8_fast;
#endif

static inline uint8_t psx_fast_rd8(uint32_t addr) {
#ifdef M24_DEEP_PROF
    g_deep_rd8_fast++;
#endif
    if (__builtin_expect((addr & 0xFFE00000U) == 0x80000000U, 1))
        return psx_ram[addr & 0x001FFFFFU];
    return psx_rd8_slow(addr);
}
#ifndef PSX_AOT_RT_IMPL
#define psx_rd8  psx_fast_rd8
#endif

#if defined(PSX_FAST_INLINE_SEL) || defined(PSX_FAST_INLINE_ALL)
static inline void psx_fast_wr8(uint32_t addr, uint8_t v) {
    if (__builtin_expect((addr & 0xFFE00000U) == 0x80000000U, 1)) {
        psx_ram[addr & 0x001FFFFFU] = v;
        return;
    }
    psx_wr8_slow(addr, v);
}
#ifndef PSX_AOT_RT_IMPL
#define psx_wr8  psx_fast_wr8
#endif
#endif

#ifdef PSX_FAST_INLINE_ALL
static inline uint16_t psx_fast_rd16(uint32_t addr) {
    if (__builtin_expect((addr & 0xFFE00000U) == 0x80000000U, 1))
        return __builtin_bswap16(*(const uint16_t *)(psx_ram + (addr & 0x001FFFFEU)));
    return psx_rd16_slow(addr);
}

static inline uint32_t psx_fast_rd32(uint32_t addr) {
    if (__builtin_expect((addr & 0xFFE00000U) == 0x80000000U, 1))
        return __builtin_bswap32(*(const uint32_t *)(psx_ram + (addr & 0x001FFFFCU)));
    return psx_rd32_slow(addr);
}

static inline void psx_fast_wr16(uint32_t addr, uint16_t v) {
    if (__builtin_expect((addr & 0xFFE00000U) == 0x80000000U, 1)) {
        *(uint16_t *)(psx_ram + (addr & 0x001FFFFEU)) = __builtin_bswap16(v);
        return;
    }
    psx_wr16_slow(addr, v);
}

static inline void psx_fast_wr32(uint32_t addr, uint32_t v) {
    if (__builtin_expect((addr & 0xFFE00000U) == 0x80000000U, 1)) {
        *(uint32_t *)(psx_ram + (addr & 0x001FFFFCU)) = __builtin_bswap32(v);
        return;
    }
    psx_wr32_slow(addr, v);
}
#ifndef PSX_AOT_RT_IMPL
#define psx_rd16 psx_fast_rd16
#define psx_rd32 psx_fast_rd32
#define psx_wr16 psx_fast_wr16
#define psx_wr32 psx_fast_wr32
#endif
#endif
#endif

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
extern uint32_t g_psx_tick_fast;
void psx_rt_tick_slow(void);
#define PSX_TICK_INSN() do { if ((++g_psx_tick_fast & 0xFFFU) == 0U) psx_rt_tick_slow(); } while (0)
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
    int      error_code;      /* 0=OK, 1=time_watchdog, 2=insn_watchdog, 3=missing_file */
    char     stage_name[48];
    char     error_msg[80];
    uint32_t last_fn;
    uint32_t last_ra;
    uint32_t insn_blocks;
    uint32_t dispatch_cnt;
} psx_frame_census_t;

void psx_run_marco23_first_frame(psx_frame_census_t *out_census);
void psx_redraw_marco23_frame(psx_frame_census_t *census);

typedef struct {
    uint32_t frames;
    uint32_t draw_frames;
    uint32_t skip_frames;
    double   fps;
    double   logic_fps;
    double   draw_fps;
    double   avg_frame_ms;
    double   worst_frame_ms;
    double   avg_draw_ms;
    double   worst_draw_ms;
    double   avg_skip_ms;
    double   worst_skip_ms;
    bool     frameskip_enabled;
    uint32_t min_free_bytes;
    uint16_t initial_map_id;
    uint16_t current_map_id;
    uint16_t player_x;
    uint16_t player_y;
    bool     transition_detected;
    char     transition_info[48];
    int      error_code;
    char     stage_name[48];
    char     error_msg[80];
    uint32_t last_fn;
    uint32_t last_ra;
    uint32_t unimpl_count;
    uint32_t last_unimpl;
} psx_field_stats_t;

extern volatile int g_frameskip_enabled;

void psx_run_marco24_field(psx_field_stats_t *out_stats);
void psx_boot_slus(void);

#endif
