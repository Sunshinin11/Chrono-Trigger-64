#include "psx_aot_rt.h"
#include <libdragon.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint8_t  *psx_ram = NULL;
uint8_t   psx_spad[PSX_SPAD_SIZE];
uint16_t *psx_vram = NULL;

/* Open-addressing hash table for O(1) PSX address -> C function dispatch */
#define FN_TABLE_CAP 8192 /* power of 2, > 3100 functions */
typedef struct {
    uint32_t addr;
    psx_fn_t fn;
} fn_slot_t;

static fn_slot_t g_fn_table[FN_TABLE_CAP];
static uint32_t g_unimpl_count = 0;
static uint32_t g_last_unimpl = 0;
static uint32_t g_otag_draws = 0;
static uint32_t g_heap_cursor = 0x80180000U;

static inline uint32_t hash_addr(uint32_t a) {
    a ^= a >> 16;
    a *= 0x45D9F3BU;
    return (a ^ (a >> 16)) & (FN_TABLE_CAP - 1);
}

void psx_register_fn(uint32_t addr, psx_fn_t fn) {
    uint32_t idx = hash_addr(addr);
    while (g_fn_table[idx].addr != 0 && g_fn_table[idx].addr != addr) {
        idx = (idx + 1) & (FN_TABLE_CAP - 1);
    }
    g_fn_table[idx].addr = addr;
    g_fn_table[idx].fn = fn;
}

