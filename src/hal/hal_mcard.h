#ifndef CT_HAL_MCARD_H
#define CT_HAL_MCARD_H
/* Cartao de memoria nativo em SRAM (ver hal_mcard.c). Chamado direto pelo codigo gerado (tools/psyq_direct.txt). */
void ct_mc_Exist(void); void ct_mc_Accept(void);
void ct_mc_ReadFile(void); void ct_mc_WriteFile(void); void ct_mc_ReadData(void); void ct_mc_WriteData(void);
void ct_mc_Open(void); void ct_mc_Close(void); void ct_mc_GetDirentry(void); void ct_mc_CreateFile(void); void ct_mc_Format(void);
void ct_mc_Sync(void);
#endif
