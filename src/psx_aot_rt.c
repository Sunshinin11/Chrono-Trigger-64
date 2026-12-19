#define PSX_AOT_RT_IMPL
#include "psx_aot_rt.h"
#include "slus_aot.h"
#include <libdragon.h>
#include <dlfcn.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint8_t  *psx_ram = NULL;
_Alignas(16) uint8_t psx_spad[PSX_SPAD_SIZE];
uint16_t *psx_vram = NULL;
uint32_t  g_prof_rd_cnt = 0;
uint32_t  g_prof_wr_cnt = 0;
#ifdef M24_DEEP_PROF
uint32_t  g_deep_rd8_fast = 0;
typedef struct {
    uint64_t mem_ticks;
    uint64_t disp_ticks;
    uint64_t tick_ticks;
    uint64_t stub_ticks;
    uint32_t rd8_slow;
    uint32_t rd16;
    uint32_t rd32;
    uint32_t wr8;
    uint32_t wr16;
    uint32_t wr32;
    uint32_t unaligned;
    uint32_t disp_hits;
    uint32_t disp_misses;
    uint32_t tick_slow_calls;
    uint32_t stub_calls;
    uint32_t unimpl_calls;
    uint32_t mem_timed_calls;
    uint32_t disp_timed_calls;
    uint32_t tick_timed_calls;
    uint32_t stub_timed_calls;
} psx_deep_prof_t;
static psx_deep_prof_t g_deep_cur;
static psx_deep_prof_t g_deep_sum;
static uint32_t g_deep_rd8_fast_sum = 0;
static uint32_t g_deep_rd8_fast_base = 0;
static uint32_t g_deep_tick_blocks_sum = 0;
static uint32_t g_deep_tick_blocks_base = 0;
static uint32_t g_deep_timer_pair_ticks_x1000 = 0;
static int g_deep_in_mem = 0;
typedef struct {
    uint32_t addr;
    uint32_t calls;
    uint64_t ticks;
} stub_prof_t;
#define MAX_STUB_PROF 48
static stub_prof_t g_stub_prof[MAX_STUB_PROF];
static int g_num_stub_prof = 0;
#endif

#ifdef M24_FN_PROF
typedef struct {
    uint32_t addr;
    uint32_t calls;
    uint64_t self_ticks;
    uint64_t inc_ticks;
    uint8_t  mod_id;
} fn_prof_t;
#define MAX_FN_PROF 512
#define FN_PROF_HT_SIZE 1024
static fn_prof_t g_fn_prof[MAX_FN_PROF];
static int16_t   g_fn_prof_ht[FN_PROF_HT_SIZE];
static int       g_num_fn_prof = 0;
static uint64_t  g_fn_sub_ticks[64];
static int       g_fn_prof_depth = 0;
static uint32_t  g_fn_prof_pair_ticks_x1000 = 0;
static uint32_t  g_vsync_mode0 = 0, g_vsync_mode1 = 0, g_vsync_modeneg = 0, g_vsync_other = 0;
#endif

/* Open-addressing hash table for O(1) PSX address -> C function dispatch */
#define FN_TABLE_CAP 8192 /* power of 2, > 3100 functions */
typedef struct {
    uint32_t addr;
    psx_fn_t fn;
    uint8_t  mod_id;
} fn_slot_t;

static fn_slot_t g_fn_table[FN_TABLE_CAP];
static psx_mod_id_t g_active_ovl = PSX_MOD_NONE;
static void *g_ovl_dl_handle = NULL;
static uint32_t g_ovl_gen = 0;
static int g_ovl_call_depth = 0;
static int g_ovl_trace = 0;
static uint32_t g_ovl_trace_count = 0;
static uint32_t g_unimpl_count = 0;
static uint32_t g_last_unimpl = 0;
static uint32_t g_otag_draws = 0;
static uint32_t g_heap_cursor = 0x80180000U;

const char *psx_mod_name(psx_mod_id_t mod) {
    switch (mod) {
        case PSX_MOD_SLUS:    return "SLUS";
        case PSX_MOD_STUB:    return "STUB";
        case PSX_MOD_KOK:     return "KOK";
        case PSX_MOD_KAZ:     return "KAZ";
        case PSX_MOD_BTL:     return "BTL";
        case PSX_MOD_MENU:    return "MENU";
        case PSX_MOD_MOVIE:   return "MOVIE";
        case PSX_MOD_MC_READ: return "MC_READ";
        case PSX_MOD_MINIGAME: return "MINIGAME";
        default:              return "NONE";
    }
}

psx_mod_id_t psx_get_active_overlay(void) {
    return g_active_ovl;
}

void psx_set_ovl_trace(int enable) {
    g_ovl_trace = enable;
    g_ovl_trace_count = 0;
}

static inline uint32_t hash_addr(uint32_t a) {
    a ^= a >> 16;
    a *= 0x45D9F3BU;
    return (a ^ (a >> 16)) & (FN_TABLE_CAP - 1);
}

static fn_slot_t g_disp_cache[256];

void psx_register_module_fn(psx_mod_id_t mod, uint32_t addr, psx_fn_t fn) {
    uint32_t idx = hash_addr(addr);
    while (g_fn_table[idx].addr != 0 && g_fn_table[idx].addr != addr) {
        idx = (idx + 1) & (FN_TABLE_CAP - 1);
    }
    g_fn_table[idx].addr = addr;
    g_fn_table[idx].fn = fn;
    g_fn_table[idx].mod_id = (uint8_t)mod;
    g_disp_cache[(addr >> 2) & 0xFFU].addr = 0;
}

void psx_register_fn(uint32_t addr, psx_fn_t fn) {
    psx_register_module_fn(PSX_MOD_STUB, addr, fn);
}

void psx_unregister_module(psx_mod_id_t mod) {
    if (mod == PSX_MOD_NONE) return;
    /* Open-addressing backward-shift deletion (Knuth Algorithm R) to preserve probe chains */
    uint32_t i = 0;
    while (i < FN_TABLE_CAP) {
        if (g_fn_table[i].addr != 0 && g_fn_table[i].mod_id == (uint8_t)mod) {
            uint32_t j = i;
            for (;;) {
                g_fn_table[j].addr = 0;
                g_fn_table[j].fn = NULL;
                g_fn_table[j].mod_id = 0;
                uint32_t k = j;
                for (;;) {
                    k = (k + 1) & (FN_TABLE_CAP - 1);
                    if (g_fn_table[k].addr == 0) break;
                    uint32_t r = hash_addr(g_fn_table[k].addr);
                    if ((j <= k) ? (r <= j || r > k) : (r <= j && r > k)) {
                        g_fn_table[j] = g_fn_table[k];
                        j = k;
                        break;
                    }
                }
                if (g_fn_table[k].addr == 0) break;
            }
            /* Re-check slot i since another entry may have shifted into i */
        } else {
            i++;
        }
    }
    memset(g_disp_cache, 0, sizeof(g_disp_cache));
}

static void psx_register_n64_stubs(void);
static void m23_abort(int code, const char *msg);

void psx_switch_overlay(psx_mod_id_t ovl) {
    psx_mod_id_t prev = g_active_ovl;
    /* Return-guard: SLUS_013.63 (resident in ct64.elf) orchestrates overlay loads.
     * Forbid dlclose() if an overlay function is currently on the C call stack,
     * because returning through psx_dispatch_call() would jump into unmapped DSO code. */
    if (g_ovl_call_depth > 0 && prev != PSX_MOD_NONE && prev != ovl) {
        char msg[80];
        snprintf(msg, sizeof(msg), "Unsafe ovl switch %s->%s (depth=%d)",
                 psx_mod_name(prev), psx_mod_name(ovl), g_ovl_call_depth);
        m23_abort(3, msg);
        return;
    }
    if (prev != PSX_MOD_NONE) {
        psx_unregister_module(prev);
    }
    if (g_ovl_dl_handle) {
        dlclose(g_ovl_dl_handle);
        g_ovl_dl_handle = NULL;
    }
    g_ovl_gen++;
    g_active_ovl = ovl;

    const char *dso_path = NULL;
    const char *reg_sym  = NULL;
    switch (ovl) {
        case PSX_MOD_KOK:     dso_path = "rom:/ovl/kok.dso";     reg_sym = "kok_register_dispatch";     break;
        case PSX_MOD_KAZ:     dso_path = "rom:/ovl/kaz.dso";     reg_sym = "kaz_register_dispatch";     break;
        case PSX_MOD_BTL:     dso_path = "rom:/ovl/btl.dso";     reg_sym = "btl_register_dispatch";     break;
        case PSX_MOD_MENU:    dso_path = "rom:/ovl/menu.dso";    reg_sym = "menu_register_dispatch";    break;
        case PSX_MOD_MOVIE:   dso_path = "rom:/ovl/movie.dso";   reg_sym = "movie_register_dispatch";   break;
        case PSX_MOD_MC_READ: dso_path = "rom:/ovl/mc_read.dso"; reg_sym = "mc_read_register_dispatch"; break;
        case PSX_MOD_MINIGAME: dso_path = "rom:/ovl/minigame.dso"; reg_sym = "minigame_register_dispatch"; break;
        default: break;
    }

    if (dso_path && reg_sym) {
        debugf("[OVL] dlopen(%s)...\n", dso_path);
        g_ovl_dl_handle = dlopen(dso_path, RTLD_LOCAL);
        if (!g_ovl_dl_handle) {
            debugf("[OVL] dlopen FAILED: %s (%s)\n", dso_path, dlerror());
            char msg[80];
            snprintf(msg, sizeof(msg), "dlopen failed: %s", dso_path);
            m23_abort(3, msg);
            return;
        }
        typedef void (*reg_fn_t)(void);
        reg_fn_t reg_fn = (reg_fn_t)dlsym(g_ovl_dl_handle, reg_sym);
        if (!reg_fn) {
            debugf("[OVL] dlsym FAILED: %s (%s)\n", reg_sym, dlerror());
            char msg[80];
            snprintf(msg, sizeof(msg), "dlsym failed: %s", reg_sym);
            m23_abort(3, msg);
            return;
        }
        reg_fn();
    }
    psx_register_n64_stubs();
    debugf("[OVL] Switch %s -> %s (dso=%s)\n",
           psx_mod_name(prev), psx_mod_name(ovl), dso_path ? dso_path : "none");
}

static psx_fn_t lookup_fn(uint32_t addr, uint8_t *out_mod) {
    uint32_t idx = hash_addr(addr);
    while (g_fn_table[idx].addr != 0) {
        if (g_fn_table[idx].addr == addr) {
            if (out_mod) *out_mod = g_fn_table[idx].mod_id;
            return g_fn_table[idx].fn;
        }
        idx = (idx + 1) & (FN_TABLE_CAP - 1);
    }
    if (out_mod) *out_mod = PSX_MOD_NONE;
    return NULL;
}

psx_mod_id_t psx_lookup_module(uint32_t addr) {
    uint8_t mod = PSX_MOD_NONE;
    lookup_fn(addr, &mod);
    return (psx_mod_id_t)mod;
}

uint8_t *psx_ptr(uint32_t addr) {
    uint32_t top = addr & 0xFFE00000U;
    if (top == 0x80000000U || top == 0xA0000000U || top == 0x00000000U) {
        return psx_ram + (addr & 0x001FFFFFU);
    }
    if (addr >= 0x1F800000U && addr < 0x1F800400U) {
        return psx_spad + (addr - 0x1F800000U);
    }
    if (addr >= 0xBF800000U && addr < 0xBF800400U) {
        return psx_spad + (addr - 0xBF800000U);
    }
    return NULL;
}

uint8_t psx_rd8_slow(uint32_t addr) {
#ifdef M24_DEEP_PROF
    uint64_t _t0 = timer_ticks();
    g_deep_cur.rd8_slow++;
    g_deep_cur.mem_timed_calls++;
#endif
    uint8_t *p = psx_ptr(addr);
    uint8_t res = p ? *p : 0;
#ifdef M24_DEEP_PROF
    g_deep_cur.mem_ticks += (timer_ticks() - _t0);
#endif
    return res;
}

uint16_t psx_rd16_slow(uint32_t addr) {
    uint8_t *p = psx_ptr(addr & ~1U);
    return p ? __builtin_bswap16(*(const uint16_t *)p) : 0;
}

uint32_t psx_rd32_slow(uint32_t addr) {
    uint8_t *p = psx_ptr(addr & ~3U);
    return p ? __builtin_bswap32(*(const uint32_t *)p) : 0;
}

void psx_wr8_slow(uint32_t addr, uint8_t v) {
    uint8_t *p = psx_ptr(addr);
    if (p) *p = v;
}

void psx_wr16_slow(uint32_t addr, uint16_t v) {
    uint8_t *p = psx_ptr(addr & ~1U);
    if (p) *(uint16_t *)p = __builtin_bswap16(v);
}

void psx_wr32_slow(uint32_t addr, uint32_t v) {
    uint8_t *p = psx_ptr(addr & ~3U);
    if (p) *(uint32_t *)p = __builtin_bswap32(v);
}

uint8_t psx_rd8(uint32_t addr) {
    if (__builtin_expect((addr & 0xFFE00000U) == 0x80000000U, 1)) {
        return psx_ram[addr & 0x001FFFFFU];
    }
    uint8_t *p = psx_ptr(addr);
    return p ? *p : 0;
}

uint16_t psx_rd16(uint32_t addr) {
#ifdef M24_DEEP_PROF
    uint64_t _t0 = timer_ticks();
    g_deep_cur.rd16++;
    g_deep_cur.mem_timed_calls++;
#endif
    uint16_t res;
    if (__builtin_expect((addr & 0xFFE00000U) == 0x80000000U, 1)) {
        res = __builtin_bswap16(*(const uint16_t *)(psx_ram + (addr & 0x001FFFFEU)));
    } else {
        uint8_t *p = psx_ptr(addr & ~1U);
        res = p ? __builtin_bswap16(*(const uint16_t *)p) : 0;
    }
#ifdef M24_DEEP_PROF
    g_deep_cur.mem_ticks += (timer_ticks() - _t0);
#endif
    return res;
}

uint32_t psx_rd32(uint32_t addr) {
#ifdef M24_DEEP_PROF
    int _nested = g_deep_in_mem;
    uint64_t _t0 = _nested ? 0 : timer_ticks();
    if (!_nested) { g_deep_cur.rd32++; g_deep_cur.mem_timed_calls++; }
#endif
    uint32_t res;
    if (__builtin_expect((addr & 0xFFE00000U) == 0x80000000U, 1)) {
        res = __builtin_bswap32(*(const uint32_t *)(psx_ram + (addr & 0x001FFFFCU)));
    } else {
        uint8_t *p = psx_ptr(addr & ~3U);
        res = p ? __builtin_bswap32(*(const uint32_t *)p) : 0;
    }
#ifdef M24_DEEP_PROF
    if (!_nested) g_deep_cur.mem_ticks += (timer_ticks() - _t0);
#endif
    return res;
}

void psx_wr8(uint32_t addr, uint8_t v) {
#ifdef M24_DEEP_PROF
    uint64_t _t0 = timer_ticks();
    g_deep_cur.wr8++;
    g_deep_cur.mem_timed_calls++;
#endif
    if (__builtin_expect((addr & 0xFFE00000U) == 0x80000000U, 1)) {
        psx_ram[addr & 0x001FFFFFU] = v;
    } else {
        uint8_t *p = psx_ptr(addr);
        if (p) *p = v;
    }
#ifdef M24_DEEP_PROF
    g_deep_cur.mem_ticks += (timer_ticks() - _t0);
#endif
}

void psx_wr16(uint32_t addr, uint16_t v) {
#ifdef M24_DEEP_PROF
    uint64_t _t0 = timer_ticks();
    g_deep_cur.wr16++;
    g_deep_cur.mem_timed_calls++;
#endif
    if (__builtin_expect((addr & 0xFFE00000U) == 0x80000000U, 1)) {
        *(uint16_t *)(psx_ram + (addr & 0x001FFFFEU)) = __builtin_bswap16(v);
    } else {
        uint8_t *p = psx_ptr(addr & ~1U);
        if (p) *(uint16_t *)p = __builtin_bswap16(v);
    }
#ifdef M24_DEEP_PROF
    g_deep_cur.mem_ticks += (timer_ticks() - _t0);
#endif
}

void psx_wr32(uint32_t addr, uint32_t v) {
#ifdef M24_DEEP_PROF
    int _nested = g_deep_in_mem;
    uint64_t _t0 = _nested ? 0 : timer_ticks();
    if (!_nested) { g_deep_cur.wr32++; g_deep_cur.mem_timed_calls++; }
#endif
    if (__builtin_expect((addr & 0xFFE00000U) == 0x80000000U, 1)) {
        *(uint32_t *)(psx_ram + (addr & 0x001FFFFCU)) = __builtin_bswap32(v);
    } else {
        uint8_t *p = psx_ptr(addr & ~3U);
        if (p) *(uint32_t *)p = __builtin_bswap32(v);
    }
#ifdef M24_DEEP_PROF
    if (!_nested) g_deep_cur.mem_ticks += (timer_ticks() - _t0);
#endif
}

uint32_t psx_lwl(uint32_t rt, uint32_t addr) {
#ifdef M24_DEEP_PROF
    uint64_t _t0 = timer_ticks();
    g_deep_cur.unaligned++;
    g_deep_cur.mem_timed_calls++;
    g_deep_in_mem = 1;
#endif
    uint32_t w = psx_rd32(addr & ~3U);
#ifdef M24_DEEP_PROF
    g_deep_in_mem = 0;
#endif
    uint32_t res;
    switch (addr & 3U) {
        case 0: res = (rt & 0x00FFFFFFU) | (w << 24); break;
        case 1: res = (rt & 0x0000FFFFU) | (w << 16); break;
        case 2: res = (rt & 0x000000FFU) | (w << 8);  break;
        default: res = w; break;
    }
#ifdef M24_DEEP_PROF
    g_deep_cur.mem_ticks += (timer_ticks() - _t0);
#endif
    return res;
}

uint32_t psx_lwr(uint32_t rt, uint32_t addr) {
#ifdef M24_DEEP_PROF
    uint64_t _t0 = timer_ticks();
    g_deep_cur.unaligned++;
    g_deep_cur.mem_timed_calls++;
    g_deep_in_mem = 1;
#endif
    uint32_t w = psx_rd32(addr & ~3U);
#ifdef M24_DEEP_PROF
    g_deep_in_mem = 0;
#endif
    uint32_t res;
    switch (addr & 3U) {
        case 0: res = w; break;
        case 1: res = (rt & 0xFF000000U) | (w >> 8);  break;
        case 2: res = (rt & 0xFFFF0000U) | (w >> 16); break;
        default: res = (rt & 0xFFFFFF00U) | (w >> 24); break;
    }
#ifdef M24_DEEP_PROF
    g_deep_cur.mem_ticks += (timer_ticks() - _t0);
#endif
    return res;
}

