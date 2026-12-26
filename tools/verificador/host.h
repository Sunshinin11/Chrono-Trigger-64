#pragma once
#include <stdint.h>
void host_io(uint32_t a,int w); void host_msg(const char*f,...); void host_quadro(void); extern int g_desenha, g_interp; extern uint32_t g_vf;

void host_modo(void);
