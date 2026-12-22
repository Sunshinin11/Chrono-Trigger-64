#include "hal.h"
#include <libdragon.h>
#include "hal_native_rt.h"

/*
 * HAL replacement for PsyQ PadRead(0) (SLUS 0x800515B8).
 * Returns the libpad active-high mask for pad 1. The button mapping follows the oracle
 * runtime (A = confirm/Cross, B = cancel/Circle, C-up/C-left = Triangle, C-right = Square, C-down = Select, L/R = L1/R1).
 * O jogo converte esses bits PSX para a mascara SNES com a tabela de 0x800587EC (Cross->A, Circle->B, Triangle->X, Square->Y).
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
    { static uint32_t nm0 = 0xFFFFFFFFu; uint32_t nm = ct_rd32(0x8002EF00U) ^ (ct_rd16(0x8002EF04U) << 3);
      if (f > 400 && nm != nm0) { nm0 = nm; debugf("[NAME] F=%lu %02lX %02lX %02lX %02lX %02lX %02lX cur=%02lX\n", (unsigned long)f, (unsigned long)ct_rd8(0x8002EF00U), (unsigned long)ct_rd8(0x8002EF01U), (unsigned long)ct_rd8(0x8002EF02U), (unsigned long)ct_rd8(0x8002EF03U), (unsigned long)ct_rd8(0x8002EF04U), (unsigned long)ct_rd8(0x8002EF05U), (unsigned long)ct_rd8(0x8002EF06U)); } }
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
#ifdef CT_DEV_REPLAY
/* so medicao: reproduz a mascara bruta do PadRead por numero de quadro (tabela {quadro, mascara} em build/generated/replay_pad.inc, gerada de um log
 * [PADLOG] por tools/icache_layout/mkreplay.py), para duas builds viverem a mesma trajetoria do jogo (hash e capturas comparaveis) */
#include "replay_pad.inc"
static uint32_t replay_mask(void) {
    extern uint32_t g_ct_dbg_frames; static unsigned k; static uint32_t cur;
    while (k < sizeof(g_replay) / sizeof(g_replay[0]) && g_replay[k][0] <= g_ct_dbg_frames) cur = g_replay[k++][1];
    return cur;
}
#endif
uint32_t hal_pad_read(int port) {
    if (port != 0) return 0;
#ifdef CT_DEV_REPLAY
    return replay_mask();
#endif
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
    if (in.btn.c_right)                     m |= PSX_PAD_SQUARE;
    if (in.btn.c_down)                      m |= PSX_PAD_SELECT;
    if (in.btn.l)                           m |= PSX_PAD_L1;
    if (in.btn.r)                           m |= PSX_PAD_R1;
    if (in.btn.start)                       m |= PSX_PAD_START;
#ifdef CT_DEV_AUTOPAD
    m |= autopad_psx();
#endif
#ifdef CT_DIAG_PADLOG   /* so desenvolvimento: mascara bruta do PadRead nativo e a mascara SNES do jogo (0x80032218) quando mudam */
    { extern uint32_t g_ct_dbg_frames; static uint32_t lm = 0xFFFFFFFFu, ls = 0xFFFFFFFFu;
      uint32_t sn = ct_rd16(0x80032218U);
      if (m != lm || sn != ls) { debugf("[PADLOG] F=%lu raw=%04lX snes=%04lX e0f0=%04lX\n", (unsigned long)g_ct_dbg_frames, (unsigned long)m, (unsigned long)sn, (unsigned long)ct_rd16(0x8002E0F0U)); lm = m; ls = sn; } }
#endif
    return m;
}