void psx_swl(uint32_t addr, uint32_t rt) {
#ifdef M24_DEEP_PROF
    uint64_t _t0 = timer_ticks();
    g_deep_cur.unaligned++;
    g_deep_cur.mem_timed_calls++;
    g_deep_in_mem = 1;
#endif
    uint32_t aligned = addr & ~3U;
    uint32_t w = psx_rd32(aligned);
    switch (addr & 3U) {
        case 0: w = (w & 0xFFFFFF00U) | (rt >> 24); break;
        case 1: w = (w & 0xFFFF0000U) | (rt >> 16); break;
        case 2: w = (w & 0xFF000000U) | (rt >> 8);  break;
        case 3: w = rt; break;
    }
    psx_wr32(aligned, w);
#ifdef M24_DEEP_PROF
    g_deep_in_mem = 0;
    g_deep_cur.mem_ticks += (timer_ticks() - _t0);
#endif
}

void psx_swr(uint32_t addr, uint32_t rt) {
#ifdef M24_DEEP_PROF
    uint64_t _t0 = timer_ticks();
    g_deep_cur.unaligned++;
    g_deep_cur.mem_timed_calls++;
    g_deep_in_mem = 1;
#endif
    uint32_t aligned = addr & ~3U;
    uint32_t w = psx_rd32(aligned);
    switch (addr & 3U) {
        case 0: w = rt; break;
        case 1: w = (w & 0x000000FFU) | (rt << 8);  break;
        case 2: w = (w & 0x0000FFFFU) | (rt << 16); break;
        case 3: w = (w & 0x00FFFFFFU) | (rt << 24); break;
    }
    psx_wr32(aligned, w);
#ifdef M24_DEEP_PROF
    g_deep_in_mem = 0;
    g_deep_cur.mem_ticks += (timer_ticks() - _t0);
#endif
}

void PSX_SYSCALL(uint32_t pc) {
    debugf("[PSX SYSCALL] @ 0x%08lX\n", (unsigned long)pc);
}

void PSX_UNHANDLED_OP(uint32_t pc, uint32_t insn) {
    debugf("[PSX UNHANDLED OP] @ 0x%08lX insn=0x%08lX\n", (unsigned long)pc, (unsigned long)insn);
}

/* ==================== NATIVE PSX -> N64 SYSTEM STUBS ==================== */

static void stub_nop_ret0(psx_cpu_t *cpu) { cpu->r[2] = 0; }
static void stub_nop_ret1(psx_cpu_t *cpu) { cpu->r[2] = 1; }

static uint32_t g_vsync_cb = 0;
static int g_joypad_polled_this_frame = 0;
static uint16_t g_cached_snes = 0;
static int g_cached_exit_btn = 0;
static int g_vrambin_loaded = 0;
static int g_kok_bypass_done = 0;

typedef struct {
    uint32_t addr;
    uint32_t cnt;
} stub_hit_t;
#define MAX_STUB_HITS 128
static stub_hit_t g_stub_hits[MAX_STUB_HITS];
static int g_num_stub_hits = 0;

static psx_jmpbuf_t g_jmpbufs[8];
static int g_num_jmpbufs = 0;

static int g_marco23_active = 0;
static int g_marco24_active = 0;

typedef struct {
    uint32_t frames;
    uint32_t draw_frames;
    uint32_t skip_frames;
    uint32_t sum_total_us;
    uint32_t worst_total_us;
    uint32_t over_33ms_frames;
    uint32_t sum_draw_us;
    uint32_t worst_draw_us;
    uint32_t sum_skip_us;
    uint32_t worst_skip_us;
    uint32_t sum_aot_us;
    uint32_t worst_aot_us;
    uint32_t sum_render_ot_us;
    uint32_t sum_decode_us;
    uint32_t worst_decode_us;
    uint32_t sum_tmem_blit_us;
    uint32_t worst_tmem_blit_us;
    uint32_t sum_vsync_wait_us;
    uint32_t worst_vsync_wait_us;
    uint32_t sum_rest_us;
    uint32_t sum_sprt_total;
    uint32_t sum_sprt_drawn;
    uint32_t sum_tile_total;
    uint32_t sum_tile_drawn;
    uint32_t sum_poly_total;
    uint32_t sum_poly_drawn;
    uint32_t sum_line_total;
    uint32_t sum_mode_count;
    uint32_t sum_sprt_decoded;
    uint32_t sum_tex_bytes;
    uint32_t sum_blits;
    uint32_t sum_dispatches;
    uint32_t sum_rd_calls;
    uint32_t sum_wr_calls;
    uint32_t cache_hits;
    uint32_t cache_misses;
    uint32_t cache_invals;
} psx_m24_prof_t;

volatile psx_m24_prof_t g_m24_prof;
static uint64_t g_prof_render_end_t = 0;
static uint32_t g_prof_frame_rd_base = 0;
static uint32_t g_prof_frame_wr_base = 0;
static uint32_t g_prof_frame_disp_base = 0;
static uint64_t g_prof_cur_decode_ticks = 0;
static uint64_t g_prof_cur_tmem_ticks = 0;
static uint64_t g_prof_cur_vsync_ticks = 0;
static uint32_t g_prof_cur_sprt_dec = 0;
static uint32_t g_prof_cur_tex_bytes = 0;
static uint32_t g_prof_cur_blits = 0;
static uint32_t g_prof_cur_uploads = 0;
static uint32_t g_prof_sum_uploads = 0;
static jmp_buf g_marco23_exit_jb;
static psx_frame_census_t *g_marco23_census = NULL;
static psx_field_stats_t *g_marco24_stats = NULL;

/*
 * Native C replacement for SLUS 0x80035F54 (VSyncCallback).
 *
 * Semantics:
 * - Registered via VSyncCallback(0x80035F54) during SLUS init (0x800360BC).
 * - Called by stub_vsync() on VSync() and directly via dispatch (~14.5 calls/frame).
 * - Takes no parameters (loads flags = *(uint32_t *)0x80062670 internally).
 * - Side effects / memory writes:
 *   1. If (flags & 0x0008): clears bit 3 in 0x80062670, reads buffer index idx = *(uint32_t *)0x80062648,
 *      computes base = 0x80062E44 + idx * 73856 ((idx * 577) << 7), and dispatches:
 *      PutDispEnv(base) [0x800538F8], PutDrawEnv(base - 92) [0x8005372C], DrawOTag(base + 20) [0x800536BC].
 *   2. Calls 0x8003FD90 (sound/AKAO VSync tick) and 0x8003DA98 (CD/stream state machine).
 *   3. Returns r[2] from 0x8003DA98 and preserves s0 (r[16]) and ra (r[31]).
 */
extern void slus_fn_8003FD90(psx_cpu_t *cpu);
extern void slus_fn_8003DA98(psx_cpu_t *cpu);
static void native_80035F54(psx_cpu_t *cpu) {
    uint32_t flags = psx_rd32(0x80062670U);
    uint32_t saved_ra = cpu->r[31];
    uint32_t saved_s0 = cpu->r[16];
    if (flags & 0x0008U) {
        psx_wr32(0x80062670U, flags & ~0x0008U);
        uint32_t idx = psx_rd32(0x80062648U);
        uint32_t base = 0x80062E44U + idx * 73856U;
        cpu->r[16] = base;
        cpu->r[4] = base;
        cpu->r[31] = 0x80035FACU;
        psx_dispatch_call(cpu, 0x800538F8U);

        idx = psx_rd32(0x80062648U);
        cpu->r[4] = 0x80062E44U + idx * 73856U - 92U;
        cpu->r[31] = 0x80035FD8U;
        psx_dispatch_call(cpu, 0x8005372CU);

        idx = psx_rd32(0x80062648U);
        cpu->r[16] = base + 20U;
        cpu->r[4] = 0x80062E44U + idx * 73856U + 20U;
        cpu->r[31] = 0x80036000U;
        psx_dispatch_call(cpu, 0x800536BCU);
    }
    cpu->r[31] = 0x80036008U;
    slus_fn_8003FD90(cpu);
    cpu->r[31] = 0x80036010U;
    slus_fn_8003DA98(cpu);
    cpu->r[16] = saved_s0;
    cpu->r[31] = saved_ra;
}
static uint64_t g_m24_last_frame_t = 0;
static double g_m24_total_ms = 0.0;
volatile int g_frameskip_enabled = 1;
static int g_m24_skip_next_draw = 0;
static int g_m24_prev_skipped = 0;
static double g_m24_sum_draw_ms = 0.0;
static double g_m24_sum_skip_ms = 0.0;
static uint64_t g_marco23_t0 = 0;
static uint64_t g_stage_t0 = 0;
static uint32_t g_stage_dispatches = 0;
static uint32_t g_stage_tick_base = 0;
static uint32_t g_total_dispatches = 0;
static uint32_t g_last_fn = 0;
static uint32_t g_last_ra = 0;
static int g_in_vsync_irq = 0;
static int g_vrambin_bypassed = 0;
static psx_cpu_t *g_irq_cpu_ptr = NULL;
static char g_stage_name[48] = "0/11: Init";
static char g_error_msg[80] = "";
static int g_error_code = 0;

uint32_t g_psx_tick_fast = 0;

static uint8_t *g_tex_arena = NULL;
static uint32_t g_tex_arena_off = 0;
volatile uint32_t g_m23_fb_addr = 0;
#define TEX_ARENA_SIZE (320 * 1024)

static void m23_draw_breadcrumb(void) {
    if (!g_marco23_active) return;
    surface_t *disp = display_get();
    graphics_fill_screen(disp, graphics_make_color(10, 14, 28, 255));
    graphics_draw_box(disp, 12, 12, 296, 22, graphics_make_color(28, 48, 96, 255));
    graphics_set_color(graphics_make_color(255, 220, 110, 255), 0);
    graphics_draw_text(disp, 20, 19, "MARCO 2.3 - BOOT PROGRESS");
    graphics_set_color(graphics_make_color(235, 245, 255, 255), 0);
    graphics_draw_text(disp, 20, 52, g_stage_name);
    char buf[80];
    double ms = (double)(timer_ticks() - g_marco23_t0) * 1000.0 / (double)TICKS_PER_SECOND;
    snprintf(buf, sizeof(buf), "Elapsed: %.1f ms | Disp: %lu", ms, (unsigned long)g_total_dispatches);
    graphics_draw_text(disp, 20, 74, buf);
    snprintf(buf, sizeof(buf), "LastFn: 0x%08lX  OTs: %lu", (unsigned long)g_last_fn, (unsigned long)g_otag_draws);
    graphics_draw_text(disp, 20, 92, buf);
    display_show(disp);
}

static void m23_set_stage(const char *name) {
    snprintf(g_stage_name, sizeof(g_stage_name), "%s", name);
    data_cache_hit_writeback(g_stage_name, sizeof(g_stage_name));
    g_stage_t0 = timer_ticks();
    g_stage_dispatches = 0;
    g_stage_tick_base = g_psx_tick_fast;
    debugf("[M23 STAGE] %s (t=%.1f ms)\n", g_stage_name,
           (double)(g_stage_t0 - g_marco23_t0) * 1000.0 / (double)TICKS_PER_SECOND);
    m23_draw_breadcrumb();
}

static void m23_abort(int code, const char *msg) {
    if (code == 0 || code == 1) code = 10; /* 1 is reserved for normal OT completion */
    g_error_code = code;
    snprintf(g_error_msg, sizeof(g_error_msg), "%s", msg);
    debugf("[M23 ABORT code=%d] stage='%s' msg='%s' fn=0x%08lX ra=0x%08lX disp=%lu ticks=%lu\n",
           code, g_stage_name, g_error_msg, (unsigned long)g_last_fn, (unsigned long)g_last_ra,
           (unsigned long)g_total_dispatches, (unsigned long)g_psx_tick_fast);
#ifdef BLOCO1_OVL_PROOF
    for (int i = 0; i < 70; i++) debugf("[FLUSH %02d] ------------------------------------------------------------\n", i);
#endif
    if (g_marco23_active || g_marco24_active) {
        g_marco23_active = 0;
        g_marco24_active = 0;
        g_ovl_call_depth = 0;
        longjmp(g_marco23_exit_jb, code ? code : 2);
    }
}

void psx_rt_tick_slow(void) {
    if (!g_marco23_active && !g_marco24_active) return;
#ifdef M24_DEEP_PROF
    uint64_t _t0 = timer_ticks();
    g_deep_cur.tick_slow_calls++;
    g_deep_cur.tick_timed_calls++;
#endif
    uint32_t stage_ticks = g_psx_tick_fast - g_stage_tick_base;
    if (stage_ticks > 40000000U) {
        m23_abort(2, "Stage insn cap (>40M blocks)");
    }
    double stage_ms = (double)(timer_ticks() - g_stage_t0) * 1000.0 / (double)TICKS_PER_SECOND;
    if (stage_ms > 12000.0) {
        m23_abort(10, "Stage timeout (>12000 ms)");
    }
#ifdef M24_DEEP_PROF
    uint64_t _t1 = timer_ticks();
    g_deep_cur.tick_ticks += (_t1 - _t0);
#endif
    if (!g_in_vsync_irq && g_vsync_cb && g_irq_cpu_ptr) {
        g_in_vsync_irq = 1;
        psx_cpu_t irq_cpu = *g_irq_cpu_ptr;
        irq_cpu.r[29] -= 256U;
        psx_dispatch_call(&irq_cpu, g_vsync_cb);
        g_in_vsync_irq = 0;
    }
}

psx_jmpbuf_t *psx_get_jmpbuf(uint32_t addr) {
    for (int i = 0; i < g_num_jmpbufs; i++) {
        if (g_jmpbufs[i].addr == addr) return &g_jmpbufs[i];
    }
    if (g_num_jmpbufs < 8) {
        g_jmpbufs[g_num_jmpbufs].addr = addr;
        return &g_jmpbufs[g_num_jmpbufs++];
    }
    return &g_jmpbufs[0];
}

static void stub_setjmp(psx_cpu_t *cpu) {
    psx_get_jmpbuf(cpu->r[4]);
    cpu->r[2] = 0;
}

static void stub_longjmp(psx_cpu_t *cpu) {
    psx_jmpbuf_t *jb = psx_get_jmpbuf(cpu->r[4]);
    int val = cpu->r[5] ? (int)cpu->r[5] : 1;
    longjmp(jb->jb, val);
}

static void stub_cd_sync(psx_cpu_t *cpu) {
    if (cpu->r[5]) psx_wr8(cpu->r[5], 0x02U); /* CdlComplete */
    cpu->r[2] = 2U;
}

static void stub_put_draw_env(psx_cpu_t *cpu) { cpu->r[2] = cpu->r[4]; }
static void stub_put_disp_env(psx_cpu_t *cpu) { cpu->r[2] = cpu->r[4]; }

static void stub_vsync_cb(psx_cpu_t *cpu) { g_vsync_cb = cpu->r[4]; cpu->r[2] = 0; }

static uint16_t get_n64_snes_pad(void) {
    if (!g_joypad_polled_this_frame) {
        g_joypad_polled_this_frame = 1;
        joypad_poll();
        joypad_inputs_t inp = joypad_get_inputs(JOYPAD_PORT_1);
        joypad_buttons_t held = inp.btn;
        uint16_t snes = 0;
        if (held.b)      snes |= 0x8000; /* B / Run / Cancel */
        if (held.a)      snes |= 0x0080; /* A / Confirm */
        if (held.start)  snes |= 0x1000;
        if (held.d_up    || inp.stick_y >  28) snes |= 0x0800;
        if (held.d_down  || inp.stick_y < -28) snes |= 0x0400;
        if (held.d_left  || inp.stick_x < -28) snes |= 0x0200;
        if (held.d_right || inp.stick_x >  28) snes |= 0x0100;
        if (held.l)      snes |= 0x0020; /* L */
        if (held.r)      snes |= 0x0010; /* R */
        if (held.c_up)   snes |= 0x0040; /* X */
        if (held.c_left) snes |= 0x0040; /* X */
        g_cached_snes = snes;
        g_cached_exit_btn = (held.z || (held.l && held.r)) ? 1 : 0;
    }
    uint16_t snes = g_cached_snes;
#ifdef M24_AUTO_WALK
    if (g_marco24_active && g_kok_bypass_done && g_marco24_stats && g_marco24_stats->frames >= 60) {
        uint32_t wf = g_marco24_stats->frames - 60U;
        if (wf < 75U)       snes = 0x0400; /* Down */
        else if (wf < 150U) snes = 0x0200; /* Left */
        else if (wf < 225U) snes = 0x0800; /* Up */
        else if (wf < 300U) snes = 0x0100; /* Right */
    }
#endif
    return snes;
}

/* PSX PadRead(0) (0x800515B8): returns active-high PSX pad bitmask for slus_fn_800389E4 */
static void stub_pad_read(psx_cpu_t *cpu) {
    uint16_t snes = get_n64_snes_pad();
    uint32_t p1 = 0;
    if (snes & 0x0800U) p1 |= 0x1000U; /* Up */
    if (snes & 0x0400U) p1 |= 0x4000U; /* Down */
    if (snes & 0x0200U) p1 |= 0x8000U; /* Left */
    if (snes & 0x0100U) p1 |= 0x2000U; /* Right */
    if (snes & 0x1000U) p1 |= 0x0800U; /* Start */
    if (snes & 0x2000U) p1 |= 0x0100U; /* Select */
    if (snes & 0x8000U) p1 |= 0x0020U; /* B */
    if (snes & 0x0080U) p1 |= 0x0040U; /* A */
    if (snes & 0x0040U) p1 |= 0x0010U; /* X */
    if (snes & 0x0020U) p1 |= 0x0004U; /* L */
    if (snes & 0x0010U) p1 |= 0x0008U; /* R */
    cpu->r[2] = p1;
}

static void stub_vsync(psx_cpu_t *cpu) {
    int32_t mode = (int32_t)cpu->r[4];
    if (mode == 1 || mode < 0) {
        cpu->r[2] = psx_rd32(0x8005B6A4U);
        return;
    }
#ifdef M24_FN_PROF
    if (g_marco24_stats && g_marco24_stats->frames >= 60 && g_m24_prof.frames < 300) {
        int32_t m = (int32_t)cpu->r[4];
        if (m == 0) g_vsync_mode0++;
        else if (m == 1) g_vsync_mode1++;
        else if (m < 0) g_vsync_modeneg++;
        else g_vsync_other++;
    }
#endif
    uint32_t vc = psx_rd32(0x8005B6A4U) + 1U;
    psx_wr32(0x8005B6A4U, vc);
    if (g_vsync_cb) {
        psx_cpu_t cb_cpu = *cpu;
#ifdef M24_DEEP_PROF
        uint64_t _cbt0 = timer_ticks();
        psx_dispatch_call(&cb_cpu, g_vsync_cb);
        g_deep_cur.stub_ticks -= (timer_ticks() - _cbt0);
#else
        psx_dispatch_call(&cb_cpu, g_vsync_cb);
#endif
    }
    uint16_t snes = get_n64_snes_pad();
    psx_wr16(0x8002E0F0U, snes);
    psx_wr8(0x8002E0F6U, (uint8_t)(snes >> 8)); /* KOK D-Pad/B/Start byte */
    psx_wr16(0x80032218U, snes);
    if (g_marco24_active && g_cached_exit_btn) {
        g_marco24_active = 0;
        longjmp(g_marco23_exit_jb, 1);
    }
    cpu->r[2] = vc;
}

