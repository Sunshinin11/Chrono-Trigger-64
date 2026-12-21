#include <math.h>
#include "hal_native_rt.h"
#include "../psx_lz16.h"
#include <libdragon.h>
#include <string.h>
#include <stdio.h>
#include <dlfcn.h>

ct_state_t g_ct;
uint32_t   g_ct_dbg_frames;
uint8_t    g_ct_active_ovl = CT_OVL_NONE;
uint8_t    g_ct_pending_ovl = CT_OVL_NONE;
#define MCLOG(n) do { extern uint32_t g_ct_dbg_frames; static int mcn_; if (g_ct_dbg_frames > 1200 && mcn_ < 150) { mcn_++; debugf("[MC] %s a0=%u ra=%08X F=%lu chan=%u state=%u\n", n, (unsigned)r[4], (unsigned)r[31], (unsigned long)g_ct_dbg_frames, (unsigned)ct_rd32(0x800ACEA0U), (unsigned)ct_rd32(0x800ACEA4U)); } } while (0)
extern void (*g_ct_ovl_dispatch)(uint32_t addr);
static void *s_ovl_handle;
static uint32_t s_mc_cmd;
static uint32_t s_tim_ptr;

/* Troca o overlay nativo: devolve a RAM do anterior e carrega o DSO do novo da ROM. So ocorre na proxima chamada
 * para codigo de overlay (nunca no meio de uma funcao do overlay antigo, cujo codigo na PSX tambem foi sobrescrito). */
void ct_ovl_swap(void) {
    static const char *const path[] = { NULL, "rom:/novl/kok.dso", "rom:/novl/minigame.dso", "rom:/novl/movie.dso",
                                        "rom:/novl/mc_read.dso", "rom:/novl/menu.dso", "rom:/novl/kaz.dso" };
    static const char *const sym[] = { NULL, "kok_dispatch", "minigame_dispatch", "movie_dispatch",
                                       "mc_read_dispatch", "menu_dispatch", "kaz_dispatch" };
    uint8_t id = g_ct_pending_ovl;
    g_ct_ovl_dispatch = NULL;
    if (s_ovl_handle) { dlclose(s_ovl_handle); s_ovl_handle = NULL; }
    g_ct_active_ovl = id;
    if (id == CT_OVL_NONE || id >= sizeof(path) / sizeof(path[0])) return;
    s_ovl_handle = dlopen(path[id], RTLD_LOCAL);
    if (!s_ovl_handle) { debugf("[OVL] dlopen falhou: %s (%s)\n", path[id], dlerror()); return; }
    g_ct_ovl_dispatch = (void (*)(uint32_t))dlsym(s_ovl_handle, sym[id]);
    if (!g_ct_ovl_dispatch) debugf("[OVL] dlsym falhou: %s (%s)\n", sym[id], dlerror());
    else debugf("[OVL] overlay %u carregado, dispatch=%p\n", (unsigned)id, (void *)g_ct_ovl_dispatch);
}
ct_regs_t  g_ct_regs;
uint8_t    g_ct_ram[CT_RAM_SIZE] __attribute__((aligned(16)));
uint8_t    g_ct_scratch[0x400];

static uint32_t s_heap_ptr = 0x80160000U;
static uint32_t s_frame_t0 = 0;
static uint32_t s_draw_us  = 0;
static uint16_t s_cur_tpage = 0;
static uint32_t s_vsync_cb = 0;   /* callback registrado com VSyncCallback */
static int      s_in_vsync_cb = 0;

/* Implemented in generated slus_native.c / kok_native.c */
extern void ct_indirect_dispatch(uint32_t addr);
extern void slus_fn_80035E98(void);

#define MAX_JMPBUFS 8
static ct_jmpbuf_t s_jmpbufs[MAX_JMPBUFS];

ct_jmpbuf_t *ct_get_jmpbuf(uint32_t psx_addr) {
    for (int i = 0; i < MAX_JMPBUFS; i++) {
        if (s_jmpbufs[i].in_use && s_jmpbufs[i].psx_addr == psx_addr)
            return &s_jmpbufs[i];
    }
    for (int i = 0; i < MAX_JMPBUFS; i++) {
        if (!s_jmpbufs[i].in_use) {
            s_jmpbufs[i].in_use = 1;
            s_jmpbufs[i].psx_addr = psx_addr;
            return &s_jmpbufs[i];
        }
    }
    s_jmpbufs[0].psx_addr = psx_addr;
    return &s_jmpbufs[0];
}

void ct_longjmp(uint32_t psx_addr, int val) {
    for (int i = 0; i < MAX_JMPBUFS; i++) {
        if (s_jmpbufs[i].in_use && s_jmpbufs[i].psx_addr == psx_addr) {
            longjmp(s_jmpbufs[i].jb, val ? val : 1);
        }
    }
    debugf("[NATIVE_RT] longjmp unknown buf 0x%08lX\n", (unsigned long)psx_addr);
}

static uint32_t fnv1a_wram(void) {
    uint32_t h = 2166136261U;
    for (uint32_t i = 0; i < CT_WRAM_SIZE; i += 4) {
        uint32_t w = *(const uint32_t *)(CT_WRAM_PTR + i);
        h ^= w;
        h *= 16777619U;
    }
    return h;
}