static psx_fn_t lookup_fn(uint32_t addr) {
    uint32_t idx = hash_addr(addr);
    while (g_fn_table[idx].addr != 0) {
        if (g_fn_table[idx].addr == addr) return g_fn_table[idx].fn;
        idx = (idx + 1) & (FN_TABLE_CAP - 1);
    }
    return NULL;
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

uint8_t psx_rd8(uint32_t addr) {
    uint8_t *p = psx_ptr(addr);
    return p ? *p : 0;
}

uint16_t psx_rd16(uint32_t addr) {
    uint8_t *p = psx_ptr(addr & ~1U);
    if (!p) return 0;
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

uint32_t psx_rd32(uint32_t addr) {
    uint8_t *p = psx_ptr(addr & ~3U);
    if (!p) return 0;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void psx_wr8(uint32_t addr, uint8_t v) {
    uint8_t *p = psx_ptr(addr);
    if (p) *p = v;
}

void psx_wr16(uint32_t addr, uint16_t v) {
    uint8_t *p = psx_ptr(addr & ~1U);
    if (!p) return;
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
}

void psx_wr32(uint32_t addr, uint32_t v) {
    uint8_t *p = psx_ptr(addr & ~3U);
    if (!p) return;
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

uint32_t psx_lwl(uint32_t rt, uint32_t addr) {
    uint32_t w = psx_rd32(addr & ~3U);
    switch (addr & 3U) {
        case 0: return (rt & 0x00FFFFFFU) | (w << 24);
        case 1: return (rt & 0x0000FFFFU) | (w << 16);
        case 2: return (rt & 0x000000FFU) | (w << 8);
        default: return w;
    }
}

uint32_t psx_lwr(uint32_t rt, uint32_t addr) {
    uint32_t w = psx_rd32(addr & ~3U);
    switch (addr & 3U) {
        case 0: return w;
        case 1: return (rt & 0xFF000000U) | (w >> 8);
        case 2: return (rt & 0xFFFF0000U) | (w >> 16);
        default: return (rt & 0xFFFFFF00U) | (w >> 24);
    }
}

void psx_swl(uint32_t addr, uint32_t rt) {
    uint32_t aligned = addr & ~3U;
    uint32_t w = psx_rd32(aligned);
    switch (addr & 3U) {
        case 0: w = (w & 0xFFFFFF00U) | (rt >> 24); break;
        case 1: w = (w & 0xFFFF0000U) | (rt >> 16); break;
        case 2: w = (w & 0xFF000000U) | (rt >> 8);  break;
        case 3: w = rt; break;
    }
    psx_wr32(aligned, w);
}

void psx_swr(uint32_t addr, uint32_t rt) {
    uint32_t aligned = addr & ~3U;
    uint32_t w = psx_rd32(aligned);
    switch (addr & 3U) {
        case 0: w = rt; break;
        case 1: w = (w & 0x000000FFU) | (rt << 8);  break;
        case 2: w = (w & 0x0000FFFFU) | (rt << 16); break;
        case 3: w = (w & 0x00FFFFFFU) | (rt << 24); break;
    }
    psx_wr32(aligned, w);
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
static void stub_vsync_cb(psx_cpu_t *cpu) { g_vsync_cb = cpu->r[4]; cpu->r[2] = 0; }

static void stub_vsync(psx_cpu_t *cpu) {
    uint32_t vc = psx_rd32(0x8005B6A4U) + 1U;
    psx_wr32(0x8005B6A4U, vc);
    if (g_vsync_cb) {
        psx_cpu_t cb_cpu = *cpu;
        psx_dispatch_call(&cb_cpu, g_vsync_cb);
    }
    /* Poll N64 controller -> SNES pad latch at 0x8002E0F0 */
    joypad_poll();
    joypad_buttons_t held = joypad_get_buttons_held(JOYPAD_PORT_1);
    uint16_t snes = 0;
    if (held.b)      snes |= 0x8000; /* Y / Cancel */
    if (held.a)      snes |= 0x0080; /* A / Confirm */
    if (held.start)  snes |= 0x1000;
    if (held.d_up)   snes |= 0x0800;
    if (held.d_down) snes |= 0x0400;
    if (held.d_left) snes |= 0x0200;
    if (held.d_right)snes |= 0x0100;
    psx_wr16(0x8002E0F0U, snes);
    psx_wr16(0x80032218U, snes);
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
    if (audio_can_write()) {
        short *buf = audio_write_begin();
        mixer_poll(buf, audio_get_buffer_length());
        audio_write_end();
    }
    cpu->r[2] = 0;
}

static void stub_memcpy(psx_cpu_t *cpu) {
    uint32_t dst = cpu->r[4], src = cpu->r[5], n = cpu->r[6];
    for (uint32_t i = 0; i < n; i++) psx_wr8(dst + i, psx_rd8(src + i));
    cpu->r[2] = dst;
}

static void stub_memset(psx_cpu_t *cpu) {
    uint32_t dst = cpu->r[4];
    uint8_t val = (uint8_t)cpu->r[5];
    uint32_t n = cpu->r[6];
    for (uint32_t i = 0; i < n; i++) psx_wr8(dst + i, val);
    cpu->r[2] = dst;
}

static void stub_g_malloc(psx_cpu_t *cpu) {
    uint32_t sz = (cpu->r[4] + 15U) & ~15U;
    uint32_t ptr = g_heap_cursor;
    g_heap_cursor += sz;
    cpu->r[2] = ptr;
}

static void stub_load_image(psx_cpu_t *cpu) {
    /* a0 = RECT* (x,y,w,h), a1 = src u16* in psx_ram */
    uint32_t rect = cpu->r[4], src = cpu->r[5];
    int16_t rx = (int16_t)psx_rd16(rect + 0);
    int16_t ry = (int16_t)psx_rd16(rect + 2);
    int16_t rw = (int16_t)psx_rd16(rect + 4);
    int16_t rh = (int16_t)psx_rd16(rect + 6);
    if (psx_vram && rx >= 0 && ry >= 0 && rx + rw <= 1024 && ry + rh <= 512) {
        uint32_t idx = 0;
        for (int y = 0; y < rh; y++) {
            for (int x = 0; x < rw; x++) {
                psx_vram[(ry + y) * 1024 + (rx + x)] = psx_rd16(src + idx * 2);
                idx++;
            }
        }
    }
    cpu->r[2] = 0;
}

static void stub_clear_otag_r(psx_cpu_t *cpu) {
    uint32_t ot = cpu->r[4];
    int32_t n = (int32_t)cpu->r[5];
    for (int32_t i = n - 1; i > 0; i--) {
        psx_wr32(ot + (uint32_t)i * 4U, (ot + (uint32_t)(i - 1) * 4U) & 0x00FFFFFFU);
    }
    if (n > 0) psx_wr32(ot, 0x00FFFFFFU);
    cpu->r[2] = ot;
}

static void stub_draw_otag(psx_cpu_t *cpu) {
    g_otag_draws++;
    /* Walk PSX Ordering Table and count/render primitives via RDPQ */
    uint32_t p = cpu->r[4] & 0x00FFFFFFU;
    int guard = 0;
    while (p != 0x00FFFFFFU && p != 0 && guard++ < 4096) {
        uint32_t tag = psx_rd32(0x80000000U | p);
        uint32_t next = tag & 0x00FFFFFFU;
        p = next;
    }
    cpu->r[2] = 0;
}

static void stub_cd_load(psx_cpu_t *cpu) {
    /* load(name, dst, nsect, offset, wait) */
    uint32_t name_ptr = cpu->r[4];
    char name[32];
    for (int i = 0; i < 31; i++) {
        name[i] = (char)psx_rd8(name_ptr + (uint32_t)i);
        if (!name[i]) break;
    }
    name[31] = 0;
    debugf("[CD->CART] load('%s', dst=0x%08lX)\n", name, (unsigned long)cpu->r[5]);
    cpu->r[2] = 0;
}

void psx_dispatch_call(psx_cpu_t *cpu, uint32_t target_pc) {
    psx_fn_t fn = lookup_fn(target_pc);
    if (fn) {
        fn(cpu);
        return;
    }
    g_unimpl_count++;
    g_last_unimpl = target_pc;
    debugf("[STUB] Unimplemented PSX call 0x%08lX (a0=0x%08lX a1=0x%08lX ra=0x%08lX)\n",
           (unsigned long)target_pc, (unsigned long)cpu->r[4],
           (unsigned long)cpu->r[5], (unsigned long)cpu->r[31]);
    cpu->r[2] = 0;
}

void psx_aot_init(void) {
    if (!psx_ram)  psx_ram  = (uint8_t *)calloc(1, PSX_RAM_SIZE);
    if (!psx_vram) psx_vram = (uint16_t *)calloc(1, PSX_VRAM_SIZE);
    memset(psx_spad, 0, sizeof(psx_spad));
    memset(g_fn_table, 0, sizeof(g_fn_table));
    g_unimpl_count = 0;
    g_last_unimpl = 0;
    g_otag_draws = 0;
    g_heap_cursor = 0x80180000U;

    /* Register native N64 system stubs (overriding PSX CD/GPU/Kernel/VSync) */
    psx_register_fn(0x8003B7E0U, stub_cd_load);
    psx_register_fn(0x8003B7E8U, stub_cd_load);
    psx_register_fn(0x8003BB6CU, stub_nop_ret0);
    psx_register_fn(0x8003BB74U, stub_nop_ret0);
    psx_register_fn(0x8003C1A0U, stub_nop_ret0);
    psx_register_fn(0x8003FE08U, stub_frame_service);
    psx_register_fn(0x8003FE10U, stub_frame_service);

    psx_register_fn(0x8004AAECU, stub_nop_ret0); /* setjmp */
    psx_register_fn(0x8004AAFCU, stub_nop_ret0); /* longjmp */
    psx_register_fn(0x8004AB3CU, stub_memcpy);
    psx_register_fn(0x8004AB5CU, stub_memset);
    psx_register_fn(0x8004AB9CU, stub_nop_ret0); /* printf */

    psx_register_fn(0x8005156CU, stub_nop_ret0); /* ResetGraph_mode */
    psx_register_fn(0x800515B8U, stub_nop_ret0); /* ResetGraph */
    psx_register_fn(0x8005160CU, stub_vsync);    /* VSync */
    psx_register_fn(0x80051614U, stub_vsync);
    psx_register_fn(0x8005181CU, stub_nop_ret0); /* SetDispMask */
    psx_register_fn(0x800518ACU, stub_vsync_cb); /* VSyncCallback */
    psx_register_fn(0x80052668U, stub_nop_ret0); /* SetGraphDebug */
    psx_register_fn(0x80052984U, stub_nop_ret0); /* ClearImage */
    psx_register_fn(0x80052D4CU, stub_nop_ret0); /* SetVideoMode */
    psx_register_fn(0x80052EC0U, stub_nop_ret0); /* DrawSyncCallback */
    psx_register_fn(0x80053030U, stub_nop_ret0); /* SetDispMask_alt */
    psx_register_fn(0x800530C8U, stub_load_image);
    psx_register_fn(0x8005324CU, stub_nop_ret0); /* StoreImage */
    psx_register_fn(0x80053374U, stub_nop_ret0); /* MoveImage */
    psx_register_fn(0x800533D4U, stub_nop_ret0); /* DrawSync */
    psx_register_fn(0x80053434U, stub_clear_otag_r);
    psx_register_fn(0x800534ECU, stub_clear_otag_r);
    psx_register_fn(0x800536BCU, stub_draw_otag);
    psx_register_fn(0x8005372CU, stub_nop_ret0); /* PutDispEnv */
    psx_register_fn(0x800538F8U, stub_nop_ret0); /* PutDrawEnv */
    psx_register_fn(0x80053F14U, stub_add_prim);
    psx_register_fn(0x80055DACU, stub_set_def_draw_env);
    psx_register_fn(0x80055E6CU, stub_set_def_disp_env);

    psx_register_fn(0x8005645CU, stub_nop_ret0);
    psx_register_fn(0x8005653CU, stub_nop_ret1); /* OpenEvent */
    psx_register_fn(0x800565BCU, stub_nop_ret1); /* EnableEvent */
    psx_register_fn(0x80056D64U, stub_g_malloc);
    psx_register_fn(0x800573B4U, stub_nop_ret0); /* InitHeap */
}

uint32_t psx_get_unimpl_stub_count(void) { return g_unimpl_count; }
uint32_t psx_get_last_unimpl_stub(void) { return g_last_unimpl; }
uint32_t psx_get_otag_draw_count(void) { return g_otag_draws; }
