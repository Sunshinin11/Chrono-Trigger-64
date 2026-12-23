#include <math.h>
#include "hal.h"
#include "hal_native_rt.h"
#include "hal_psyq_direct.h"
#include "hal_mcard.h"
#include "../psx_lz16.h"
#include <libdragon.h>
#include <string.h>
#include <stdio.h>
#include <dlfcn.h>
#include <malloc.h>

ct_state_t g_ct;
uint32_t   g_ct_dbg_frames;
uint8_t    g_ct_active_ovl = CT_OVL_NONE;
uint8_t    g_ct_pending_ovl = CT_OVL_NONE;
extern void (*g_ct_ovl_dispatch)(uint32_t addr);
static void *s_ovl_handle;
/* Base do texto do overlay: a ordem do codigo dos DSO (tools/icache_layout) supoe o texto num endereco conhecido (cache de instrucoes de
 * mapeamento direto, 16 KiB). O dlopen poe o modulo onde o heap tem espaco (deterministico para um mesmo build); a ferramenta de calibracao
 * mede esse endereco e grava em dso_base.h (CT_DSO_BASE_X, modulo 16 KiB) e o enchimento correspondente no DSO (order/X_pad.S). Aqui so se confere:
 * se a base nao bater, o log avisa e a ordem do codigo continua correta, apenas fora de posicao (mais recargas de cache). */
#if !defined(CT_NO_DSO_PIN) && defined(__has_include)
#if __has_include("../../tools/icache_layout/order/dso_base.h")
#include "../../tools/icache_layout/order/dso_base.h"
#endif
#endif
static int32_t ct_dso_expect(uint8_t id)
{
    switch (id) {
#ifdef CT_DSO_BASE_KOK
    case 1: return CT_DSO_BASE_KOK;
#endif
#ifdef CT_DSO_BASE_KAZ
    case 6: return CT_DSO_BASE_KAZ;
#endif
    default: return -1;
    }
}

/* Troca o overlay nativo: devolve a RAM do anterior e carrega o DSO do novo da ROM. So ocorre na proxima chamada
 * para codigo de overlay (nunca no meio de uma funcao do overlay antigo, cujo codigo na PSX tambem foi sobrescrito). */
#ifndef CT_DIAG_SNAPN
#define CT_DIAG_SNAPN 1
#endif
#ifdef CT_DIAG_SNAPOVL   /* diagnostico: snapshot de RAM/regs na entrada do overlay CT_DIAG_SNAPOVL (para o Unicorn) */
static void ct_diag_snap_now(void) {
    data_cache_hit_writeback(g_ct_ram, sizeof g_ct_ram); data_cache_hit_writeback(g_ct_scratch, sizeof g_ct_scratch);
    data_cache_hit_writeback(&g_ct_regs, sizeof g_ct_regs); data_cache_hit_writeback(&g_ct, sizeof g_ct);
    debugf("[SNAP_PRE] ram=%08lX scr=%08lX regs=%08lX ct=%08lX ctsz=%lu p=%02X\n", (unsigned long)((uintptr_t)g_ct_ram & 0x1FFFFFFFu), (unsigned long)((uintptr_t)g_ct_scratch & 0x1FFFFFFFu), (unsigned long)((uintptr_t)&g_ct_regs & 0x1FFFFFFFu), (unsigned long)((uintptr_t)&g_ct & 0x1FFFFFFFu), (unsigned long)sizeof g_ct, (unsigned)g_ct.p);
    uint32_t t0 = TICKS_READ(); while (TICKS_READ() - t0 < 120000000U) { }
}
#endif
#ifndef CT_BALLAST_SIZE
#define CT_BALLAST_SIZE (72 * 1024)
#endif
void *g_ct_ballast;
void ct_ovl_swap(void) {
    static const char *const path[] = { NULL, "rom:/novl/kok.dso", "rom:/novl/minigame.dso", "rom:/novl/movie.dso",
                                        "rom:/novl/mc_read.dso", "rom:/novl/menu.dso", "rom:/novl/kaz.dso",
                                        "rom:/novl/mc_write.dso", "rom:/novl/mc_systm.dso",
                                        "rom:/novl/warp.dso", "rom:/novl/omake.dso", "rom:/novl/staff.dso", "rom:/novl/sysdemo.dso", "rom:/novl/btl.dso" };
    static const char *const sym[] = { NULL, "kok_dispatch", "minigame_dispatch", "movie_dispatch",
                                       "mc_read_dispatch", "menu_dispatch", "kaz_dispatch",
                                       "mc_write_dispatch", "mc_systm_dispatch",
                                       "warp_dispatch", "omake_dispatch", "staff_dispatch", "sysdemo_dispatch", "btl_dispatch" };
    uint8_t id = g_ct_pending_ovl;
    g_ct_ovl_dispatch = NULL;
    if (s_ovl_handle) { dlclose(s_ovl_handle); s_ovl_handle = NULL; }
    g_ct_active_ovl = id;
    if (id == CT_OVL_NONE || id >= sizeof(path) / sizeof(path[0])) return;
    { heap_stats_t hs; sys_get_heap_stats(&hs); struct mallinfo mi = mallinfo(); debugf("[OVL] f=%lu map=%04lX mode=%lu ra=%08lX antes do dlopen %s: heap total=%d usado=%d; arena=%d uordblks=%d fordblks=%d keepcost=%d\n", (unsigned long)g_ct_dbg_frames, (unsigned long)ct_rd16(0x8002E100U), (unsigned long)ct_rd32(g_ct_regs.r[28]), (unsigned long)g_ct_regs.r[31], path[id], hs.total, hs.used, mi.arena, mi.uordblks, mi.fordblks, mi.keepcost); }
    /* O DSO precisa do modulo residente + a tabela temporaria de relocacao ao mesmo tempo (kok: ~1,7 MB); a folga do heap e de ~0,1 MB.
     * Os caches/anel de textura do desenho (~832 KiB) sao devolvidos durante o dlopen e recriados depois (mesmo mecanismo do FMV). */
#ifdef CT_DIAG_OVLHEAP
    { extern void hal_gfx_diag_ptrs(void); hal_gfx_diag_ptrs(); }
#endif
    hal_gfx_suspend();
#ifdef CT_DIAG_HEAPLOG
    { extern void ct_heaplog_dump(uint32_t, uint32_t); ct_heaplog_dump(0x80300000U, 0x80900000U); }
#endif
#ifdef CT_DIAG_OVLHEAP
    {   /* percorre os chunks do dlmalloc (cabecalho: size com bit0 = chunk anterior em uso) e lista os em uso acima de 0x80560000 */
        extern void *sbrk(long); struct mallinfo m0 = mallinfo(); uint8_t *end = (uint8_t *)sbrk(0), *c = end - m0.arena;
        uint8_t *top = NULL; unsigned nused = 0;
        while (c + 16 < end) {
            uint32_t sz = *(uint32_t *)(c + 4) & ~7U; if (sz < 16 || c + sz > end) { debugf("[OVLHEAP] heap corrompido/fim em %p sz=%lu\n", c, (unsigned long)sz); break; }
            uint32_t nsz = (c + sz + 8 <= end) ? *(uint32_t *)(c + sz + 4) : 1U; int used = (nsz & 1U) != 0;
            if ((uintptr_t)c >= 0x80560000U && (used || sz > 100000U)) { debugf("[OVLHEAP] chunk %p +%lu %s\n", c, (unsigned long)sz, used ? "EM USO" : "livre"); nused++; }
            top = c; c += sz;
        }
        (void)top; (void)nused;
    }
    { uint32_t lo = 0, hi = 4U << 20; while (hi - lo > 4096) { uint32_t m = (lo + hi) / 2; void *volatile p = memalign(16, m); if (p) { *(volatile uint32_t *)p = 1; free(p); lo = m; } else hi = m; }
      void *volatile gp = memalign(16, 1800000); struct mallinfo mi2 = mallinfo(); debugf("[OVLHEAP] bloco de 1,8 MB em %p; g_ct_ram=%p framebuf?\n", gp, (void *)g_ct_ram); free(gp); debugf("[OVLHEAP] maior bloco livre ~%lu B; arena=%d uordblks=%d fordblks=%d\n", (unsigned long)lo, mi2.arena, mi2.uordblks, mi2.fordblks); }
#endif
    uint32_t t_dl0 = get_ticks_ms();
    s_ovl_handle = dlopen(path[id], RTLD_LOCAL);
    debugf("[OVL] dlopen %s levou %lu ms\n", path[id], (unsigned long)(get_ticks_ms() - t_dl0));
    hal_gfx_resume();
    { const int32_t ex = ct_dso_expect(id); if (ex >= 0 && s_ovl_handle) { const uint32_t pb = (uint32_t)(uintptr_t)((void **)s_ovl_handle)[10];   /* dso_module_t.prog_base */
        debugf("[OVL] overlay %u base do texto %08lX (esperado mod 16K %04X: %s)\n", (unsigned)id, (unsigned long)pb, (unsigned)ex, ((pb & 0x3FFFU) == (uint32_t)ex) ? "ok" : "DIFERENTE"); } }
    if (s_ovl_handle) {   /* um quadro de host do overlay antigo pode sobreviver a uma troca (entrada de batalha): o mesmo overlay precisa voltar ao MESMO endereco */
        static uint32_t last_base[16]; const uint32_t pb = (uint32_t)(uintptr_t)((void **)s_ovl_handle)[10];
        if (id < 16) { if (last_base[id] && last_base[id] != pb) debugf("[OVL] AVISO: overlay %u recarregado em %08lX (antes %08lX)\n", (unsigned)id, (unsigned long)pb, (unsigned long)last_base[id]); last_base[id] = pb; }
    }
    if (!s_ovl_handle) { debugf("[OVL] dlopen falhou: %s (%s)\n", path[id], dlerror()); return; }
    g_ct_ovl_dispatch = (void (*)(uint32_t))dlsym(s_ovl_handle, sym[id]);
    if (!g_ct_ovl_dispatch) debugf("[OVL] dlsym falhou: %s (%s)\n", sym[id], dlerror());
    else debugf("[OVL] overlay %u carregado, dispatch=%p\n", (unsigned)id, (void *)g_ct_ovl_dispatch);
#ifdef CT_DIAG_SNAPOVL
    { static int nth; if (id == CT_DIAG_SNAPOVL && ++nth == CT_DIAG_SNAPN) ct_diag_snap_now(); }
#endif
}
void ct_ovl_swap_if_pending(void) { if (g_ct_pending_ovl != g_ct_active_ovl) ct_ovl_swap(); }
ct_regs_t  g_ct_regs;
uint8_t    g_ct_ram[CT_RAM_SIZE] __attribute__((aligned(16)));
uint8_t    g_ct_scratch[0x404];
#if defined(CT_LAYOUT_PAD) && CT_LAYOUT_PAD > 0
/* so ajuste de posicao (cache de instrucoes/dados de mapeamento direto): desloca o fim do BSS e, com ele, a base dos overlays */
uint8_t    g_ct_layout_pad[CT_LAYOUT_PAD] __attribute__((used, aligned(32)));
#endif

