#include <math.h>
#include "hal_native_rt.h"
#include "hal_psyq_direct.h"
#include "slus_native.h"
#include <libdragon.h>

/* Cada funcao e a traducao da logica do servico PsyQ do SLUS no endereco indicado; o codigo gerado a chama
 * direto (sem ct_native_call/despacho por endereco). Os servicos de GPU gravam nas structs do proprio jogo
 * (RAM do PSX) exatamente como a libgpu; so o que depende do hardware do PSX vai para o hal_gfx (RDP). */

/* origem: 0x800530C8 DrawSync, 0x8005156C, 0x8005187C, 0x800522B0, 0x80052D4C SetVideoMode, 0x80052EC0 DrawSyncCallback.
 * No N64 o desenho do quadro e sincrono em DrawOTag (hal_gfx), entao nao ha fila de GPU para esperar: retorna 0. */
void ct_psyq_ret0(void) { g_ct_regs.r[2] = 0; }

/* origem: 0x8005645C 0x8005647C 0x800564BC 0x8005651C 0x8005652C 0x8005653C 0x8005649C 0x800564AC (libc/libapi de
 * inicializacao que devolvem sucesso) e 0x8004E50C. */
void ct_psyq_ret1(void) { g_ct_regs.r[2] = 1; }

/* origem: 0x800565BC GetSp */
void ct_psyq_GetSp(void) { g_ct_regs.r[2] = g_ct_regs.r[29]; }

/* origem: 0x8005372C PutDispEnv / 0x800538F8 PutDrawEnv: RECT {x,y,w,h} em +0. A largura do ambiente escolhe o
 * esticamento horizontal do RDP (256 px -> 320; 320+ sem escala). */
static void put_env(int draw) {
    uint32_t *r = g_ct_regs.r;
#ifdef CT_DIAG_ENV
    { static uint32_t last[2]; uint32_t cur=((uint32_t)ct_rd16(r[4]+4)<<16)|ct_rd16(r[4]+6); if (last[draw?1:0]!=cur) { last[draw?1:0]=cur; debugf("[ENV] %s rect=%d,%d,%d,%d w8=%u ofs=%d,%d clip=%d,%d,%d,%d\n", draw ? "draw" : "disp", (int16_t)ct_rd16(r[4]), (int16_t)ct_rd16(r[4]+2), (int16_t)ct_rd16(r[4]+4), (int16_t)ct_rd16(r[4]+6), 0u, (int16_t)ct_rd16(r[4]+8), (int16_t)ct_rd16(r[4]+10), (int16_t)ct_rd16(r[4]), (int16_t)ct_rd16(r[4]+2), (int16_t)ct_rd16(r[4]+4), (int16_t)ct_rd16(r[4]+6)); } }
#endif
    (void)draw;
    uint32_t wpx = ct_rd16(r[4] + 4);
    if (wpx >= 200U && wpx <= 640U) hal_gfx_set_xscale(wpx >= 300U ? 1.0f : 320.0f / (float)wpx);
    if (draw) hal_gfx_set_drawenv((int16_t)ct_rd16(r[4] + 6));
    r[2] = 0;
}
void ct_psyq_PutDispEnv(void) { put_env(0); }
void ct_psyq_PutDrawEnv(void) { put_env(1); }

/* origem: 0x80055DAC SetDefDrawEnv(env, x, y, w, h) - DRAWENV de 92 bytes como a libgpu: clip, ofs, tw, tpage, dtd, dfe, isbg, rgb */
void ct_psyq_SetDefDrawEnv(void) {
    uint32_t *r = g_ct_regs.r;
    uint32_t env = r[4];
    ct_wr16(env + 0, (uint16_t)r[5]); ct_wr16(env + 2, (uint16_t)r[6]); ct_wr16(env + 4, (uint16_t)r[7]);
    uint16_t hh = (uint16_t)ct_rd32(r[29] + 16);
    ct_wr16(env + 6, hh);
    ct_wr16(env + 8, (uint16_t)r[5]); ct_wr16(env + 10, (uint16_t)r[6]);
    ct_wr16(env + 12, 0); ct_wr16(env + 14, 0); ct_wr16(env + 16, 0); ct_wr16(env + 18, 0);
    ct_wr16(env + 20, 0x000AU);
    ct_wr8(env + 22, 1);                     /* dtd */
    ct_wr8(env + 23, (hh < 288U) ? 0 : 1);   /* dfe */
    ct_wr8(env + 24, 0); ct_wr8(env + 25, 0); ct_wr8(env + 26, 0); ct_wr8(env + 27, 0);
    r[2] = env;
}

