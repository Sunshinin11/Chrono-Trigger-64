#pragma once
#include <stdint.h>
extern uint8_t ct_lang;                 /* 0 ingles, 1 portugues */
void ct_lang_init(void);
void ct_lang_set(uint8_t l);
int ct_lang_load(const char *path, uint32_t dst, int32_t nsect, int32_t off);
int ct_lang_glifo(int x, int y, uint8_t *row);
void ct_lang_troca(void);              /* item IDIOMA do titulo (era o SLOT 2) */
extern uint32_t ct_lang_fonte;
void ct_lang_vsync(void);