#ifdef CT_DIAG_OT
static uint32_t s_ot_calls, s_ot_nodes, s_ot_codes[256], s_ot_skipped, s_ot_steps, s_ot_safety;
static void ot_diag_dump(void) {
    debugf("[OT_DIAG] calls=%lu nodes_len>0=%lu last_steps=%lu safety_hits=%lu\n", (unsigned long)s_ot_calls, (unsigned long)s_ot_nodes, (unsigned long)s_ot_steps, (unsigned long)s_ot_safety);
    for (int i = 0; i < 256; i++)
        if (s_ot_codes[i]) debugf("[OT_DIAG]   code 0x%02X: %lu\n", i, (unsigned long)s_ot_codes[i]);
}
#endif
static void ot_submit_and_draw(uint32_t ot_addr) {
#ifdef CT_DIAG_RDP
    uint32_t _t0 = TICKS_READ();
#endif
    ct_spu_update();
#ifdef CT_DIAG_RDP
    uint32_t _t1 = TICKS_READ();
#endif
    hal_gfx_begin_frame();
#ifdef CT_DIAG_OT
    s_ot_calls++;
    if ((s_ot_calls % 120) == 1) { debugf("[OT_DIAG] ot=0x%08lX first=0x%08lX\n", (unsigned long)ot_addr, (unsigned long)ct_rd32(ot_addr)); ot_diag_dump(); }
#endif

    uint32_t cur = ot_addr;
    int safety = 0;
    int z = 0;
#ifdef CT_DEV_PADSEQ
    uint32_t _sig = 0;   /* dev: assinatura da cena (so medicao) */
#endif
    while (cur != 0 && (cur & 0x00FFFFFFU) != 0x00FFFFFFU && safety < 4096) {
        uint32_t tag = ct_rd32(cur);
        uint32_t next = tag & 0x00FFFFFFU;
        uint32_t len = tag >> 24;
        if (len > 0) {
            uint32_t code_w = ct_rd32(cur + 4);
            uint8_t code = (uint8_t)(code_w >> 24);
#ifdef CT_DEV_PADSEQ
            _sig = _sig * 31u + code * 7u + len;
#endif
#ifdef CT_DIAG_OT
            s_ot_nodes++; s_ot_codes[code]++;
#endif
#ifndef CT_DIAG_PRIM_MAX
#define CT_DIAG_PRIM_MAX 90
#endif
#ifndef CT_DIAG_PRIM_FRAME
#define CT_DIAG_PRIM_FRAME 1100
#endif
#ifdef CT_DIAG_PRIM
            { extern uint32_t g_ct_dbg_frames; static int dbgn; static int fc; static uint32_t lastot; if (ot_addr != lastot) { fc++; lastot = ot_addr; }
              if (g_ct_dbg_frames == CT_DIAG_PRIM_FRAME && dbgn++ < CT_DIAG_PRIM_MAX) debugf("[PRIM] f=%d code=%02X len=%u w1=%08lX w2=%08lX w3=%08lX w4=%08lX w5=%08lX\n", fc, code, (unsigned)len, (unsigned long)ct_rd32(cur+8), (unsigned long)ct_rd32(cur+12), (unsigned long)ct_rd32(cur+16), (unsigned long)ct_rd32(cur+20), (unsigned long)ct_rd32(cur+24)); }
#endif
#ifdef CT_DIAG_QUAD
            if ((code & 0xFC) == 0x2C) { extern uint32_t g_ct_dbg_frames; static int qn;
              if (g_ct_dbg_frames >= 300 && g_ct_dbg_frames <= 1150 && (g_ct_dbg_frames % 10) == 0 && qn < 400) { qn++;
                uint32_t v0 = ct_rd32(cur+8), v1 = ct_rd32(cur+16), v2 = ct_rd32(cur+24), v3 = ct_rd32(cur+32);
                debugf("[QUAD] F=%lu c=%02X (%d,%d) (%d,%d) (%d,%d) (%d,%d) tp=%04lX cl=%04lX uv=%02X,%02X %02X,%02X %02X,%02X %02X,%02X\n", (unsigned long)g_ct_dbg_frames, code,
                  (int16_t)v0, (int16_t)(v0>>16), (int16_t)v1, (int16_t)(v1>>16), (int16_t)v2, (int16_t)(v2>>16), (int16_t)v3, (int16_t)(v3>>16),
                  (unsigned long)(ct_rd32(cur+20)>>16), (unsigned long)(ct_rd32(cur+12)>>16),
                  (unsigned)(ct_rd32(cur+12)&0xFF),(unsigned)((ct_rd32(cur+12)>>8)&0xFF),(unsigned)(ct_rd32(cur+20)&0xFF),(unsigned)((ct_rd32(cur+20)>>8)&0xFF),(unsigned)(ct_rd32(cur+28)&0xFF),(unsigned)((ct_rd32(cur+28)>>8)&0xFF),(unsigned)(ct_rd32(cur+36)&0xFF),(unsigned)((ct_rd32(cur+36)>>8)&0xFF)); } }
#endif
#ifdef CT_DIAG_STK
            if (code == 0x2F && 0) { g_stk_lo = (cur & 0x1FFFFFFFu) | 0x80000000u; g_stk_hi = g_stk_lo + 36; debugf("[STK] watch %08lX\n", (unsigned long)g_stk_lo); }
#endif
            uint8_t r = (uint8_t)(code_w & 0xFF);
            uint8_t g = (uint8_t)((code_w >> 8) & 0xFF);
            uint8_t b = (uint8_t)((code_w >> 16) & 0xFF);
            int semi = (code & 0x02) ? 1 : 0;

            if ((code & 0xFC) == 0x64 || (code & 0xFC) == 0x74 || (code & 0xFC) == 0x7C) {
                /* SPRT / SPRT_8 / SPRT_16 */
                uint32_t xy = ct_rd32(cur + 8);
                int16_t x = (int16_t)(xy & 0xFFFF);
                int16_t y = (int16_t)(xy >> 16);
                uint32_t uvc = ct_rd32(cur + 12);
                uint8_t u = (uint8_t)(uvc & 0xFF);
                uint8_t v = (uint8_t)((uvc >> 8) & 0xFF);
                uint16_t clut = (uint16_t)(uvc >> 16);
                int16_t w = 8, h = 8;
                if ((code & 0xFC) == 0x7C) { w = 16; h = 16; }
                else if ((code & 0xFC) == 0x64 && len >= 4) {
                    uint32_t wh = ct_rd32(cur + 16);
                    w = (int16_t)(wh & 0xFFFF);
                    h = (int16_t)(wh >> 16);
                }
                hal_gfx_draw_sprt(x, y, u, v, w, h, s_cur_tpage, clut, r, g, b, semi, z);
            } else if ((code & 0xFC) == 0x60) {
                /* TILE */
                uint32_t xy = ct_rd32(cur + 8);
                int16_t x = (int16_t)(xy & 0xFFFF);
                int16_t y = (int16_t)(xy >> 16);
                uint32_t wh = ct_rd32(cur + 12);
                int16_t w = (int16_t)(wh & 0xFFFF);
                int16_t h = (int16_t)(wh >> 16);
                hal_gfx_draw_tile(x, y, w, h, r, g, b, semi ? (1 | (int)(s_cur_tpage << 8)) : 0, z);
            } else if ((code & 0xFC) == 0x2C) {
                /* POLY_FT4 */
                uint32_t xy0 = ct_rd32(cur + 8);
                int16_t x0 = (int16_t)(xy0 & 0xFFFF);
                int16_t y0 = (int16_t)(xy0 >> 16);
                uint32_t uvc0 = ct_rd32(cur + 12);
                uint8_t u0 = (uint8_t)(uvc0 & 0xFF);
                uint8_t v0 = (uint8_t)((uvc0 >> 8) & 0xFF);
                uint16_t clut = (uint16_t)(uvc0 >> 16);
                uint32_t uvc1 = ct_rd32(cur + 20);
                uint16_t tpage = (uint16_t)(uvc1 >> 16);
                uint32_t xy3 = ct_rd32(cur + 32);
                int16_t x3 = (int16_t)(xy3 & 0xFFFF);
                int16_t y3 = (int16_t)(xy3 >> 16);
                int16_t x1 = (int16_t)(ct_rd32(cur + 16) & 0xFFFF), y1 = (int16_t)(ct_rd32(cur + 16) >> 16);
                int16_t x2 = (int16_t)(ct_rd32(cur + 24) & 0xFFFF), y2 = (int16_t)(ct_rd32(cur + 24) >> 16);
                if (x0 == x2 && x1 == x3 && y0 == y1 && y2 == y3 && x3 > x0 && y3 > y0) {
                    hal_gfx_draw_sprt(x0, y0, u0, v0, x3 - x0, y3 - y0, tpage, clut, r, g, b, semi, z);
                } else {
                    /* quadrilatero girado/escalado (ex.: pendulo do titulo, modo 7): textura real */
                    int16_t qxy[8] = { x0, y0, x1, y1, x2, y2, x3, y3 };
                    uint8_t quv[8] = { u0, v0, (uint8_t)(uvc1 & 0xFF), (uint8_t)((uvc1 >> 8) & 0xFF),
                                       (uint8_t)(ct_rd32(cur + 28) & 0xFF), (uint8_t)((ct_rd32(cur + 28) >> 8) & 0xFF),
                                       (uint8_t)(ct_rd32(cur + 36) & 0xFF), (uint8_t)((ct_rd32(cur + 36) >> 8) & 0xFF) };
                    hal_gfx_draw_tquad(qxy, quv, tpage, clut, r, g, b, semi, z);
                }
            } else if ((code & 0xFC) == 0x20 || (code & 0xFC) == 0x28 || (code & 0xFC) == 0x30 || (code & 0xFC) == 0x38) {
                /* POLY_F3/F4/G3/G4 (sem textura) */
                int gouraud = ((code & 0xFC) >= 0x30);
                int nv = (((code & 0xFC) == 0x28) || ((code & 0xFC) == 0x38)) ? 4 : 3;
                int16_t xy[8]; uint8_t rgb[12];
                for (int k = 0; k < nv; k++) {
                    uint32_t cw = gouraud ? ct_rd32(cur + 4 + 8 * k) : code_w;
                    uint32_t pw = gouraud ? ct_rd32(cur + 8 + 8 * k) : ct_rd32(cur + 8 + 4 * k);
                    rgb[k * 3] = (uint8_t)(cw & 0xFF); rgb[k * 3 + 1] = (uint8_t)((cw >> 8) & 0xFF); rgb[k * 3 + 2] = (uint8_t)((cw >> 16) & 0xFF);
                    xy[k * 2] = (int16_t)(pw & 0xFFFF); xy[k * 2 + 1] = (int16_t)(pw >> 16);
                }
                hal_gfx_draw_poly(nv, xy, rgb, s_cur_tpage, semi, z);
            } else if (code == 0xE4) {
                /* area de desenho: largura 256 (campo, esticada para 320) ou 320 (logo, titulo, menus) */
                uint32_t wpx = (code_w & 0x3FFU) + 1U;
                hal_gfx_set_xscale(wpx >= 300U ? 1.0f : 320.0f / (float)wpx);
            } else if (code == 0xE5) {
#ifdef CT_DIAG_STK
                { static int n5; if (n5++ < 40) debugf("[E5] F=%lu x=%d y=%d\n", (unsigned long)g_ct_dbg_frames, (int)((int32_t)(code_w << 21) >> 21), (int)((int32_t)(code_w << 10) >> 21)); }
#endif
            } else if (code == 0xE1) {
                /* DR_MODE / DR_TPAGE */
                s_cur_tpage = (uint16_t)(code_w & 0xFFFF);
            }
            z++;
        }
        if (next == 0 || next == 0x00FFFFFFU) break;
        cur = 0x80000000U | next;
        safety++;
    }

#ifdef CT_DIAG_OT
#ifdef CT_DEV_PADSEQ
    { extern uint32_t g_ct_dbg_sig; if (safety > 20) g_ct_dbg_sig = _sig; }
#endif
    s_ot_steps = (uint32_t)safety; if (safety >= 4096) s_ot_safety++;
#endif
#ifdef CT_DIAG_RDP
    uint32_t _t2 = TICKS_READ();
#endif
    hal_gfx_end_frame();
    s_draw_us = hal_gfx_last_draw_us();
#ifdef CT_DIAG_RDP
    { static uint32_t k; if ((++k % 60) == 0) debugf("[OTT] spu=%lu walk=%lu end=%lu us\n", (unsigned long)((_t1-_t0)/47), (unsigned long)((_t2-_t1)/47), (unsigned long)((TICKS_READ()-_t2)/47)); }
#endif
}

static int s_kok_trace = 0;

#ifdef CT_DIAG_MEMCOUNT
uint32_t g_ct_n_rd, g_ct_n_wr;
/* microbench da traducao de endereco: ct_rd32 (mascara+compara+bswap) x leitura direta de uint32 nativo */
void ct_membench(void) {
    enum { N = 2000000 };
    volatile uint32_t sink = 0; uint32_t a = 0, b = 0, t0, t1, t2;
    uint32_t sn_rd = g_ct_n_rd, sn_wr = g_ct_n_wr;
    t0 = TICKS_READ();
    for (uint32_t i = 0; i < N; i++) a += ct_rd32(0x80010000U + ((i & 0xFFFU) * 4U));
    t1 = TICKS_READ();
    const uint32_t *raw = (const uint32_t *)&g_ct_ram[0x10000];
    for (uint32_t i = 0; i < N; i++) { g_ct_n_rd++; b += raw[i & 0xFFFU]; }
    t2 = TICKS_READ();
    g_ct_n_rd = sn_rd; g_ct_n_wr = sn_wr;
    sink = a + b;
    debugf("[MEMBENCH] ct_rd32=%.2f ns/acesso  direto=%.2f ns/acesso (%u ticks/%u)\n", (double)(t1 - t0) * 1000.0 / 46.875 / N, (double)(t2 - t1) * 1000.0 / 46.875 / N, (unsigned)(t1 - t0), (unsigned)(t2 - t1));
}
#endif