/* origem: 0x80055E6C SetDefDispEnv(env, x, y, w, h) - DISPENV: disp={x,y,w,h}, screen={0,0,256,240}, isinter/isrgb24/pad = 0 */
void ct_psyq_SetDefDispEnv(void) {
    uint32_t *r = g_ct_regs.r;
    uint32_t env = r[4];
    ct_wr16(env + 0, (uint16_t)r[5]); ct_wr16(env + 2, (uint16_t)r[6]); ct_wr16(env + 4, (uint16_t)r[7]);
    ct_wr16(env + 6, (uint16_t)ct_rd32(r[29] + 16));
    ct_wr16(env + 8, 0); ct_wr16(env + 10, 0); ct_wr16(env + 12, 256); ct_wr16(env + 14, 240);
    ct_wr8(env + 16, 0); ct_wr8(env + 17, 0); ct_wr8(env + 18, 0); ct_wr8(env + 19, 0);
    r[2] = env;
}

/* origem: 0x80055EEC GetClut(x, y) */
void ct_psyq_GetClut(void) { uint32_t *r = g_ct_regs.r; r[2] = ((r[5] << 6) | ((r[4] >> 4) & 0x3FU)) & 0xFFFFU; }

/* origem: 0x8005600C SetShadeTex(prim, tge): bit 0 do codigo de comando = TGE desligado */
void ct_psyq_SetShadeTex(void) {
    uint32_t *r = g_ct_regs.r;
    uint8_t c = (uint8_t)ct_rd8(r[4] + 7);
    if (r[5]) c |= 1; else c &= (uint8_t)~1;
    ct_wr8(r[4] + 7, c);
}

/* origem: 0x8005605C SetPolyFT4 / 0x8005607C SetPolyG4 / 0x800560BC SetSprt / 0x800560DC SetTile: tamanho (len) e codigo do GP0 */
void ct_psyq_SetPolyFT4(void) { uint32_t *r = g_ct_regs.r; ct_wr8(r[4] + 3, 9); ct_wr8(r[4] + 7, 0x2C); }
void ct_psyq_SetPolyG4(void)  { uint32_t *r = g_ct_regs.r; ct_wr8(r[4] + 3, 8); ct_wr8(r[4] + 7, 0x38); }
void ct_psyq_SetSprt(void)    { uint32_t *r = g_ct_regs.r; ct_wr8(r[4] + 3, 4); ct_wr8(r[4] + 7, 0x64); }
void ct_psyq_SetTile(void)    { uint32_t *r = g_ct_regs.r; ct_wr8(r[4] + 3, 3); ct_wr8(r[4] + 7, 0x60); }

