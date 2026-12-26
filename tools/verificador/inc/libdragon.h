#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
void debugf(const char *f, ...);
#define assertf(c,...) do{ if(!(c)){debugf(__VA_ARGS__);abort();} }while(0)
int dfs_open(const char*); int dfs_read(void*,int,int,int); int dfs_seek(int,int,int); int dfs_size(int); int dfs_close(int);
typedef struct { struct { unsigned d_up:1,d_down:1,d_left:1,d_right:1,a:1,b:1,c_up:1,c_down:1,c_left:1,c_right:1,l:1,r:1,start:1,z:1; } btn; int stick_x, stick_y; } joypad_inputs_t;
#define JOYPAD_PORT_1 0
void joypad_poll(void); joypad_inputs_t joypad_get_inputs(int);
uint64_t get_ticks_us(void); uint64_t get_ticks_ms(void); uint32_t TICKS_READ(void);
#define TICKS_FROM_US(x) ((x)*47)
void register_VI_handler(void (*)(void));
#define data_cache_hit_writeback(a,b) ((void)0)
#define data_cache_hit_writeback_invalidate(a,b) ((void)0)
#define data_cache_hit_invalidate(a,b) ((void)0)
#define PhysicalAddr(x) ((uint32_t)(uintptr_t)(x))
#define UncachedAddr(x) (x)
int sram_detect(void); void sram_read(void*,uint32_t,int); void sram_write(const void*,uint32_t,int);
typedef struct{int total,used;} heap_stats_t;
#define sys_get_heap_stats(h) ((void)0)