static void stub_set_def_draw_env(psx_cpu_t *cpu) {
    uint32_t env = cpu->r[4];
    psx_wr16(env + 0, (uint16_t)cpu->r[5]);
    psx_wr16(env + 2, (uint16_t)cpu->r[6]);
    psx_wr16(env + 4, (uint16_t)cpu->r[7]);
    psx_wr16(env + 6, (uint16_t)psx_rd32(cpu->r[29] + 16));
    cpu->r[2] = env;
}

static void stub_set_def_disp_env(psx_cpu_t *cpu) {
    uint32_t env = cpu->r[4];
    psx_wr16(env + 0, (uint16_t)cpu->r[5]);
    psx_wr16(env + 2, (uint16_t)cpu->r[6]);
    psx_wr16(env + 4, (uint16_t)cpu->r[7]);
    psx_wr16(env + 6, (uint16_t)psx_rd32(cpu->r[29] + 16));
    cpu->r[2] = env;
}

static void stub_add_prim(psx_cpu_t *cpu) {
    uint32_t ot = cpu->r[4], p = cpu->r[5];
    uint32_t old_ot = psx_rd32(ot);
    uint32_t old_p  = psx_rd32(p);
    psx_wr32(p, (old_p & 0xFF000000U) | (old_ot & 0x00FFFFFFU));
    psx_wr32(ot, (old_ot & 0xFF000000U) | (p & 0x00FFFFFFU));
    cpu->r[2] = 0;
}

static void stub_frame_service(psx_cpu_t *cpu) {
    psx_wr32(0x80099018U, psx_rd32(0x80099018U) & ~2U);
    cpu->r[2] = 0;
}

static void stub_memcpy(psx_cpu_t *cpu) {
    uint32_t dst = cpu->r[4], src = cpu->r[5], n = cpu->r[6];
    if ((dst & 0xFFE00000U) == 0x80000000U && (src & 0xFFE00000U) == 0x80000000U &&
        (dst & 0x1FFFFFU) + n <= PSX_RAM_SIZE && (src & 0x1FFFFFU) + n <= PSX_RAM_SIZE) {
        memcpy(psx_ram + (dst & 0x1FFFFFU), psx_ram + (src & 0x1FFFFFU), n);
    } else {
        for (uint32_t i = 0; i < n; i++) psx_wr8(dst + i, psx_rd8(src + i));
    }
    cpu->r[2] = dst;
}

static void stub_memset(psx_cpu_t *cpu) {
    uint32_t dst = cpu->r[4];
    uint8_t val = (uint8_t)cpu->r[5];
    uint32_t n = cpu->r[6];
    for (uint32_t i = 0; i < n; i++) psx_wr8(dst + i, val);
    cpu->r[2] = dst;
}

static void stub_memmove(psx_cpu_t *cpu) {
    uint32_t dst = cpu->r[4], src = cpu->r[5], n = cpu->r[6];
    if (dst < src) {
        for (uint32_t i = 0; i < n; i++) psx_wr8(dst + i, psx_rd8(src + i));
    } else if (dst > src) {
        for (uint32_t i = n; i > 0; i--) psx_wr8(dst + i - 1U, psx_rd8(src + i - 1U));
    }
    cpu->r[2] = dst;
}

static void stub_strcpy(psx_cpu_t *cpu) {
    uint32_t dst = cpu->r[4], src = cpu->r[5];
    for (uint32_t i = 0; ; i++) {
        uint8_t ch = psx_rd8(src + i);
        psx_wr8(dst + i, ch);
        if (!ch) break;
    }
    cpu->r[2] = dst;
}

static void stub_g_malloc(psx_cpu_t *cpu) {
    uint32_t sz = (cpu->r[4] + 15U) & ~15U;
    uint32_t ptr = g_heap_cursor;
    g_heap_cursor += sz;
    cpu->r[2] = ptr;
}

static void stub_get_tpage(psx_cpu_t *cpu) {
    uint32_t tp = cpu->r[4] & 3U, abr = cpu->r[5] & 3U;
    uint32_t x = cpu->r[6], y = cpu->r[7];
    cpu->r[2] = ((tp << 7) | (abr << 5) | ((y & 0x100U) >> 4) | ((x >> 6) & 0xFU)) & 0xFFFFU;
}

static void stub_get_clut(psx_cpu_t *cpu) {
    uint32_t x = cpu->r[4], y = cpu->r[5];
    cpu->r[2] = ((y << 6) | ((x >> 4) & 0x3FU)) & 0xFFFFU;
}

static void stub_set_semi_trans(psx_cpu_t *cpu) {
    uint8_t c = psx_rd8(cpu->r[4] + 7);
    if (cpu->r[5]) c |= 2; else c &= (uint8_t)~2;
    psx_wr8(cpu->r[4] + 7, c);
}

static void stub_set_shade_tex(psx_cpu_t *cpu) {
    uint8_t c = psx_rd8(cpu->r[4] + 7);
    if (cpu->r[5]) c |= 1; else c &= (uint8_t)~1;
    psx_wr8(cpu->r[4] + 7, c);
}

static void stub_set_poly_g4(psx_cpu_t *cpu) {
    psx_wr8(cpu->r[4] + 3, 8);
    psx_wr8(cpu->r[4] + 7, 0x38);
}

static void stub_set_sprt(psx_cpu_t *cpu) {
    psx_wr8(cpu->r[4] + 3, 4);
    psx_wr8(cpu->r[4] + 7, 0x64);
}

static void stub_set_tile(psx_cpu_t *cpu) {
    psx_wr8(cpu->r[4] + 3, 3);
    psx_wr8(cpu->r[4] + 7, 0x60);
}

static void stub_set_draw_mode(psx_cpu_t *cpu) {
    uint32_t p = cpu->r[4], dfe = cpu->r[5], dtd = cpu->r[6], tpage = cpu->r[7];
    uint32_t w1 = 0xE1000000U | (tpage & 0x1FFU) | (dtd ? 0x200U : 0U) | (dfe ? 0x400U : 0U);
    psx_wr8(p + 3, 2);
    psx_wr32(p + 4, w1);
    psx_wr32(p + 8, 0);
}

static void stub_set_draw_area(psx_cpu_t *cpu) {
    uint32_t p = cpu->r[4], r = cpu->r[5];
    int16_t x = (int16_t)psx_rd16(r + 0), y = (int16_t)psx_rd16(r + 2);
    int16_t w = (int16_t)psx_rd16(r + 4), h = (int16_t)psx_rd16(r + 6);
    psx_wr8(p + 3, 2);
    psx_wr32(p + 4, 0xE3000000U | (((uint32_t)y & 0x3FFU) << 10) | ((uint32_t)x & 0x3FFU));
    psx_wr32(p + 8, 0xE4000000U | (((uint32_t)(y + h - 1) & 0x3FFU) << 10) | ((uint32_t)(x + w - 1) & 0x3FFU));
    cpu->r[2] = 0;
}

static uint32_t g_vram_row_gen[512];

static inline void vram_mark_dirty(int ry, int rh) {
    if (ry < 0) { rh += ry; ry = 0; }
    if (ry + rh > 512) rh = 512 - ry;
    for (int i = 0; i < rh; i++) g_vram_row_gen[ry + i]++;
}

static void stub_clear_image(psx_cpu_t *cpu) {
    uint32_t rect = cpu->r[4];
    int16_t rx = (int16_t)psx_rd16(rect + 0), ry = (int16_t)psx_rd16(rect + 2);
    int16_t rw = (int16_t)psx_rd16(rect + 4), rh = (int16_t)psx_rd16(rect + 6);
    uint16_t c = (uint16_t)(((cpu->r[5] >> 3) & 0x1F) | (((cpu->r[6] >> 3) & 0x1F) << 5) | (((cpu->r[7] >> 3) & 0x1F) << 10));
    if (psx_vram && rx >= 0 && ry >= 0 && rx + rw <= 1024 && ry + rh <= 512) {
        for (int y = 0; y < rh; y++)
            for (int x = 0; x < rw; x++)
                psx_vram[(ry + y) * 1024 + (rx + x)] = c;
        vram_mark_dirty(ry, rh);
    }
    cpu->r[2] = 0;
}

static void stub_load_image(psx_cpu_t *cpu) {
    uint32_t rect = cpu->r[4], src = cpu->r[5];
    int16_t rx = (int16_t)psx_rd16(rect + 0), ry = (int16_t)psx_rd16(rect + 2);
    int16_t rw = (int16_t)psx_rd16(rect + 4), rh = (int16_t)psx_rd16(rect + 6);
    if (psx_vram && rx >= 0 && ry >= 0 && rx + rw <= 1024 && ry + rh <= 512) {
        uint32_t npix = (uint32_t)rw * (uint32_t)rh;
        if ((src & 0xFFE00000U) == 0x80000000U && (src & 0x001FFFFFU) + npix * 2U <= PSX_RAM_SIZE) {
            const uint16_t *sp = (const uint16_t *)(psx_ram + (src & 0x001FFFFEU));
            uint32_t idx = 0;
            for (int y = 0; y < rh; y++) {
                uint16_t *vp = psx_vram + (ry + y) * 1024 + rx;
                for (int x = 0; x < rw; x++) {
                    vp[x] = __builtin_bswap16(sp[idx++]);
                }
            }
        } else {
            uint32_t idx = 0;
            for (int y = 0; y < rh; y++)
                for (int x = 0; x < rw; x++)
                    psx_vram[(ry + y) * 1024 + (rx + x)] = psx_rd16(src + (idx++) * 2);
        }
        vram_mark_dirty(ry, rh);
    }
    cpu->r[2] = 0;
}

static void stub_store_image(psx_cpu_t *cpu) {
    uint32_t rect = cpu->r[4], dst = cpu->r[5];
    int16_t rx = (int16_t)psx_rd16(rect + 0), ry = (int16_t)psx_rd16(rect + 2);
    int16_t rw = (int16_t)psx_rd16(rect + 4), rh = (int16_t)psx_rd16(rect + 6);
    if (psx_vram && dst && rx >= 0 && ry >= 0 && rx + rw <= 1024 && ry + rh <= 512) {
        uint32_t idx = 0;
        for (int y = 0; y < rh; y++)
            for (int x = 0; x < rw; x++)
                psx_wr16(dst + (idx++) * 2, psx_vram[(ry + y) * 1024 + (rx + x)]);
    }
    cpu->r[2] = 0;
}

static void stub_move_image(psx_cpu_t *cpu) {
    uint32_t rect = cpu->r[4];
    int16_t sx = (int16_t)psx_rd16(rect + 0), sy = (int16_t)psx_rd16(rect + 2);
    int16_t sw = (int16_t)psx_rd16(rect + 4), sh = (int16_t)psx_rd16(rect + 6);
    int16_t dx = (int16_t)cpu->r[5], dy = (int16_t)cpu->r[6];
    if (psx_vram && sx >= 0 && sy >= 0 && dx >= 0 && dy >= 0 &&
        sx + sw <= 1024 && sy + sh <= 512 && dx + sw <= 1024 && dy + sh <= 512) {
        for (int y = 0; y < sh; y++)
            for (int x = 0; x < sw; x++)
                psx_vram[(dy + y) * 1024 + (dx + x)] = psx_vram[(sy + y) * 1024 + (sx + x)];
        vram_mark_dirty(dy, sh);
    }
    cpu->r[2] = 0;
}

static void stub_clear_otag(psx_cpu_t *cpu) {
    uint32_t ot = cpu->r[4];
    int32_t n = (int32_t)cpu->r[5];
    if (n > 0 && (ot & 0xFFE00000U) == 0x80000000U && (ot & 0x001FFFFFU) + (uint32_t)n * 4U <= PSX_RAM_SIZE) {
        uint32_t *op = (uint32_t *)(psx_ram + (ot & 0x001FFFFCU));
        for (int32_t i = 0; i < n - 1; i++) {
            op[i] = __builtin_bswap32((ot + (uint32_t)(i + 1) * 4U) & 0x00FFFFFFU);
        }
        op[n - 1] = __builtin_bswap32(0x00FFFFFFU);
    } else {
        for (int32_t i = 0; i < n - 1; i++) {
            psx_wr32(ot + (uint32_t)i * 4U, (ot + (uint32_t)(i + 1) * 4U) & 0x00FFFFFFU);
        }
        if (n > 0) psx_wr32(ot + (uint32_t)(n - 1) * 4U, 0x00FFFFFFU);
    }
    cpu->r[2] = ot;
}

static inline uint16_t psx_bgr555_to_rgba5551(uint16_t c) {
    if (c == 0) return 0; /* PSX 0x0000 = transparent */
    uint16_t r = (c & 0x1FU);
    uint16_t g = ((c >> 5) & 0x1FU);
    uint16_t b = ((c >> 10) & 0x1FU);
    return (uint16_t)((r << 11) | (g << 6) | (b << 1) | 1U);
}

static uint16_t *alloc_tex_buf(int w, int h) {
    uint32_t bytes = (uint32_t)(w * h * 2);
    bytes = (bytes + 7U) & ~7U;
    if (!g_tex_arena || g_tex_arena_off + bytes > TEX_ARENA_SIZE) return NULL;
    uint16_t *ptr = (uint16_t *)(g_tex_arena + g_tex_arena_off);
    g_tex_arena_off += bytes;
    return ptr;
}

#define TEX_CACHE_SLOTS      1024
#define TEX_CACHE_ARENA_SIZE (256 * 1024)

typedef struct {
    uint16_t tpage_base;
    uint8_t  u0, v0;
    uint16_t w, h;
    uint16_t stride;
    uint8_t  tp;
    uint32_t tex_gen;
    uint8_t *buf;
    uint32_t cap_bytes;
    uint8_t  valid;
} tex_cache_slot_t;

static tex_cache_slot_t g_tex_cache[TEX_CACHE_SLOTS];
static uint32_t g_tex_cache_arena_off = 0;

#define PAL16_CACHE_SLOTS  128
#define PAL256_CACHE_SLOTS 16

typedef struct {
    uint16_t clut;
    uint32_t clut_gen;
    uint8_t  valid;
    _Alignas(16) uint16_t colors[16];
} pal16_slot_t;

typedef struct {
    uint16_t clut;
    uint32_t clut_gen;
    uint8_t  valid;
    _Alignas(16) uint16_t colors[256];
} pal256_slot_t;

static pal16_slot_t  g_pal16_cache[PAL16_CACHE_SLOTS];
static pal256_slot_t g_pal256_cache[PAL256_CACHE_SLOTS];

static uint16_t *get_cached_psx_pal16(uint16_t clut, uint32_t clut_gen) {
    uint32_t idx = ((uint32_t)clut * 2654435761U) & (PAL16_CACHE_SLOTS - 1);
    pal16_slot_t *s = NULL;
    for (uint32_t way = 0; way < 8; way++) {
        pal16_slot_t *cand = &g_pal16_cache[(idx + way) & (PAL16_CACHE_SLOTS - 1)];
        if (!cand->valid) { s = cand; break; }
        if (cand->clut == clut) {
            if (cand->clut_gen == clut_gen) return cand->colors;
            s = cand;
            break;
        }
    }
    if (!s) s = &g_pal16_cache[idx];
    int cx = (int)(clut & 0x3FU) * 16;
    int cy = (int)((clut >> 6) & 0x1FFU);
    const uint16_t *clut_row = &psx_vram[cy * 1024];
    for (int i = 0; i < 16; i++) {
        s->colors[i] = psx_bgr555_to_rgba5551(clut_row[(cx + i) & 1023]);
    }
    data_cache_hit_writeback(s->colors, sizeof(s->colors));
    s->clut = clut;
    s->clut_gen = clut_gen;
    s->valid = 1;
    return s->colors;
}

static uint16_t *get_cached_psx_pal256(uint16_t clut, uint32_t clut_gen) {
    uint32_t idx = ((uint32_t)clut * 2654435761U) & (PAL256_CACHE_SLOTS - 1);
    pal256_slot_t *s = NULL;
    for (uint32_t way = 0; way < 4; way++) {
        pal256_slot_t *cand = &g_pal256_cache[(idx + way) & (PAL256_CACHE_SLOTS - 1)];
        if (!cand->valid) { s = cand; break; }
        if (cand->clut == clut) {
            if (cand->clut_gen == clut_gen) return cand->colors;
            s = cand;
            break;
        }
    }
    if (!s) s = &g_pal256_cache[idx];
    int cx = (int)(clut & 0x3FU) * 16;
    int cy = (int)((clut >> 6) & 0x1FFU);
    const uint16_t *clut_row = &psx_vram[cy * 1024];
    for (int i = 0; i < 256; i++) {
        s->colors[i] = psx_bgr555_to_rgba5551(clut_row[(cx + i) & 1023]);
    }
    data_cache_hit_writeback(s->colors, sizeof(s->colors));
    s->clut = clut;
    s->clut_gen = clut_gen;
    s->valid = 1;
    return s->colors;
}

static void decode_psx_sprite_ci(uint8_t *dst, int w, int h, uint32_t tpage, int u0, int v0, uint16_t *out_stride) {
    int tp = (tpage >> 7) & 3;
    int tx = (int)(tpage & 0xFU) * 64;
    int ty = (int)((tpage >> 4) & 1U) * 256;
    uint16_t stride = (tp == 0) ? (uint16_t)((w + 1) >> 1) : ((tp == 1) ? (uint16_t)w : (uint16_t)(w * 2));
    *out_stride = stride;
    for (int y = 0; y < h; y++) {
        int vy = (ty + ((v0 + y) & 0xFF)) & 511;
        const uint16_t *vram_row = &psx_vram[vy * 1024];
        if (tp == 0) {
            uint8_t *drow = dst + y * stride;
            for (int x = 0; x < w; x += 2) {
                int ux0 = (u0 + x) & 0xFF;
                uint16_t w0 = vram_row[(tx + (ux0 >> 2)) & 1023];
                uint8_t p0 = (uint8_t)((w0 >> ((ux0 & 3) * 4)) & 0xFU);
                uint8_t p1 = 0;
                if (x + 1 < w) {
                    int ux1 = (u0 + x + 1) & 0xFF;
                    uint16_t w1 = vram_row[(tx + (ux1 >> 2)) & 1023];
                    p1 = (uint8_t)((w1 >> ((ux1 & 3) * 4)) & 0xFU);
                }
                drow[x >> 1] = (uint8_t)((p0 << 4) | p1);
            }
        } else if (tp == 1) {
            uint8_t *drow = dst + y * stride;
            for (int x = 0; x < w; x++) {
                int ux = (u0 + x) & 0xFF;
                uint16_t word = vram_row[(tx + (ux >> 1)) & 1023];
                drow[x] = (uint8_t)((ux & 1) ? (word >> 8) : (word & 0xFFU));
            }
        } else {
            uint16_t *drow = (uint16_t *)(dst + y * stride);
            for (int x = 0; x < w; x++) {
                int ux = (u0 + x) & 0xFF;
                drow[x] = psx_bgr555_to_rgba5551(vram_row[(tx + ux) & 1023]);
            }
        }
    }
    data_cache_hit_writeback(dst, (unsigned long)(stride * h));
}