/* origem: 0x800561DC SetDrawMode(p, dfe, dtd, tpage, tw): cabecalho de 2 palavras com GP0 E1 */
void ct_psyq_SetDrawMode(void) {
    uint32_t *r = g_ct_regs.r;
    uint32_t p = r[4];
    const uint32_t tw = ct_rd32(r[29] + 16); uint32_t e2 = 0;
    ct_wr8(p + 3, 2);
    ct_wr32(p + 4, 0xE1000000U | (r[7] & 0x9FFU) | (r[6] ? 0x200U : 0U) | (r[5] ? 0x400U : 0U));
    if (tw) e2 = 0xE2000000U | ((uint32_t)(ct_rd8(tw + 2) >> 3) << 15) | ((uint32_t)(ct_rd8(tw) >> 3) << 10)
               | (((uint32_t)-(int16_t)ct_rd16(tw + 6) << 2) & 0x3E0U) | (((uint32_t)-(int16_t)ct_rd16(tw + 4) & 0xFFU) >> 3);
    ct_wr32(p + 8, e2);
}
/* origem: 0x8005611C SetDrawTPage(p, dfe, dtd, tpage): so UMA palavra. Usava a rotina de cima, que gravava um zero depois do pacote */
void ct_psyq_SetDrawTPage(void) {
    uint32_t *r = g_ct_regs.r;
    ct_wr8(r[4] + 3, 1);
    ct_wr32(r[4] + 4, 0xE1000000U | (r[7] & 0x9FFU) | (r[6] ? 0x200U : 0U) | (r[5] ? 0x400U : 0U));
}

/* origem: 0x80055F8C setaddr(prim, addr): so o encadeamento (24 bits baixos) */
void ct_psyq_setaddr(void) {
    uint32_t *r = g_ct_regs.r;
    ct_wr32(r[4], (ct_rd32(r[4]) & 0xFF000000U) | (r[5] & 0x00FFFFFFU));
}
/* origem: 0x80055FBC termPrim(prim): fim de lista da OT */
void ct_psyq_termPrim(void) { uint32_t *r = g_ct_regs.r; ct_wr32(r[4], ct_rd32(r[4]) | 0x00FFFFFFU); }

/* origem: 0x8005704C rsin / 0x8005711C rcos (ponto fixo 4096 = 1.0; angulo em 4096 por volta; a pose de repouso do pendulo comprova) */
void ct_psyq_rsin(void) {
    uint32_t *r = g_ct_regs.r;
    float rad = (float)(int32_t)(r[4] & 0x0FFFU) * (6.28318530718f / 4096.0f);
    r[2] = (uint32_t)(int32_t)(sinf(rad) * 4096.0f);
}
void ct_psyq_rcos(void) {
    uint32_t *r = g_ct_regs.r;
    float rad = (float)(int32_t)(r[4] & 0x0FFFU) * (6.28318530718f / 4096.0f);
    r[2] = (uint32_t)(int32_t)(cosf(rad) * 4096.0f);
}

/* origem: 0x8005627C OpenTIM(addr) / 0x8005628C ReadTIM(TIM_IMAGE *img): mode, crect, caddr, prect, paddr */
static uint32_t s_tim_ptr;
void ct_psyq_OpenTIM(void) { s_tim_ptr = g_ct_regs.r[4]; g_ct_regs.r[2] = 0; }
void ct_psyq_ReadTIM_8005628C(void) {
    uint32_t *r = g_ct_regs.r;
    uint32_t img = r[4], p = s_tim_ptr;
    if (!p || ct_rd32(p) != 0x10U) { r[2] = 0; return; }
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
}

/* origem: 0x80056F5C (SLUS) ReadTIM(tim, out): TIM_IMAGE do PsyQ = { u32 mode; RECT prect (+4); u32 *paddr (+0xC); RECT crect (+0x10); u32 *caddr (+0x18) },
 * com os retangulos embutidos (conferido pelo disassembly de 0x80056F5C e pelo chamador 0x80036F8C). Sem CLUT (mode bit 3 = 0) so a parte da imagem. */