uint32_t s_heap_ptr = 0x80160000U;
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

/* ---- copias em massa na ordem de bytes do PSX sobre a RAM em palavras nativas (ver hal_native_rt.h) ---- */
void ct_ram_read(void *dst, uint32_t addr, uint32_t n) {
    uint8_t *d = (uint8_t *)dst;
    if (n && (!CT_ISRAM(addr) || !CT_ISRAM(addr + n - 1U))) { while (n--) *d++ = (uint8_t)ct_rd8(addr++); return; }   /* scratchpad/IO */
    while (n && (addr & 3U)) { *d++ = *ct_rb(addr++); n--; }
    if (!((uintptr_t)d & 3U)) while (n >= 4) { *(uint32_t *)d = __builtin_bswap32(*ct_rw(addr)); d += 4; addr += 4; n -= 4; }
    while (n--) *d++ = *ct_rb(addr++);
}
void ct_ram_write(uint32_t addr, const void *src, uint32_t n) {
#ifdef CT_DIAG_MAPW
    if (addr <= 0x8002E100U && addr + n > 0x8002E100U) debugf("[MAPWR] ct_ram_write range %08lX n=%lu f=%lu ra=%08lX\n", (unsigned long)addr, (unsigned long)n, (unsigned long)g_ct_dbg_frames, (unsigned long)g_ct_regs.r[31]);
#endif
    const uint8_t *s = (const uint8_t *)src;
    if (n && (!CT_ISRAM(addr) || !CT_ISRAM(addr + n - 1U))) { while (n--) ct_wr8(addr++, *s++); return; }   /* scratchpad/IO */
    while (n && (addr & 3U)) { *ct_rb(addr++) = *s++; n--; }
    if (!((uintptr_t)s & 3U)) while (n >= 4) { *ct_rw(addr) = __builtin_bswap32(*(const uint32_t *)s); s += 4; addr += 4; n -= 4; }
    while (n--) *ct_rb(addr++) = *s++;
}
void ct_ram_move(uint32_t dst, uint32_t src, uint32_t n) {
#ifdef CT_DIAG_MAPW
    if (dst <= 0x8002E100U && dst + n > 0x8002E100U) debugf("[MAPWR] ct_ram_move range %08lX n=%lu f=%lu ra=%08lX\n", (unsigned long)dst, (unsigned long)n, (unsigned long)g_ct_dbg_frames, (unsigned long)g_ct_regs.r[31]);
#endif
    if (!n || dst == src) return;
    if (!CT_ISRAM(dst) || !CT_ISRAM(src) || !CT_ISRAM(dst + n - 1U) || !CT_ISRAM(src + n - 1U)) {   /* scratchpad/IO: byte a byte, sentido seguro */
        if (dst > src && dst < src + n) for (uint32_t i = n; i; i--) ct_wr8(dst + i - 1, (uint8_t)ct_rd8(src + i - 1));
        else for (uint32_t i = 0; i < n; i++) ct_wr8(dst + i, (uint8_t)ct_rd8(src + i));
        return;
    }
    int back = dst > src && dst < src + n;
    if (!((dst | src | n) & 3U)) {
        if (!back) for (uint32_t i = 0; i < n; i += 4) *ct_rw(dst + i) = *ct_rw(src + i);
        else for (uint32_t i = n; i; i -= 4) *ct_rw(dst + i - 4) = *ct_rw(src + i - 4);
    } else if (!back) for (uint32_t i = 0; i < n; i++) *ct_rb(dst + i) = *ct_rb(src + i);
    else for (uint32_t i = n; i; i--) *ct_rb(dst + i - 1) = *ct_rb(src + i - 1);
}
void ct_ram_fill(uint32_t dst, uint8_t c, uint32_t n) {
#ifdef CT_DIAG_MAPW
    if (dst <= 0x8002E100U && dst + n > 0x8002E100U) debugf("[MAPWR] ct_ram_fill range %08lX n=%lu f=%lu ra=%08lX\n", (unsigned long)dst, (unsigned long)n, (unsigned long)g_ct_dbg_frames, (unsigned long)g_ct_regs.r[31]);
#endif
    if (!CT_ISRAM(dst) || !CT_ISRAM(dst + n - 1U)) { for (uint32_t i = 0; i < n; i++) ct_wr8(dst + i, c); return; }
    while (n && (dst & 3U)) { *ct_rb(dst++) = c; n--; }
    uint32_t w = (uint32_t)c * 0x01010101U;
    while (n >= 4) { *ct_rw(dst) = w; dst += 4; n -= 4; }
    while (n--) *ct_rb(dst++) = c;
}
static void ct_load_rows(int x, int y, int w, int h, uint32_t src) {   /* VRAM <- RAM do PSX, linha a linha */
    static uint8_t row[2048];
    for (int j = 0; j < h; j++) { ct_ram_read(row, src + (uint32_t)j * (uint32_t)w * 2U, (uint32_t)w * 2U); hal_gfx_load_vram(x, y + j, w, 1, row); }
}
static void ct_cstr(char *out, uint32_t addr, int max) {   /* string C da RAM do PSX -> buffer do host */
    int i = 0;
    for (; i < max - 1; i++) { char c = (char)*ct_rb(addr + i); out[i] = c; if (!c) return; }
    out[i] = 0;
}