#ifdef CT_DIAG_UNRES
static struct { uint32_t addr, n, ra; } s_unres_tab[64];
void ct_unres_dump(void) {
    for (int i = 0; i < 64; i++)
        if (s_unres_tab[i].n > 100)
            debugf("[UNRES_TOP] 0x%08lX n=%lu ra=0x%08lX\n", (unsigned long)s_unres_tab[i].addr,
                   (unsigned long)s_unres_tab[i].n, (unsigned long)s_unres_tab[i].ra);
}
#endif
void ct_endclamp(uint32_t a0, uint32_t a1) {
    if (a1 != 0x8002E309U) return;
    uint16_t p = (uint16_t)ct_rd16(a0), e = (uint16_t)ct_rd16(a1), d = (uint16_t)(p - e);
    if (d != 0 && d <= 16) { ct_wr16(a0, e);
#ifdef CT_DIAG_CMP
        debugf("[ENDCLAMP] ptr=%04X -> end=%04X\n", (unsigned)p, (unsigned)e);
#endif
    }
}

void ct_rom_trace(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t s4, uint32_t ra) {
    debugf("[ROMREQ] a0=%08lX a1=%08lX a2=%08lX a3=%08lX sp16=%08lX ra=%08lX F=%lu\n", (unsigned long)a0, (unsigned long)a1, (unsigned long)a2, (unsigned long)a3, (unsigned long)s4, (unsigned long)ra, (unsigned long)g_ct_dbg_frames);
}

void ct_cmp_trace(uint32_t a0, uint32_t a1) {
    static int n;
    if (g_ct_dbg_frames >= 2000 && a1 == 0x8002E309U && n < 400) { n++;
        debugf("[CMP] #%d ptr=%04X end=%04X F=%lu\n", n, (unsigned)ct_rd16(a0), (unsigned)ct_rd16(a1), (unsigned long)g_ct_dbg_frames); }
#ifdef CT_DIAG_FREEZE
    if (g_ct_dbg_frames >= 2000 && a1 == 0x8002E309U) { static int fz; if (ct_rd16(a1) == 0x153FU && ++fz == 1) { debugf("[FREEZE] congelado na chamada 30 da comparacao\n"); data_cache_hit_writeback_invalidate(g_ct_ram, 0x200000); data_cache_hit_writeback_invalidate(&g_ct_regs, sizeof(g_ct_regs)); data_cache_hit_writeback_invalidate(&g_ct, sizeof(g_ct)); data_cache_hit_writeback_invalidate(g_ct_scratch, 0x400); debugf("[FREEZE] cache gravado\n"); for (;;) {} } }
#endif
}

void ct_loop_tick(uint32_t pc) {
    static uint32_t n;
    if ((++n & 0x1FFFFFU) == 0) debugf("[LOOP] pc=0x%08lX n=%lu frames=%lu t=%lu ms\n", (unsigned long)pc, (unsigned long)n, (unsigned long)g_ct_dbg_frames, (unsigned long)get_ticks_ms());
    if ((n & 0x1FFFFFU) == 0) { debugf("[PPU]"); for (uint32_t i = 0; i < 0x40; i++) debugf("%s%02X", (i & 15) ? "" : " ", (unsigned)ct_rd8(0x80030100U + i)); debugf("\n"); }
    if ((n & 0x1FFFFFU) == 0)
        debugf("[LOOP2] s2=%08lX s3=%08lX s1=%08lX cnt=%02X f=%02X sp28=%04X end=%04X src0=%02X%02X%02X%02X%02X%02X%02X%02X d=%02X%02X%02X%02X\n", (unsigned long)g_ct_regs.r[18], (unsigned long)g_ct_regs.r[19], (unsigned long)g_ct_regs.r[17],
               (unsigned)ct_rd8(0x8002E30BU), (unsigned)ct_rd8(0x1F8003D3U | 0x80000000U), (unsigned)ct_rd16(g_ct_regs.r[29] + 28U), (unsigned)ct_rd16(0x8002E309U),
               (unsigned)ct_rd8(g_ct_regs.r[19]),(unsigned)ct_rd8(g_ct_regs.r[19]+1),(unsigned)ct_rd8(g_ct_regs.r[19]+2),(unsigned)ct_rd8(g_ct_regs.r[19]+3),(unsigned)ct_rd8(g_ct_regs.r[19]+4),(unsigned)ct_rd8(g_ct_regs.r[19]+5),(unsigned)ct_rd8(g_ct_regs.r[19]+6),(unsigned)ct_rd8(g_ct_regs.r[19]+7),
               (unsigned)ct_rd8(0x8002E305U),(unsigned)ct_rd8(0x8002E306U),(unsigned)ct_rd8(0x8002E307U),(unsigned)ct_rd8(0x8002E308U));
}

void ct_unresolved_call(uint32_t addr) {
#ifdef CT_DIAG_UNRES
    for (int i = 0; i < 64; i++) {
        if (s_unres_tab[i].n == 0) { s_unres_tab[i].addr = addr; s_unres_tab[i].ra = g_ct_regs.r[31]; }
        if (s_unres_tab[i].addr == addr) { s_unres_tab[i].n++; break; }
    }
#endif
    static uint32_t s_seen[256]; static int s_nseen, s_unres;
    int known = 0;
    for (int i = 0; i < s_nseen; i++) if (s_seen[i] == addr) { known = 1; break; }
    if (!known && s_nseen < 256) {
        s_seen[s_nseen++] = addr; s_unres++;
        debugf("[UNRESOLVED #%d] target=0x%08lX ra=0x%08lX a0=0x%08lX a1=0x%08lX a2=0x%08lX sp=0x%08lX\n",
               s_unres, (unsigned long)addr, (unsigned long)g_ct_regs.r[31],
               (unsigned long)g_ct_regs.r[4], (unsigned long)g_ct_regs.r[5], (unsigned long)g_ct_regs.r[6],
               (unsigned long)g_ct_regs.r[29]);
    }
}

/* origem: 0x800534EC (SLUS PsyQ) ClearOTag(ot, n) - chamada direta (sem despacho por endereco) */
void ct_psyq_ClearOTag(void) {
    uint32_t *r = g_ct_regs.r;
 /* ClearOTag(ot, n) */
            uint32_t ot = r[4];
            uint32_t n = r[5];
            if (r[4] != 0 && n > 0 && n < 8192) {
                for (uint32_t i = 0; i < n; i++) {
                    uint32_t next = (i + 1 < n) ? ((ot + (i + 1) * 4) & 0x00FFFFFFU) : 0x00FFFFFFU;
                    ct_wr32(ot + i * 4, next);
                }
            }
            r[2] = ot;
}

/* origem: 0x80055F0C (SLUS PsyQ) AddPrim(ot_entry, prim) - chamada direta (sem despacho por endereco) */
void ct_psyq_AddPrim(void) {
    uint32_t *r = g_ct_regs.r;
 /* AddPrim(ot_entry, prim) */
            uint32_t ot_entry = r[4];
            uint32_t prim = r[5];
            uint32_t old_next = ct_rd32(ot_entry) & 0x00FFFFFFU;
            uint32_t prim_hdr = ct_rd32(prim) & 0xFF000000U;
            ct_wr32(prim, prim_hdr | old_next);
            ct_wr32(ot_entry, prim & 0x00FFFFFFU);
            r[2] = 0;
}

/* origem: 0x80053F14 (SLUS PsyQ) SetDrawArea(prim, rect) - chamada direta (sem despacho por endereco) */
void ct_psyq_SetDrawArea(void) {
    uint32_t *r = g_ct_regs.r;
 /* SetDrawArea(prim, rect) */
            uint32_t p = r[4], rc = r[5];
            int16_t x = (int16_t)ct_rd16(rc + 0), y = (int16_t)ct_rd16(rc + 2);
            int16_t w = (int16_t)ct_rd16(rc + 4), h = (int16_t)ct_rd16(rc + 6);
            ct_wr8(p + 3, 2);
            ct_wr32(p + 4, 0xE3000000U | (((uint32_t)y & 0x3FFU) << 10) | ((uint32_t)x & 0x3FFU));
            ct_wr32(p + 8, 0xE4000000U | (((uint32_t)(y + h - 1) & 0x3FFU) << 10) | ((uint32_t)(x + w - 1) & 0x3FFU));
            r[2] = 0;
}

/* origem: 0x80055EAC (SLUS PsyQ) GetTPage - chamada direta (sem despacho por endereco) */
void ct_psyq_GetTPage(void) {
    uint32_t *r = g_ct_regs.r;
 /* GetTPage */
            uint32_t tp = r[4] & 3U, abr = r[5] & 3U, x = r[6], y = r[7];
            r[2] = ((tp << 7) | (abr << 5) | ((y & 0x100U) >> 4) | ((x >> 6) & 0xFU)) & 0xFFFFU;
}

/* origem: 0x80055FDC (SLUS PsyQ) SetSemiTrans - chamada direta (sem despacho por endereco) */
void ct_psyq_SetSemiTrans(void) {
    uint32_t *r = g_ct_regs.r;
 /* SetSemiTrans */
            uint8_t c = (uint8_t)ct_rd8(r[4] + 7);
            if (r[5]) c |= 2; else c &= (uint8_t)~2;
            ct_wr8(r[4] + 7, c);
}

#ifdef CT_DIAG_CALLS
static struct { uint32_t addr, n; } s_call_tab[256];
void ct_calls_dump(void);
static void ct_calls_note(uint32_t addr) {
    { extern uint32_t g_ct_dbg_frames; if (g_ct_dbg_frames < 420 || g_ct_dbg_frames >= 600) return; }
    { static uint32_t tot; if ((++tot % 3000000U) == 0) ct_calls_dump(); }
    for (int i = 0; i < 256; i++) {
        if (s_call_tab[i].n == 0) s_call_tab[i].addr = addr;
        if (s_call_tab[i].addr == addr) { s_call_tab[i].n++; return; }
    }
}
void ct_calls_dump(void) {
    for (int i = 0; i < 256; i++)
        if (s_call_tab[i].n > 50) debugf("[CALLS] 0x%08lX n=%lu\n", (unsigned long)s_call_tab[i].addr, (unsigned long)s_call_tab[i].n);
}
#endif
/* origem: 0x8003FE10 (SLUS/PsyQ)  - chamada direta */
void ct_psyq_8003FE10(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    r[2] = 0;
}