void ct_psyq_ReadTIM_80056F5C(void) {
    uint32_t *r = g_ct_regs.r;
    uint32_t a0 = r[4], o = r[5];
    uint32_t mode = ct_rd32(a0);
    ct_wr32(o, mode);
    uint32_t img;
    if (mode & 8U) {
        a0 += 4U;
        img = a0 + (ct_rd32(a0) & ~3U) + 4U;
        a0 += 4U; ct_wr16(o + 0x10, (uint16_t)ct_rd16(a0)); ct_wr16(o + 0x12, (uint16_t)ct_rd16(a0 + 2U));
        a0 += 4U; ct_wr16(o + 0x14, (uint16_t)ct_rd16(a0)); ct_wr16(o + 0x16, (uint16_t)ct_rd16(a0 + 2U));
        a0 += 4U; ct_wr32(o + 0x18, a0);
    } else img = a0 + 8U;
    ct_wr16(o + 4, (uint16_t)ct_rd16(img)); ct_wr16(o + 6, (uint16_t)ct_rd16(img + 2U));
    img += 4U; ct_wr16(o + 8, (uint16_t)ct_rd16(img)); ct_wr16(o + 10, (uint16_t)ct_rd16(img + 2U));
    img += 4U; ct_wr32(o + 12, img);
}

/* ---- libc/BIOS (tabelas A0/B0 do PSX): o SLUS chama stubs "li t2,0xA0/0xB0; jr t2; li t1,N" ---- */
uint32_t g_ct_gte_lzcs;

/* origem: 0x8004B43C (stub A0:1B) strlen(s) */
void ct_psyq_strlen(void) {
    uint32_t *r = g_ct_regs.r; uint32_t p = r[4], n = 0;
    while (ct_rd8(p + n)) n++;
    r[2] = n;
}

/* origem: 0x8004B44C (stub A0:2E) memchr(s, c, n): ponteiro do primeiro byte igual ou 0 */
void ct_psyq_memchr(void) {
    uint32_t *r = g_ct_regs.r; uint32_t p = r[4], n = r[6]; uint8_t c = (uint8_t)r[5];
    r[2] = 0;
    for (uint32_t i = 0; i < n; i++) if ((uint8_t)ct_rd8(p + i) == c) { r[2] = p + i; break; }
}

/* origem: 0x8004AADC (stub B0:38 exit): o jogo chama com 1 quando um arquivo nao esta na tabela de 86 entradas e com 0
 * em erro de leitura; no PSX o BIOS encerra o programa. Aqui para com mensagem na tela (nunca segue com dados faltando). */
void ct_psyq_bios_exit(void) {
    uint32_t *r = g_ct_regs.r;
    debugf("[PSX exit(%ld)] ra=0x%08lX\n", (long)(int32_t)r[4], (unsigned long)r[31]);
    assertf(0, "PSX exit(%ld) ra=0x%08lX: arquivo/leitura do disco invalido", (long)(int32_t)r[4], (unsigned long)r[31]);
}

/* origem: 0x8004AB6C (stub A0:2F rand): gerador congruencial padrao do BIOS (seed 1; next = next*1103515245 + 12345; (next>>16)&0x7FFF) */
void ct_psyq_rand(void) {
    static uint32_t seed = 1;
    seed = seed * 1103515245U + 12345U;
    g_ct_regs.r[2] = (seed >> 16) & 0x7FFFU;
}

/* origem: 0x8004AB7C (stub A0:33 malloc) / 0x8004AB8C (stub A0:34 free): mesmo heap de incremento do malloc da libc do jogo (0x80056D5C) */
static uint32_t s_heap_ptr = 0x80160000U;
void ct_psyq_malloc_bios(void) {
    uint32_t *r = g_ct_regs.r; uint32_t sz = (r[4] + 15U) & ~15U;
    r[2] = s_heap_ptr; s_heap_ptr += sz;
}
void ct_psyq_free_bios(void) { /* heap de incremento: nada a devolver (igual ao free da libc do jogo, 0x80056E0C) */ }

/* origem: 0x8004ABAC sprintf(buf, fmt, ...): so guarda a1..a3 na area de argumentos do chamador e cai em 0x8004ABB8
 * (o formatador inteiro, traduzido pelo gerador como slus_fn_8004ABB8) */
void ct_psyq_sprintf_entry(void) {
    uint32_t *r = g_ct_regs.r;
    ct_wr32(r[29] + 4U, r[5]); ct_wr32(r[29] + 8U, r[6]); ct_wr32(r[29] + 12U, r[7]);
    ct_indirect_dispatch(0x8004ABB8U);
}