static uint32_t fnv1a_wram(void) {
    uint32_t h = 2166136261U;
    for (uint32_t i = 0; i < CT_WRAM_SIZE; i += 4) {
        uint32_t w = __builtin_bswap32(*(const uint32_t *)(CT_WRAM_PTR + i));   /* mesma ordem do hash antigo (paridade) */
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
#ifdef CT_DIAG_WALK
static uint32_t g_walk_spr, g_walk_nspr;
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
#ifdef CT_DIAG_WALK
    uint32_t _t1w = TICKS_READ();
#endif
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
              if (g_ct_dbg_frames == CT_DIAG_PRIM_FRAME && dbgn++ < CT_DIAG_PRIM_MAX) debugf("[PRIM] cur=%08lX f=%d code=%02X len=%u w1=%08lX w2=%08lX w3=%08lX w4=%08lX w5=%08lX\n", (unsigned long)cur, fc, code, (unsigned)len, (unsigned long)ct_rd32(cur+8), (unsigned long)ct_rd32(cur+12), (unsigned long)ct_rd32(cur+16), (unsigned long)ct_rd32(cur+20), (unsigned long)ct_rd32(cur+24)); }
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
            /* GP0 bit 0 de primitiva texturada (SPRT 0x64-67/0x74-77/0x7C-7F, POLY_FT4 0x2C-2F) = textura crua: o GPU NAO modula
             * pela cor da primitiva (equivale a 0x80,0x80,0x80). A janela de mensagem do MC_READ desenha tiles 0x65 com cores
             * 0x38..0x80 (uma rampa que no PSX nao aparece); modular aqui deixava a janela escura com blocos claros. */
            if (((code & 0xFC) == 0x64 || (code & 0xFC) == 0x74 || (code & 0xFC) == 0x7C || (code & 0xFC) == 0x2C) && (code & 0x01)) { r = g = b = 0x80; }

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
#ifdef CT_DIAG_WALK
                { uint32_t _w0 = TICKS_READ(); hal_gfx_draw_sprt(x, y, u, v, w, h, s_cur_tpage, clut, r, g, b, semi, z); g_walk_spr += TICKS_READ() - _w0; g_walk_nspr++; }
#else
                hal_gfx_draw_sprt(x, y, u, v, w, h, s_cur_tpage, clut, r, g, b, semi, z);
#endif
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
#ifdef CT_DIAG_ENV
                { static uint32_t l4; if (l4 != code_w) { l4 = code_w; debugf("[ENV] E4 x2=%u y2=%u\n", (unsigned)(code_w & 0x3FF), (unsigned)((code_w >> 10) & 0x3FF)); } }
#endif
                /* area de desenho: largura 256 (campo, esticada para 320) ou 320 (logo, titulo, menus) */
                uint32_t wpx = (code_w & 0x3FFU) + 1U;
                hal_gfx_set_xscale(wpx >= 300U ? 1.0f : 320.0f / (float)wpx);
            } else if (code == 0xE3) {
#ifdef CT_DIAG_ENV
                { static uint32_t l3; if (l3 != code_w) { l3 = code_w; debugf("[ENV] E3 x1=%u y1=%u\n", (unsigned)(code_w & 0x3FF), (unsigned)((code_w >> 10) & 0x3FF)); } }
#endif
            } else if (code == 0xE5) {
#ifdef CT_DIAG_ENV
                { static uint32_t l5; if (l5 != code_w) { l5 = code_w; debugf("[ENV] E5 ofs=%d,%d (len=%u)\n", (int)((int32_t)(code_w << 21) >> 21), (int)((int32_t)(code_w << 10) >> 21), (unsigned)len); } }
#endif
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
#ifdef CT_DIAG_WALK
    { static uint32_t k; uint32_t _tw = TICKS_READ(); static uint32_t tt; tt += _tw - _t1w; if (++k % 60 == 0) { debugf("[WALK] total=%lu us sprt=%lu us n=%lu (por quadro)\n", (unsigned long)(tt / 60 / 47), (unsigned long)(g_walk_spr / 60 / 47), (unsigned long)(g_walk_nspr / 60)); tt = g_walk_spr = g_walk_nspr = 0; } }
#endif
    hal_gfx_end_frame();
    ct_spu_submit();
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
        debugf("[ENDCLAMP] ptr=%04X -> end=%04X f=%lu ra=%08lX a0=%08lX\n", (unsigned)p, (unsigned)e, (unsigned long)g_ct_dbg_frames, (unsigned long)g_ct_regs.r[31], (unsigned long)a0);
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
            if (r[6]) ct_ram_move(r[4], r[5], r[6]);
            r[2] = r[4];
            }
}

/* origem: 0x8004AB5C (SLUS/PsyQ) memset(dst, c, n) - chamada direta */
void ct_psyq_8004AB5C(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    { /* memset(dst, c, n) */
            if (r[6] > 0) ct_ram_fill(r[4], (uint8_t)r[5], r[6]);
            r[2] = r[4];
            }
}