/* origem: 0x8004AAFC (SLUS/PsyQ) longjmp - chamada direta */
void ct_psyq_8004AAFC(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    /* longjmp */
            ct_longjmp(r[4], (int)r[5]);
}

/* origem: 0x8004AB3C (SLUS/PsyQ) memcpy(dst, src, n) - chamada direta */
void ct_psyq_8004AB3C(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    { /* memcpy(dst, src, n) */
            uint8_t *d = ct_ptr(r[4]);
            const uint8_t *s = ct_ptr(r[5]);
            uint32_t n = r[6];
            if (d && s && n > 0) memmove(d, s, n);
            r[2] = r[4];
            }
}

/* origem: 0x8004AB5C (SLUS/PsyQ) memset(dst, c, n) - chamada direta */
void ct_psyq_8004AB5C(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    { /* memset(dst, c, n) */
            uint8_t *d = ct_ptr(r[4]);
            if (d && r[6] > 0) memset(d, (int)(r[5] & 0xFF), r[6]);
            r[2] = r[4];
            }
}

/* origem: 0x8004AB1C (SLUS/PsyQ) strcpy - chamada direta */
void ct_psyq_8004AB1C(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    { /* strcpy */
            char *d = (char *)ct_ptr(r[4]);
            const char *s = (const char *)ct_ptr(r[5]);
            if (d && s) strcpy(d, s);
            r[2] = r[4];
            }
}

/* origem: 0x8004AB0C (SLUS/PsyQ) strcmp - chamada direta */
void ct_psyq_8004AB0C(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    { /* strcmp */
            const char *a = (const char *)ct_ptr(r[4]);
            const char *b = (const char *)ct_ptr(r[5]);
            r[2] = (a && b) ? (uint32_t)strcmp(a, b) : 0;
            }
}

/* origem: 0x8004AB9C (SLUS/PsyQ) printf - chamada direta */
void ct_psyq_8004AB9C(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    /* printf */
            r[2] = 0;
}

/* origem: 0x800492EC (SLUS/PsyQ) SPU/CD - chamada direta */
void ct_psyq_800492EC(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    /* SPU/CD */
            r[2] = 0;
}

/* origem: 0x80050E0C (SLUS/PsyQ) CdSync -> CdlComplete - chamada direta */
void ct_psyq_80050E0C(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    /* CdSync -> CdlComplete */
            if (r[5]) ct_wr8(r[5], 0x02U);
            r[2] = 2U;
}

/* origem: 0x800515B8 (SLUS/PsyQ) PadRead - chamada direta */
void ct_psyq_800515B8(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    /* PadRead */
            r[2] = hal_pad_read(0);
}

/* origem: 0x80053030 (SLUS/PsyQ)  - chamada direta */
void ct_psyq_80053030(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    hal_gfx_set_disp_mask((int)r[4]);
            r[2] = r[4];
}

/* origem: 0x800518AC (SLUS/PsyQ) VSyncCallback(fn) - chamada direta */
void ct_psyq_800518AC(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    /* VSyncCallback(fn) */
            r[2] = s_vsync_cb;   /* devolve o callback anterior (o MC_READ o restaura ao sair) */
            s_vsync_cb = r[4];
}

/* origem: 0x8005324C (SLUS/PsyQ) ClearImage(rect, r, g, b) - chamada direta */
void ct_psyq_8005324C(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    /* ClearImage(rect, r, g, b) */
            hal_gfx_clear_screen((uint8_t)r[5], (uint8_t)r[6], (uint8_t)r[7]);
            r[2] = 0;
}

/* origem: 0x800533D4 (SLUS/PsyQ) StoreImage(rect, dst) - chamada direta */
void ct_psyq_800533D4(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    { /* StoreImage(rect, dst) */
            int16_t sx = (int16_t)ct_rd16(r[4] + 0), sy = (int16_t)ct_rd16(r[4] + 2);
            int16_t sw = (int16_t)ct_rd16(r[4] + 4), sh = (int16_t)ct_rd16(r[4] + 6);
            uint8_t *dst = (uint8_t *)ct_ptr(r[5]);
            if (dst && sw > 0 && sh > 0) hal_gfx_store_vram(sx, sy, sw, sh, dst);
            r[2] = 0;
            }
}

/* origem: 0x80053434 (SLUS/PsyQ) MoveImage(rect, dx, dy) - chamada direta */
void ct_psyq_80053434(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    { /* MoveImage(rect, dx, dy) */
            hal_gfx_move_vram((int16_t)ct_rd16(r[4]), (int16_t)ct_rd16(r[4] + 2), (int16_t)ct_rd16(r[4] + 4),
                              (int16_t)ct_rd16(r[4] + 6), (int16_t)r[5], (int16_t)r[6]);
            r[2] = 0;
            }
}

/* origem: 0x8004CF00 (SLUS/PsyQ) MemCardExist - chamada direta */
void ct_psyq_8004CF00(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    MCLOG("Exist"); s_mc_cmd = 1; r[2] = 1;
}

/* origem: 0x8004CFFC (SLUS/PsyQ) MemCardAccept - chamada direta */
void ct_psyq_8004CFFC(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    MCLOG("Accept"); s_mc_cmd = 2; r[2] = 1;
}

/* origem: 0x8004C09C (SLUS/PsyQ)  - chamada direta */
void ct_psyq_8004C09C(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    MCLOG("FileOp"); s_mc_cmd = 3; r[2] = 1;
}

/* origem: 0x8004BD8C (SLUS/PsyQ) Close/Stop - chamada direta */
void ct_psyq_8004BD8C(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    r[2] = 1;
}

/* origem: 0x8004CDE4 (SLUS/PsyQ) MemCardSync(mode, &cmds, &rslt) - chamada direta */
void ct_psyq_8004CDE4(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    {                                                   /* MemCardSync(mode, &cmds, &rslt) */
            uint32_t cmd = s_mc_cmd ? s_mc_cmd : 1U;
            { static int mcn; if (cmd != 1U || mcn < 3) { mcn++; debugf("[MC] sync cmd=%u ra=%08X F=%lu state=%u\n", (unsigned)cmd, (unsigned)r[31], (unsigned long)g_ct_dbg_frames, (unsigned)ct_rd32(0x800ACEA4U)); } }
            if (r[5]) ct_wr32(r[5], cmd);
            static int s_mc_new = 0;
            if (r[6]) { static int s_first_poll = 1; if (r[4] == 1U && s_first_poll) { s_first_poll = 0; ct_wr32(r[6], 3U); } else ct_wr32(r[6], (cmd == 3U) ? 5U : 0U); }
            (void)s_mc_new;
            if (cmd == 1U && r[4] == 1U) s_mc_new = 0;
            s_mc_cmd = 0;
            r[2] = 1;
            }
}

/* origem: 0x8004AB4C (SLUS/PsyQ) BIOS A0:2A memcpy(dst, src, n) - chamada direta */
void ct_psyq_8004AB4C(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    { /* BIOS A0:2A memcpy(dst, src, n) */
            if (r[6] && ct_ptr(r[4]) && ct_ptr(r[5])) memmove(ct_ptr(r[4]), ct_ptr(r[5]), r[6]);
            r[2] = r[4];
            }
}

/* origem: 0x8004A52C (SLUS/PsyQ) origem: 0x8004A52C (SLUS) - GPU: faixa de exibicao X/Y no bloco interno [0x800597C4]+384/386 - chamada direta */
void ct_psyq_8004A52C(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    { /* origem: 0x8004A52C (SLUS) - GPU: faixa de exibicao X/Y no bloco interno [0x800597C4]+384/386 */
            uint32_t b = ct_rd32(0x800597C4U);
            ct_wr16(b + 384U, (uint16_t)(r[4] & 0x7FFFU));
            ct_wr16(b + 386U, (uint16_t)(r[5] & 0x7FFFU));
            }
}

/* origem: 0x8004A8CC (SLUS/PsyQ) origem: 0x8004A8CC (SLUS) - GPU: offset de exibicao em +388/390 e copia em 0x8005976C - chamada direta */
void ct_psyq_8004A8CC(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    { /* origem: 0x8004A8CC (SLUS) - GPU: offset de exibicao em +388/390 e copia em 0x8005976C */
            uint32_t b = ct_rd32(0x800597C4U);
            ct_wr16(b + 388U, (uint16_t)r[4]);
            ct_wr16(b + 390U, (uint16_t)r[5]);
            ct_wr16(0x8005976CU, (uint16_t)r[4]);
            ct_wr16(0x8005976EU, (uint16_t)r[5]);
            }
}

/* origem: 0x8004A8FC (SLUS/PsyQ)  - chamada direta */
void ct_psyq_8004A8FC(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    /* origem: 0x8004A8FC (SLUS) - monta pacote de comando do GPU (area de desenho) e envia por 0x8004894C:
                           * hardware do PSX; o N64 recebe as areas por PutDispEnv/SetDrawEnv na HAL grafica. Sem efeito em RAM do jogo. */
}

/* origem: 0x8005124C (SLUS/PsyQ) origem: 0x8005124C (SLUS) - espera do GPU (0x80050564) e retorna 1 - chamada direta */
void ct_psyq_8005124C(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    /* origem: 0x8005124C (SLUS) - espera do GPU (0x80050564) e retorna 1 */
            r[2] = 1U;
}

/* origem: 0x80050FC8 (SLUS/PsyQ) origem: 0x80050FC8 (SLUS) - CdControl: comando no controlador de CD; o CD vem do DFS (hal_cd_dfs), retorno 1 = aceito - chamada direta */
void ct_psyq_80050FC8(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    /* origem: 0x80050FC8 (SLUS) - CdControl: comando no controlador de CD; o CD vem do DFS (hal_cd_dfs), retorno 1 = aceito */
            r[2] = 1U;
}