static uint8_t *get_cached_psx_sprite(int w, int h, uint32_t tpage, uint8_t u0, uint8_t v0,
                                      int *out_tp, uint16_t *out_stride, bool *out_decoded) {
    uint16_t tpage_base = (uint16_t)(tpage & 0x19FU);
    int tp = (tpage >> 7) & 3;
    int ty = (int)((tpage >> 4) & 1U) * 256;
    *out_tp = tp;
    uint32_t tex_gen = 0;
    for (int y = 0; y < h; y += 4) {
        int vy = (ty + ((v0 + y) & 0xFF)) & 511;
        tex_gen += g_vram_row_gen[vy] * (uint32_t)(y + 1);
    }

    uint32_t hval = ((uint32_t)tpage_base * 73856093U) ^
                    (((uint32_t)u0 << 8) | v0) ^ (((uint32_t)w << 16) | (uint32_t)h);
    uint32_t base_idx = hval & (TEX_CACHE_SLOTS - 1);

    for (uint32_t way = 0; way < 16; way++) {
        tex_cache_slot_t *s = &g_tex_cache[(base_idx + way) & (TEX_CACHE_SLOTS - 1)];
        if (!s->valid) break;
        if (s->tpage_base == tpage_base &&
            s->u0 == u0 && s->v0 == v0 && s->w == (uint16_t)w && s->h == (uint16_t)h) {
            if (s->tex_gen == tex_gen) {
                g_m24_prof.cache_hits++;
                *out_stride = s->stride;
                *out_decoded = false;
                return s->buf;
            }
            g_m24_prof.cache_invals++;
            g_m24_prof.cache_misses++;
            decode_psx_sprite_ci(s->buf, w, h, tpage, u0, v0, &s->stride);
            s->tex_gen = tex_gen;
            *out_stride = s->stride;
            *out_decoded = true;
            return s->buf;
        }
    }

    tex_cache_slot_t *s = &g_tex_cache[(base_idx + ((hval >> 10) & 15U)) & (TEX_CACHE_SLOTS - 1)];
    for (uint32_t way = 0; way < 16; way++) {
        tex_cache_slot_t *cand = &g_tex_cache[(base_idx + way) & (TEX_CACHE_SLOTS - 1)];
        if (!cand->valid) {
            s = cand;
            break;
        }
    }
    uint16_t stride = (tp == 0) ? (uint16_t)((w + 1) >> 1) : ((tp == 1) ? (uint16_t)w : (uint16_t)(w * 2));
    uint32_t need = ((uint32_t)(stride * h) + 15U) & ~15U;
    if (!s->buf || s->cap_bytes < need) {
        if (g_tex_arena && g_tex_cache_arena_off + need <= TEX_CACHE_ARENA_SIZE) {
            s->buf = (uint8_t *)(g_tex_arena + g_tex_cache_arena_off);
            s->cap_bytes = need;
            g_tex_cache_arena_off += need;
        } else {
            uint8_t *fb = (uint8_t *)alloc_tex_buf((stride * h + 1) / 2, 1);
            if (!fb) return NULL;
            g_m24_prof.cache_misses++;
            decode_psx_sprite_ci(fb, w, h, tpage, u0, v0, out_stride);
            *out_decoded = true;
            return fb;
        }
    }
    g_m24_prof.cache_misses++;
    decode_psx_sprite_ci(s->buf, w, h, tpage, u0, v0, &s->stride);
    s->tpage_base = tpage_base;
    s->u0 = u0;
    s->v0 = v0;
    s->w = (uint16_t)w;
    s->h = (uint16_t)h;
    s->tp = (uint8_t)tp;
    s->tex_gen = tex_gen;
    s->valid = 1;
    *out_stride = s->stride;
    *out_decoded = true;
    return s->buf;
}

static uint32_t fnv1a_32(const uint8_t *data, size_t len) {
    uint32_t h = 0x811C9DC5U;
    for (size_t i = 0; i < len; i++) {
        h ^= data[i];
        h *= 0x01000193U;
    }
    return h;
}

typedef struct {
    int16_t  dx0, dy0, dx1, dy1;
    int16_t  s0, t0;
    uint16_t w, h, stride;
    uint16_t clut;
    uint8_t  tp;
    uint8_t  want_mode;
    uint8_t  pal_slot;
    uint8_t  is_atlas;
    uint8_t *tb;
} ot_sprt_cmd_t;

#define MAX_OT_SPRTS 512
static ot_sprt_cmd_t g_ot_sprts[MAX_OT_SPRTS];
static uint8_t g_ot_sprt_drawn[MAX_OT_SPRTS];

static void flush_ot_sprites(int n, int *rdp_mode_id, int *rdp_tlut_mode,
                             const uint8_t **last_tb, int *last_pal_slot,
                             uint16_t tmem_tlut_clut[16], uint32_t tmem_tlut_gen[16],
                             uint16_t *tmem_ci8_clut) {
    if (n <= 0) return;
    memset(g_ot_sprt_drawn, 0, (size_t)n);
    for (int i = 0; i < n; i++) {
        if (g_ot_sprt_drawn[i]) continue;
        const uint8_t *batch_tb = g_ot_sprts[i].tb;
        uint8_t batch_pal = g_ot_sprts[i].pal_slot;
        uint8_t batch_mode = g_ot_sprts[i].want_mode;

        /* Draw i, then greedily draw any later j with same (tb, pal_slot, mode) that does
         * not overlap any undrawn sprite k in (i..j-1), preserving exact PSX OT order. */
        int cur = i;
        while (cur < n) {
            ot_sprt_cmd_t *cmd = &g_ot_sprts[cur];
            g_ot_sprt_drawn[cur] = 1;

            rdpq_tlut_t want_tlut = (cmd->tp < 2) ? TLUT_RGBA16 : TLUT_NONE;
            if (*rdp_mode_id != (int)cmd->want_mode || *rdp_tlut_mode != (int)want_tlut) {
                rdpq_set_mode_standard();
                rdpq_mode_alphacompare(1);
                rdpq_mode_tlut(want_tlut);
                if (cmd->want_mode != 1) {
                    rdpq_mode_combiner(RDPQ_COMBINER_TEX_FLAT);
                    rdpq_mode_blender(RDPQ_BLENDER_MULTIPLY);
                    uint8_t a = (cmd->want_mode == 3) ? 64 : 128;
                    rdpq_set_prim_color(RGBA32(255, 255, 255, a));
                }
                *rdp_mode_id = (int)cmd->want_mode;
                *rdp_tlut_mode = (int)want_tlut;
            }

            uint16_t surf_w = cmd->is_atlas ? 64 : cmd->w;
            uint16_t surf_h = cmd->is_atlas ? 64 : cmd->h;
            uint16_t surf_stride = cmd->is_atlas ? 32 : cmd->stride;
            tex_format_t fmt = (cmd->tp == 0) ? FMT_CI4 : ((cmd->tp == 1) ? FMT_CI8 : FMT_RGBA16);
            surface_t surf = surface_make(cmd->tb, fmt, surf_w, surf_h, surf_stride);
            rdpq_texparms_t parms = { .palette = cmd->pal_slot };
            uint32_t tmem_limit = (cmd->tp < 2) ? 2048U : 4096U;

            if (((uint32_t)surf_stride * (uint32_t)surf_h) <= tmem_limit) {
                if (cmd->tb != *last_tb || *last_pal_slot != (int)cmd->pal_slot) {
                    rdpq_tex_upload(TILE0, &surf, &parms);
                    *last_tb = cmd->tb;
                    *last_pal_slot = (int)cmd->pal_slot;
                    g_prof_cur_uploads++;
                }
                rdpq_texture_rectangle(TILE0, cmd->dx0, cmd->dy0, cmd->dx1, cmd->dy1, cmd->s0, cmd->t0);
            } else {
                if (cmd->tp == 0 && cmd->pal_slot != 0) {
                    int cy = (int)((cmd->clut >> 6) & 0x1FFU);
                    uint32_t cgen = g_vram_row_gen[cy];
                    uint16_t *pal16 = get_cached_psx_pal16(cmd->clut, cgen);
                    rdpq_tex_upload_tlut(pal16, 0, 16);
                    tmem_tlut_clut[0] = cmd->clut;
                    tmem_tlut_gen[0] = cgen;
                    *tmem_ci8_clut = 0xFFFFU;
                }
                rdpq_tex_blit(&surf, cmd->dx0 - cmd->s0, cmd->dy0 - cmd->t0, NULL);
                *last_tb = NULL;
                *last_pal_slot = -1;
                g_prof_cur_uploads++;
            }

            /* Find next j > cur matching (batch_tb, batch_pal, batch_mode) with no undrawn overlap */
            int next = n;
            for (int j = cur + 1; j < n; j++) {
                if (g_ot_sprt_drawn[j]) continue;
                ot_sprt_cmd_t *cj = &g_ot_sprts[j];
                if (cj->tb != batch_tb || cj->pal_slot != batch_pal || cj->want_mode != batch_mode) continue;
                bool blocked = false;
                for (int k = i + 1; k < j; k++) {
                    if (g_ot_sprt_drawn[k]) continue;
                    ot_sprt_cmd_t *ck = &g_ot_sprts[k];
                    if (cj->dx0 < ck->dx1 && cj->dx1 > ck->dx0 &&
                        cj->dy0 < ck->dy1 && cj->dy1 > ck->dy0) {
                        blocked = true;
                        break;
                    }
                }
                if (!blocked) { next = j; break; }
            }
            cur = next;
        }
    }
}

static bool render_otag_rdp(uint32_t ot_addr, psx_frame_census_t *c) {
    psx_frame_census_t local_census;
    if (!c) c = &local_census;
    memset(c, 0, sizeof(*c));
    c->otag_num = g_otag_draws;
    c->ot_addr = ot_addr;
    if (!psx_ram || !psx_vram || !ot_addr) {
        c->error_code = 6;
        snprintf(c->stage_name, sizeof(c->stage_name), "Redraw/Render RDP");
        snprintf(c->error_msg, sizeof(c->error_msg), "NULL ptr: ram=%p vram=%p ot=0x%lX",
                 (void *)psx_ram, (void *)psx_vram, (unsigned long)ot_addr);
        return false;
    }
    if (!g_tex_arena) g_tex_arena = (uint8_t *)memalign(16, TEX_ARENA_SIZE);
    g_tex_arena_off = TEX_CACHE_ARENA_SIZE;
    if (!g_tex_arena) {
        debugf("[M23 RDP] ERR: tex_arena alloc failed (%d B)\n", TEX_ARENA_SIZE);
        c->error_code = 6;
        snprintf(c->stage_name, sizeof(c->stage_name), "Redraw/Render RDP");
        snprintf(c->error_msg, sizeof(c->error_msg), "NULL g_tex_arena (%d B)", TEX_ARENA_SIZE);
        return false;
    }

    uint64_t t_render_start = timer_ticks();
    g_prof_cur_decode_ticks = 0;
    g_prof_cur_tmem_ticks = 0;
    g_prof_cur_vsync_ticks = 0;
    g_prof_cur_sprt_dec = 0;
    g_prof_cur_tex_bytes = 0;
    g_prof_cur_blits = 0;
    g_prof_cur_uploads = 0;
    int ot_sprt_cnt = 0;
    uint64_t t_disp0 = timer_ticks();
    display_context_t disp = display_get();
    g_prof_cur_vsync_ticks += timer_ticks() - t_disp0;
    if (!disp) {
        c->error_code = 6;
        snprintf(c->stage_name, sizeof(c->stage_name), "Redraw/Render RDP");
        snprintf(c->error_msg, sizeof(c->error_msg), "NULL display_get()");
        return false;
    }
    rdpq_attach(disp, NULL);
    rdpq_clear(RGBA32(0, 0, 0, 255));

    uint32_t cur_tpage = 0;
    uint32_t cur_abr = 0;
    int rdp_mode_id = 0;
    int rdp_tlut_mode = -1;
    const uint8_t *last_tb = NULL;
    int last_pal_slot = -1;
    uint16_t tmem_tlut_clut[16];
    uint32_t tmem_tlut_gen[16];
    for (int _ti = 0; _ti < 16; _ti++) { tmem_tlut_clut[_ti] = 0xFFFFU; tmem_tlut_gen[_ti] = 0; }
    int tmem_tlut_next = 0;
    uint16_t tmem_ci8_clut = 0xFFFFU;
    uint32_t tmem_ci8_gen = 0;
    int off_x = 0, off_y = 0;
    uint32_t p = ot_addr & 0x00FFFFFFU;
    int guard = 0;
    while (p != 0x00FFFFFFU && p != 0 && guard++ < 4096) {
        uint32_t addr = 0x80000000U | p;
        uint32_t tag = psx_rd32(addr);
        uint32_t len = tag >> 24;
        if (len > 0) {
            c->total_prims++;
            uint8_t code = psx_rd8(addr + 7);
            if ((code & 0xF0U) == 0xE0U) {
                c->mode_count++;
                uint32_t w = psx_rd32(addr + 4);
                uint8_t cmd = (uint8_t)(w >> 24);
                if (cmd == 0xE1U) { cur_tpage = w & 0x1FFU; cur_abr = (w >> 5) & 3U; }
                else if (cmd == 0xE5U) {
                    off_x = (int)(w & 0x7FFU); if (off_x & 0x400) off_x -= 0x800;
                    off_y = (int)((w >> 11) & 0x7FFU); if (off_y & 0x400) off_y -= 0x800;
                }
            } else if ((code & 0xFCU) == 0x64U || (code & 0xFCU) == 0x74U || (code & 0xFCU) == 0x7CU) {
                c->sprt_total++;
                int16_t x0 = (int16_t)psx_rd16(addr + 8) + off_x;
                int16_t y0 = (int16_t)psx_rd16(addr + 10) + off_y;
                uint8_t u0 = psx_rd8(addr + 12), v0 = psx_rd8(addr + 13);
                uint16_t clut = psx_rd16(addr + 14);
                int w = (code & 0xFCU) == 0x64U ? (int16_t)psx_rd16(addr + 16) : ((code & 0xFCU) == 0x7CU ? 16 : 8);
                int h = (code & 0xFCU) == 0x64U ? (int16_t)psx_rd16(addr + 18) : ((code & 0xFCU) == 0x7CU ? 16 : 8);
                if (w <= 0 || h <= 0) {
                    c->sprt_discarded++; c->discard_zero_size++;
                } else if (x0 + w <= 0 || y0 + h <= 0 || x0 >= 320 || y0 >= 240) {
                    c->sprt_discarded++; c->discard_offscreen++;
                } else if (w > 256 || h > 256) {
                    c->sprt_discarded++; c->discard_bad_tex++;
                } else {
                    bool did_dec = false;
                    int tp = (int)((cur_tpage >> 7) & 3U);
                    uint8_t is_atlas = (tp == 0 && (u0 & 63U) + (uint32_t)w <= 64U && (v0 & 63U) + (uint32_t)h <= 64U) ? 1 : 0;
                    uint16_t stride = 0;
                    uint64_t t_dec0 = timer_ticks();
                    uint8_t *tb = is_atlas
                        ? get_cached_psx_sprite(64, 64, cur_tpage, (uint8_t)(u0 & ~63U), (uint8_t)(v0 & ~63U), &tp, &stride, &did_dec)
                        : get_cached_psx_sprite(w, h, cur_tpage, u0, v0, &tp, &stride, &did_dec);
                    uint64_t t_dec1 = timer_ticks();
                    if (did_dec) {
                        g_prof_cur_decode_ticks += t_dec1 - t_dec0;
                        g_prof_cur_sprt_dec++;
                        g_prof_cur_tex_bytes += (uint32_t)(stride * (is_atlas ? 64 : h));
                    }
                    if (!tb) {
                        c->sprt_discarded++; c->discard_bad_tex++;
                    } else {
                        uint64_t t_tb0 = timer_ticks();
                        if (ot_sprt_cnt >= MAX_OT_SPRTS) {
                            flush_ot_sprites(ot_sprt_cnt, &rdp_mode_id, &rdp_tlut_mode,
                                             &last_tb, &last_pal_slot,
                                             tmem_tlut_clut, tmem_tlut_gen, &tmem_ci8_clut);
                            ot_sprt_cnt = 0;
                        }
                        int want_mode = (code & 0x02U) ? ((cur_abr == 3U) ? 3 : 2) : 1;
                        int pal_slot = 0;
                        if (tp == 0) {
                            int cy = (int)((clut >> 6) & 0x1FFU);
                            uint32_t cgen = g_vram_row_gen[cy];
                            int hit_slot = -1;
                            for (int _si = 0; _si < 16; _si++) {
                                if (tmem_tlut_clut[_si] == clut && tmem_tlut_gen[_si] == cgen) {
                                    hit_slot = _si;
                                    break;
                                }
                            }
                            if (hit_slot >= 0) {
                                pal_slot = hit_slot;
                            } else {
                                pal_slot = tmem_tlut_next;
                                if (tmem_tlut_clut[pal_slot] != 0xFFFFU && ot_sprt_cnt > 0) {
                                    flush_ot_sprites(ot_sprt_cnt, &rdp_mode_id, &rdp_tlut_mode,
                                                     &last_tb, &last_pal_slot,
                                                     tmem_tlut_clut, tmem_tlut_gen, &tmem_ci8_clut);
                                    ot_sprt_cnt = 0;
                                }
                                tmem_tlut_next = (tmem_tlut_next + 1) & 15;
                                uint16_t *pal16 = get_cached_psx_pal16(clut, cgen);
                                rdpq_tex_upload_tlut(pal16, pal_slot * 16, 16);
                                tmem_tlut_clut[pal_slot] = clut;
                                tmem_tlut_gen[pal_slot] = cgen;
                                tmem_ci8_clut = 0xFFFFU;
                            }
                        } else if (tp == 1) {
                            int cy = (int)((clut >> 6) & 0x1FFU);
                            uint32_t cgen = g_vram_row_gen[cy];
                            if (tmem_ci8_clut != clut || tmem_ci8_gen != cgen) {
                                if (ot_sprt_cnt > 0) {
                                    flush_ot_sprites(ot_sprt_cnt, &rdp_mode_id, &rdp_tlut_mode,
                                                     &last_tb, &last_pal_slot,
                                                     tmem_tlut_clut, tmem_tlut_gen, &tmem_ci8_clut);
                                    ot_sprt_cnt = 0;
                                }
                                uint16_t *pal256 = get_cached_psx_pal256(clut, cgen);
                                rdpq_tex_upload_tlut(pal256, 0, 256);
                                tmem_ci8_clut = clut;
                                tmem_ci8_gen = cgen;
                                for (int _si = 0; _si < 16; _si++) tmem_tlut_clut[_si] = 0xFFFFU;
                            }
                            pal_slot = 0;
                        }
                        int dx0 = x0 < 0 ? 0 : x0;
                        int dy0 = y0 < 0 ? 0 : y0;
                        int dx1 = (x0 + w) > 320 ? 320 : (x0 + w);
                        int dy1 = (y0 + h) > 240 ? 240 : (y0 + h);
                        ot_sprt_cmd_t *sc = &g_ot_sprts[ot_sprt_cnt++];
                        sc->dx0 = (int16_t)dx0;
                        sc->dy0 = (int16_t)dy0;
                        sc->dx1 = (int16_t)dx1;
                        sc->dy1 = (int16_t)dy1;
                        sc->s0 = (int16_t)((is_atlas ? (int)(u0 & 63U) : 0) + (dx0 - x0));
                        sc->t0 = (int16_t)((is_atlas ? (int)(v0 & 63U) : 0) + (dy0 - y0));
                        sc->w = (uint16_t)w;
                        sc->h = (uint16_t)h;
                        sc->stride = stride;
                        sc->clut = clut;
                        sc->tp = (uint8_t)tp;
                        sc->want_mode = (uint8_t)want_mode;
                        sc->pal_slot = (uint8_t)pal_slot;
                        sc->is_atlas = is_atlas;
                        sc->tb = tb;
                        g_prof_cur_tmem_ticks += timer_ticks() - t_tb0;
                        g_prof_cur_blits++;
                        c->sprt_drawn++;
                    }
                }
            } else if ((code & 0xFCU) == 0x60U || (code & 0xFCU) == 0x68U ||
                       (code & 0xFCU) == 0x70U || (code & 0xFCU) == 0x78U) {
                c->tile_total++;
                uint8_t cr = psx_rd8(addr + 4), cg = psx_rd8(addr + 5), cb = psx_rd8(addr + 6);
                int16_t x0 = (int16_t)psx_rd16(addr + 8) + off_x;
                int16_t y0 = (int16_t)psx_rd16(addr + 10) + off_y;
                int w = (code & 0xFCU) == 0x60U ? (int16_t)psx_rd16(addr + 12) :
                        ((code & 0xFCU) == 0x78U ? 16 : ((code & 0xFCU) == 0x70U ? 8 : 1));
                int h = (code & 0xFCU) == 0x60U ? (int16_t)psx_rd16(addr + 14) :
                        ((code & 0xFCU) == 0x78U ? 16 : ((code & 0xFCU) == 0x70U ? 8 : 1));
                if (w <= 0 || h <= 0) {
                    c->tile_discarded++; c->discard_zero_size++;
                } else if (x0 + w <= 0 || y0 + h <= 0 || x0 >= 320 || y0 >= 240) {
                    c->tile_discarded++; c->discard_offscreen++;
                } else {
                    if (ot_sprt_cnt > 0) {
                        uint64_t t_tb0 = timer_ticks();
                        flush_ot_sprites(ot_sprt_cnt, &rdp_mode_id, &rdp_tlut_mode,
                                         &last_tb, &last_pal_slot,
                                         tmem_tlut_clut, tmem_tlut_gen, &tmem_ci8_clut);
                        g_prof_cur_tmem_ticks += timer_ticks() - t_tb0;
                        ot_sprt_cnt = 0;
                    }
                    int cx0 = x0 < 0 ? 0 : x0, cy0 = y0 < 0 ? 0 : y0;
                    int cx1 = (x0 + w) > 320 ? 320 : (x0 + w), cy1 = (y0 + h) > 240 ? 240 : (y0 + h);
                    rdp_mode_id = 0;
                    rdp_tlut_mode = -1;
                    last_tb = NULL;
                    last_pal_slot = -1;
                    if (code & 0x02U) {
                        rdpq_set_mode_standard();
                        rdpq_mode_combiner(RDPQ_COMBINER_FLAT);
                        rdpq_mode_blender(RDPQ_BLENDER_MULTIPLY);
                        if (cur_abr == 2U) {
                            /* PSX subtractive fade (B - F): blend black with alpha = F */
                            uint8_t a = (uint8_t)((cr + cg + cb) / 3U);
                            rdpq_set_prim_color(RGBA32(0, 0, 0, a));
                        } else {
                            uint8_t a = (cur_abr == 3U) ? 64 : 128;
                            rdpq_set_prim_color(RGBA32(cr, cg, cb, a));
                        }
                        rdpq_fill_rectangle(cx0, cy0, cx1, cy1);
                    } else {
                        rdpq_set_mode_fill(RGBA32(cr, cg, cb, 255));
                        rdpq_fill_rectangle(cx0, cy0, cx1, cy1);
                    }
                    c->tile_drawn++;
                }
            } else if ((code & 0xE0U) == 0x20U) {
                if (ot_sprt_cnt > 0) {
                    uint64_t t_tb0 = timer_ticks();
                    flush_ot_sprites(ot_sprt_cnt, &rdp_mode_id, &rdp_tlut_mode,
                                     &last_tb, &last_pal_slot,
                                     tmem_tlut_clut, tmem_tlut_gen, &tmem_ci8_clut);
                    g_prof_cur_tmem_ticks += timer_ticks() - t_tb0;
                    ot_sprt_cnt = 0;
                }
                c->poly_total++;
                int is_quad = (code & 0x08U) != 0;
                int is_gouraud = (code & 0x10U) != 0;
                int is_tex = (code & 0x04U) != 0;
                int stride = is_tex ? (is_gouraud ? 12 : 8) : (is_gouraud ? 8 : 4);
                int xy_off = 8;
                int16_t x0 = (int16_t)psx_rd16(addr + xy_off) + off_x;
                int16_t y0 = (int16_t)psx_rd16(addr + xy_off + 2) + off_y;
                int16_t x1 = (int16_t)psx_rd16(addr + xy_off + stride) + off_x;
                int16_t y1 = (int16_t)psx_rd16(addr + xy_off + stride + 2) + off_y;
                int16_t x2 = (int16_t)psx_rd16(addr + xy_off + stride * 2) + off_x;
                int16_t y2 = (int16_t)psx_rd16(addr + xy_off + stride * 2 + 2) + off_y;
                uint8_t cr = psx_rd8(addr + 4), cg = psx_rd8(addr + 5), cb = psx_rd8(addr + 6);
                float alpha = (code & 0x02U) ? ((cur_abr == 3U) ? 0.25f : 0.5f) : 1.0f;
                float v0[] = { (float)x0, (float)y0, cr / 255.0f, cg / 255.0f, cb / 255.0f, alpha };
                float v1[] = { (float)x1, (float)y1, cr / 255.0f, cg / 255.0f, cb / 255.0f, alpha };
                float v2[] = { (float)x2, (float)y2, cr / 255.0f, cg / 255.0f, cb / 255.0f, alpha };
                rdp_mode_id = 0;
                rdp_tlut_mode = -1;
                last_tb = NULL;
                last_pal_slot = -1;
                rdpq_set_mode_standard();
                rdpq_mode_combiner(RDPQ_COMBINER_SHADE);
                if (code & 0x02U) rdpq_mode_blender(RDPQ_BLENDER_MULTIPLY);
                rdpq_triangle(&TRIFMT_SHADE, v0, v1, v2);
                if (is_quad) {
                    int16_t x3 = (int16_t)psx_rd16(addr + xy_off + stride * 3) + off_x;
                    int16_t y3 = (int16_t)psx_rd16(addr + xy_off + stride * 3 + 2) + off_y;
                    float v3[] = { (float)x3, (float)y3, cr / 255.0f, cg / 255.0f, cb / 255.0f, alpha };
                    rdpq_triangle(&TRIFMT_SHADE, v1, v2, v3);
                }
                c->poly_drawn++;
            } else if ((code & 0xE0U) == 0x40U) {
                c->line_total++;
                c->line_discarded++;
                c->discard_unsupported++;
            } else {
                c->other_count++;
            }
        }
        p = tag & 0x00FFFFFFU;
    }
    if (ot_sprt_cnt > 0) {
        uint64_t t_tb0 = timer_ticks();
        flush_ot_sprites(ot_sprt_cnt, &rdp_mode_id, &rdp_tlut_mode,
                         &last_tb, &last_pal_slot,
                         tmem_tlut_clut, tmem_tlut_gen, &tmem_ci8_clut);
        g_prof_cur_tmem_ticks += timer_ticks() - t_tb0;
        ot_sprt_cnt = 0;
    }
    uint64_t t_wait0 = timer_ticks();
    rdpq_sync_pipe();
    rdpq_detach_show();
    if (g_marco23_active) rspq_wait();
    g_prof_cur_vsync_ticks += timer_ticks() - t_wait0;
    (void)t_render_start;
    g_m23_fb_addr = (uint32_t)(uintptr_t)disp->buffer;
    data_cache_hit_writeback((void *)&g_m23_fb_addr, 4);
    return true;
}