/* origem: 0x8004B4FC (wrapper de 0x8004B604: StopCard B0:4C + 0x8004B87C) - o BIOS do cartao nao existe no N64:
 * o cartao e o hal_mcard (SRAM). Devolve 0 como a funcao original. */
void ct_psyq_StopCARD(void) { g_ct_regs.r[2] = 0; }

/* ---- servicos que dependem de hardware do PSX sem equivalente nativo: registram a chamada (uma vez por endereco) ---- */
static void ct_hw_note(uint32_t addr, const char *what) {
    static uint32_t seen[64]; static int n;
    for (int i = 0; i < n; i++) if (seen[i] == addr) return;
    if (n < 64) seen[n++] = addr;
    debugf("[PSXHW] 0x%08lX (%s) chamado ra=0x%08lX a0=0x%08lX: sem equivalente nativo\n", (unsigned long)addr, what,
           (unsigned long)g_ct_regs.r[31], (unsigned long)g_ct_regs.r[4]);
}
/* ---- libgte nativa (so o que o jogo usa: matriz de rotacao/translacao, offset/tela, RotTransPers4 = RTPT + RTPS) ----
 * origem (disassembly do SLUS): 0x800574CC TransMatrix(m,v), 0x800574FC SetRotMatrix (ctc2 0..4), 0x8005752C SetTransMatrix (ctc2 5..7),
 * 0x8005754C SetGeomOffset (ctc2 24,25 = x<<16, y<<16), 0x8005756C SetGeomScreen (ctc2 26), 0x8005757C RotTransPers4 (RTPT sobre v0..v2,
 * RTPS sobre v3, grava SXY0..3, IR0 e flag, devolve SZ3>>2). O GTE em si nao existe: o calculo e C inteiro. */
