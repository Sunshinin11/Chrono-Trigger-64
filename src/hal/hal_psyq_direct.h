#ifndef CT_HAL_PSYQ_DIRECT_H
#define CT_HAL_PSYQ_DIRECT_H
/* Servicos PsyQ (libgpu/libgte/libc do SLUS) como funcoes nativas, chamadas direto pelo codigo gerado
 * (tools/psyq_direct.txt). Cada funcao registra o endereco de origem em hal_psyq_direct.c. */
void ct_psyq_ret0(void);        /* servicos GPU sem efeito observavel no N64 (DrawSync etc.): devolvem 0 */
void ct_psyq_ret1(void);        /* servicos que devolvem 1 (sucesso) */
void ct_psyq_GetSp(void);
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
void ct_psyq_setaddr(void);
void ct_psyq_termPrim(void);
void ct_psyq_rsin(void);
void ct_psyq_rcos(void);
void ct_psyq_OpenTIM(void);
void ct_psyq_ReadTIM_8005628C(void);
void ct_psyq_ReadTIM_80056F5C(void);
#endif