static void stub_draw_otag(psx_cpu_t *cpu) {
    g_otag_draws++;
    g_joypad_polled_this_frame = 0;
    uint32_t p = cpu->r[4] & 0x00FFFFFFU;
    int prims = 0, guard = 0;
    uint32_t scan = p;
    while (scan != 0x00FFFFFFU && scan != 0 && guard++ < 4096 && prims <= 10) {
        uint32_t tag = psx_rd32(0x80000000U | scan);
        if ((tag >> 24) > 0) prims++;
        scan = tag & 0x00FFFFFFU;
    }
    if (g_marco24_active && g_kok_bypass_done && prims > 10) {
        uint64_t t_stub_entry = timer_ticks();
        uint64_t now = t_stub_entry;
        if (g_m24_last_frame_t != 0 && g_marco24_stats) {
            double fms = (double)(now - g_m24_last_frame_t) * 1000.0 / (double)TICKS_PER_SECOND;
            g_m24_total_ms += fms;
            if (fms > g_marco24_stats->worst_frame_ms) g_marco24_stats->worst_frame_ms = fms;
            g_marco24_stats->frames++;
            g_marco24_stats->avg_frame_ms = g_m24_total_ms / (double)g_marco24_stats->frames;
            if (g_marco24_stats->avg_frame_ms > 0.01) {
                g_marco24_stats->fps = 1000.0 / g_marco24_stats->avg_frame_ms;
            }
        }
        g_m24_last_frame_t = now;
        /* Reset per-frame watchdog */
        g_stage_t0 = now;
        g_stage_dispatches = 0;
        g_stage_tick_base = g_psx_tick_fast;
        snprintf(g_stage_name, sizeof(g_stage_name), "Marco 2.4: Field Loop");

        uint32_t aot_us = g_prof_render_end_t ? (uint32_t)((t_stub_entry - g_prof_render_end_t) * 1000000ULL / (uint64_t)TICKS_PER_SECOND) : 0;
        uint32_t d_disp = g_total_dispatches - g_prof_frame_disp_base;
        uint32_t d_rd   = g_prof_rd_cnt - g_prof_frame_rd_base;
        uint32_t d_wr   = g_prof_wr_cnt - g_prof_frame_wr_base;

        bool do_skip = (g_frameskip_enabled && g_m24_skip_next_draw && !g_m24_prev_skipped);
        psx_frame_census_t c;
        memset(&c, 0, sizeof(c));
        uint64_t t_rnd0 = timer_ticks();
        if (!do_skip) {
            if (!render_otag_rdp(cpu->r[4], &c)) {
                m23_abort(c.error_code ? c.error_code : 6, c.error_msg);
            }
        }
        uint64_t t_rnd1 = timer_ticks();
        uint32_t rnd_us  = do_skip ? 0U : (uint32_t)((t_rnd1 - t_rnd0) * 1000000ULL / (uint64_t)TICKS_PER_SECOND);
        uint32_t rest_us = (uint32_t)((t_rnd0 - t_stub_entry) * 1000000ULL / (uint64_t)TICKS_PER_SECOND);
        uint32_t tot_us  = aot_us + rnd_us + rest_us;

        if (do_skip) {
            g_m24_prev_skipped = 1;
            g_m24_skip_next_draw = 0;
        } else {
            g_m24_prev_skipped = 0;
            g_m24_skip_next_draw = (g_frameskip_enabled && tot_us > 16667U) ? 1 : 0;
        }

        if (g_marco24_stats) {
            double f_cost_ms = (double)tot_us / 1000.0;
            g_marco24_stats->frameskip_enabled = (g_frameskip_enabled != 0);
            if (do_skip) {
                g_marco24_stats->skip_frames++;
                g_m24_sum_skip_ms += f_cost_ms;
                g_marco24_stats->avg_skip_ms = g_m24_sum_skip_ms / (double)g_marco24_stats->skip_frames;
                if (f_cost_ms > g_marco24_stats->worst_skip_ms) g_marco24_stats->worst_skip_ms = f_cost_ms;
            } else {
                g_marco24_stats->draw_frames++;
                g_m24_sum_draw_ms += f_cost_ms;
                g_marco24_stats->avg_draw_ms = g_m24_sum_draw_ms / (double)g_marco24_stats->draw_frames;
                if (f_cost_ms > g_marco24_stats->worst_draw_ms) g_marco24_stats->worst_draw_ms = f_cost_ms;
            }
            if (g_m24_total_ms > 0.01 && g_marco24_stats->frames > 0) {
                g_marco24_stats->logic_fps = (double)g_marco24_stats->frames * 1000.0 / g_m24_total_ms;
                g_marco24_stats->draw_fps  = (double)g_marco24_stats->draw_frames * 1000.0 / g_m24_total_ms;
            }
        }

        if (g_marco24_stats && g_marco24_stats->frames >= 60 && g_m24_prof.frames < 300) {
            uint32_t dec_us   = do_skip ? 0U : (uint32_t)(g_prof_cur_decode_ticks * 1000000ULL / (uint64_t)TICKS_PER_SECOND);
            uint32_t tmem_us  = do_skip ? 0U : (uint32_t)(g_prof_cur_tmem_ticks * 1000000ULL / (uint64_t)TICKS_PER_SECOND);
            uint32_t vs_us    = do_skip ? 0U : (uint32_t)(g_prof_cur_vsync_ticks * 1000000ULL / (uint64_t)TICKS_PER_SECOND);
            uint32_t ot_us    = (rnd_us > dec_us + tmem_us + vs_us) ? (rnd_us - dec_us - tmem_us - vs_us) : 0;
            g_m24_prof.frames++;
            g_m24_prof.sum_total_us += tot_us;
            if (do_skip) {
                g_m24_prof.skip_frames++;
                g_m24_prof.sum_skip_us += tot_us;
                if (tot_us > g_m24_prof.worst_skip_us) g_m24_prof.worst_skip_us = tot_us;
            } else {
                g_m24_prof.draw_frames++;
                g_m24_prof.sum_draw_us += tot_us;
                if (tot_us > g_m24_prof.worst_draw_us) g_m24_prof.worst_draw_us = tot_us;
                if (tot_us > g_m24_prof.worst_total_us) g_m24_prof.worst_total_us = tot_us;
                if (tot_us > 16667U) g_m24_prof.over_33ms_frames++;
            }
            g_m24_prof.sum_aot_us += aot_us;
            if (aot_us > g_m24_prof.worst_aot_us) g_m24_prof.worst_aot_us = aot_us;
            g_m24_prof.sum_render_ot_us += ot_us;
            g_m24_prof.sum_decode_us += dec_us;
            if (dec_us > g_m24_prof.worst_decode_us) g_m24_prof.worst_decode_us = dec_us;
            g_m24_prof.sum_tmem_blit_us += tmem_us;
            if (tmem_us > g_m24_prof.worst_tmem_blit_us) g_m24_prof.worst_tmem_blit_us = tmem_us;
            g_m24_prof.sum_vsync_wait_us += vs_us;
            if (vs_us > g_m24_prof.worst_vsync_wait_us) g_m24_prof.worst_vsync_wait_us = vs_us;
            g_m24_prof.sum_rest_us += rest_us;
            g_m24_prof.sum_sprt_total += c.sprt_total;
            g_m24_prof.sum_sprt_drawn += c.sprt_drawn;
            g_m24_prof.sum_tile_total += c.tile_total;
            g_m24_prof.sum_tile_drawn += c.tile_drawn;
            g_m24_prof.sum_poly_total += c.poly_total;
            g_m24_prof.sum_poly_drawn += c.poly_drawn;
            g_m24_prof.sum_line_total += c.line_total;
            g_m24_prof.sum_mode_count += c.mode_count;
            if (!do_skip) {
                g_m24_prof.sum_sprt_decoded += g_prof_cur_sprt_dec;
                g_m24_prof.sum_tex_bytes += g_prof_cur_tex_bytes;
                g_m24_prof.sum_blits += g_prof_cur_blits;
                g_prof_sum_uploads += g_prof_cur_uploads;
            }
            g_m24_prof.sum_dispatches += d_disp;
            g_m24_prof.sum_rd_calls += d_rd;
            g_m24_prof.sum_wr_calls += d_wr;
#ifdef M24_DEEP_PROF
            g_deep_sum.mem_ticks       += g_deep_cur.mem_ticks;
            g_deep_sum.disp_ticks      += g_deep_cur.disp_ticks;
            g_deep_sum.tick_ticks      += g_deep_cur.tick_ticks;
            g_deep_sum.stub_ticks      += g_deep_cur.stub_ticks;
            g_deep_sum.rd8_slow        += g_deep_cur.rd8_slow;
            g_deep_sum.rd16            += g_deep_cur.rd16;
            g_deep_sum.rd32            += g_deep_cur.rd32;
            g_deep_sum.wr8             += g_deep_cur.wr8;
            g_deep_sum.wr16            += g_deep_cur.wr16;
            g_deep_sum.wr32            += g_deep_cur.wr32;
            g_deep_sum.unaligned       += g_deep_cur.unaligned;
            g_deep_sum.disp_hits       += g_deep_cur.disp_hits;
            g_deep_sum.disp_misses     += g_deep_cur.disp_misses;
            g_deep_sum.tick_slow_calls += g_deep_cur.tick_slow_calls;
            g_deep_sum.stub_calls      += g_deep_cur.stub_calls;
            g_deep_sum.unimpl_calls    += g_deep_cur.unimpl_calls;
            g_deep_sum.mem_timed_calls += g_deep_cur.mem_timed_calls;
            g_deep_sum.disp_timed_calls+= g_deep_cur.disp_timed_calls;
            g_deep_sum.tick_timed_calls+= g_deep_cur.tick_timed_calls;
            g_deep_sum.stub_timed_calls+= g_deep_cur.stub_timed_calls;
            g_deep_rd8_fast_sum        += (g_deep_rd8_fast - g_deep_rd8_fast_base);
            g_deep_tick_blocks_sum     += (g_psx_tick_fast - g_deep_tick_blocks_base);
#endif
            data_cache_hit_writeback((void *)&g_m24_prof, sizeof(g_m24_prof));
#ifdef M24_AUTO_WALK
            if (g_m24_prof.frames == 300) {
                rspq_wait();
                if (g_m23_fb_addr) {
                    data_cache_hit_invalidate((void *)(uintptr_t)g_m23_fb_addr, 320U * 240U * 2U);
                }
                uint32_t fb_hash = g_m23_fb_addr ? fnv1a_32((const uint8_t *)(uintptr_t)g_m23_fb_addr, 320U * 240U * 2U) : 0;
                uint32_t h128 = 2166136261U, h8 = 2166136261U;
                for (uint32_t _i = 0; _i < 128U * 1024U; _i++) {
                    h128 = (h128 ^ psx_ram[0x20000U + _i]) * 16777619U;
                }
                for (uint32_t _i = 0; _i < 8U * 1024U; _i++) {
                    h8 = (h8 ^ psx_ram[0x10000U + _i]) * 16777619U;
                }
                double nf = 300.0;
                double nd = g_m24_prof.draw_frames ? (double)g_m24_prof.draw_frames : 1.0;
                double tot_ms = (double)g_m24_prof.sum_total_us / (1000.0 * nf);
                double logic_fps = 1000.0 / tot_ms;
                double draw_fps = (double)g_m24_prof.draw_frames * logic_fps / nf;
                double draw_avg_ms = (double)g_m24_prof.sum_draw_us / (1000.0 * nd);
                double skip_avg_ms = g_m24_prof.skip_frames ? (double)g_m24_prof.sum_skip_us / (1000.0 * (double)g_m24_prof.skip_frames) : 0.0;
                double aot_ms = (double)g_m24_prof.sum_aot_us / (1000.0 * nf);
                double ot_ms  = (double)g_m24_prof.sum_render_ot_us / (1000.0 * nd);
                double dec_ms = (double)g_m24_prof.sum_decode_us / (1000.0 * nd);
                double tmem_ms= (double)g_m24_prof.sum_tmem_blit_us / (1000.0 * nd);
                double vs_ms  = (double)g_m24_prof.sum_vsync_wait_us / (1000.0 * nd);
                debugf("\n=== M24 300-FRAME WALK PROFILE ===\n");
                debugf("[M24] frames=300 fskip=%d logic=%.2f fps draw=%.2f fps skipped=%lu/300 | draw_avg=%.2f ms worst=%.2f ms over16=%lu/%lu | skip_avg=%.2f ms worst=%.2f ms\n",
                       g_frameskip_enabled, logic_fps, draw_fps, (unsigned long)g_m24_prof.skip_frames,
                       draw_avg_ms, (double)g_m24_prof.worst_draw_us / 1000.0,
                       (unsigned long)g_m24_prof.over_33ms_frames, (unsigned long)g_m24_prof.draw_frames,
                       skip_avg_ms, (double)g_m24_prof.worst_skip_us / 1000.0);
                debugf("[M24] breakdown: avg_tot=%.2f ms | logic=%.2f ms (worst=%.2f ms) | draw_only=%.2f ms (ot=%.2f dec=%.2f tmem=%.2f vs=%.2f)\n",
                       tot_ms, aot_ms, (double)g_m24_prof.worst_aot_us / 1000.0,
                       ot_ms + dec_ms + tmem_ms + vs_ms, ot_ms, dec_ms, tmem_ms, vs_ms);
                debugf("[M24] prims: sprt=%.1f/%.1f tile=%.1f/%.1f poly=%.1f/%.1f mode=%.1f | uploads=%.1f/df | disp=%.1f/f | wram128=0x%08lX wram8=0x%08lX fb=0x%08lX xy=(%u,%u)\n",
                       (double)g_m24_prof.sum_sprt_drawn / nd, (double)g_m24_prof.sum_sprt_total / nd,
                       (double)g_m24_prof.sum_tile_drawn / nd, (double)g_m24_prof.sum_tile_total / nd,
                       (double)g_m24_prof.sum_poly_drawn / nd, (double)g_m24_prof.sum_poly_total / nd,
                       (double)g_m24_prof.sum_mode_count / nd,
                       (double)g_prof_sum_uploads / nd,
                       (double)g_m24_prof.sum_dispatches / nf,
                       (unsigned long)h128, (unsigned long)h8, (unsigned long)fb_hash,
                       (unsigned)psx_rd16(0x8002F800U + 0x02U), (unsigned)psx_rd16(0x8002F880U + 0x02U));
#ifdef M24_DEEP_PROF
                double tps = (double)TICKS_PER_SECOND;
                double pair = (double)g_deep_timer_pair_ticks_x1000 / 1000.0;
                double mem_t  = (double)g_deep_sum.mem_ticks  - pair * (double)g_deep_sum.mem_timed_calls;
                double disp_t = (double)g_deep_sum.disp_ticks - pair * (double)g_deep_sum.disp_timed_calls;
                double tick_t = (double)g_deep_sum.tick_ticks - pair * (double)g_deep_sum.tick_timed_calls;
                double stub_t = (double)g_deep_sum.stub_ticks - pair * (double)g_deep_sum.stub_timed_calls;
                if (mem_t < 0) mem_t = 0;
                if (disp_t < 0) disp_t = 0;
                if (tick_t < 0) tick_t = 0;
                if (stub_t < 0) stub_t = 0;
                double mem_ms  = (mem_t  * 1000.0) / (tps * nf);
                double disp_ms = (disp_t * 1000.0) / (tps * nf);
                double tick_ms = (tick_t * 1000.0) / (tps * nf);
                double stub_ms = (stub_t * 1000.0) / (tps * nf);
                double code_ms = aot_ms - (mem_ms + disp_ms + tick_ms + stub_ms);
                debugf("[DEEP] timer_pair=%.2f ticks | mem=%.2f ms | disp=%.2f ms | tick=%.2f ms | stubs=%.2f ms | code=%.2f ms\n",
                       pair, mem_ms, disp_ms, tick_ms, stub_ms, code_ms);
                debugf("[DEEP CNT/f] rd8_fast=%.1f rd8_slow=%.1f rd16=%.1f rd32=%.1f wr8=%.1f wr16=%.1f wr32=%.1f unal=%.1f\n",
                       (double)g_deep_rd8_fast_sum / nf, (double)g_deep_sum.rd8_slow / nf,
                       (double)g_deep_sum.rd16 / nf, (double)g_deep_sum.rd32 / nf,
                       (double)g_deep_sum.wr8 / nf, (double)g_deep_sum.wr16 / nf,
                       (double)g_deep_sum.wr32 / nf, (double)g_deep_sum.unaligned / nf);
                debugf("[DEEP CNT/f] disp_hits=%.1f disp_miss=%.1f tick_blocks=%.1f tick_slow=%.1f stub_calls=%.1f unimpl=%.1f\n",
                       (double)g_deep_sum.disp_hits / nf, (double)g_deep_sum.disp_misses / nf,
                       (double)g_deep_tick_blocks_sum / nf, (double)g_deep_sum.tick_slow_calls / nf,
                       (double)g_deep_sum.stub_calls / nf, (double)g_deep_sum.unimpl_calls / nf);
                for (int _si = 0; _si < g_num_stub_prof; _si++) {
                    for (int _sj = _si + 1; _sj < g_num_stub_prof; _sj++) {
                        if (g_stub_prof[_sj].ticks > g_stub_prof[_si].ticks) {
                            stub_prof_t _tmp = g_stub_prof[_si];
                            g_stub_prof[_si] = g_stub_prof[_sj];
                            g_stub_prof[_sj] = _tmp;
                        }
                    }
                }
                int _top = g_num_stub_prof < 5 ? g_num_stub_prof : 5;
                for (int _si = 0; _si < _top; _si++) {
                    uint32_t _us = (uint32_t)((g_stub_prof[_si].ticks * 1000000ULL) / (uint64_t)TICKS_PER_SECOND);
                    debugf("[DEEP STUB #%d] 0x%08lX: %lu calls/300f, %lu us/300f\n",
                           _si + 1, (unsigned long)g_stub_prof[_si].addr,
                           (unsigned long)g_stub_prof[_si].calls,
                           (unsigned long)_us);
                }
#endif
#ifdef M24_FN_PROF
                {
                    double tps_fn = (double)TICKS_PER_SECOND;
                    double pair_fn = (double)g_fn_prof_pair_ticks_x1000 / 1000.0;
                    double sum_self_ms = 0.0;
                    for (int _fi = 0; _fi < g_num_fn_prof; _fi++) {
                        double st = (double)g_fn_prof[_fi].self_ticks - pair_fn * (double)g_fn_prof[_fi].calls;
                        if (st < 0) st = 0;
                        sum_self_ms += (st * 1000.0) / (tps_fn * nf);
                    }
                    for (int _fi = 0; _fi < g_num_fn_prof; _fi++) {
                        for (int _fj = _fi + 1; _fj < g_num_fn_prof; _fj++) {
                            if (g_fn_prof[_fj].self_ticks > g_fn_prof[_fi].self_ticks) {
                                fn_prof_t _tmp = g_fn_prof[_fi];
                                g_fn_prof[_fi] = g_fn_prof[_fj];
                                g_fn_prof[_fj] = _tmp;
                            }
                        }
                    }
                    int _ntop = g_num_fn_prof < 20 ? g_num_fn_prof : 20;
                    debugf("\n=== M24 FN PROFILE (TOP 20 BY SELF TIME, unique=%d, total_self=%.2f ms/f) ===\n",
                           g_num_fn_prof, sum_self_ms);
                    debugf("[VSYNC MODES/300f] mode0=%lu mode1=%lu mode<0=%lu other=%lu\n",
                           (unsigned long)g_vsync_mode0, (unsigned long)g_vsync_mode1,
                           (unsigned long)g_vsync_modeneg, (unsigned long)g_vsync_other);
                    for (int _fi = 0; _fi < _ntop; _fi++) {
                        double st = (double)g_fn_prof[_fi].self_ticks - pair_fn * (double)g_fn_prof[_fi].calls;
                        if (st < 0) st = 0;
                        double it = (double)g_fn_prof[_fi].inc_ticks - pair_fn * (double)g_fn_prof[_fi].calls;
                        if (it < 0) it = 0;
                        double sm = (st * 1000.0) / (tps_fn * nf);
                        double im = (it * 1000.0) / (tps_fn * nf);
                        double pct = sum_self_ms > 0.01 ? (sm * 100.0 / sum_self_ms) : 0.0;
                        debugf("[FN #%02d] 0x%08lX (%-4s) calls=%.1f/f self=%.3f ms/f (%.1f%%) inc=%.3f ms/f\n",
                               _fi + 1, (unsigned long)g_fn_prof[_fi].addr,
                               psx_mod_name((psx_mod_id_t)g_fn_prof[_fi].mod_id),
                               (double)g_fn_prof[_fi].calls / nf, sm, pct, im);
                    }
                    for (int _fi = 0; _fi < g_num_fn_prof; _fi++) {
                        for (int _fj = _fi + 1; _fj < g_num_fn_prof; _fj++) {
                            if (g_fn_prof[_fj].calls > g_fn_prof[_fi].calls) {
                                fn_prof_t _tmp = g_fn_prof[_fi];
                                g_fn_prof[_fi] = g_fn_prof[_fj];
                                g_fn_prof[_fj] = _tmp;
                            }
                        }
                    }
                    int _ctop = g_num_fn_prof < 10 ? g_num_fn_prof : 10;
                    debugf("\n=== M24 FN PROFILE (TOP 10 BY CALL COUNT) ===\n");
                    for (int _fi = 0; _fi < _ctop; _fi++) {
                        double st = (double)g_fn_prof[_fi].self_ticks - pair_fn * (double)g_fn_prof[_fi].calls;
                        if (st < 0) st = 0;
                        double sm = (st * 1000.0) / (tps_fn * nf);
                        debugf("[CALL #%02d] 0x%08lX (%-4s) calls=%.1f/f self=%.3f ms/f\n",
                               _fi + 1, (unsigned long)g_fn_prof[_fi].addr,
                               psx_mod_name((psx_mod_id_t)g_fn_prof[_fi].mod_id),
                               (double)g_fn_prof[_fi].calls / nf, sm);
                    }
                }
#endif
                for (int _fi = 0; _fi < 70; _fi++) {
                    debugf("[FLUSH %02d] ------------------------------------------------------------\n", _fi);
                }
                g_marco24_active = 0;
                longjmp(g_marco23_exit_jb, 1);
            }
#endif
        }
#ifdef M24_DEEP_PROF
        memset(&g_deep_cur, 0, sizeof(g_deep_cur));
        g_deep_rd8_fast_base = g_deep_rd8_fast;
        g_deep_tick_blocks_base = g_psx_tick_fast;
#endif
        if (do_skip && g_frameskip_enabled && tot_us < 16667U && g_prof_render_end_t) {
            uint64_t target_t = g_prof_render_end_t + (uint64_t)TICKS_PER_SECOND / 60ULL;
            while ((uint64_t)timer_ticks() < target_t) { }
        }
        g_prof_render_end_t = timer_ticks();
        g_prof_frame_disp_base = g_total_dispatches;
        g_prof_frame_rd_base = g_prof_rd_cnt;
        g_prof_frame_wr_base = g_prof_wr_cnt;
        if (g_marco24_stats) {
            uint8_t p_off = psx_rd8(0x8002E197U);
            if (p_off >= 0x80U) p_off = 0x02U;
            g_marco24_stats->current_map_id = psx_rd16(0x8002E100U);
            g_marco24_stats->player_x = psx_rd16(0x8002F800U + p_off);
            g_marco24_stats->player_y = psx_rd16(0x8002F880U + p_off);
            struct mallinfo mi = mallinfo();
            uint32_t free_b = (uint32_t)mi.fordblks;
            if (g_marco24_stats->min_free_bytes == 0 || free_b < g_marco24_stats->min_free_bytes) {
                g_marco24_stats->min_free_bytes = free_b;
            }
            if (!g_marco24_stats->transition_detected &&
                g_marco24_stats->current_map_id != g_marco24_stats->initial_map_id) {
                g_marco24_stats->transition_detected = true;
                snprintf(g_marco24_stats->transition_info, sizeof(g_marco24_stats->transition_info),
                         "map 0x%04X -> 0x%04X",
                         g_marco24_stats->initial_map_id, g_marco24_stats->current_map_id);
            }
        }
        cpu->r[2] = 0;
        return;
    }
    if (g_marco23_active && g_kok_bypass_done && prims > 10) {
        m23_set_stage("10/11: Building Field OT");
        m23_set_stage("11/11: Rendering RDP Frame");
        psx_frame_census_t c;
        if (!render_otag_rdp(cpu->r[4], &c)) {
            m23_abort(c.error_code ? c.error_code : 6, c.error_msg);
        }
        c.wram_fnv1a_128k = fnv1a_32(psx_ram + 0x10000U, 0x20000U);
        c.wram_fnv1a_8k   = fnv1a_32(psx_ram + 0x2E000U, 0x2000U);
        c.boot_to_frame_ms = (double)(timer_ticks() - g_marco23_t0) * 1000.0 / (double)TICKS_PER_SECOND;
        struct mallinfo mi = mallinfo();
        c.min_free_bytes = (uint32_t)mi.fordblks;
        c.error_code = 0;
        snprintf(c.stage_name, sizeof(c.stage_name), "%s", g_stage_name);
        c.last_fn = g_last_fn;
        c.last_ra = g_last_ra;
        c.insn_blocks = g_psx_tick_fast;
        c.dispatch_cnt = g_total_dispatches;
        if (g_marco23_census) *g_marco23_census = c;
        debugf("[MARCO 2.3] First field frame OT #%lu prims=%lu (sprt=%lu/%lu tile=%lu/%lu poly=%lu/%lu mode=%lu other=%lu) wram128=0x%08lX wram8=0x%08lX boot=%.2f ms free=%lu B\n",
               (unsigned long)c.otag_num, (unsigned long)c.total_prims,
               (unsigned long)c.sprt_drawn, (unsigned long)c.sprt_total,
               (unsigned long)c.tile_drawn, (unsigned long)c.tile_total,
               (unsigned long)c.poly_drawn, (unsigned long)c.poly_total,
               (unsigned long)c.mode_count, (unsigned long)c.other_count,
               (unsigned long)c.wram_fnv1a_128k, (unsigned long)c.wram_fnv1a_8k,
               c.boot_to_frame_ms, (unsigned long)c.min_free_bytes);
        debugf("=== Shouted Stubs Summary (%d unique) ===\n", g_num_stub_hits);
        for (int i = 0; i < g_num_stub_hits; i++) {
            debugf("  0x%08lX : %lu calls\n", (unsigned long)g_stub_hits[i].addr, (unsigned long)g_stub_hits[i].cnt);
        }
        g_marco23_active = 0;
        longjmp(g_marco23_exit_jb, 1);
    }
    if (!g_marco24_active && !g_marco23_active && prims > 0) {
        psx_frame_census_t c;
        memset(&c, 0, sizeof(c));
        render_otag_rdp(cpu->r[4], &c);
        if ((g_otag_draws % 60U) == 1U || g_otag_draws <= 3U) {
            debugf("[OT #%lu] active=%s prims=%lu sprt=%lu/%lu poly=%lu/%lu tile=%lu/%lu\n",
                   (unsigned long)g_otag_draws, psx_mod_name(g_active_ovl),
                   (unsigned long)c.total_prims, (unsigned long)c.sprt_drawn, (unsigned long)c.sprt_total,
                   (unsigned long)c.poly_drawn, (unsigned long)c.poly_total,
                   (unsigned long)c.tile_drawn, (unsigned long)c.tile_total);
        }
    }
    cpu->r[2] = 0;
}

