#include <math.h>
#include "hal_native_rt.h"
#include "hal_psyq_direct.h"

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
    (void)draw;
    uint32_t wpx = ct_rd16(r[4] + 4);
    if (wpx >= 200U && wpx <= 640U) hal_gfx_set_xscale(wpx >= 300U ? 1.0f : 320.0f / (float)wpx);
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

/* origem: 0x800561DC SetDrawMode(p, dfe, dtd, tpage) (e a variante 0x8005611C): cabecalho de 2 palavras com GP0 E1 */
void ct_psyq_SetDrawMode(void) {
    uint32_t *r = g_ct_regs.r;
    uint32_t p = r[4];
    ct_wr8(p + 3, 2);
    ct_wr32(p + 4, 0xE1000000U | (r[7] & 0x1FFU) | (r[6] ? 0x200U : 0U) | (r[5] ? 0x400U : 0U));
    ct_wr32(p + 8, 0);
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

/* origem: 0x80056F5C ReadTIM(tim, out) (variante sem estado) */
void ct_psyq_ReadTIM_80056F5C(void) {
    uint32_t *r = g_ct_regs.r;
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
}