/* origem: 0x8004B4CC (SLUS/PsyQ) origem: 0x8004B4CC (SLUS) - reset/init do controlador de CD (registradores/interrupcao): hardware, substituido por DFS - chamada direta */
void ct_psyq_8004B4CC(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    /* origem: 0x8004B4CC (SLUS) - reset/init do controlador de CD (registradores/interrupcao): hardware, substituido por DFS */
            r[2] = 0U;
}

/* origem: 0x8004B958 (SLUS/PsyQ) origem: 0x8004B958 (SLUS) - estado da fila de CD em 0x800A9A80 (campos traduzidos; o resto e interrupcao de hardware) - chamada direta */
void ct_psyq_8004B958(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    { /* origem: 0x8004B958 (SLUS) - estado da fila de CD em 0x800A9A80 (campos traduzidos; o resto e interrupcao de hardware) */
            uint32_t s0 = 0x800A9A80U;
            ct_wr32(s0 + 12U, 0); ct_wr32(s0 + 68U, 0);
            ct_wr32(s0 + 0U, 0); ct_wr32(s0 + 4U, 0); ct_wr32(s0 + 8U, 0);
            ct_wr32(s0 + 84U, 0);
            ct_wr32(s0 + 20U, 0xFFFFFFFFU);
            ct_wr32(s0 + 76U, 1); ct_wr32(s0 + 72U, 1);
            ct_wr32(s0 + 80U, ct_rd32(s0 + 84U));
            }
}