static void stub_cd_load(psx_cpu_t *cpu) {
    char name[64];
    for (int i = 0; i < 63; i++) {
        name[i] = (char)psx_rd8(cpu->r[4] + (uint32_t)i);
        if (!name[i]) break;
    }
    name[63] = 0;
    uint32_t dst = cpu->r[5];
    int32_t nsect = (int32_t)cpu->r[6];
    int32_t off = (int32_t)cpu->r[7];

    char path[96];
    snprintf(path, sizeof(path), "rom:/disc/%s", name);
    for (char *q = path + 10; *q; q++) {
        if (*q == '\\') *q = '/';
        else if (*q >= 'A' && *q <= 'Z') *q += 32;
    }
    if (strstr(path, "/submap.dat") || strstr(path, "/monster.dat")) {
        const char *pak_path = strstr(path, "/submap.dat")
                                   ? "/disc/data/submap.pak"
                                   : "/disc/data/monster.pak";
        int fd = dfs_open(pak_path);
        if (fd < 0) {
            char msg[80];
            snprintf(msg, sizeof(msg), "Missing CTPK file: %.48s", pak_path);
            m23_abort(3, msg);
            return;
        }
        uint32_t hdr[4];
        if (dfs_read(hdr, 4, 4, fd) != 16 || hdr[0] != 0x4354504BU) {
            dfs_close(fd);
            m23_abort(3, "Invalid CTPK header");
            return;
        }
        uint32_t rec_sect = hdr[1];
        uint32_t nrec     = hdr[2];
        uint32_t uniq_cnt = hdr[3];
        if (dst == 0) { dst = g_heap_cursor; g_heap_cursor += 64 * 1024; }
        uint8_t *dp = psx_ptr(dst);
        size_t loaded = 0;
        if (dp && nsect > 0) {
            uint32_t rec_bytes = rec_sect * 2048U;
            static uint8_t s_pak_raw[23 * 2048];
            uint32_t req_off = (uint32_t)off;
            uint32_t rem_sect = (uint32_t)nsect;
            while (rem_sect > 0) {
                uint32_t rec_idx = req_off / rec_sect;
                uint32_t sub_sect = req_off % rec_sect;
                uint32_t take_sect = rec_sect - sub_sect;
                if (take_sect > rem_sect) take_sect = rem_sect;
                if (rec_idx >= nrec) break;

                uint32_t uidx = 0;
                dfs_seek(fd, (int)(16U + rec_idx * 4U), SEEK_SET);
                dfs_read(&uidx, 1, 4, fd);

                uint32_t uoff = 0, ucsize = 0;
                uint32_t tbl_base = 16U + nrec * 4U;
                dfs_seek(fd, (int)(tbl_base + uidx * 4U), SEEK_SET);
                dfs_read(&uoff, 1, 4, fd);
                dfs_seek(fd, (int)(tbl_base + uniq_cnt * 4U + uidx * 4U), SEEK_SET);
                dfs_read(&ucsize, 1, 4, fd);

                memset(s_pak_raw, 0, rec_bytes);
                if (ucsize > 0 && ucsize <= rec_bytes) {
                    dfs_seek(fd, (int)uoff, SEEK_SET);
                    dfs_read(s_pak_raw, 1, (int)ucsize, fd);
                }
                size_t copy_bytes = take_sect * 2048U;
                memcpy(dp + loaded, s_pak_raw + sub_sect * 2048U, copy_bytes);
                loaded += copy_bytes;
                req_off += take_sect;
                rem_sect -= take_sect;
            }
        }
        dfs_close(fd);
        debugf("[CD->CART] '%s' (CTPK) -> 0x%08lX nsect=%ld off=%ld (%u B) head=%08lX\n",
               name, (unsigned long)dst, (long)nsect, (long)off, (unsigned int)loaded,
               (unsigned long)psx_rd32(dst));
        if (g_marco24_active && g_kok_bypass_done && g_marco24_stats &&
            g_marco24_stats->frames > 2 && strstr(name, "SUBMAP.DAT")) {
            g_marco24_stats->transition_detected = true;
            snprintf(g_marco24_stats->transition_info, sizeof(g_marco24_stats->transition_info),
                     "SUBMAP off=%ld (%u B)", (long)off, (unsigned int)loaded);
        }
        if (strstr(name, "SUBMAP.DAT")) m23_set_stage("6/11: Loading SUBMAP.DAT");
        else if (strstr(name, "MONSTER.DAT")) m23_set_stage("7/11: Loading MONSTER.DAT");
        cpu->r[2] = dst;
        return;
    }

    FILE *f = fopen(path, "rb");
    if (!f) {
        char msg[80];
        snprintf(msg, sizeof(msg), "Missing DFS file: %.48s", name);
        m23_abort(3, msg);
        return;
    }
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (dst == 0) { dst = g_heap_cursor; g_heap_cursor += 64 * 1024; }
    uint8_t *dp = psx_ptr(dst);
    size_t loaded = 0;
    if (dp && fsize > 0) {
        uint32_t off_in_ram = dst & 0x001FFFFFU;
        size_t max_len = PSX_RAM_SIZE - off_in_ram;
        if (nsect <= 0) {
            size_t want = (size_t)fsize;
            if (want > max_len) want = max_len;
            loaded = fread(dp, 1, want, f);
        } else {
            fseek(f, off * 2048L, SEEK_SET);
            size_t want = (size_t)nsect * 2048U;
            if (want > max_len) want = max_len;
            loaded = fread(dp, 1, want, f);
        }
    }
    fclose(f);
    debugf("[CD->CART] '%s' -> 0x%08lX nsect=%ld off=%ld (%u B)\n",
           name, (unsigned long)dst, (long)nsect, (long)off, (unsigned int)loaded);

    if (g_marco24_active && g_kok_bypass_done && g_marco24_stats &&
        g_marco24_stats->frames > 2 && strstr(name, "SUBMAP.DAT")) {
        g_marco24_stats->transition_detected = true;
        snprintf(g_marco24_stats->transition_info, sizeof(g_marco24_stats->transition_info),
                 "SUBMAP off=%ld (%u B)", (long)off, (unsigned int)loaded);
    }
    if (strstr(path, "/kok.bin")) {
        psx_switch_overlay(PSX_MOD_KOK);
    } else if (strstr(path, "/kaz.bin")) {
        psx_switch_overlay(PSX_MOD_KAZ);
    } else if (strstr(path, "/btl.bin")) {
        psx_switch_overlay(PSX_MOD_BTL);
    } else if (strstr(path, "/menu.bin")) {
        psx_switch_overlay(PSX_MOD_MENU);
    } else if (strstr(path, "/movie.bin")) {
        psx_switch_overlay(PSX_MOD_MOVIE);
    } else if (strstr(path, "/mc_read.bin")) {
        psx_switch_overlay(PSX_MOD_MC_READ);
    } else if (strstr(path, "/minigame.bin")) {
        psx_switch_overlay(PSX_MOD_MINIGAME);
    }

    if (strstr(name, "ROGO.TIM")) m23_set_stage("2/11: SLUS Logo (ROGO.TIM)");
    else if (strstr(name, "INIT00.BIN")) m23_set_stage("3/11: Loading INIT00.BIN");
    else if (strstr(name, "SUBMAP.DAT")) m23_set_stage("6/11: Loading SUBMAP.DAT");
    else if (strstr(name, "MONSTER.DAT")) m23_set_stage("7/11: Loading MONSTER.DAT");
    else if (strstr(name, "ROM.BIN")) m23_set_stage("8/11: Loading ROM.BIN");
    else if (strstr(name, "PLYRCHR.BIN")) {
        m23_set_stage("9/11: Loading PLYRCHR.BIN");
    }
    else if (strstr(name, "VRAMBIN.BIN")) {
        m23_set_stage("4/11: Loading VRAMBIN.BIN");
        g_vrambin_loaded = 1;
    }
    cpu->r[2] = dst;
}

