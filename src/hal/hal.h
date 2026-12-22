#ifndef CT_HAL_H
#define CT_HAL_H

#include <stdint.h>
#include <stdbool.h>

/* PSX Pad button bitmask (matches libpad PadRead format) */
/* PSX libpad PadRead() bit layout (active-high), verified against the oracle's PadRead stub */
#define PSX_PAD_L2       0x0001
#define PSX_PAD_R2       0x0002
#define PSX_PAD_L1       0x0004
#define PSX_PAD_R1       0x0008
#define PSX_PAD_TRIANGLE 0x0010
#define PSX_PAD_CIRCLE   0x0020
#define PSX_PAD_CROSS    0x0040
#define PSX_PAD_SQUARE   0x0080
#define PSX_PAD_SELECT   0x0100
#define PSX_PAD_L3       0x0200
#define PSX_PAD_R3       0x0400
#define PSX_PAD_START    0x0800
#define PSX_PAD_UP       0x1000
#define PSX_PAD_RIGHT    0x2000
#define PSX_PAD_DOWN     0x4000
#define PSX_PAD_LEFT     0x8000

/* Blend / ABR modes (PSX GPU) */
#define HAL_BLEND_NONE   0
#define HAL_BLEND_HALF   1  /* 0.5*B + 0.5*F */
#define HAL_BLEND_ADD    2  /* B + F */
#define HAL_BLEND_SUB    3  /* B - F */
#define HAL_BLEND_ADD25  4  /* B + 0.25*F */

typedef struct {
    uint32_t frames;
    uint32_t logic_us;
    uint32_t draw_us;
    uint32_t total_us;
    uint32_t worst_us;
    uint32_t over16_count;
    uint64_t sum_total_us;
    uint64_t win_logic_us, win_draw_us;   /* janela de 60 quadros (medicao A/B) */
    uint32_t uploads_per_frame;
    uint32_t prims_per_frame;
    uint32_t wram_hash;
} hal_diag_t;

extern hal_diag_t g_hal_diag;

/* Graphics HAL (replaces PSX libgpu: ResetGraph, LoadImage, DrawOTag, VSync) */
void hal_gfx_init(void);
void hal_gfx_begin_frame(void);
void hal_gfx_end_frame(void);
uint32_t hal_gfx_last_draw_us(void);
uint32_t hal_gfx_last_wait_us(void);
void hal_gfx_clear_screen(uint8_t r, uint8_t g, uint8_t b);
void hal_gfx_set_disp_mask(int enable);
void hal_gfx_suspend(void);
void hal_gfx_set_xscale(float s);
void hal_gfx_set_drawenv(int cliph);
void hal_gfx_resume(void);
uint32_t hal_vsync(int mode);

/* Upload CLUT (BGR555 -> N64 RGBA5551) */
void hal_gfx_store_vram(int x, int y, int w, int h, uint8_t *dst_le);
void hal_gfx_move_vram(int sx, int sy, int w, int h, int dx, int dy);
void hal_gfx_load_vram(int x, int y, int w, int h, const uint8_t *src_le);


/* Submit primitives directly (replaces ClearOTagR + AddPrim + DrawOTag) */
void hal_gfx_draw_sprt(int16_t x, int16_t y, uint8_t u, uint8_t v,
                       int16_t w, int16_t h, uint16_t tpage, uint16_t clut,
                       uint8_t r, uint8_t g, uint8_t b, int semi_trans, int z_order);

void hal_gfx_draw_tile(int16_t x, int16_t y, int16_t w, int16_t h,
                       uint8_t r, uint8_t g, uint8_t b, int semi_trans, int z_order);

/* Poligonos sem textura (F3/F4/G3/G4): n = 3 ou 4 vertices, cores por vertice (flat repete a mesma cor) */
void hal_gfx_draw_tquad(const int16_t *xy, const uint8_t *uv, uint16_t tpage, uint16_t clut, uint8_t r, uint8_t g, uint8_t b, int semi_trans, int z_order);
void hal_gfx_draw_poly(int n, const int16_t *xy, const uint8_t *rgb, uint16_t tpage, int semi_trans, int z_order);

/* CD / DFS HAL (replaces SLUS cd_load / cd_wait_idle) */
int hal_cd_load(const char *psx_path, uint32_t dst, uint32_t max_bytes);
int hal_cd_load_sectors(const char *psx_path, uint32_t dst, int32_t nsect, int32_t off_sect);   /* dst = endereco PSX (RAM em palavras nativas) */

/* Pad HAL (replaces PSX PadRead) */
uint32_t hal_pad_read(int port);

/* Diagnostics */
void hal_diag_update(uint32_t logic_us, uint32_t draw_us);
void hal_diag_print(void);

#endif /* CT_HAL_H */