static struct { int16_t rt[9]; int32_t tr[3]; int32_t ofx, ofy; uint16_t h; int16_t dqa; int32_t dqb; } s_gte;
static int32_t gte_clamp(int64_t v, int32_t lo, int32_t hi) { return v < lo ? lo : (v > hi ? hi : (int32_t)v); }
static uint8_t s_unr[257];
static uint32_t gte_div(uint32_t h, uint32_t sz) {          /* UNR do GTE (divisao por tabela, como o hardware) */
    if (h >= sz * 2U) return 0x1FFFFU;
    static int s_unr_init; if (!s_unr_init) { for (int i = 0; i <= 256; i++) { int v = (0x40000 / (i + 0x100) + 1) / 2 - 0x101; s_unr[i] = (uint8_t)(v < 0 ? 0 : v); } s_unr_init = 1; }
    int z = 0; { uint32_t t = sz & 0xFFFFU; while (z < 16 && !(t & 0x8000U)) { t <<= 1; z++; } }
    uint32_t n = h << z, d = sz << z;
    uint32_t u = (uint32_t)s_unr[(d - 0x7FC0U) >> 7] + 0x101U;
    d = (uint32_t)(((uint64_t)0x2000080U - (uint64_t)d * u) >> 8) & 0xFFFFFFFFU;
    d = (uint32_t)((0x0000080ULL + (uint64_t)d * u) >> 8);
    uint64_t r = (((uint64_t)n * d) + 0x8000U) >> 16;
    return r > 0x1FFFFU ? 0x1FFFFU : (uint32_t)r;
}
static void gte_rtp(uint32_t vaddr, int32_t *sx, int32_t *sy, int32_t *sz, int32_t *ir0) {
    int32_t v[3] = { (int16_t)ct_rd16(vaddr), (int16_t)ct_rd16(vaddr + 2U), (int16_t)ct_rd16(vaddr + 4U) };
    int32_t ir[3];
    for (int i = 0; i < 3; i++) {
        int64_t m = ((int64_t)s_gte.tr[i] << 12) + (int64_t)s_gte.rt[i * 3] * v[0] + (int64_t)s_gte.rt[i * 3 + 1] * v[1] + (int64_t)s_gte.rt[i * 3 + 2] * v[2];
        ir[i] = gte_clamp(m >> 12, -0x8000, 0x7FFF);
        if (i == 2) *sz = gte_clamp(m >> 12, 0, 0xFFFF);
    }
    uint32_t n = gte_div(s_gte.h, (uint32_t)*sz);
    *sx = gte_clamp(((int64_t)s_gte.ofx + (int64_t)ir[0] * n) >> 16, -0x400, 0x3FF);
    *sy = gte_clamp(((int64_t)s_gte.ofy + (int64_t)ir[1] * n) >> 16, -0x400, 0x3FF);
    *ir0 = gte_clamp(((int64_t)s_gte.dqb + (int64_t)s_gte.dqa * n) >> 12, 0, 0x1000);
}
void ct_psyq_gte_TransMatrix(void) { uint32_t *r = g_ct_regs.r; for (int i = 0; i < 3; i++) ct_wr32(r[4] + 0x14U + 4U * i, ct_rd32(r[5] + 4U * i)); r[2] = r[4]; }
void ct_psyq_gte_SetRotMatrix(void) {
    uint32_t *r = g_ct_regs.r;
    for (int i = 0; i < 9; i++) s_gte.rt[i] = (int16_t)ct_rd16(r[4] + 2U * i);
}
void ct_psyq_gte_SetTransMatrix(void) { uint32_t *r = g_ct_regs.r; for (int i = 0; i < 3; i++) s_gte.tr[i] = (int32_t)ct_rd32(r[4] + 0x14U + 4U * i); }
void ct_psyq_gte_SetGeomOffset(void) { uint32_t *r = g_ct_regs.r; s_gte.ofx = (int32_t)(r[4] << 16); s_gte.ofy = (int32_t)(r[5] << 16); }
void ct_psyq_gte_SetGeomScreen(void) { s_gte.h = (uint16_t)g_ct_regs.r[4]; }
void ct_psyq_gte_RotTransPers4(void) {
    uint32_t *r = g_ct_regs.r; uint32_t sp = r[29];
    int32_t sx[4], sy[4], sz[4], ir0 = 0;
    uint32_t va[4] = { r[4], r[5], r[6], r[7] };
    for (int i = 0; i < 4; i++) gte_rtp(va[i], &sx[i], &sy[i], &sz[i], &ir0);
    for (int i = 0; i < 4; i++) ct_wr32(ct_rd32(sp + 16U + 4U * i), ((uint32_t)(uint16_t)sy[i] << 16) | (uint16_t)sx[i]);
    ct_wr32(ct_rd32(sp + 32U), (uint32_t)ir0);
    ct_wr32(ct_rd32(sp + 36U), 0);        /* flag do GTE: saturacoes nao sao rastreadas (os chamadores nao usam) */
    r[2] = (uint32_t)sz[3] >> 2;
}

#define CDHW(addr, name, ret) void ct_psyq_cdhw_##addr(void) { ct_hw_note(0x##addr##U, name); g_ct_regs.r[2] = (ret); }
/* libcd por registradores do controlador de CD (CdControlB / CdReady / CdSync / CdGetSector / CdDiskReady): o motor de
 * leitura assincrona do SLUS (0x8003C0C8..0x8003E64C) nao tem controlador; todo o carregamento passa por cd_load (DFS).
 * Devolve 0 (falha) para o motor nao seguir com dados que nao existem. */
CDHW(80050D5C, "libcd CdDiskReady", 0)
CDHW(80050DCC, "libcd CdSync", 0)
CDHW(80050E2C, "libcd CdReady", 0)
CDHW(800510FC, "libcd CdControlB", 0)
CDHW(8005126C, "libcd CdGetSector (DMA3)", 0)
CDHW(800513DC, "libcd CdGetDiskType/Status", 0)
CDHW(800515EC, "libapi ResetCallback/CdInit", 0)