void psx_dispatch_call(psx_cpu_t *cpu, uint32_t target_pc) {
#ifdef M24_DEEP_PROF
    uint64_t _dt0 = timer_ticks();
    g_deep_cur.disp_timed_calls++;
#endif
    g_last_fn = target_pc;
    g_last_ra = cpu->r[31];
    g_total_dispatches++;
    g_stage_dispatches++;
    if (g_marco23_active && (g_stage_dispatches & 0xFFFU) == 0U) {
        if (g_stage_dispatches > 5000000U) {
            m23_abort(2, "Stage dispatch cap (>5M calls)");
        }
        double stage_ms = (double)(timer_ticks() - g_stage_t0) * 1000.0 / (double)TICKS_PER_SECOND;
        if (stage_ms > 12000.0) {
            m23_abort(10, "Stage timeout (>12000 ms)");
        }
    }
    psx_fn_t fn = NULL;
    uint8_t mod_id = PSX_MOD_NONE;
    uint32_t cidx = (target_pc >> 2) & 0xFFU;
    if (g_disp_cache[cidx].addr == target_pc) {
        fn = g_disp_cache[cidx].fn;
        mod_id = g_disp_cache[cidx].mod_id;
#ifdef M24_DEEP_PROF
        g_deep_cur.disp_hits++;
#endif
    } else {
#ifdef M24_DEEP_PROF
        g_deep_cur.disp_misses++;
#endif
        fn = lookup_fn(target_pc, &mod_id);
        if (fn) {
            g_disp_cache[cidx].addr = target_pc;
            g_disp_cache[cidx].fn = fn;
            g_disp_cache[cidx].mod_id = mod_id;
        }
    }
#ifdef M24_DEEP_PROF
    g_deep_cur.disp_ticks += (timer_ticks() - _dt0);
#endif
    if (fn) {
        if (g_ovl_trace && target_pc >= 0x8009FC00U && g_ovl_trace_count < 64) {
            g_ovl_trace_count++;
            debugf("[OVL TRACE] call 0x%08lX -> %s (active=%s gen=%lu)\n",
                   (unsigned long)target_pc, psx_mod_name((psx_mod_id_t)mod_id),
                   psx_mod_name(g_active_ovl), (unsigned long)g_ovl_gen);
        }
        int is_ovl = (mod_id >= PSX_MOD_KOK && mod_id < PSX_MOD_COUNT);
        if (is_ovl) g_ovl_call_depth++;
#ifdef M24_FN_PROF
        if (target_pc != 0x800536BCU && g_marco24_stats && g_marco24_stats->frames >= 60 && g_m24_prof.frames < 300) {
            int _d = g_fn_prof_depth++;
            if (_d < 64) g_fn_sub_ticks[_d] = 0;
            uint64_t _ft0 = timer_ticks();
            fn(cpu);
            uint64_t _ft_inc = timer_ticks() - _ft0;
            g_fn_prof_depth--;
            uint64_t _ft_sub = (_d < 64) ? g_fn_sub_ticks[_d] : 0;
            uint64_t _ft_self = (_ft_inc > _ft_sub) ? (_ft_inc - _ft_sub) : 0;
            if (_d > 0 && (_d - 1) < 64) g_fn_sub_ticks[_d - 1] += _ft_inc;
            uint32_t _h = ((target_pc >> 2) * 2654435761U) & (FN_PROF_HT_SIZE - 1);
            int _idx = -1;
            for (uint32_t _step = 0; _step < FN_PROF_HT_SIZE; _step++) {
                uint32_t _slot = (_h + _step) & (FN_PROF_HT_SIZE - 1);
                int16_t _e = g_fn_prof_ht[_slot];
                if (_e < 0) {
                    if (g_num_fn_prof < MAX_FN_PROF) {
                        _idx = g_num_fn_prof++;
                        g_fn_prof_ht[_slot] = (int16_t)_idx;
                        g_fn_prof[_idx] = (fn_prof_t){ target_pc, 0, 0, 0, mod_id };
                    }
                    break;
                }
                if (g_fn_prof[_e].addr == target_pc) {
                    _idx = _e;
                    break;
                }
            }
            if (_idx >= 0) {
                g_fn_prof[_idx].calls++;
                g_fn_prof[_idx].self_ticks += _ft_self;
                g_fn_prof[_idx].inc_ticks  += _ft_inc;
            }
        } else {
            fn(cpu);
        }
#elif defined(M24_DEEP_PROF)
        if (mod_id == PSX_MOD_STUB && target_pc != 0x800536BCU) {
            uint64_t _st0 = timer_ticks();
            uint64_t _prev_sub = g_deep_cur.stub_ticks;
            g_deep_cur.stub_calls++;
            g_deep_cur.stub_timed_calls++;
            fn(cpu);
            uint64_t _dt = (timer_ticks() - _st0) + (g_deep_cur.stub_ticks - _prev_sub);
            g_deep_cur.stub_ticks = _prev_sub + _dt;
            if (g_marco24_stats && g_marco24_stats->frames >= 60 && g_m24_prof.frames < 300) {
                int _found = 0;
                for (int _k = 0; _k < g_num_stub_prof; _k++) {
                    if (g_stub_prof[_k].addr == target_pc) {
                        g_stub_prof[_k].calls++;
                        g_stub_prof[_k].ticks += _dt;
                        _found = 1;
                        break;
                    }
                }
                if (!_found && g_num_stub_prof < MAX_STUB_PROF) {
                    g_stub_prof[g_num_stub_prof++] = (stub_prof_t){ target_pc, 1, _dt };
                }
            }
        } else {
            fn(cpu);
        }
#else
        fn(cpu);
#endif
        if (is_ovl) g_ovl_call_depth--;
        return;
    }
#ifdef M24_DEEP_PROF
    g_deep_cur.unimpl_calls++;
#endif
    g_unimpl_count++;
    g_last_unimpl = target_pc;
    for (int i = 0; i < g_num_stub_hits; i++) {
        if (g_stub_hits[i].addr == target_pc) { g_stub_hits[i].cnt++; cpu->r[2] = 0; return; }
    }
    if (g_num_stub_hits < MAX_STUB_HITS) {
        g_stub_hits[g_num_stub_hits++] = (stub_hit_t){ target_pc, 1 };
    }
    debugf("[STUB] Unimplemented PSX call 0x%08lX (active=%s a0=0x%08lX a1=0x%08lX ra=0x%08lX)\n",
           (unsigned long)target_pc, psx_mod_name(g_active_ovl), (unsigned long)cpu->r[4],
           (unsigned long)cpu->r[5], (unsigned long)cpu->r[31]);
    cpu->r[2] = 0;
}

static void stub_set_poly_ft4(psx_cpu_t *cpu) {
    uint32_t p = cpu->r[4];
    psx_wr8(p + 3, 9U);
    psx_wr8(p + 7, 0x2CU);
}

static void stub_read_tim(psx_cpu_t *cpu) {
    uint32_t a0 = cpu->r[4];
    uint32_t a1 = cpu->r[5];
    uint32_t mode = psx_rd32(a0);
    psx_wr32(a1 + 0, mode);
    uint32_t cur = a0 + 4U;
    if (mode & 8U) {
        uint32_t csz = psx_rd32(cur);
        psx_wr32(a1 + 8,  cur + 4U);   /* crect */
        psx_wr32(a1 + 4,  cur + 12U);  /* caddr */
        cur += csz;
    } else {
        psx_wr32(a1 + 8, 0);
        psx_wr32(a1 + 4, 0);
    }
    psx_wr32(a1 + 16, cur + 4U);  /* prect */
    psx_wr32(a1 + 12, cur + 12U); /* paddr */
    cpu->r[2] = mode;
}

static void stub_rsin(psx_cpu_t *cpu) {
    int32_t a = (int32_t)(cpu->r[4] & 0x0FFFU);
    float rad = (float)a * (6.28318530718f / 4096.0f);
    cpu->r[2] = (uint32_t)(int32_t)(sinf(rad) * 4096.0f);
}

static void stub_rcos(psx_cpu_t *cpu) {
    int32_t a = (int32_t)(cpu->r[4] & 0x0FFFU);
    float rad = (float)a * (6.28318530718f / 4096.0f);
    cpu->r[2] = (uint32_t)(int32_t)(cosf(rad) * 4096.0f);
}

static void stub_strcmp(psx_cpu_t *cpu) {
    const char *s1 = (const char *)psx_ptr(cpu->r[4]);
    const char *s2 = (const char *)psx_ptr(cpu->r[5]);
    cpu->r[2] = (uint32_t)(int32_t)strcmp(s1, s2);
}

static void psx_register_n64_stubs(void) {
    /* Register native N64 system stubs AFTER slus/kok_register_dispatch so they override PSX CD/GPU/Kernel/VSync */
    psx_register_fn(0x8003B7E0U, stub_cd_load);
    psx_register_fn(0x8003B7E8U, stub_cd_load);
    psx_register_fn(0x8003BB6CU, stub_nop_ret0);
    psx_register_fn(0x8003BB74U, stub_nop_ret0);
    psx_register_fn(0x8003FE08U, stub_frame_service);
    psx_register_fn(0x8003FE10U, stub_frame_service);

    /* PsyQ SPU init/attr (SPU is replaced by N64 mixer) */
    psx_register_fn(0x80047F3CU, stub_nop_ret0);
    psx_register_fn(0x8004826CU, stub_nop_ret0);
    psx_register_fn(0x8004846CU, stub_nop_ret0);
    psx_register_fn(0x80048E1CU, stub_nop_ret0);
    psx_register_fn(0x80048E6CU, stub_nop_ret0);
    psx_register_fn(0x800492ECU, stub_nop_ret0);
    psx_register_fn(0x8004944CU, stub_nop_ret0);
    psx_register_fn(0x800494ACU, stub_nop_ret0);
    psx_register_fn(0x8004956CU, stub_nop_ret1); /* SpuIsTransferCompleted -> 1 */
    psx_register_fn(0x80049B0CU, stub_nop_ret0);

    /* PSX BIOS libc & setjmp */
    psx_register_fn(0x8004AAECU, stub_setjmp);
    psx_register_fn(0x8004AAFCU, stub_longjmp);
    psx_register_fn(0x8004AB0CU, stub_strcmp);
    psx_register_fn(0x8004AB1CU, stub_strcpy);
    psx_register_fn(0x8004AB2CU, stub_memmove);
    psx_register_fn(0x8004AB3CU, stub_memcpy);
    psx_register_fn(0x8004AB5CU, stub_memset);
    psx_register_fn(0x8004AB9CU, stub_nop_ret0);

    /* PsyQ CD / Pad / VSync / GPU init */
    psx_register_fn(0x8004E50CU, stub_nop_ret1); /* CdInit */
    psx_register_fn(0x80050DECU, stub_nop_ret0);
    psx_register_fn(0x80050E0CU, stub_cd_sync);  /* CdSync -> CdlComplete (2) */
    psx_register_fn(0x80050E4CU, stub_nop_ret0);
    psx_register_fn(0x80050E6CU, stub_nop_ret0);
    psx_register_fn(0x80050E8CU, stub_nop_ret0);
    psx_register_fn(0x800513BCU, stub_nop_ret0);
    psx_register_fn(0x8005156CU, stub_nop_ret0); /* SetDispMask */
    psx_register_fn(0x800515B8U, stub_pad_read);
    psx_register_fn(0x8005160CU, stub_vsync);
    psx_register_fn(0x80051614U, stub_vsync);
    psx_register_fn(0x8005181CU, stub_nop_ret0); /* ResetGraph */
    psx_register_fn(0x8005187CU, stub_nop_ret0);
    psx_register_fn(0x800518ACU, stub_vsync_cb);
    psx_register_fn(0x800522B0U, stub_nop_ret0);
    psx_register_fn(0x80052D4CU, stub_nop_ret0);
    psx_register_fn(0x80052EC0U, stub_nop_ret0);
    psx_register_fn(0x80053030U, stub_nop_ret0); /* SetVideoMode */
    psx_register_fn(0x800530C8U, stub_nop_ret0); /* DrawSync */
    psx_register_fn(0x8005324CU, stub_clear_image);
    psx_register_fn(0x80053374U, stub_load_image);
    psx_register_fn(0x800533D4U, stub_store_image);
    psx_register_fn(0x80053434U, stub_move_image);
    psx_register_fn(0x800534ECU, stub_clear_otag);
    psx_register_fn(0x800536BCU, stub_draw_otag);
    psx_register_fn(0x8005372CU, stub_put_disp_env);
    psx_register_fn(0x800538F8U, stub_put_draw_env);
    psx_register_fn(0x80053F14U, stub_set_draw_area);
    psx_register_fn(0x800558D0U, stub_store_image);
    psx_register_fn(0x80055DACU, stub_set_def_draw_env);
    psx_register_fn(0x80055E6CU, stub_set_def_disp_env);
    psx_register_fn(0x80055EACU, stub_get_tpage);
    psx_register_fn(0x80055EECU, stub_get_clut);
    psx_register_fn(0x80055F0CU, stub_add_prim);
    psx_register_fn(0x80055FDCU, stub_set_semi_trans);
    psx_register_fn(0x8005600CU, stub_set_shade_tex);
    psx_register_fn(0x8005605CU, stub_set_poly_ft4);
    psx_register_fn(0x8005607CU, stub_set_poly_g4);
    psx_register_fn(0x800560BCU, stub_set_sprt);
    psx_register_fn(0x800560DCU, stub_set_tile);
    psx_register_fn(0x800561DCU, stub_set_draw_mode);
    psx_register_fn(0x8005704CU, stub_rcos);
    psx_register_fn(0x8005711CU, stub_rsin);

    /* PSX BIOS Kernel / Events / Heap */
    psx_register_fn(0x8005640CU, stub_nop_ret0); /* InitHeap */
    psx_register_fn(0x8005645CU, stub_nop_ret1); /* SetMem */
    psx_register_fn(0x8005647CU, stub_nop_ret1); /* OpenEvent */
    psx_register_fn(0x800564BCU, stub_nop_ret1); /* EnableEvent */
    psx_register_fn(0x8005651CU, stub_nop_ret1); /* EnterCriticalSection */
    psx_register_fn(0x8005652CU, stub_nop_ret1); /* ExitCriticalSection */
    psx_register_fn(0x8005653CU, stub_nop_ret1);
    psx_register_fn(0x80056D64U, stub_g_malloc);
    psx_register_fn(0x80056F5CU, stub_read_tim);
    psx_register_fn(0x800573B4U, stub_nop_ret0);
    psx_register_fn(0x80057CDCU, stub_nop_ret0);
}

