#ifndef CT_HAL_PSYQ_DIRECT_H
#define CT_HAL_PSYQ_DIRECT_H
#include <stdint.h>
/* Servicos PsyQ (libgpu/libgte/libc do SLUS) como funcoes nativas, chamadas direto pelo codigo gerado
 * (tools/psyq_direct.txt). Cada funcao registra o endereco de origem em hal_psyq_direct.c. */
void ct_psyq_ret0(void);        /* servicos GPU sem efeito observavel no N64 (DrawSync etc.): devolvem 0 */
void ct_psyq_ret1(void);        /* servicos que devolvem 1 (sucesso) */
void ct_psyq_GetSp(void);
void ct_psyq_cd_load(void);
void ct_psyq_VSync(void);
void ct_psyq_LoadImage(void);
void ct_psyq_ClearImage(void);
void ct_psyq_DrawOTag(void);
void ct_psyq_bzero(void);
void ct_psyq_PutDispEnv(void);
void ct_psyq_PutDrawEnv(void);
void ct_psyq_SetDefDrawEnv(void);
void ct_psyq_SetDefDispEnv(void);
void ct_psyq_GetClut(void);
void ct_psyq_SetShadeTex(void);
void ct_psyq_SetPolyFT4(void);
void ct_psyq_SetPolyG4(void);
void ct_psyq_SetSprt(void);
void ct_psyq_SetTile(void);
void ct_psyq_SetDrawMode(void);
void ct_psyq_SetDrawTPage(void);
void ct_psyq_setaddr(void);
void ct_psyq_termPrim(void);
void ct_psyq_rsin(void);
void ct_psyq_rcos(void);
void ct_psyq_OpenTIM(void);
void ct_psyq_ReadTIM_8005628C(void);
void ct_psyq_ReadTIM_80056F5C(void);

/* libc/BIOS (A0/B0) como funcoes nativas: a origem de cada uma esta em hal_psyq_direct.c */
void ct_psyq_strlen(void);
void ct_psyq_memchr(void);
void ct_psyq_bios_exit(void);
void ct_psyq_rand(void);
void ct_psyq_malloc_bios(void);
void ct_psyq_free_bios(void);
void ct_psyq_sprintf_entry(void);
void ct_psyq_StopCARD(void);
void ct_psyq_bcopy(void);
void ct_psyq_strstr(void);
void ct_psyq_gte_TransMatrix(void); void ct_psyq_gte_SetRotMatrix(void); void ct_psyq_gte_SetTransMatrix(void);
void ct_psyq_gte_SetGeomOffset(void); void ct_psyq_gte_SetGeomScreen(void); void ct_psyq_gte_RotTransPers4(void);
/* libcd por hardware (controlador de CD): o CD do N64 vem do DFS (cd_load); estas entradas registram a chamada e falham */
void ct_psyq_cdhw_80050D5C(void); void ct_psyq_cdhw_80050DCC(void); void ct_psyq_cdhw_80050E2C(void);
void ct_psyq_cdhw_800510FC(void); void ct_psyq_cdhw_8005126C(void); void ct_psyq_cdhw_800513DC(void); void ct_psyq_cdhw_800515EC(void);
/* alcancaveis so a partir de codigo morto (InitCARD substituido; overlay MOVIE.BIN substituido por hal_fmv): armadilha ruidosa */
void ct_psyq_dead_8004B51C(void); void ct_psyq_dead_8004B52C(void); void ct_psyq_dead_8004B5BC(void);
void ct_psyq_movie_8004E4DC(void); void ct_psyq_movie_8004E6DC(void); void ct_psyq_movie_8004E7EC(void);
void ct_psyq_movie_8004E95C(void); void ct_psyq_movie_8004E9EC(void); void ct_psyq_movie_8004EADC(void);
void ct_psyq_movie_8004EBBC(void); void ct_psyq_movie_80057E34(void); void ct_psyq_movie_80057EB0(void);
void ct_psyq_movie_80057F78(void); void ct_psyq_movie_8005839C(void); void ct_psyq_movie_800586EC(void);
void ct_psyq_movie_800587DC(void);

/* GTE: so LZCS/LZCR (mtc2 $30 / mfc2 $31) sao usados pelo codigo traduzido (raiz quadrada da libgte) */
extern uint32_t g_ct_gte_lzcs;
static inline uint32_t ct_gte_lzcr(uint32_t v) { if ((int32_t)v < 0) v = ~v; return v ? (uint32_t)__builtin_clz(v) : 32U; }
#endif