#define DEADFN(addr, name) void ct_psyq_##name##_##addr(void) { ct_hw_note(0x##addr##U, #name " (codigo morto)"); g_ct_regs.r[2] = 0; }
DEADFN(8004B51C, dead) DEADFN(8004B52C, dead) DEADFN(8004B5BC, dead)
DEADFN(8004E4DC, movie) DEADFN(8004E6DC, movie) DEADFN(8004E7EC, movie) DEADFN(8004E95C, movie) DEADFN(8004E9EC, movie)
DEADFN(8004EADC, movie) DEADFN(8004EBBC, movie) DEADFN(80057E34, movie) DEADFN(80057EB0, movie) DEADFN(80057F78, movie)
DEADFN(8005839C, movie) DEADFN(800586EC, movie) DEADFN(800587DC, movie)

/* origem: 0x8004AB3C (stub A0:27 bcopy): bcopy(src, dst, n), RAM com sobreposicao. Antes estava mapeado como memcpy(dst, src, n):
 * Fundamento: o stub e A0:27 da tabela do BIOS do PSX, onde bcopy recebe (src, dst, len). Os chamadores do KOK (0x800FCFD4,
 * 0x800FD0B4) nao decidem sozinhos (nao ha prova por teste diferencial; o Unicorn do tools/difftest precisa de snapshot). */
void ct_psyq_bcopy(void) {
    uint32_t *r = g_ct_regs.r; uint32_t s = r[4], d = r[5], n = r[6];
    if (d <= s) { for (uint32_t i = 0; i < n; i++) ct_wr8(d + i, (uint8_t)ct_rd8(s + i)); }
    else { for (uint32_t i = n; i-- > 0;) ct_wr8(d + i, (uint8_t)ct_rd8(s + i)); }
    r[2] = d;
}

/* origem: 0x8004AB2C (stub A0:24 strstr): ponteiro da primeira ocorrencia de a1 em a0, ou 0 */
void ct_psyq_strstr(void) {
    uint32_t *r = g_ct_regs.r; uint32_t h = r[4], nd = r[5];
    r[2] = 0;
    if (!ct_rd8(nd)) { r[2] = h; return; }
    for (; ct_rd8(h); h++) {
        uint32_t i = 0;
        while (ct_rd8(nd + i) && ct_rd8(h + i) == ct_rd8(nd + i)) i++;
        if (!ct_rd8(nd + i)) { r[2] = h; return; }
    }
}

#ifdef CT_DEV_GTETEST
/* so medicao: rotacao identidade, H=1000, offset (160,120): v=(100,50,2000) -> SX=160+50=210, SY=120+25=145; v=(-300,90,1500) -> 160-200=-40... */
void ct_gte_selftest(void) {
    static const int16_t vs[4][4] = { {100,50,2000,0}, {-300,90,1500,0}, {0,0,1000,0}, {1000,-1000,4000,0} };
    s_gte.rt[0] = s_gte.rt[4] = s_gte.rt[8] = 0x1000; s_gte.tr[0] = s_gte.tr[1] = s_gte.tr[2] = 0;
    s_gte.ofx = 160 << 16; s_gte.ofy = 120 << 16; s_gte.h = 1000;
    for (int i = 0; i < 4; i++) { int32_t sx, sy, sz, ir0; uint32_t a = 0x80100000U + 8U * i;
        for (int k = 0; k < 3; k++) ct_wr16(a + 2U * k, (uint16_t)vs[i][k]);
        gte_rtp(a, &sx, &sy, &sz, &ir0);
        debugf("[GTE] v=(%d,%d,%d) -> sx=%ld sy=%ld sz=%ld (esperado sx=%d sy=%d)\\n", vs[i][0], vs[i][1], vs[i][2], (long)sx, (long)sy, (long)sz,
               160 + (int)((long)vs[i][0] * 1000 / vs[i][2]), 120 + (int)((long)vs[i][1] * 1000 / vs[i][2])); }
}
#endif
