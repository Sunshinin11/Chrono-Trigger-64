#include "hal_native_rt.h"
#include "../psx_lz16.h"
#include <libdragon.h>
#include <string.h>
#include <stdio.h>

ct_state_t g_ct;
ct_regs_t  g_ct_regs;
uint8_t    g_ct_slus_bin[0x30000];
uint8_t    g_ct_stack[0x10000];
uint8_t    g_ct_scratch[0x400];

static uint32_t s_heap_ptr = 0x80160000U;
static uint32_t s_frame_t0 = 0;
static uint32_t s_draw_us  = 0;
static uint16_t s_cur_tpage = 0;

/* Implemented in generated slus_native.c / kok_native.c */
extern void ct_indirect_dispatch(uint32_t addr);
extern void slus_fn_80035E98(void);
extern void slus_fn_800363B8(void);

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
        uint32_t w = *(const uint32_t *)(&g_ct.wram[i]);
        h ^= w;
        h *= 16777619U;
    }
    return h;
}

static void ot_submit_and_draw(uint32_t ot_addr) {
    hal_gfx_begin_frame();

    uint32_t cur = ot_addr;
    int safety = 0;
    int z = 0;
    while (cur != 0 && (cur & 0x00FFFFFFU) != 0x00FFFFFFU && safety < 4096) {
        uint32_t tag = ct_rd32(cur);
        uint32_t next = tag & 0x00FFFFFFU;
        uint32_t len = tag >> 24;
        if (len > 0) {
            uint32_t code_w = ct_rd32(cur + 4);
            uint8_t code = (uint8_t)(code_w >> 24);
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
                hal_gfx_draw_tile(x, y, w, h, r, g, b, semi, z);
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
                hal_gfx_draw_sprt(x0, y0, u0, v0, x3 - x0, y3 - y0, tpage, clut, r, g, b, semi, z);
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

    hal_gfx_end_frame();
    s_draw_us = hal_gfx_last_draw_us();
}

static int s_kok_trace = 0;

void ct_unresolved_call(uint32_t addr) {
    static int s_unres = 0;
    if (s_unres < 30) {
        s_unres++;
        debugf("[UNRESOLVED #%d] target=0x%08lX ra=0x%08lX a0=0x%08lX a1=0x%08lX sp=0x%08lX\n",
               s_unres, (unsigned long)addr, (unsigned long)g_ct_regs.r[31],
               (unsigned long)g_ct_regs.r[4], (unsigned long)g_ct_regs.r[5],
               (unsigned long)g_ct_regs.r[29]);
    }
}

void ct_native_call(uint32_t addr) {
    uint32_t *r = g_ct_regs.r;
    if (s_kok_trace > 0 && s_kok_trace <= 40) {
        s_kok_trace++;
        debugf("[KOK_CALL #%d] 0x%08lX ra=0x%08lX a0=0x%08lX a1=0x%08lX\n",
               s_kok_trace - 1, (unsigned long)addr, (unsigned long)r[31], (unsigned long)r[4], (unsigned long)r[5]);
    }
    switch (addr) {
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
        case 0x8003FE10U:
            r[2] = 0;
            break;

        case 0x8004AAFCU: /* longjmp */
            ct_longjmp(r[4], (int)r[5]);
            break;

        case 0x8004AB3CU: { /* memcpy(dst, src, n) */
            uint8_t *d = ct_ptr(r[4]);
            const uint8_t *s = ct_ptr(r[5]);
            uint32_t n = r[6];
            if (d && s && n > 0) memmove(d, s, n);
            r[2] = r[4];
            break;
        }
        case 0x8004AB5CU: { /* memset(dst, c, n) */
            uint8_t *d = ct_ptr(r[4]);
            if (d && r[6] > 0) memset(d, (int)(r[5] & 0xFF), r[6]);
            r[2] = r[4];
            break;
        }
        case 0x8004AB24U: { /* strcpy */
            char *d = (char *)ct_ptr(r[4]);
            const char *s = (const char *)ct_ptr(r[5]);
            if (d && s) strcpy(d, s);
            r[2] = r[4];
            break;
        }
        case 0x8004AB14U: { /* strcmp */
            const char *a = (const char *)ct_ptr(r[4]);
            const char *b = (const char *)ct_ptr(r[5]);
            r[2] = (a && b) ? (uint32_t)strcmp(a, b) : 0;
            break;
        }
        case 0x8004AB9CU: /* printf */
            r[2] = 0;
            break;

        case 0x8005156CU: /* ResetGraph */
        case 0x800515B8U:
        case 0x80052668U: /* SetGraphDebug */
        case 0x80052D4CU: /* SetVideoMode */
        case 0x80052EC0U: /* DrawSyncCallback */
        case 0x800533D4U: /* DrawSync */
        case 0x800518ACU: /* VSyncCallback */
        case 0x8005372CU: /* PutDispEnv */
        case 0x800538F8U: /* PutDrawEnv */
        case 0x8005645CU:
        case 0x8005653CU: /* OpenEvent */
        case 0x800565BCU: /* EnableEvent */
        case 0x800573B4U: /* InitHeap */
            r[2] = 0;
            break;

        case 0x8005181CU: /* SetDispMask */
        case 0x80053030U:
            hal_gfx_set_disp_mask((int)r[4]);
            r[2] = r[4];
            break;

        case 0x8005160CU: /* VSync(mode) */
        case 0x80051614U: {
            int mode = (int)r[4];
            r[2] = hal_vsync(mode);
            if (mode == 0) {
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
                    }
                }
                s_frame_t0 = get_ticks_us();
                s_draw_us = 0;
            }
            break;
        }

        case 0x80052984U: /* ClearImage(rect, r, g, b) */
            hal_gfx_clear_screen((uint8_t)r[5], (uint8_t)r[6], (uint8_t)r[7]);
            r[2] = 0;
            break;

        case 0x800530C8U: { /* LoadImage(rect_addr, src_addr) */
            int16_t vx = (int16_t)ct_rd16(r[4] + 0);
            int16_t vy = (int16_t)ct_rd16(r[4] + 2);
            int16_t vw = (int16_t)ct_rd16(r[4] + 4);
            int16_t vh = (int16_t)ct_rd16(r[4] + 6);
            const uint8_t *src = ct_ptr(r[5]);
            static int s_li = 0;
            if (s_li < 10 && r[4] != 0) {
                s_li++;
                debugf("[LOAD_IMG #%d] (%d,%d %dx%d) src=0x%08lX\n", s_li, vx, vy, vw, vh, (unsigned long)r[5]);
            }
            if (src) {
                if (vy >= 480) {
                    hal_gfx_load_clut(vx, vy, vw, vh, (const uint16_t *)src);
                } else {
                    hal_gfx_load_texpage(vx, vy, vw, vh, src);
                }
            }
            r[2] = 0;
            break;
        }
        case 0x8005324CU: /* StoreImage */
        case 0x80053374U: /* MoveImage */
            r[2] = 0;
            break;

        case 0x80053434U: /* ClearOTag(ot, n) */
        case 0x800534ECU: { /* ClearOTagR(ot, n) */
            uint32_t ot = r[4];
            uint32_t n = r[5];
            if (r[4] != 0 && n > 0 && n < 8192) {
                for (uint32_t i = 0; i < n; i++) {
                    uint32_t next = (i + 1 < n) ? ((ot + (i + 1) * 4) & 0x00FFFFFFU) : 0x00FFFFFFU;
                    ct_wr32(ot + i * 4, next);
                }
            }
            r[2] = ot;
            break;
        }
        case 0x80053F14U: { /* AddPrim(ot_entry, prim) */
            uint32_t ot_entry = r[4];
            uint32_t prim = r[5];
            uint32_t old_next = ct_rd32(ot_entry) & 0x00FFFFFFU;
            uint32_t prim_hdr = ct_rd32(prim) & 0xFF000000U;
            ct_wr32(prim, prim_hdr | old_next);
            ct_wr32(ot_entry, prim & 0x00FFFFFFU);
            r[2] = 0;
            break;
        }
        case 0x800536BCU: { /* DrawOTag(ot) */
            static int s_ot = 0;
            if (s_ot < 5) {
                s_ot++;
                debugf("[DRAW_OT #%d] ot=0x%08lX\n", s_ot, (unsigned long)r[4]);
            }
            ot_submit_and_draw(r[4]);
            r[2] = 0;
            break;
        }

        case 0x80056D64U: { /* malloc(size) */
            uint32_t sz = (r[4] + 15U) & ~15U;
            r[2] = s_heap_ptr;
            s_heap_ptr += sz;
            break;
        }

        case 0x80036460U: /* Mode 255 (MOVIE) -> enter KOK field for 60fps proof */
        case 0x80036714U: /* Mode 253 (STAFF) -> enter KOK field for 60fps proof */
        case 0x8009FD50U:
            ct_wr32(g_ct_regs.r[28], 1U);
            ct_wr16(0x8002E100U, 0x0002U);
            slus_fn_800363B8();
            break;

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

void ct_native_init(void) {
    memset(&g_ct, 0, sizeof(g_ct));
    memset(&g_ct_regs, 0, sizeof(g_ct_regs));
    memset(g_ct_stack, 0, sizeof(g_ct_stack));
    memset(g_ct_scratch, 0, sizeof(g_ct_scratch));
    memset(s_jmpbufs, 0, sizeof(s_jmpbufs));
    hal_gfx_init();

    /* Load SLUS_013.63 rodata/data into g_ct_slus_bin (skip 0x800 PSX-EXE header) */
    int fp = dfs_open("/disc/slus_013.63");
    if (fp >= 0) {
        uint32_t sz = (uint32_t)dfs_size(fp);
        if (sz > 0x800) {
            uint32_t body = sz - 0x800;
            if (body > sizeof(g_ct_slus_bin)) body = sizeof(g_ct_slus_bin);
            dfs_seek(fp, 0x800, SEEK_SET);
            dfs_read(g_ct_slus_bin, 1, (int)body, fp);
        }
        dfs_close(fp);
    }
    /* PSX kernel patches initial SP word at 0x80035F48 */
    ct_st32_le(&g_ct_slus_bin[0x80035F48U - 0x80034500U], 0x001FFF00U);
    g_ct_regs.r[29] = 0x801FFF00U;
}

void ct_native_boot_kok_field(void) {
    ct_native_init();
    debugf("[NATIVE] Booting SLUS -> KOK.BIN field natively (no psx_ram/psx_vram/DSO)\n");
    slus_fn_80035E98();
}