#ifdef CT_DIAG_SLOW
static void ct_native_call_impl(uint32_t addr);
void ct_native_call(uint32_t addr) {
    uint32_t t0 = TICKS_READ();
    ct_native_call_impl(addr);
    uint32_t dt = TICKS_READ() - t0;
    static int n;
    extern uint32_t g_ct_dbg_frames; if (g_ct_dbg_frames > 250 && dt > TICKS_FROM_US(3000) && n < 40) { n++; debugf("[SLOW] %08lX %lu us ra=%08lX\n", (unsigned long)addr, (unsigned long)(dt / 47), (unsigned long)g_ct_regs.r[31]); }
}
static void ct_native_call_impl(uint32_t addr) {
#elif defined(CT_DIAG_PROF)
static void ct_native_call_impl(uint32_t addr);
static struct { uint32_t a, n; uint64_t t; } s_pf[512];
void ct_native_call(uint32_t addr) {
    extern uint32_t g_ct_dbg_frames;
    uint32_t t0 = TICKS_READ();
    ct_native_call_impl(addr);
    if (g_ct_dbg_frames > 300) {
        uint32_t h = (addr * 2654435761u) >> 23;
        while (s_pf[h].a && s_pf[h].a != addr) h = (h + 1) & 511;
        s_pf[h].a = addr; s_pf[h].n++; s_pf[h].t += TICKS_READ() - t0;
        static uint32_t k; if (addr == 0x800536BCU && (++k % 40) == 0) {
            for (int j = 0; j < 8; j++) { int b = -1; uint64_t bt = 0; for (int i = 0; i < 512; i++) if (s_pf[i].t > bt) { bt = s_pf[i].t; b = i; }
                if (b < 0) { break; }
                debugf("[PROF] %08lX n=%lu t=%lu us\n", (unsigned long)s_pf[b].a, (unsigned long)s_pf[b].n, (unsigned long)(s_pf[b].t / 47)); s_pf[b].t = 0; }
            for (int i = 0; i < 512; i++) { s_pf[i].t = 0; s_pf[i].n = 0; }
            debugf("[PROF] ----\n");
        }
    }
}
static void ct_native_call_impl(uint32_t addr) {
#else
void ct_native_call(uint32_t addr) {
#endif
    uint32_t *r = g_ct_regs.r;
#ifdef CT_DIAG_UNIQ
    { static uint32_t seen[512]; static int ns; extern uint32_t g_ct_dbg_frames;
      if (g_ct_dbg_frames > 600) { int f = 0; for (int i = 0; i < ns; i++) if (seen[i] == addr) { f = 1; break; }
        if (!f && ns < 512) { seen[ns++] = addr; debugf("[UNIQ] %08lX ra=%08lX a0=%lX a1=%lX\n", (unsigned long)addr, (unsigned long)r[31], (unsigned long)r[4], (unsigned long)r[5]); } } }
#endif
#ifdef CT_DIAG_CALLS
    ct_calls_note(addr);
#endif
#ifdef CT_DIAG_SPU
    if (addr >= 0x80047F3CU && addr < 0x8004A000U) {
        static int n; if (n < 400) { n++;
            debugf("[SPU] %08lX ra=%08lX a=%lX,%lX,%lX,%lX\n", (unsigned long)addr, (unsigned long)r[31], (unsigned long)r[4], (unsigned long)r[5], (unsigned long)r[6], (unsigned long)r[7]); }
    }
#endif
    if (s_kok_trace > 0 && s_kok_trace <= 40) {
        s_kok_trace++;
        debugf("[KOK_CALL #%d] 0x%08lX ra=0x%08lX a0=0x%08lX a1=0x%08lX\n",
               s_kok_trace - 1, (unsigned long)addr, (unsigned long)r[31], (unsigned long)r[4], (unsigned long)r[5]);
    }
    switch (addr) {
        case 0x800A0C50U: /* MOVIE.BIN: tocar filme N (a0 = indice da tabela) - player nativo, ver hal_fmv.c */
            ct_fmv_play(r[4] & 0xFFFFU);
            r[2] = 0;
            break;
        case 0x8003B7E0U: /* cd_load(path, dst, nsect, off_sect) */
        case 0x8003B7E8U: {
            const char *path = (const char *)ct_ptr(r[4]);
            uint32_t dst_addr = r[5];
            if (dst_addr == 0) { dst_addr = s_heap_ptr; s_heap_ptr += 64 * 1024; }
            uint8_t *dst = ct_ptr(dst_addr);
            int32_t nsect = (int32_t)r[6];
            int32_t off_sect = (int32_t)r[7];
            int got = (path && dst) ? hal_cd_load_sectors(path, dst, nsect, off_sect) : -1;
            debugf("[HAL_CD] '%s' -> 0x%08lX nsect=%ld off=%ld got=%d ra=0x%08lX\n",
                   path ? path : "(null)", (unsigned long)dst_addr, (long)nsect, (long)off_sect, got, (unsigned long)r[31]);
            if (path && got >= 0) {
                if (strstr(path, "MINIGAME.BIN")) g_ct_pending_ovl = CT_OVL_MINIGAME;
                else if (strstr(path, "MOVIE.BIN")) g_ct_pending_ovl = CT_OVL_MOVIE;
                else if (strstr(path, "KOK.BIN")) g_ct_pending_ovl = CT_OVL_KOK;
                else if (strstr(path, "MC_READ")) g_ct_pending_ovl = CT_OVL_MC_READ;
                else if (strstr(path, "MENU.BIN")) g_ct_pending_ovl = CT_OVL_MENU;
                else if (strstr(path, "KAZ.BIN")) g_ct_pending_ovl = CT_OVL_KAZ;
            }
            if (path && strstr(path, "ROM.BIN")) s_kok_trace = 1;
            r[2] = dst_addr;
            break;
        }
        case 0x8003BB2CU: /* cd_wait_idle */
        case 0x8003BB6CU:
        case 0x8003BB74U:
        case 0x8003C1A0U: /* cd_busy */
        case 0x8003C1A8U:
        case 0x8003FD34U: /* cd_stop_stream */
        case 0x8003FE08U: /* frame_service */
        case 0x8003FE10U: ct_psyq_8003FE10(); break;
        case 0x8004AAFCU: ct_psyq_8004AAFC(); break;
        case 0x8004AB2CU: /* memmove */
        case 0x8004AB3CU: ct_psyq_8004AB3C(); break;
        case 0x8004AB5CU: ct_psyq_8004AB5C(); break;
        case 0x8004AB1CU: ct_psyq_8004AB1C(); break;
        case 0x8004AB0CU: ct_psyq_8004AB0C(); break;
        case 0x8004AB9CU: ct_psyq_8004AB9C(); break;
        case 0x8005156CU: case 0x8005187CU: case 0x800522B0U: /* SetDispMask etc. */
        case 0x80052D4CU: case 0x80052EC0U:                   /* SetVideoMode/DrawSyncCallback */
        case 0x800530C8U:                                     /* DrawSync */
        case 0x8005372CU: case 0x800538F8U: {                 /* PutDispEnv / PutDrawEnv: RECT {x,y,w,h} em +0 */
#ifdef CT_DIAG_ENV
            { static int en; if (g_ct_dbg_frames >= 300 && en < 40) { en++; debugf("[ENV] %s F=%lu clip=%d,%d,%d,%d ofs=%d,%d tw=%d,%d,%d,%d tp=%04X rest=%08lX %08lX\n", addr == 0x800538F8U ? "draw" : "disp", (unsigned long)g_ct_dbg_frames,
                (int16_t)ct_rd16(r[4]), (int16_t)ct_rd16(r[4]+2), (int16_t)ct_rd16(r[4]+4), (int16_t)ct_rd16(r[4]+6), (int16_t)ct_rd16(r[4]+8), (int16_t)ct_rd16(r[4]+10),
                (int16_t)ct_rd16(r[4]+12), (int16_t)ct_rd16(r[4]+14), (int16_t)ct_rd16(r[4]+16), (int16_t)ct_rd16(r[4]+18), (unsigned)ct_rd16(r[4]+20), (unsigned long)ct_rd32(r[4]+24), (unsigned long)ct_rd32(r[4]+28)); } }
#endif
            uint32_t wpx = ct_rd16(r[4] + 4);
            if (wpx >= 200U && wpx <= 640U) hal_gfx_set_xscale(wpx >= 300U ? 1.0f : 320.0f / (float)wpx);
            r[2] = 0;
            break;
        }
        case 0x8005640CU: case 0x800573B4U: case 0x80057CDCU: /* InitHeap etc. */
        case 0x80050DECU: case 0x80050E4CU: case 0x80050E6CU: case 0x80050E8CU: case 0x800513BCU:
        case 0x80047F3CU: case 0x8004826CU: case 0x8004846CU: case 0x80048E1CU: case 0x80048E6CU:
        case 0x800492ECU: case 0x8004944CU: case 0x800494ACU: case 0x80049B0CU: ct_psyq_800492EC(); break;
        case 0x8005645CU: case 0x8005647CU: case 0x800564BCU: case 0x8005651CU:
        case 0x8005652CU: case 0x8005653CU: case 0x8004E50CU: case 0x8005649CU: case 0x800564ACU:
            r[2] = 1;
            break;
        case 0x80050E0CU: ct_psyq_80050E0C(); break;
        case 0x800565BCU: /* GetSp */
            r[2] = r[29];
            break;
        case 0x800515B8U: ct_psyq_800515B8(); break;
        case 0x8005181CU: /* ResetGraph */
        case 0x80053030U: ct_psyq_80053030(); break;
        case 0x800518ACU: ct_psyq_800518AC(); break;
        case 0x8005160CU: /* VSync(mode) */
        case 0x80051614U: {
            int mode = (int)r[4];
            if (mode == 1 || mode < 0) {   /* so consulta o contador de quadros */
                r[2] = ct_rd32(0x8005B6A4U);
                break;
            }
            (void)hal_vsync(mode);
            {
                uint32_t now = get_ticks_us();
                uint32_t total = (s_frame_t0 != 0) ? (now - s_frame_t0) : 0;
                uint32_t wait_us = hal_gfx_last_wait_us();
                uint32_t active = (total > wait_us) ? (total - wait_us) : 0;
                uint32_t logic = (active > s_draw_us) ? (active - s_draw_us) : active;
                if (s_frame_t0 != 0) {
                    hal_diag_update(logic, s_draw_us);
                    if ((g_hal_diag.frames % 60) == 0) {
                        g_hal_diag.wram_hash = fnv1a_wram();
                        hal_diag_print();
#ifdef CT_DIAG_MEMCOUNT
                        { extern void ct_membench(void); static int mb; debugf("[MEMCOUNT] rd=%lu wr=%lu (acumulado)\n", (unsigned long)g_ct_n_rd, (unsigned long)g_ct_n_wr); g_ct_n_rd = g_ct_n_wr = 0; if (!mb++) ct_membench(); }
#endif
#ifdef CT_DIAG_CALLS
                        if (g_hal_diag.frames % 600 == 0) { extern void ct_calls_dump(void); ct_calls_dump(); }
#endif
#ifdef CT_DIAG_UNRES
                        if (g_hal_diag.frames % 600 == 0) { extern void ct_unres_dump(void); ct_unres_dump(); }
#endif
                    }
                }
                s_frame_t0 = get_ticks_us();
                s_draw_us = 0;
            }
            /* contador de quadros do PsyQ (le-se com VSync(-1)) */
            uint32_t vc = ct_rd32(0x8005B6A4U) + 1U;
            ct_wr32(0x8005B6A4U, vc);
            /* callback de VSync do jogo (equivale a interrupcao de vblank) */
            if (s_vsync_cb && !s_in_vsync_cb) {
                s_in_vsync_cb = 1;
                ct_regs_t saved = g_ct_regs;
                g_ct_regs.r[29] -= 256U;
                ct_indirect_dispatch(s_vsync_cb);
                g_ct_regs = saved;
                s_in_vsync_cb = 0;
            }
            /* estado do controle na memoria do jogo (mascara SNES) */
            uint16_t snes = hal_pad_read_snes();
            ct_wr16(0x8002E0F0U, snes);
            ct_wr8(0x8002E0F6U, (uint8_t)(snes >> 8));
            ct_wr16(0x80032218U, snes);
            r[2] = vc;
            break;
        }

        case 0x8005324CU: ct_psyq_8005324C(); break;
        case 0x800533D4U: case 0x800558D0U: ct_psyq_800533D4(); break;
        case 0x80053374U: case 0x800557E4U: { /* LoadImage(rect_addr, src_addr); 0x800557E4 = variante com espera */
            int16_t vx = (int16_t)ct_rd16(r[4] + 0);
            int16_t vy = (int16_t)ct_rd16(r[4] + 2);
            int16_t vw = (int16_t)ct_rd16(r[4] + 4);
            int16_t vh = (int16_t)ct_rd16(r[4] + 6);
            const uint8_t *src = ct_ptr(r[5]);
#ifdef CT_DIAG_LOADIMG
            debugf("[LI] x=%d y=%d w=%d h=%d src=%08lX ra=%08lX d=%08lX\n", vx, vy, vw, vh, (unsigned long)r[5], (unsigned long)r[31], src ? (unsigned long)ct_rd32(r[5]) : 0UL);
#endif
            if (vw > 0 && vh > 0 && vx >= 0 && vy >= 0 && vx + vw <= 1024 && vy + vh <= 512) {
                if (src) hal_gfx_load_vram(vx, vy, vw, vh, src);
            }
            r[2] = 0;
            break;
        }
        case 0x80053434U: ct_psyq_80053434(); break;
        case 0x800534ECU: ct_psyq_ClearOTag(); break;
        case 0x80055F8CU: /* setaddr(prim, addr): so o encadeamento (24 bits baixos) */
            ct_wr32(r[4], (ct_rd32(r[4]) & 0xFF000000U) | (r[5] & 0x00FFFFFFU));
            break;
        case 0x80055FBCU: /* termPrim(prim): fim de lista da OT */
            ct_wr32(r[4], ct_rd32(r[4]) | 0x00FFFFFFU);
            break;
        case 0x800532DCU: { /* ClearImage(rect, r, g, b): preenche o retangulo da VRAM */
            int16_t vx = (int16_t)ct_rd16(r[4] + 0), vy = (int16_t)ct_rd16(r[4] + 2);
            int16_t vw = (int16_t)ct_rd16(r[4] + 4), vh = (int16_t)ct_rd16(r[4] + 6);
            if (vw > 0 && vh > 0 && vx >= 0 && vy >= 0 && vx + vw <= 1024 && vy + vh <= 512) {
                static uint8_t row[2048];
                uint16_t px = (uint16_t)(((r[5] & 0xFFU) >> 3) | (((r[6] & 0xFFU) >> 3) << 5) | (((r[7] & 0xFFU) >> 3) << 10));
                for (int i = 0; i < vw; i++) { row[i * 2] = (uint8_t)(px & 0xFF); row[i * 2 + 1] = (uint8_t)(px >> 8); }
                for (int y = 0; y < vh; y++) hal_gfx_load_vram(vx, vy + y, vw, 1, row);
            }
            r[2] = 0;
            break;
        }
        case 0x80055F0CU: ct_psyq_AddPrim(); break;
        case 0x80053F14U: ct_psyq_SetDrawArea(); break;
        case 0x80055DACU: case 0x80055E6CU: { /* SetDefDrawEnv / SetDefDispEnv */
            uint32_t env = r[4];
            ct_wr16(env + 0, (uint16_t)r[5]);
            ct_wr16(env + 2, (uint16_t)r[6]);
            ct_wr16(env + 4, (uint16_t)r[7]);
            uint16_t hh = (uint16_t)ct_rd32(r[29] + 16);
            ct_wr16(env + 6, hh);
            if (addr == 0x80055DACU) {          /* DRAWENV (92 bytes), como a libgpu: ofs, tw, tpage, dtd, dfe, isbg, rgb */
                ct_wr16(env + 8, (uint16_t)r[5]); ct_wr16(env + 10, (uint16_t)r[6]);
                ct_wr16(env + 12, 0); ct_wr16(env + 14, 0); ct_wr16(env + 16, 0); ct_wr16(env + 18, 0);
                ct_wr16(env + 20, 0x000AU);
                ct_wr8(env + 22, 1);                     /* dtd */
                ct_wr8(env + 23, (hh < 288U) ? 0 : 1);   /* dfe */
                ct_wr8(env + 24, 0); ct_wr8(env + 25, 0); ct_wr8(env + 26, 0); ct_wr8(env + 27, 0);
            } else {                             /* DISPENV: screen={0,0,256,240}, isinter/isrgb24/pad = 0 */
                ct_wr16(env + 8, 0); ct_wr16(env + 10, 0); ct_wr16(env + 12, 256); ct_wr16(env + 14, 240);
                ct_wr8(env + 16, 0); ct_wr8(env + 17, 0); ct_wr8(env + 18, 0); ct_wr8(env + 19, 0);
            }
            r[2] = env;
            break;
        }
        case 0x80055EACU: ct_psyq_GetTPage(); break;
        case 0x80055EECU: /* GetClut */
            r[2] = ((r[5] << 6) | ((r[4] >> 4) & 0x3FU)) & 0xFFFFU;
            break;
        case 0x80055FDCU: ct_psyq_SetSemiTrans(); break;
        case 0x8005600CU: { /* SetShadeTex */
            uint8_t c = (uint8_t)ct_rd8(r[4] + 7);
            if (r[5]) c |= 1; else c &= (uint8_t)~1;
            ct_wr8(r[4] + 7, c);
            break;
        }
        case 0x8005605CU: ct_wr8(r[4] + 3, 9); ct_wr8(r[4] + 7, 0x2C); break; /* SetPolyFT4 */
        case 0x8005607CU: ct_wr8(r[4] + 3, 8); ct_wr8(r[4] + 7, 0x38); break; /* SetPolyG4 */
        case 0x800560BCU: ct_wr8(r[4] + 3, 4); ct_wr8(r[4] + 7, 0x64); break; /* SetSprt */
        case 0x800560DCU: ct_wr8(r[4] + 3, 3); ct_wr8(r[4] + 7, 0x60); break; /* SetTile */
        case 0x800561DCU: { /* SetDrawMode(p, dfe, dtd, tpage) */
        set_draw_mode:;
            uint32_t p = r[4];
            ct_wr8(p + 3, 2);
            ct_wr32(p + 4, 0xE1000000U | (r[7] & 0x1FFU) | (r[6] ? 0x200U : 0U) | (r[5] ? 0x400U : 0U));
            ct_wr32(p + 8, 0);
            break;
        }
        case 0x8005704CU: case 0x8005711CU: { /* 0x8005704C = rsin, 0x8005711C = rcos (pose de repouso do pendulo comprova) */
            float rad = (float)(int32_t)(r[4] & 0x0FFFU) * (6.28318530718f / 4096.0f);
            r[2] = (uint32_t)(int32_t)((addr == 0x8005704CU ? sinf(rad) : cosf(rad)) * 4096.0f);
#ifdef CT_DIAG_TRIG
            if (r[31] == 0x800C1D30U) { static int n; if (g_ct_dbg_frames >= 300 && g_ct_dbg_frames <= 1100 && (g_ct_dbg_frames % 20) == 0 && n < 120) { n++;
                debugf("[TRIG] F=%lu ang=%ld s3(x-scr)=%ld s8(y-scr)=%ld scrX=%ld objX=%ld objY=%ld scale=%ld div=%u\n", (unsigned long)g_ct_dbg_frames, (long)(int32_t)r[4],
                  (long)(int32_t)r[19], (long)(int32_t)r[30], (long)(int16_t)ct_rd16(0x80062658U), (long)(int16_t)ct_rd16(0x800F4EC8U), (long)(int16_t)ct_rd16(0x800F4ECAU), (long)(int16_t)ct_rd16(0x800F4DF0U), (unsigned)ct_rd16(0x800F4E78U));
                debugf("[TRIG2] shadow ea02..ea09=%02x %02x %02x %02x %02x %02x %02x %02x ppu 0105=%02x 010d..0114=%02x %02x %02x %02x %02x %02x %02x %02x 011a..0120=%02x %02x %02x %02x %02x %02x %02x\n",
                  (unsigned)ct_rd8(0x8002EA02U),(unsigned)ct_rd8(0x8002EA03U),(unsigned)ct_rd8(0x8002EA04U),(unsigned)ct_rd8(0x8002EA05U),(unsigned)ct_rd8(0x8002EA06U),(unsigned)ct_rd8(0x8002EA07U),(unsigned)ct_rd8(0x8002EA08U),(unsigned)ct_rd8(0x8002EA09U),
                  (unsigned)ct_rd8(0x80030105U),
                  (unsigned)ct_rd8(0x8003010DU),(unsigned)ct_rd8(0x8003010EU),(unsigned)ct_rd8(0x8003010FU),(unsigned)ct_rd8(0x80030110U),(unsigned)ct_rd8(0x80030111U),(unsigned)ct_rd8(0x80030112U),(unsigned)ct_rd8(0x80030113U),(unsigned)ct_rd8(0x80030114U),
                  (unsigned)ct_rd8(0x8003011AU),(unsigned)ct_rd8(0x8003011BU),(unsigned)ct_rd8(0x8003011CU),(unsigned)ct_rd8(0x8003011DU),(unsigned)ct_rd8(0x8003011EU),(unsigned)ct_rd8(0x8003011FU),(unsigned)ct_rd8(0x80030120U)); } }
#endif
            break;
        }
        case 0x80056F5CU: { /* ReadTIM(tim, out) */
            uint32_t a0 = r[4], a1 = r[5];
            uint32_t mode = ct_rd32(a0);
            ct_wr32(a1, mode);
            uint32_t cur = a0 + 4U;
            if (mode & 8U) {
                uint32_t csz = ct_rd32(cur);
                ct_wr32(a1 + 8, cur + 4U);
                ct_wr32(a1 + 4, cur + 12U);
                cur += csz;
            } else { ct_wr32(a1 + 8, 0); ct_wr32(a1 + 4, 0); }
            ct_wr32(a1 + 16, cur + 4U);
            ct_wr32(a1 + 12, cur + 12U);
            r[2] = mode;
            break;
        }
        case 0x800536BCU: { /* DrawOTag(ot) */
            { extern uint32_t g_ct_dbg_frames; g_ct_dbg_frames++;
#ifdef CT_DIAG_FNPROF
              if ((g_ct_dbg_frames % 40) == 0) ct_prof_dump();
#endif
            }
            static int s_ot = 0;
            if (s_ot < 5) {
                s_ot++;
                debugf("[DRAW_OT #%d] ot=0x%08lX\n", s_ot, (unsigned long)r[4]);
            }
            ot_submit_and_draw(r[4]);
            r[2] = 0;
            break;
        }

        /* libmcrd (cartao de memoria): sem cartao. Cada comando conclui na hora com McErrCardNotExist (1);
         * a interface do jogo oferece seguir sem salvar. O save de verdade fica na SRAM (a fazer). */
        case 0x80055C4CU: { /* carrega pixels: (dados, modo, espera, x, y, largura_px, altura) */
            int mode = (int)r[5];
            int16_t x = (int16_t)r[7], y = (int16_t)ct_rd32(r[29] + 16);
            int32_t wpx = (int32_t)ct_rd32(r[29] + 20), h = (int16_t)ct_rd32(r[29] + 24);
            int32_t w = mode == 0 ? wpx / 4 : mode == 1 ? wpx / 2 : wpx;
            const uint8_t *src = ct_ptr(r[4]);
            if (src && w > 0 && h > 0 && x >= 0 && y >= 0 && x + w <= 1024 && y + h <= 512) hal_gfx_load_vram(x, y, (int)w, (int)h, src);
            r[2] = 0;
            break;
        }
        case 0x8005627CU: /* OpenTIM(addr) */
            s_tim_ptr = r[4];
            r[2] = 0;
            break;
        case 0x8005628CU: { /* ReadTIM(TIM_IMAGE *img): mode, crect, caddr, prect, paddr */
            uint32_t img = r[4], p = s_tim_ptr;
            if (!p || ct_rd32(p) != 0x10U) { r[2] = 0; break; }
            uint32_t flag = ct_rd32(p + 4);
            p += 8;
            ct_wr32(img, flag);
            if (flag & 8U) {
                ct_wr32(img + 4, p + 4); ct_wr32(img + 8, p + 12);
                p += ct_rd32(p);
            } else { ct_wr32(img + 4, 0); ct_wr32(img + 8, 0); }
            ct_wr32(img + 12, p + 4); ct_wr32(img + 16, p + 12);
            p += ct_rd32(p);
            s_tim_ptr = p;
            r[2] = p;
            break;
        }
        case 0x8004CF00U: ct_psyq_8004CF00(); break;
        case 0x8004CFFCU: ct_psyq_8004CFFC(); break;
        case 0x8004C09CU: case 0x8004CB74U: case 0x8004C224U: case 0x8004C268U: ct_psyq_8004C09C(); break;
        case 0x8004BD8CU: case 0x8004BA08U: ct_psyq_8004BD8C(); break;
        case 0x8004CDE4U: ct_psyq_8004CDE4(); break;
        case 0x8004AB4CU: ct_psyq_8004AB4C(); break;
        case 0x80056CFCU: /* bzero(p, n) */
            if (r[4] && r[5] && ct_ptr(r[4])) memset(ct_ptr(r[4]), 0, r[5]);
            break;
        case 0x80056E0CU: /* free(p): heap de incremento, nada a devolver */
            break;
        case 0x8005611CU: /* SetDrawMode (variante) */
            goto set_draw_mode;
        /* libgte: configuracao do GTE; o desenho 3D de menus ainda nao usa o GTE */
        case 0x8005754CU: case 0x8005756CU: case 0x800575FCU: case 0x800574CCU: case 0x800574FCU: case 0x8005752CU:
            break;
        case 0x80056D5CU:
        case 0x80056D64U: { /* malloc(size) */
            uint32_t sz = (r[4] + 15U) & ~15U;
            r[2] = s_heap_ptr;
            s_heap_ptr += sz;
            break;
        }

        /* ---- PsyQ que antes caia em ct_unresolved_call (so log): agora traduzidos (agente 1) ---- */
        case 0x8004A52CU: ct_psyq_8004A52C(); break;
        case 0x8004A8CCU: ct_psyq_8004A8CC(); break;
        case 0x8004A8FCU: ct_psyq_8004A8FC(); break;
        case 0x8005124CU: ct_psyq_8005124C(); break;
        case 0x80050FC8U: ct_psyq_80050FC8(); break;
        case 0x8004B4CCU: ct_psyq_8004B4CC(); break;
        case 0x8004B958U: ct_psyq_8004B958(); break;
        case 0x80057B0CU: { /* origem: 0x80057B0C (SLUS) - SpuSetCommonAttr: CD/EXT mix e reverb -> bits do SPUCNT (0x1F801DAA) */
            int a0 = (int8_t)r[4], a1 = (int8_t)r[5];
            uint32_t bit = 0; int on = (int8_t)r[6];
            if (a0 == 0) bit = (a1 == 0) ? 0x1U : (a1 == 1 ? 0x4U : 0U);       /* CDMIX / CDREV */
            else if (a0 == 1) bit = (a1 == 0) ? 0x2U : (a1 == 1 ? 0x8U : 0U);  /* EXTMIX / EXTREV */
            if (bit) {
                uint32_t c = ct_io_rd(0x1F801DAAU, 2);
                c = on ? (c | bit) : (c & ~bit);
                ct_io_wr(0x1F801DAAU, c, 2);
            }
            break;
        }
        case 0x80057BCCU: { /* origem: 0x80057BCC (SLUS) - SpuSetCommonAttr: volume CD (a0=0) / EXT (a0=1), limite 127, v*258 */
            int a0 = (int8_t)r[4]; int l = (int16_t)r[5], rr = (int16_t)r[6];
            if (l > 127) l = 127;
            if (rr > 127) rr = 127;
            uint32_t base = (a0 == 0) ? 0x1F801DB0U : (a0 == 1 ? 0x1F801DB4U : 0U);
            if (base) {
                ct_io_wr(base, (uint16_t)(l * 258), 2);
                ct_io_wr(base + 2U, (uint16_t)(rr * 258), 2);
            }
            break;
        }


        default: {
            if (addr >= 0x8009FC00U && addr < 0x80150000U) {
                static int s_ind_cnt = 0;
                if (s_ind_cnt < 25) {
                    s_ind_cnt++;
                    debugf("[KOK_IND #%d] 0x%08lX a0=0x%08lX\n", s_ind_cnt, (unsigned long)addr, (unsigned long)r[4]);
                }
            }
            if (addr >= 0x80034500U && addr < 0x80150000U) {
                ct_indirect_dispatch(addr);
            }
            break;
        }
    }
}

/* Entrada de desenvolvimento (so com -DCT_BOOT_FIELD): na primeira passada pelo despachante de
 * modos do SLUS, troca o modo para "campo" (1) e a localizacao para o quarto do Crono (0x0002).
 * Nao existe na build final: ali o jogo segue a sequencia real (logo, video, titulo, New Game). */
#ifndef CT_BOOT_MAP
#define CT_BOOT_MAP 0x0002   /* -DCT_BOOT_MAP=0xNNNN escolhe outro mapa (dev) */
#endif
#ifdef CT_DIAG_MODE
void ct_dev_log_mode(void) {   /* a cada passagem do despachante de modos do SLUS */
    static uint32_t last = 0xFFFFFFFFU; uint32_t m = ct_rd32(g_ct_regs.r[28]);
    if (m != last) { debugf("[MODE] %lu (gp=%08lX gp+176=%lu)\n", (unsigned long)m, (unsigned long)g_ct_regs.r[28], (unsigned long)ct_rd8(g_ct_regs.r[28] + 176)); last = m; }
    { static uint32_t n; if ((++n % 300U) == 1U) debugf("[MODE?] n=%lu m=%lu\n", (unsigned long)n, (unsigned long)m); }
}
#endif
void ct_dev_enter_field(void) {
    /* Dev-only: FMV (modo 255) ainda nao existe no N64; pula para o campo apos o init normal. */
    if (ct_rd32(g_ct_regs.r[28]) != 255U) return;
    ct_wr32(g_ct_regs.r[28], 1U);
    ct_wr16(0x8002E100U, (uint16_t)CT_BOOT_MAP);
    debugf("[DEV] CT_BOOT_FIELD: FMV pulada, entrando no campo (modo 1, mapa 0x%04X)\n", (unsigned)CT_BOOT_MAP);
}

void ct_native_init(void) {
    memset(&g_ct, 0, sizeof(g_ct));
    memset(&g_ct_regs, 0, sizeof(g_ct_regs));
    memset(g_ct_ram, 0, sizeof(g_ct_ram));
    memset(g_ct_scratch, 0, sizeof(g_ct_scratch));
    memset(s_jmpbufs, 0, sizeof(s_jmpbufs));
    hal_gfx_init();
    ct_spu_init();

    /* Load SLUS_013.63 rodata/data em 0x80034500 de g_ct_ram (skip 0x800 PSX-EXE header) */
    int fp = dfs_open("/disc/slus_013.63");
    if (fp >= 0) {
        uint32_t sz = (uint32_t)dfs_size(fp);
        if (sz > 0x800) {
            uint32_t body = sz - 0x800;
            if (body > 0x30000U) body = 0x30000U;
            dfs_seek(fp, 0x800, SEEK_SET);
            dfs_read(&g_ct_ram[0x34500U], 1, (int)body, fp);
        }
        dfs_close(fp);
    }
    /* PSX kernel patches initial SP word at 0x80035F48 */
    ct_st32_le(&g_ct_ram[0x35F48U], 0x001FFF00U);
    g_ct_regs.r[29] = 0x801FFF00U;
}

void ct_native_boot_kok_field(void) {
    ct_native_init();
    g_ct_pending_ovl = CT_OVL_KOK;
    debugf("[NATIVE] Booting SLUS -> KOK.BIN field natively (no psx_ram/psx_vram/DSO)\n");
    slus_fn_80035E98();
}

#ifdef CT_DIAG_FNPROF
static struct { uint32_t a, n; uint64_t t; } s_fp[1024];
static uint64_t s_fp_child[160]; static int s_fp_depth; static uint32_t s_fp_stk[160];
#ifdef CT_DIAG_STK
uint32_t g_stk_lo = 0x8002EA00u, g_stk_hi = 0x8002EA60u;
void ct_diag_stack(const char *tag, uint32_t addr, uint32_t v) {
    extern uint32_t g_ct_dbg_frames; static int n;
    if (!(addr >= 0x8002EA00U && addr < 0x8002EA08U && g_ct_dbg_frames < 330 && g_ct_dbg_frames > 301 && v != 0)) return;
    { uint32_t pc = ct_rd16(0x1F8003D0U); debugf("[SNES] pc=%04X bank=%02X P=%02X code:", (unsigned)pc, (unsigned)ct_rd8(0x1F8003D2U), (unsigned)ct_rd8(0x1F8003D3U)); for (int i = -8; i < 12; i++) debugf(" %02X", (unsigned)ct_rd8(0x8002E020U + pc + i)); debugf("\n"); }
    if (n++ >= 200) return;
    if (0) debugf("[VAL] F=%lu ofs62658=%04X 62660=%04X pos(4ec8+8,+a)=%04X,%04X v0=%08lX 4df0=%04X 4e78=%04X 59c8=%04X\n", (unsigned long)g_ct_dbg_frames, (unsigned)ct_rd16(0x80062658U), (unsigned)ct_rd16(0x80062660U), (unsigned)ct_rd16(0x800F4ED0U), (unsigned)ct_rd16(0x800F4ED2U), (unsigned long)ct_rd32(addr), (unsigned)ct_rd16(0x800F4DF0U), (unsigned)ct_rd16(0x800F4E78U), (unsigned)ct_rd16(0x800D59C8U));
    debugf("[STK] %s F=%lu a=%08lX v=%08lX:", tag, (unsigned long)g_ct_dbg_frames, (unsigned long)addr, (unsigned long)v);
    for (int i = s_fp_depth; i > 0 && i > s_fp_depth - 10; i--) debugf(" %08lX", (unsigned long)s_fp_stk[i]);
    debugf("\n");
}
#endif
#ifdef CT_DIAG_STK
#ifndef CT_DIAG_SNAP_SKIP
#define CT_DIAG_SNAP_SKIP 0
#endif
static int s_snap_state;   /* 0 aguardando, 1 snapshot feito (aguarda saida), 2 concluido */
static int s_snap_skip = CT_DIAG_SNAP_SKIP;
static void snap_dump(const char *tag) {
    data_cache_hit_writeback(g_ct_ram, sizeof g_ct_ram);
    data_cache_hit_writeback(g_ct_scratch, sizeof g_ct_scratch);
    data_cache_hit_writeback(&g_ct_regs, sizeof g_ct_regs);
    data_cache_hit_writeback(&g_ct, sizeof g_ct);
    debugf("[SNAP_%s] ram=%08lX scr=%08lX regs=%08lX ct=%08lX ctsz=%lu p=%02X\n", tag, (unsigned long)((uintptr_t)g_ct_ram & 0x1FFFFFFFu), (unsigned long)((uintptr_t)g_ct_scratch & 0x1FFFFFFFu), (unsigned long)((uintptr_t)&g_ct_regs & 0x1FFFFFFFu), (unsigned long)((uintptr_t)&g_ct & 0x1FFFFFFFu), (unsigned long)sizeof g_ct, (unsigned)g_ct.p);
    uint32_t t0 = TICKS_READ();
    while (TICKS_READ() - t0 < 120000000U) { }
}
#endif
ct_prof_guard_t ct_prof_enter(uint32_t addr) {
#ifdef CT_DIAG_STK
    { extern uint32_t g_ct_dbg_frames;
      if (addr == 0x800A2074U && s_snap_state == 0 && g_ct_dbg_frames >= 317 && s_snap_skip-- <= 0) { snap_dump("PRE"); s_snap_state = 1; } }
#endif
    if (s_fp_depth < 150) s_fp_depth++;
    s_fp_child[s_fp_depth] = 0; s_fp_stk[s_fp_depth] = addr;
    ct_prof_guard_t g = { addr, TICKS_READ() };
    return g;
}
void ct_prof_leave(ct_prof_guard_t *g) {
#ifdef CT_DIAG_STK
    if (g->addr == 0x800A2074U && s_snap_state == 1) { snap_dump("POS"); s_snap_state = 2; }
#endif
    extern uint32_t g_ct_dbg_frames;
    uint32_t dt = TICKS_READ() - g->t0;
    uint64_t self = dt > s_fp_child[s_fp_depth] ? dt - s_fp_child[s_fp_depth] : 0;
    if (s_fp_depth > 0) s_fp_depth--;
    s_fp_child[s_fp_depth] += dt;
    if (g_ct_dbg_frames > 300) {
        uint32_t h = (g->addr * 2654435761u) >> 22;
        while (s_fp[h].a && s_fp[h].a != g->addr) h = (h + 1) & 1023;
        s_fp[h].a = g->addr; s_fp[h].n++; s_fp[h].t += self;
    }
}
void ct_prof_dump(void) {
    for (int j = 0; j < 14; j++) {
        int b = -1; uint64_t bt = 0;
        for (int i = 0; i < 1024; i++) if (s_fp[i].t > bt) { bt = s_fp[i].t; b = i; }
        if (b < 0) break;
        debugf("[FNP] %08lX n=%lu self=%lu us\n", (unsigned long)s_fp[b].a, (unsigned long)s_fp[b].n, (unsigned long)(s_fp[b].t / 47));
        s_fp[b].t = 0;
    }
    for (int i = 0; i < 1024; i++) { s_fp[i].t = 0; s_fp[i].n = 0; }
    debugf("[FNP] ----\n");
}
#endif