/* origem: 0x8004AB1C (SLUS/PsyQ) strcpy - chamada direta */
void ct_psyq_8004AB1C(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    { /* strcpy */
            { uint32_t d = r[4], s = r[5]; uint8_t c; do { c = (uint8_t)ct_rd8(s++); ct_wr8(d++, c); } while (c); }
            r[2] = r[4];
            }
}

/* origem: 0x8004AB0C (SLUS/PsyQ) strcmp - chamada direta */
void ct_psyq_8004AB0C(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    { /* strcmp */
            uint32_t a = r[4], b = r[5]; int32_t df = 0;
            for (;;) { uint8_t x = (uint8_t)ct_rd8(a++), y = (uint8_t)ct_rd8(b++); df = (int32_t)x - (int32_t)y; if (df || !x) break; }
            r[2] = (uint32_t)df;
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

/* origem: 0x8005324C (SLUS/PsyQ) ClearImage(rect, r, g, b) (string "ClearImage" em 0x80035D04 no disassembly; 0x800532DC e a "ClearImage2"): preenche o RETANGULO da VRAM, nao a tela inteira (antes chamava hal_gfx_clear_screen) */
void ct_psyq_ClearImage(void);
void ct_psyq_8005324C(void) {
    ct_psyq_ClearImage();
}

/* origem: 0x800533D4 (SLUS/PsyQ) StoreImage(rect, dst) - chamada direta */
void ct_psyq_800533D4(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    { /* StoreImage(rect, dst) */
            int16_t sx = (int16_t)ct_rd16(r[4] + 0), sy = (int16_t)ct_rd16(r[4] + 2);
            int16_t sw = (int16_t)ct_rd16(r[4] + 4), sh = (int16_t)ct_rd16(r[4] + 6);
#ifdef CT_DIAG_VRAMIO
            { static uint32_t seen[64]; static int ns; uint32_t k = ((uint32_t)(uint16_t)sx << 16) ^ ((uint32_t)(uint16_t)sy << 8) ^ (uint32_t)(uint16_t)sw ^ ((uint32_t)(uint16_t)sh << 20); int f = 0; for (int i = 0; i < ns; i++) if (seen[i] == k) f = 1;
              if (!f && ns < 64) { seen[ns++] = k; debugf("[VRAMIO] StoreImage x=%d y=%d w=%d h=%d dst=%08lX ra=%08lX\n", sx, sy, sw, sh, (unsigned long)r[5], (unsigned long)r[31]); } }
#endif
            if (sw > 0 && sh > 0 && sw <= 1024) {
                static uint8_t row[2048];
                for (int y = 0; y < sh; y++) { hal_gfx_store_vram(sx, sy + y, sw, 1, row); ct_ram_write(r[5] + (uint32_t)y * (uint32_t)sw * 2U, row, (uint32_t)sw * 2U); }
            }
            r[2] = 0;
            }
}

/* origem: 0x80053434 (SLUS/PsyQ) MoveImage(rect, dx, dy): string "MoveImage" em 0x80035D34 (disassembly: se rect.w ou rect.h for 0 devolve -1; senao enfileira o comando 0x14 do GPU com (dx|dy<<16) e o rect) */
void ct_psyq_80053434(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    if ((int16_t)ct_rd16(r[4] + 4) == 0 || (int16_t)ct_rd16(r[4] + 6) == 0) { r[2] = 0xFFFFFFFFU; return; }
#ifdef CT_DIAG_VRAMIO
    { static uint32_t seen[64]; static int ns; uint32_t k = ((uint32_t)(uint16_t)ct_rd16(r[4]) << 16) ^ ((uint32_t)(uint16_t)ct_rd16(r[4] + 2) << 8) ^ (uint32_t)(uint16_t)ct_rd16(r[4] + 4) ^ ((uint32_t)(uint16_t)r[5] << 22) ^ ((uint32_t)(uint16_t)r[6] << 11); int f = 0; for (int i = 0; i < ns; i++) if (seen[i] == k) f = 1;
      if (!f && ns < 64) { seen[ns++] = k; debugf("[VRAMIO] MoveImage x=%d y=%d w=%d h=%d -> %d,%d ra=%08lX\n", (int16_t)ct_rd16(r[4]), (int16_t)ct_rd16(r[4] + 2), (int16_t)ct_rd16(r[4] + 4), (int16_t)ct_rd16(r[4] + 6), (int16_t)r[5], (int16_t)r[6], (unsigned long)r[31]); } }
#endif
    hal_gfx_move_vram((int16_t)ct_rd16(r[4]), (int16_t)ct_rd16(r[4] + 2), (int16_t)ct_rd16(r[4] + 4),
                      (int16_t)ct_rd16(r[4] + 6), (int16_t)r[5], (int16_t)r[6]);
    r[2] = 0;
}

/* origem: 0x8004AB4C (SLUS/PsyQ) BIOS A0:2A memcpy(dst, src, n) - chamada direta */
void ct_psyq_8004AB4C(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    { /* BIOS A0:2A memcpy(dst, src, n) */
            if (r[6]) ct_ram_move(r[4], r[5], r[6]);
            r[2] = r[4];
            }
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

/* origem: 0x8004B4CC (SLUS) InitCARD(val) da libcard: inicia o driver de cartao do BIOS (B0:4A StartCard.. A0:70 _bu_init); o cartao e o hal_mcard (SRAM), nao ha driver de BIOS. NAO e init do CD (rotulo anterior estava errado) */
void ct_psyq_8004B4CC(void) {
    uint32_t *r = g_ct_regs.r; (void)r;
    /* origem: 0x8004B4CC (SLUS) InitCARD: driver de cartao do BIOS inexistente aqui (hal_mcard) */
            r[2] = 0U;
}

/* origem: 0x8004B958 (SLUS) MemCardInit da libmcrd (confirmado no disassembly: zera o estado do cartao em 0x800A9A80, instala o tratador da IRQ7 do controle/cartao com InterruptCallback(7, 0x8004D0C4); a funcao seguinte 0x8004B9C8 espera o estado livre e remove a IRQ7 = MemCardEnd, e 0x8004BA08 = MemCardExist). Aqui so os campos de estado; a IRQ7 nao existe no N64 */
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

/* cd_load(path, dst, nsect, off_sect), origem 0x8003B7E0/0x8003B7E8 (SLUS) */
void ct_psyq_cd_load(void) {
    uint32_t *r = g_ct_regs.r;
    {
            char path_buf[128]; ct_cstr(path_buf, r[4], sizeof path_buf); const char *path = path_buf;
            uint32_t dst_addr = r[5];
            if (dst_addr == 0) { dst_addr = s_heap_ptr; s_heap_ptr += 64 * 1024; }
            uint32_t dst = dst_addr;
            int32_t nsect = (int32_t)r[6];
            int32_t off_sect = (int32_t)r[7];
            int got = (path && CT_ISRAM(dst)) ? hal_cd_load_sectors(path, dst, nsect, off_sect) : -1;
            debugf("[HAL_CD] '%s' -> 0x%08lX nsect=%ld off=%ld got=%d ra=0x%08lX\n",
                   path ? path : "(null)", (unsigned long)dst_addr, (long)nsect, (long)off_sect, got, (unsigned long)r[31]);
            if (path && got >= 0) {
                if (strstr(path, "MINIGAME.BIN")) g_ct_pending_ovl = CT_OVL_MINIGAME;
                else if (strstr(path, "MOVIE.BIN")) g_ct_pending_ovl = CT_OVL_MOVIE;
                else if (strstr(path, "KOK.BIN")) g_ct_pending_ovl = CT_OVL_KOK;
                else if (strstr(path, "MC_READ")) g_ct_pending_ovl = CT_OVL_MC_READ;
                else if (strstr(path, "MC_WRITE")) g_ct_pending_ovl = CT_OVL_MC_WRITE;
                else if (strstr(path, "MC_SYSTM")) g_ct_pending_ovl = CT_OVL_MC_SYSTM;
                else if (strstr(path, "MENU.BIN")) g_ct_pending_ovl = CT_OVL_MENU;
                else if (strstr(path, "KAZ.BIN")) g_ct_pending_ovl = CT_OVL_KAZ;
                else if (strstr(path, "BTL.BIN")) g_ct_pending_ovl = CT_OVL_BTL;
                else if (strstr(path, "WARP.BIN")) g_ct_pending_ovl = CT_OVL_WARP;
                else if (strstr(path, "OMAKE.BIN")) g_ct_pending_ovl = CT_OVL_OMAKE;
                else if (strstr(path, "STAFF.BIN")) g_ct_pending_ovl = CT_OVL_STAFF;
                else if (strstr(path, "sysdemo.bin") || strstr(path, "SYSDEMO.BIN")) g_ct_pending_ovl = CT_OVL_SYSDEMO;
            }
            if (path && strstr(path, "ROM.BIN")) s_kok_trace = 1;
            r[2] = dst_addr;
            return;
        }
}

/* VSync(mode), origem 0x8005160C/0x80051614 (SLUS): dono do ritmo de quadros */
void ct_psyq_VSync(void) {
    uint32_t *r = g_ct_regs.r;
    {
            int mode = (int)r[4];
            if (mode == 1 || mode < 0) {   /* so consulta o contador de quadros */
                r[2] = ct_rd32(0x8005B6A4U);
                return;
            }
            (void)hal_vsync(mode);
#ifdef CT_DEV_BATTLE_AT
            {   /* so desenvolvimento: no quadro CT_DEV_BATTLE_AT chama a MESMA funcao de entrada de batalha do campo (KOK 0x800FEF6C: carrega
                 * BTL.BIN e roda a batalha) para exercitar o overlay sem andar ate um encontro; os registradores do chamador sao preservados */
                static int fired;
                if (!fired && g_hal_diag.frames >= (uint32_t)CT_DEV_BATTLE_AT && ct_rd32(g_ct_regs.r[28]) == 1U && g_ct_active_ovl == CT_OVL_KOK) {
                    uint32_t save[32]; memcpy(save, g_ct_regs.r, sizeof save); fired = 1;
                    debugf("[DEV] CT_DEV_BATTLE_AT: chamando a entrada de batalha 0x800FEF6C\n");
                    ct_native_call(0x800FEF6CU);
                    debugf("[DEV] entrada de batalha retornou\n");
                    memcpy(g_ct_regs.r, save, sizeof save);
                }
            }
#endif
            {
                uint32_t now = get_ticks_us();
                uint32_t total = (s_frame_t0 != 0) ? (now - s_frame_t0) : 0;
                uint32_t wait_us = hal_gfx_last_wait_us();
                uint32_t active = (total > wait_us) ? (total - wait_us) : 0;
                uint32_t logic = (active > s_draw_us) ? (active - s_draw_us) : active;
                if (s_frame_t0 != 0) {
                    hal_diag_update(logic, s_draw_us);
#ifdef CT_DIAG_MAPW
                    { static uint32_t lm = 0xFFFFFFFFu, lmo = 0xFFFFFFFFu, lb = 0xFFFFFFFFu; uint32_t m = ct_rd16(0x8002E100U), mo = ct_rd32(g_ct_regs.r[28]), b = ct_rd32(0x8002E0F0U);
                      if (m != lm || mo != lmo) { debugf("[MAPW] f=%lu map=%04lX mode=%lu ovl=%u\n", (unsigned long)g_ct_dbg_frames, (unsigned long)m, (unsigned long)mo, (unsigned)g_ct_active_ovl); lm = m; lmo = mo; } (void)lb; (void)b; }
#endif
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
            /* Controle: NAO escreve a mascara SNES aqui. No original o VSync nao toca no controle; quem le e
             * o laco do jogo (0x800389E4 -> PadRead 0x800515B8 -> tabela de bits em 0x800587EC -> mascara de 16 bits em
             * 0x80032218/19, e o codigo do jogo calcula borda/repeticao a partir dai). Escrever 0x8002E0F0/F6 e
             * 0x80032218 daqui sobrescrevia as variaveis de pad do proprio codigo do jogo (borda perdida/duplicada). */
            r[2] = vc;
            return;
        }
}

/* LoadImage(rect, src), origem 0x80053374 (0x800557E4 = com espera) (SLUS) */
void ct_psyq_LoadImage(void) {
    uint32_t *r = g_ct_regs.r;
    { /* LoadImage(rect_addr, src_addr); 0x800557E4 = variante com espera */
            int16_t vx = (int16_t)ct_rd16(r[4] + 0);
            int16_t vy = (int16_t)ct_rd16(r[4] + 2);
            int16_t vw = (int16_t)ct_rd16(r[4] + 4);
            int16_t vh = (int16_t)ct_rd16(r[4] + 6);
            uint32_t src = r[5];
#ifdef CT_DIAG_LOADIMG
            debugf("[LI] x=%d y=%d w=%d h=%d src=%08lX ra=%08lX d=%08lX\n", vx, vy, vw, vh, (unsigned long)r[5], (unsigned long)r[31], (unsigned long)ct_rd32(r[5]));
#endif
            if (vw > 0 && vh > 0 && vx >= 0 && vy >= 0 && vx + vw <= 1024 && vy + vh <= 512) {
                ct_load_rows(vx, vy, vw, vh, src);
            }
            r[2] = 0;
            return;
        }
}

/* ClearImage(rect, r, g, b), origem 0x800532DC (SLUS) */
void ct_psyq_ClearImage(void) {
    uint32_t *r = g_ct_regs.r;
    { /* ClearImage(rect, r, g, b): preenche o retangulo da VRAM */
            int16_t vx = (int16_t)ct_rd16(r[4] + 0), vy = (int16_t)ct_rd16(r[4] + 2);
            int16_t vw = (int16_t)ct_rd16(r[4] + 4), vh = (int16_t)ct_rd16(r[4] + 6);
            if (vw > 0 && vh > 0 && vx >= 0 && vy >= 0 && vx + vw <= 1024 && vy + vh <= 512) {
                static uint8_t row[2048];
                uint16_t px = (uint16_t)(((r[5] & 0xFFU) >> 3) | (((r[6] & 0xFFU) >> 3) << 5) | (((r[7] & 0xFFU) >> 3) << 10));
                for (int i = 0; i < vw; i++) { row[i * 2] = (uint8_t)(px & 0xFF); row[i * 2 + 1] = (uint8_t)(px >> 8); }
                for (int y = 0; y < vh; y++) hal_gfx_load_vram(vx, vy + y, vw, 1, row);
            }
            r[2] = 0;
            return;
        }
}

/* DrawOTag(ot), origem 0x800536BC (SLUS) */
void ct_psyq_DrawOTag(void) {
    uint32_t *r = g_ct_regs.r;
    { /* DrawOTag(ot) */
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
            return;
        }
}

/* malloc(size), origem 0x80056D5C/0x80056D64 (SLUS): heap de incremento */
void ct_psyq_malloc(void) {
    uint32_t *r = g_ct_regs.r;
    uint32_t sz = (r[4] + 15U) & ~15U;
    r[2] = s_heap_ptr;
    s_heap_ptr += sz;
}

/* bzero(p, n), origem 0x80056CFC (SLUS) */
void ct_psyq_bzero(void) {
    uint32_t *r = g_ct_regs.r;
    if (r[4] && r[5]) ct_ram_fill(r[4], 0, r[5]);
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
        case 0x8003B7E0U: case 0x8003B7E8U: ct_psyq_cd_load(); break;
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
        case 0x8005156CU: case 0x8005187CU: case 0x800522B0U: case 0x80052D4CU: case 0x80052EC0U: case 0x800530C8U: ct_psyq_ret0(); break;
        case 0x8005372CU: ct_psyq_PutDispEnv(); break;
        case 0x800538F8U: ct_psyq_PutDrawEnv(); break;
        case 0x8005640CU: case 0x800573B4U: case 0x80057CDCU: /* InitHeap etc. */
        case 0x80050DECU: case 0x80050E4CU: case 0x80050E6CU: case 0x80050E8CU: case 0x800513BCU:
        case 0x80047F3CU: case 0x8004826CU: case 0x8004846CU: case 0x80048E1CU: case 0x80048E6CU:
        case 0x800492ECU: case 0x8004944CU: case 0x800494ACU: case 0x80049B0CU: ct_psyq_800492EC(); break;
        case 0x8005645CU: case 0x8005647CU: case 0x800564BCU: case 0x8005651CU:
        case 0x8005652CU: case 0x8005653CU: case 0x8004E50CU: case 0x8005649CU: case 0x800564ACU: ct_psyq_ret1(); break;
        case 0x80050E0CU: ct_psyq_80050E0C(); break;
        case 0x800565BCU: ct_psyq_GetSp(); break;
        case 0x800515B8U: ct_psyq_800515B8(); break;
        case 0x8005181CU: /* ResetGraph */
        case 0x80053030U: ct_psyq_80053030(); break;
        case 0x800518ACU: ct_psyq_800518AC(); break;
        case 0x8005160CU: case 0x80051614U: ct_psyq_VSync(); break;
        case 0x8005324CU: ct_psyq_8005324C(); break;
        case 0x800533D4U: case 0x800558D0U: ct_psyq_800533D4(); break;
        case 0x80053374U: case 0x800557E4U: ct_psyq_LoadImage(); break;
        case 0x80053434U: ct_psyq_80053434(); break;
        case 0x800534ECU: ct_psyq_ClearOTag(); break;
        case 0x80055F8CU: ct_psyq_setaddr(); break;
        case 0x80055FBCU: ct_psyq_termPrim(); break;
        case 0x800532DCU: ct_psyq_ClearImage(); break;
        case 0x80055F0CU: ct_psyq_AddPrim(); break;
        case 0x80053F14U: ct_psyq_SetDrawArea(); break;
        case 0x80055DACU: ct_psyq_SetDefDrawEnv(); break;
        case 0x80055E6CU: ct_psyq_SetDefDispEnv(); break;
        case 0x80055EACU: ct_psyq_GetTPage(); break;
        case 0x80055EECU: ct_psyq_GetClut(); break;
        case 0x80055FDCU: ct_psyq_SetSemiTrans(); break;
        case 0x8005600CU: ct_psyq_SetShadeTex(); break;
        case 0x8005605CU: ct_psyq_SetPolyFT4(); break;
        case 0x8005607CU: ct_psyq_SetPolyG4(); break;
        case 0x800560BCU: ct_psyq_SetSprt(); break;
        case 0x800560DCU: ct_psyq_SetTile(); break;
        case 0x800561DCU: case 0x8005611CU: ct_psyq_SetDrawMode(); break;
        case 0x8005704CU: ct_psyq_rsin(); break;
        case 0x8005711CU: ct_psyq_rcos(); break;
        case 0x80056F5CU: ct_psyq_ReadTIM_80056F5C(); break;
        case 0x800536BCU: ct_psyq_DrawOTag(); break;

        /* libmcrd (cartao de memoria): sem cartao. Cada comando conclui na hora com McErrCardNotExist (1);
         * a interface do jogo oferece seguir sem salvar. O save de verdade fica na SRAM (a fazer). */
        case 0x80055C4CU: { /* carrega pixels: (dados, modo, espera, x, y, largura_px, altura) */
            int mode = (int)r[5];
            int16_t x = (int16_t)r[7], y = (int16_t)ct_rd32(r[29] + 16);
            int32_t wpx = (int32_t)ct_rd32(r[29] + 20), h = (int16_t)ct_rd32(r[29] + 24);
            int32_t w = mode == 0 ? wpx / 4 : mode == 1 ? wpx / 2 : wpx;
            if (w > 0 && h > 0 && x >= 0 && y >= 0 && x + w <= 1024 && y + h <= 512) ct_load_rows(x, y, (int)w, (int)h, r[4]);
            r[2] = 0;
            break;
        }
        case 0x8005627CU: ct_psyq_OpenTIM(); break;
        case 0x8005628CU: ct_psyq_ReadTIM_8005628C(); break;
        /* libmcrd (cartao de memoria) nativa em SRAM: hal_mcard.c */
        case 0x8004BA08U: ct_mc_Exist(); break;
        case 0x8004BD8CU: ct_mc_Accept(); break;
        case 0x8004C734U: ct_mc_ReadFile(); break;
        case 0x8004C954U: ct_mc_WriteFile(); break;
        case 0x8004C268U: ct_mc_ReadData(); break;
        case 0x8004C4D0U: ct_mc_WriteData(); break;
        case 0x8004C09CU: ct_mc_Open(); break;
        case 0x8004C224U: ct_mc_Close(); break;
        case 0x8004CB74U: ct_mc_GetDirentry(); break;
        case 0x8004CF00U: ct_mc_CreateFile(); break;
        case 0x8004CFFCU: ct_mc_Format(); break;
        case 0x8004CDE4U: ct_mc_Sync(); break;
        case 0x8004AB4CU: ct_psyq_8004AB4C(); break;
        case 0x80056CFCU: ct_psyq_bzero(); break;
        case 0x80056E0CU: ct_psyq_ret0(); break;   /* free(p): heap de incremento, nada a devolver */
        /* libgte: configuracao do GTE; o desenho 3D de menus ainda nao usa o GTE */
        case 0x8005754CU: case 0x8005756CU: case 0x800575FCU: case 0x800574CCU: case 0x800574FCU: case 0x8005752CU:
            break;
        case 0x80056D5CU: case 0x80056D64U: ct_psyq_malloc(); break;

        /* ---- PsyQ que antes caia em ct_unresolved_call (so log): agora traduzidos (agente 1) ---- */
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
#ifndef CT_BOOT_MODE
#define CT_BOOT_MODE 1       /* -DCT_BOOT_MODE=N (dev) escolhe o modo do despachante do SLUS ao pular a FMV (1 = campo) */
#endif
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
    ct_wr32(g_ct_regs.r[28], CT_BOOT_MODE);
    ct_wr16(0x8002E100U, (uint16_t)CT_BOOT_MAP);
    debugf("[DEV] CT_BOOT_FIELD: FMV pulada, entrando no campo (modo 1, mapa 0x%04X)\n", (unsigned)CT_BOOT_MAP);
}


void ct_native_init(void) {
    /* Layout do heap: o primeiro dlopen do processo cria pequenas alocacoes do proprio libdragon/libgcc que NUNCA sao devolvidas (registro
     * de quadros de excecao e lista de modulos: ~1,5 KB em 7 chunks). Se isso acontecer so no primeiro overlay do jogo, elas ficam no meio do
     * heap, entre os buffers de textura (devolvidos a cada troca de overlay) e o DSO, e partem o espaco livre em dois pedacos: o DSO da batalha
     * (resident 1,8 MB + tabela de relocacao temporaria 0,65 MB, contiguos) nao cabia. Abrir e fechar um DSO minimo AQUI, antes das alocacoes
     * grandes, deixa esses chunks nos enderecos baixos. */
    { void *h = dlopen("rom:/novl/movie.dso", RTLD_LOCAL); if (h) dlclose(h); }
    /* Lastro: o primeiro filme (FMV) deixa ~38 KB de alocacoes permanentes do libdragon (registro dos overlays do RSP, estado do decodificador
     * Opus), feitas com os caches do desenho devolvidos, isto e, no MEIO do espaco livre do heap, onde partem o maior bloco contiguo
     * (medido: 2,6 MB livres partidos em 0,6 + 1,98 MB; o dlopen do btl.dso precisa de 2,49 MB seguidos). O lastro e um buraco livre pequeno e
     * baixo, criado aqui e devolvido logo antes do primeiro filme: o alocador serve esses pedidos pequenos a partir dele. */
    g_ct_ballast = memalign(16, CT_BALLAST_SIZE);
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
            static uint8_t ibuf[0x4000]; uint32_t off = 0;
            while (off < body) { uint32_t k = body - off < sizeof ibuf ? body - off : (uint32_t)sizeof ibuf; dfs_read(ibuf, 1, (int)k, fp); ct_ram_write(0x80034500U + off, ibuf, k); off += k; }
        }
        dfs_close(fp);
    }
    /* PSX kernel patches initial SP word at 0x80035F48 */
    ct_wr32(0x80035F48U, 0x001FFF00U);
    g_ct_regs.r[29] = 0x801FFF00U;
}

void ct_native_boot_kok_field(void) {
    ct_native_init();
#ifdef CT_DEV_MCTEST
    { extern void ct_mc_selftest(void); ct_mc_selftest(); }
#endif
#ifdef CT_DEV_GTETEST
    { extern void ct_gte_selftest(void); ct_gte_selftest(); }
#endif
    g_ct_pending_ovl = CT_OVL_KOK;
    debugf("[NATIVE] Booting SLUS -> KOK.BIN field natively (no psx_ram/psx_vram/DSO)\n");
    slus_fn_80035E98();
}

#ifdef CT_DIAG_FNPROF
static struct { uint32_t a, n; uint64_t t; } s_fp[1024];
static uint64_t s_fp_child[160]; static int s_fp_depth; static uint32_t s_fp_stk[160];
#ifdef CT_DIAG_STK
#ifndef CT_WATCH_LO
#define CT_WATCH_LO 0x8002EA00u
#define CT_WATCH_HI 0x8002EA60u
#endif
uint32_t g_stk_lo = CT_WATCH_LO, g_stk_hi = CT_WATCH_HI;
static int s_inv;
void ct_diag_stack(const char *tag, uint32_t addr, uint32_t v) {
    extern uint32_t g_ct_dbg_frames; static int n;
    #ifdef CT_WATCH_ONLY
    if (!(addr >= g_stk_lo && addr < g_stk_hi)) return;
#else
    if (!(addr >= 0x8002EA00U && addr < 0x8002EB00U && s_inv == 1 && g_ct_dbg_frames >= 317)) return;
#endif
    { uint32_t pc = ct_rd16(0x1F8003D0U); debugf("[SNES] pc=%04X bank=%02X P=%02X code:", (unsigned)pc, (unsigned)ct_rd8(0x1F8003D2U), (unsigned)ct_rd8(0x1F8003D3U)); for (int i = -8; i < 12; i++) debugf(" %02X", (unsigned)ct_rd8(0x8002E020U + pc + i)); debugf("\n"); }
    if (n++ >= 3000) return;
    if (0) debugf("[VAL] F=%lu ofs62658=%04X 62660=%04X pos(4ec8+8,+a)=%04X,%04X v0=%08lX 4df0=%04X 4e78=%04X 59c8=%04X\n", (unsigned long)g_ct_dbg_frames, (unsigned)ct_rd16(0x80062658U), (unsigned)ct_rd16(0x80062660U), (unsigned)ct_rd16(0x800F4ED0U), (unsigned)ct_rd16(0x800F4ED2U), (unsigned long)ct_rd32(addr), (unsigned)ct_rd16(0x800F4DF0U), (unsigned)ct_rd16(0x800F4E78U), (unsigned)ct_rd16(0x800D59C8U));
#ifdef CT_WATCH_ONLY
    { uint32_t *q = g_ct_regs.r; debugf("[REG] a2(dst)=%08lX a3(in)=%08lX t3(start)=%08lX t4(end)=%08lX t2=%08lX t1=%08lX t0=%08lX v0=%08lX\n", (unsigned long)q[6], (unsigned long)q[7], (unsigned long)q[11], (unsigned long)q[12], (unsigned long)q[10], (unsigned long)q[9], (unsigned long)q[8], (unsigned long)q[2]); }
#endif
    debugf("[STK] inv=%d %s F=%lu a=%08lX v=%08lX:", s_inv, tag, (unsigned long)g_ct_dbg_frames, (unsigned long)addr, (unsigned long)v);
    for (int i = s_fp_depth; i > 0 && i > s_fp_depth - 10; i--) debugf(" %08lX", (unsigned long)s_fp_stk[i]);
    debugf("\n");
}
#endif
#ifdef CT_DIAG_STK
#ifndef CT_DIAG_SNAP_ADDR
#define CT_DIAG_SNAP_ADDR 0x800A2074U
#endif
#ifndef CT_DIAG_SNAP_FRAME
#define CT_DIAG_SNAP_FRAME 317
#endif
#ifndef CT_DIAG_SNAP_OVL
#define CT_DIAG_SNAP_OVL -1
#endif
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
#ifdef CT_WATCH_ONLY
    if (addr == 0x8004703CU) { uint32_t *q = g_ct_regs.r; debugf("[LZ] a0=%08lX a1=%08lX ra=%08lX hdr=%08lX in=%08lX %08lX %08lX\n", (unsigned long)q[4], (unsigned long)q[5], (unsigned long)q[31], (unsigned long)(ct_rd16(q[4]) + (ct_rd16(q[4] + 2U) << 16)), (unsigned long)ct_rd32(q[4] + 4U), (unsigned long)ct_rd32(q[4] + 8U), (unsigned long)ct_rd32(q[4] + 12U)); }
#endif
    { extern uint32_t g_ct_dbg_frames;
      if (addr == CT_DIAG_SNAP_ADDR && g_ct_dbg_frames >= CT_DIAG_SNAP_FRAME && (CT_DIAG_SNAP_OVL < 0 || (int)g_ct_active_ovl == CT_DIAG_SNAP_OVL)) { s_inv++; if (s_snap_state == 0 && s_inv - 1 == s_snap_skip) { snap_dump("PRE"); s_snap_state = 1; } } }
#endif
    if (s_fp_depth < 150) s_fp_depth++;
    s_fp_child[s_fp_depth] = 0; s_fp_stk[s_fp_depth] = addr;
    ct_prof_guard_t g = { addr, TICKS_READ() };
    return g;
}
void ct_prof_leave(ct_prof_guard_t *g) {
#ifdef CT_DIAG_STK
    if (g->addr == CT_DIAG_SNAP_ADDR && s_snap_state == 1) { snap_dump("POS"); s_snap_state = 2; }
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

#ifdef CT_DIAG_MAPW
void ct_diag_mapw(uint32_t addr, uint32_t v) { debugf("[MAPWR] f=%lu addr=%08lX v=%lX ra=%08lX\n", (unsigned long)g_ct_dbg_frames, (unsigned long)addr, (unsigned long)v, (unsigned long)g_ct_regs.r[31]); }
#endif

/* Pilha fora da RAM e da scratchpad (ou desalinhada, ou quadro maior que a regiao): nao existe no jogo; para com mensagem. */
uint8_t *ct_sp_base_cold(uint32_t sp, int32_t lo, int32_t hi, uint32_t fn) {
    uint32_t so = sp - 0x1F800000U;
    if ((sp & 3U) == 0U && (uint32_t)(so + (uint32_t)lo) <= (uint32_t)(0x3D0 - (hi - lo))) {
#ifdef CT_DIAG_SP
        { static uint32_t n; if ((n++ & 4095U) == 0U) debugf("[SP] pilha na scratchpad: fn=%08lX sp=%08lX lo=%ld hi=%ld (ocorrencia %lu)\n", (unsigned long)fn, (unsigned long)sp, (long)lo, (long)hi, (unsigned long)n); }
#endif
        return g_ct_scratch + so;
    }
    debugf("[SP] pilha invalida sp=%08lX lo=%ld hi=%ld fn=%08lX ra=%08lX\n", (unsigned long)sp, (long)lo, (long)hi, (unsigned long)fn, (unsigned long)g_ct_regs.r[31]);
    assertf(0, "pilha invalida sp=%08lX em %08lX", (unsigned long)sp, (unsigned long)fn);
    return g_ct_ram;
}

/* Acessos completos a RAM/scratchpad/IO usados pelo codigo gerado (uma copia so; ver hal_native_rt.h) */
uint32_t ct_rd8_g(uint32_t a)  { return ct_rd8_slow(a); }
uint32_t ct_rd16_g(uint32_t a) { return ct_rd16_slow(a); }
uint32_t ct_rd32_g(uint32_t a) { return ct_rd32_slow(a); }
void ct_wr8_g(uint32_t a, uint8_t v)   { ct_wr8_slow(a, v); }
void ct_wr16_g(uint32_t a, uint16_t v) { ct_wr16_slow(a, v); }
void ct_wr32_g(uint32_t a, uint32_t v) { ct_wr32_slow(a, v); }

#ifdef CT_DIAG_HEAPLOG   /* so desenvolvimento (make HEAPLOG=1): rastreia as alocacoes vivas para ver o mapa do heap */
extern void *__real_malloc(size_t); extern void *__real_memalign(size_t, size_t); extern void *__real_calloc(size_t, size_t); extern void __real_free(void *); extern void *__real_realloc(void *, size_t);
#define HL_MAX 4096
static struct { void *p; uint32_t n, ra, fr; } s_hl[HL_MAX];
static void hl_add(void *p, size_t n, void *ra) { if (!p) return; for (int i = 0; i < HL_MAX; i++) if (!s_hl[i].p) { s_hl[i].p = p; s_hl[i].n = (uint32_t)n; s_hl[i].ra = (uint32_t)(uintptr_t)ra; s_hl[i].fr = (uint32_t)g_ct_dbg_frames; return; } }
static void hl_del(void *p) { for (int i = 0; i < HL_MAX; i++) if (s_hl[i].p == p) { s_hl[i].p = NULL; return; } }
void ct_heaplog_dump(uint32_t lo, uint32_t hi) { for (int i = 0; i < HL_MAX; i++) if (s_hl[i].p && (uint32_t)(uintptr_t)s_hl[i].p >= lo && (uint32_t)(uintptr_t)s_hl[i].p < hi) debugf("[HEAPLIVE] %p +%lu ra=%08lX f=%lu\n", s_hl[i].p, (unsigned long)s_hl[i].n, (unsigned long)s_hl[i].ra, (unsigned long)s_hl[i].fr); }
void *__wrap_malloc(size_t n) { void *p = __real_malloc(n); hl_add(p, n, __builtin_return_address(0)); return p; }
void *__wrap_memalign(size_t a, size_t n) { void *p = __real_memalign(a, n); hl_add(p, n, __builtin_return_address(0)); return p; }
void *__wrap_calloc(size_t c, size_t n) { void *p = __real_calloc(c, n); hl_add(p, c * n, __builtin_return_address(0)); return p; }
void *__wrap_realloc(void *q, size_t n) { if (q) hl_del(q); void *p = __real_realloc(q, n); hl_add(p, n, __builtin_return_address(0)); return p; }
void __wrap_free(void *p) { if (p) hl_del(p); __real_free(p); }
extern void *__real_malloc_uncached_aligned(size_t, size_t);
void *__wrap_malloc_uncached_aligned(size_t a, size_t n) { void *p = __real_malloc_uncached_aligned(a, n); if (p) { void *c = (void *)((uintptr_t)p & ~0x20000000UL); for (int i = 0; i < HL_MAX; i++) if (s_hl[i].p == c) { s_hl[i].ra = (uint32_t)(uintptr_t)__builtin_return_address(0) | 1U; break; } } return p; }
#endif