void psx_aot_init(void) {
    if (!psx_ram)  psx_ram  = (uint8_t *)calloc(1, PSX_RAM_SIZE);
    if (!psx_vram) psx_vram = (uint16_t *)calloc(1, PSX_VRAM_SIZE);
    if (!psx_ram || !psx_vram) {
        m23_abort(3, "Out of RAM for psx_ram/psx_vram");
        return;
    }
    memset(psx_ram, 0, PSX_RAM_SIZE);
    memset(psx_vram, 0, PSX_VRAM_SIZE);
    memset(psx_spad, 0, sizeof(psx_spad));
    memset(g_fn_table, 0, sizeof(g_fn_table));
    memset(g_disp_cache, 0, sizeof(g_disp_cache));
    if (g_ovl_dl_handle) {
        dlclose(g_ovl_dl_handle);
        g_ovl_dl_handle = NULL;
    }
    g_active_ovl = PSX_MOD_NONE;
    g_ovl_gen = 0;
    g_ovl_call_depth = 0;
    g_ovl_trace_count = 0;
    memset(g_vram_row_gen, 0, sizeof(g_vram_row_gen));
    memset(g_tex_cache, 0, sizeof(g_tex_cache));
    memset(g_pal16_cache, 0, sizeof(g_pal16_cache));
    memset(g_pal256_cache, 0, sizeof(g_pal256_cache));
    g_tex_cache_arena_off = 0;
    memset((void *)&g_m24_prof, 0, sizeof(g_m24_prof));
#ifdef M24_FN_PROF
    memset(g_fn_prof_ht, -1, sizeof(g_fn_prof_ht));
    g_num_fn_prof = 0;
    g_fn_prof_depth = 0;
    g_vsync_mode0 = g_vsync_mode1 = g_vsync_modeneg = g_vsync_other = 0;
    {
        uint64_t _p0 = timer_ticks();
        for (int _pi = 0; _pi < 1000; _pi++) { volatile uint64_t _x = timer_ticks(); (void)_x; }
        g_fn_prof_pair_ticks_x1000 = (uint32_t)(timer_ticks() - _p0);
    }
#endif
#ifdef M24_DEEP_PROF
    memset(&g_deep_cur, 0, sizeof(g_deep_cur));
    memset(&g_deep_sum, 0, sizeof(g_deep_sum));
    g_deep_rd8_fast = 0;
    g_deep_rd8_fast_sum = 0;
    g_deep_rd8_fast_base = 0;
    g_deep_tick_blocks_sum = 0;
    g_deep_tick_blocks_base = 0;
    g_deep_in_mem = 0;
    memset(g_stub_prof, 0, sizeof(g_stub_prof));
    g_num_stub_prof = 0;
    {
        volatile uint64_t sink = 0;
        uint64_t cal0 = timer_ticks();
        for (int _ci = 0; _ci < 10000; _ci++) {
            uint64_t _a = timer_ticks();
            uint64_t _b = timer_ticks();
            sink += (_b - _a);
        }
        uint64_t cal1 = timer_ticks();
        g_deep_timer_pair_ticks_x1000 = (uint32_t)((cal1 - cal0) / 10ULL);
        (void)sink;
    }
#endif
    g_unimpl_count = 0;
    g_last_unimpl = 0;
    g_otag_draws = 0;
    g_heap_cursor = 0x80180000U;
    g_vsync_cb = 0;
    g_joypad_polled_this_frame = 0;
    g_cached_snes = 0;
    g_cached_exit_btn = 0;
    g_vrambin_loaded = 0;
    g_vrambin_bypassed = 0;
    g_kok_bypass_done = 0;
    g_num_stub_hits = 0;
    g_num_jmpbufs = 0;
    g_tex_arena_off = 0;
    g_total_dispatches = 0;
    g_stage_dispatches = 0;
    g_psx_tick_fast = 0;
    g_stage_tick_base = 0;
    g_last_fn = 0;
    g_last_ra = 0;
    g_error_code = 0;
    g_error_msg[0] = 0;
    g_in_vsync_irq = 0;
    psx_register_n64_stubs();
}

void psx_redraw_marco23_frame(psx_frame_census_t *census) {
    if (!census) return;
    psx_frame_census_t tmp;
    if (!render_otag_rdp(census->ot_addr, &tmp)) {
        census->error_code = tmp.error_code;
        snprintf(census->stage_name, sizeof(census->stage_name), "%s", tmp.stage_name);
        snprintf(census->error_msg, sizeof(census->error_msg), "%s", tmp.error_msg);
        census->last_fn = g_last_fn;
        census->last_ra = g_last_ra;
        census->insn_blocks = g_psx_tick_fast;
        census->dispatch_cnt = g_total_dispatches;
    }
}

void psx_run_marco23_first_frame(psx_frame_census_t *out_census) {
    g_marco23_census = out_census;
    g_marco23_t0 = timer_ticks();
    g_total_dispatches = 0;
    g_psx_tick_fast = 0;
    g_last_fn = 0;
    g_last_ra = 0;
    g_error_code = 0;
    g_error_msg[0] = 0;
    g_in_vsync_irq = 0;
    g_marco23_active = 1;
    int jr = setjmp(g_marco23_exit_jb);
    if (jr == 0) {
        m23_set_stage("0/11: psx_aot_init");
        psx_aot_init();
        slus_register_dispatch();
        psx_register_n64_stubs();
        psx_register_fn(0x80035F54U, native_80035F54);

        FILE *f = fopen("rom:/disc/slus_013.63", "rb");
        if (!f) m23_abort(4, "Missing rom:/disc/slus_013.63");
        fseek(f, 0x800, SEEK_SET);
        fread(psx_ram + 0x34500U, 1, 0x2E800U, f);
        fclose(f);

        m23_set_stage("1/11: Loading SLUS_013.63");
        psx_cpu_t cpu;
        memset(&cpu, 0, sizeof(cpu));
        cpu.r[28] = 0x8006258CU;
        cpu.r[29] = 0x801FFF00U;
        g_irq_cpu_ptr = &cpu;
        psx_dispatch_call(&cpu, 0x80036020U);
        if (out_census && out_census->otag_num == 0 && g_error_code == 0) {
            out_census->error_code = 5;
            snprintf(out_census->stage_name, sizeof(out_census->stage_name), "%s", g_stage_name);
            snprintf(out_census->error_msg, sizeof(out_census->error_msg), "SLUS returned without OT");
            out_census->last_fn = g_last_fn;
            out_census->last_ra = g_last_ra;
            out_census->insn_blocks = g_psx_tick_fast;
            out_census->dispatch_cnt = g_total_dispatches;
            out_census->boot_to_frame_ms = (double)(timer_ticks() - g_marco23_t0) * 1000.0 / (double)TICKS_PER_SECOND;
            struct mallinfo mi = mallinfo();
            out_census->min_free_bytes = (uint32_t)mi.fordblks;
        }
    } else if (jr != 1 && out_census) {
        memset(out_census, 0, sizeof(*out_census));
        out_census->error_code = g_error_code ? g_error_code : jr;
        snprintf(out_census->stage_name, sizeof(out_census->stage_name), "%s", g_stage_name);
        snprintf(out_census->error_msg, sizeof(out_census->error_msg), "%s", g_error_msg);
        out_census->last_fn = g_last_fn;
        out_census->last_ra = g_last_ra;
        out_census->insn_blocks = g_psx_tick_fast;
        out_census->dispatch_cnt = g_total_dispatches;
        out_census->boot_to_frame_ms = (double)(timer_ticks() - g_marco23_t0) * 1000.0 / (double)TICKS_PER_SECOND;
        struct mallinfo mi = mallinfo();
        out_census->min_free_bytes = (uint32_t)mi.fordblks;
    }
    g_irq_cpu_ptr = NULL;
    g_marco23_active = 0;
    g_ovl_call_depth = 0;
    if (out_census) data_cache_hit_writeback(out_census, sizeof(*out_census));
}

void psx_run_bloco1_ovl_proof(void) {
    psx_frame_census_t c1;
    memset(&c1, 0, sizeof(c1));
    debugf("\n=== BLOCO 1 OVERLAY SWITCH PROOF ===\n");
    psx_set_ovl_trace(1);
    psx_run_marco23_first_frame(&c1);
    debugf("[B1] KOK frame1: err=%d otag=%lu prims=%lu sprt=%lu unimpl=%lu wram128=0x%08lX wram8=0x%08lX free=%lu\n",
           c1.error_code, (unsigned long)c1.otag_num, (unsigned long)c1.total_prims,
           (unsigned long)c1.sprt_drawn, (unsigned long)psx_get_unimpl_stub_count(),
           (unsigned long)c1.wram_fnv1a_128k, (unsigned long)c1.wram_fnv1a_8k,
           (unsigned long)c1.min_free_bytes);

    debugf("[B1] Check while KOK active: 0x800A0604=%s, 0x8009FF18=%s\n",
           psx_mod_name(psx_lookup_module(0x800A0604U)),
           psx_mod_name(psx_lookup_module(0x8009FF18U)));

    /* Switch KOK -> KAZ and make a real KAZ call */
    psx_set_ovl_trace(1);
    psx_switch_overlay(PSX_MOD_KAZ);
    debugf("[B1] Check while KAZ active: 0x800A0604=%s, 0x8009FF18=%s, 0x800A032C=%s\n",
           psx_mod_name(psx_lookup_module(0x800A0604U)),
           psx_mod_name(psx_lookup_module(0x8009FF18U)),
           psx_mod_name(psx_lookup_module(0x800A032CU)));
    psx_cpu_t cpu;
    memset(&cpu, 0, sizeof(cpu));
    cpu.r[29] = 0x801FFF00U;
    psx_dispatch_call(&cpu, 0x800A032CU);

    /* Cycle BTL -> MENU -> MOVIE -> MC_READ */
    psx_switch_overlay(PSX_MOD_BTL);
    debugf("[B1] Check while BTL active: 0x800A1474=%s, 0x800A032C=%s\n",
           psx_mod_name(psx_lookup_module(0x800A1474U)),
           psx_mod_name(psx_lookup_module(0x800A032CU)));
    psx_switch_overlay(PSX_MOD_MENU);
    debugf("[B1] Check while MENU active: 0x800A0488=%s, 0x800A1474=%s\n",
           psx_mod_name(psx_lookup_module(0x800A0488U)),
           psx_mod_name(psx_lookup_module(0x800A1474U)));
    psx_switch_overlay(PSX_MOD_MOVIE);
    debugf("[B1] Check while MOVIE active: 0x8009FDE4=%s, 0x800A0488=%s\n",
           psx_mod_name(psx_lookup_module(0x8009FDE4U)),
           psx_mod_name(psx_lookup_module(0x800A0488U)));
    psx_switch_overlay(PSX_MOD_MC_READ);
    debugf("[B1] Check while MC_READ active: 0x800A1360=%s, 0x8009FDE4=%s\n",
           psx_mod_name(psx_lookup_module(0x800A1360U)),
           psx_mod_name(psx_lookup_module(0x8009FDE4U)));

    /* Switch back to KOK and re-run frame 1 */
    psx_frame_census_t c2;
    memset(&c2, 0, sizeof(c2));
    psx_set_ovl_trace(1);
    psx_run_marco23_first_frame(&c2);
    debugf("[B1] KOK frame2 (after full cycle): err=%d otag=%lu prims=%lu sprt=%lu unimpl=%lu wram128=0x%08lX wram8=0x%08lX free=%lu\n",
           c2.error_code, (unsigned long)c2.otag_num, (unsigned long)c2.total_prims,
           (unsigned long)c2.sprt_drawn, (unsigned long)psx_get_unimpl_stub_count(),
           (unsigned long)c2.wram_fnv1a_128k, (unsigned long)c2.wram_fnv1a_8k,
           (unsigned long)c2.min_free_bytes);
    psx_set_ovl_trace(0);
    debugf("=== END BLOCO 1 PROOF ===\n");
#ifdef BLOCO1_OVL_PROOF
    /* Flush ares 4 KiB stdio pipe buffer when stdout is redirected to a file */
    for (int i = 0; i < 70; i++) {
        debugf("[FLUSH %02d] ------------------------------------------------------------\n", i);
    }
#endif
}

void psx_run_marco24_field(psx_field_stats_t *out_stats) {
    if (out_stats) memset(out_stats, 0, sizeof(*out_stats));
    g_marco24_stats = out_stats;
    g_marco23_census = NULL;
    g_marco23_t0 = timer_ticks();
    g_m24_last_frame_t = 0;
    g_m24_total_ms = 0.0;
    g_m24_skip_next_draw = 0;
    g_m24_prev_skipped = 0;
    g_m24_sum_draw_ms = 0.0;
    g_m24_sum_skip_ms = 0.0;
    g_prof_sum_uploads = 0;
#ifdef M24_FRAMESKIP_OFF
    g_frameskip_enabled = 0;
#endif
    g_total_dispatches = 0;
    g_psx_tick_fast = 0;
    g_last_fn = 0;
    g_last_ra = 0;
    g_error_code = 0;
    g_error_msg[0] = 0;
    g_in_vsync_irq = 0;
    g_marco23_active = 0;
    g_marco24_active = 1;
    if (out_stats) {
        out_stats->initial_map_id = 0x0002U;
        out_stats->current_map_id = 0x0002U;
    }
    int jr = setjmp(g_marco23_exit_jb);
    if (jr == 0) {
        snprintf(g_stage_name, sizeof(g_stage_name), "0/11: psx_aot_init");
        psx_aot_init();
        slus_register_dispatch();
        psx_register_n64_stubs();
        psx_register_fn(0x80035F54U, native_80035F54);

        FILE *f = fopen("rom:/disc/slus_013.63", "rb");
        if (!f) m23_abort(4, "Missing rom:/disc/slus_013.63");
        fseek(f, 0x800, SEEK_SET);
        fread(psx_ram + 0x34500U, 1, 0x2E800U, f);
        fclose(f);

        m23_set_stage("1/11: Loading SLUS_013.63");
        psx_cpu_t cpu;
        memset(&cpu, 0, sizeof(cpu));
        cpu.r[28] = 0x8006258CU;
        cpu.r[29] = 0x801FFF00U;
        g_irq_cpu_ptr = &cpu;
        psx_dispatch_call(&cpu, 0x80036020U);
    } else if (jr != 1 && out_stats) {
        out_stats->error_code = g_error_code ? g_error_code : jr;
        snprintf(out_stats->stage_name, sizeof(out_stats->stage_name), "%s", g_stage_name);
        snprintf(out_stats->error_msg, sizeof(out_stats->error_msg), "%s", g_error_msg);
        out_stats->last_fn = g_last_fn;
        out_stats->last_ra = g_last_ra;
    }
    g_ovl_call_depth = 0;
    if (out_stats) {
        out_stats->unimpl_count = g_unimpl_count;
        out_stats->last_unimpl = g_last_unimpl;
        if (out_stats->min_free_bytes == 0) {
            struct mallinfo mi = mallinfo();
            out_stats->min_free_bytes = (uint32_t)mi.fordblks;
        }
        data_cache_hit_writeback(out_stats, sizeof(*out_stats));
    }
    debugf("[MARCO 2.4] frames=%lu fps=%.2f avg=%.2fms worst=%.2fms minFree=%lu B map=0x%04X xy=(%u,%u) trans=%d (%s) unimpl=%lu\n",
           out_stats ? (unsigned long)out_stats->frames : 0UL,
           out_stats ? out_stats->fps : 0.0,
           out_stats ? out_stats->avg_frame_ms : 0.0,
           out_stats ? out_stats->worst_frame_ms : 0.0,
           out_stats ? (unsigned long)out_stats->min_free_bytes : 0UL,
           out_stats ? out_stats->current_map_id : 0U,
           out_stats ? out_stats->player_x : 0U,
           out_stats ? out_stats->player_y : 0U,
           out_stats ? (int)out_stats->transition_detected : 0,
           out_stats ? out_stats->transition_info : "",
           (unsigned long)g_unimpl_count);
    debugf("=== Marco 2.4 Shouted Stubs (%d unique) ===\n", g_num_stub_hits);
    for (int i = 0; i < g_num_stub_hits; i++) {
        debugf("  0x%08lX : %lu calls\n", (unsigned long)g_stub_hits[i].addr, (unsigned long)g_stub_hits[i].cnt);
    }
    g_irq_cpu_ptr = NULL;
    g_marco24_active = 0;
    g_marco24_stats = NULL;
}

uint32_t psx_get_unimpl_stub_count(void) { return g_unimpl_count; }
uint32_t psx_get_last_unimpl_stub(void) { return g_last_unimpl; }
uint32_t psx_get_otag_draw_count(void) { return g_otag_draws; }

void psx_boot_slus(void) {
    psx_aot_init();
    slus_register_dispatch();
    psx_register_n64_stubs();
    int fd = dfs_open("/disc/slus_013.63");
    if (fd >= 0) {
        uint32_t fsz = (uint32_t)dfs_size(fd);
        uint8_t *hdr = (uint8_t *)malloc(0x800);
        if (hdr && fsz > 0x800U) {
            dfs_read(hdr, 1, 0x800, fd);
            uint32_t t_addr = (uint32_t)hdr[0x18] | ((uint32_t)hdr[0x19] << 8) |
                              ((uint32_t)hdr[0x1A] << 16) | ((uint32_t)hdr[0x1B] << 24);
            uint32_t t_size = (uint32_t)hdr[0x1C] | ((uint32_t)hdr[0x1D] << 8) |
                              ((uint32_t)hdr[0x1E] << 16) | ((uint32_t)hdr[0x1F] << 24);
            uint32_t off = t_addr & 0x001FFFFFU;
            if (off + t_size <= PSX_RAM_SIZE) {
                dfs_read(psx_ram + off, 1, (int)t_size, fd);
            }
            debugf("[PSX BOOT] SLUS_013.63 loaded @ 0x%08lX (%lu B)\n",
                   (unsigned long)t_addr, (unsigned long)t_size);
        }
        free(hdr);
        dfs_close(fd);
    }

    psx_cpu_t cpu;
    memset(&cpu, 0, sizeof(cpu));
    cpu.r[29] = 0x801FFFF0U;
    cpu.pc    = 0x80035E98U;
    g_irq_cpu_ptr = &cpu;
    debugf("[PSX BOOT] Jumping to SLUS entry 0x80035E98\n");
    psx_dispatch_call(&cpu, 0x80035E98U);
}
