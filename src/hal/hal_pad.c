#include "hal.h"
#include <libdragon.h>
#include "hal_native_rt.h"

/*
 * HAL replacement for PsyQ PadRead(0) (SLUS 0x800515B8).
 * Returns the libpad active-high mask for pad 1. The button mapping follows the oracle
 * runtime (A = confirm/Cross, B = cancel/Circle, C-up/C-left = Triangle, L/R = L1/R1).
 */
#ifdef CT_DEV_AUTOPAD
extern uint32_t g_ct_dbg_frames;
/* dev: aperta Start e A por 20 quadros a cada 120, depois de CT_DEV_AUTOPAD quadros de desenho */
static int autopad_on(void) { return g_ct_dbg_frames > CT_DEV_AUTOPAD && ((g_ct_dbg_frames - CT_DEV_AUTOPAD) % 120) < 20; }
/* 1o toque so Start; depois so Cross (confirma) */
static uint32_t autopad_psx(void) { return autopad_on() ? (g_ct_dbg_frames - CT_DEV_AUTOPAD < 120 ? PSX_PAD_START : g_ct_dbg_frames - CT_DEV_AUTOPAD < 240 ? 0 : PSX_PAD_CROSS) : 0; }
#ifdef CT_DEV_PADSEQ
/* dev (so medicao): roteiro de botoes, 1 caractere por janela de 120 quadros apos CT_DEV_AUTOPAD:
 * S start, X cross, O circle, T triangle, Q square, U/D/L/R direcoes, '.' nada */
uint32_t g_ct_dbg_sig;
#ifndef CT_DEV_PADHOLD
#define CT_DEV_PADHOLD 20   /* quadros com o botao apertado */
#endif
/* por evento: aperta o botao 20 quadros; o proximo passo so vem quando a cena mudou
 * (assinatura da Ordering Table) e passaram >=60 quadros, ou apos 900 quadros (limite) */
static uint32_t padseq_psx(void) {
    static const char seq[] = CT_DEV_PADSEQ;
    static uint32_t idx, t0, sig0, last_f; static int pressed;
    uint32_t n = sizeof seq - 1, f = g_ct_dbg_frames;
    if (f <= CT_DEV_AUTOPAD || f == last_f) goto out;
    last_f = f;
#ifdef CT_DEV_PADDBG
    if (f > 400 && (f % 100) == 0) { debugf("[PS] F=%lu st=%08lX sub=%08lX flag=%lu fade=%u cur=%u\n", (unsigned long)f, (unsigned long)ct_rd32(0x800ACE34U), (unsigned long)ct_rd32(0x800ACE98U), (unsigned long)ct_rd32(0x800AC980U), (unsigned)ct_rd16(0x800AC97CU), (unsigned)ct_rd16(0x800ACE5EU)); }
#endif
    if (!t0) { t0 = f; sig0 = g_ct_dbg_sig; }
    if (idx >= n) goto out;
    uint32_t dt = f - t0;
    if (dt >= CT_DEV_PADHOLD) pressed = 0; else pressed = 1;
    if (dt >= 60 && ((g_ct_dbg_sig != sig0 && dt >= 90) || dt >= 400 || (seq[idx] == '.' && dt >= 120))) { idx++; t0 = f; sig0 = g_ct_dbg_sig; pressed = 1; debugf("[PADSEQ] passo %lu F=%lu\n", (unsigned long)idx, (unsigned long)f); }
out:;
    char c = idx < n ? seq[idx] : '.';
    if (!pressed) return 0;
    switch (c) { case 'S': return PSX_PAD_START; case 'X': return PSX_PAD_CROSS; case 'O': return PSX_PAD_CIRCLE; case 'T': return PSX_PAD_TRIANGLE;
                 case 'Q': return PSX_PAD_SQUARE; case 'U': return PSX_PAD_UP; case 'D': return PSX_PAD_DOWN; case 'L': return PSX_PAD_LEFT; case 'R': return PSX_PAD_RIGHT; default: return 0; }
}
#define autopad_psx padseq_psx
#endif
#endif
uint32_t hal_pad_read(int port) {
    if (port != 0) return 0;
    joypad_poll();
    joypad_inputs_t in = joypad_get_inputs(JOYPAD_PORT_1);

    uint32_t m = 0;
    if (in.btn.d_up    || in.stick_y >  28) m |= PSX_PAD_UP;
    if (in.btn.d_down  || in.stick_y < -28) m |= PSX_PAD_DOWN;
    if (in.btn.d_left  || in.stick_x < -28) m |= PSX_PAD_LEFT;
    if (in.btn.d_right || in.stick_x >  28) m |= PSX_PAD_RIGHT;
    if (in.btn.a)                           m |= PSX_PAD_CROSS;
    if (in.btn.b)                           m |= PSX_PAD_CIRCLE;
    if (in.btn.c_up || in.btn.c_left)       m |= PSX_PAD_TRIANGLE;
    if (in.btn.c_down)                      m |= PSX_PAD_SELECT;
    if (in.btn.l)                           m |= PSX_PAD_L1;
    if (in.btn.r)                           m |= PSX_PAD_R1;
    if (in.btn.start)                       m |= PSX_PAD_START;
#ifdef CT_DEV_AUTOPAD
    m |= autopad_psx();
#endif
    return m;
}

/*
 * Estado do controle no formato que o jogo (KOK) le na memoria: mascara do SNES.
 * Mesmo mapeamento do caminho AOT (get_n64_snes_pad).
 */
uint16_t hal_pad_read_snes(void) {
    joypad_poll();
    joypad_buttons_t held = joypad_get_buttons_held(JOYPAD_PORT_1);
    joypad_inputs_t inp = joypad_get_inputs(JOYPAD_PORT_1);
    uint16_t snes = 0;
    if (held.b)     snes |= 0x8000;
    if (held.a)     snes |= 0x0080;
    if (held.start) snes |= 0x1000;
    if (held.d_up    || inp.stick_y >  28) snes |= 0x0800;
    if (held.d_down  || inp.stick_y < -28) snes |= 0x0400;
    if (held.d_left  || inp.stick_x < -28) snes |= 0x0200;
    if (held.d_right || inp.stick_x >  28) snes |= 0x0100;
    if (held.l) snes |= 0x0020;
    if (held.r) snes |= 0x0010;
    if (held.c_up || held.c_left) snes |= 0x0040;
#ifdef CT_DEV_AUTOPAD
#ifdef CT_DEV_PADSEQ
    { uint32_t m = padseq_psx();   /* so medicao: o roteiro vale tambem na mascara SNES que o jogo le */
      static const struct { uint32_t psx; uint16_t snes; } mp[] = { {PSX_PAD_START,0x1000},{PSX_PAD_CROSS,0x0080},{PSX_PAD_CIRCLE,0x8000},{PSX_PAD_TRIANGLE,0x0040},
          {PSX_PAD_SQUARE,0x4000},{PSX_PAD_UP,0x0800},{PSX_PAD_DOWN,0x0400},{PSX_PAD_LEFT,0x0200},{PSX_PAD_RIGHT,0x0100} };
      for (unsigned i = 0; i < sizeof mp / sizeof mp[0]; i++) if (m & mp[i].psx) snes |= mp[i].snes;
    }
#else
    if (autopad_on()) snes |= (g_ct_dbg_frames - CT_DEV_AUTOPAD < 120) ? 0x1000 : 0x0080;
#endif
#endif
    return snes;
}
