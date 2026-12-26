/* Cutscenes (FMV) nativas.
 * O original le MOVIE\*.STR do CD e decodifica no MDEC do PSX. Aqui o video foi convertido offline
 * (tools/convert_fmv.py) para H.264 + ULC e e tocado pelo player do libdragon: decodificacao no
 * RSP, conversao YUV->RGB no RDP, audio no mixer. Nada do MDEC/CD do PSX e emulado.
 * O gancho esta em ct_native_call(0x800A0C50): a funcao "tocar filme N" do overlay MOVIE.BIN. */
#include <libdragon.h>
#include <stdio.h>
#include <malloc.h>
#include <unistd.h>
#include "hal_native_rt.h"
#include "hal.h"

/* indice da tabela de MOVIE.BIN -> nome base em rom:/movie/ (ids 1 e 2 = ESP1/ESP2, ausentes no disco,
 * mesma duracao de ENOSP1/ENOSP2) */
static const char *const s_names[12] = {
    "op", "enosp1", "enosp2", "m1", "m2", "m3", "m4", "m5", "m6", "m7", "enosp1", "enosp2",
};

#ifdef CT_TELEMETRIA
static int s_des, s_ult; static uint32_t s_pior, s_antes;   /* quadros desenhados x ultimo quadro (diferenca = pulados) e maior intervalo */
#endif
#ifndef CT_FMV_FILA
#define CT_FMV_FILA 10   /* quadros prontos de antemao: absorvem as trocas de cena */
#endif
void ct_fmv_ram(int liga);
static void osd(void *ctx, int frame_idx, float time_sec, fmv_control_t *ctrl) {
    (void)ctx; (void)frame_idx; (void)time_sec;
    joypad_poll();
    joypad_buttons_t b = joypad_get_buttons_pressed(JOYPAD_PORT_1);
    /* Pular SOMENTE com Start, nunca automatico e sem timeout: o Start tem de ser solto (apos 3 s) e apertado de novo (borda de subida);
     * Start preso/residual do menu anterior nao conta. Nenhum outro botao pula. */
#ifdef CT_TELEMETRIA
    { uint32_t t = TICKS_READ(); if (frame_idx == 0) s_des = 0, s_pior = 0; else if (TICKS_DISTANCE(s_antes, t) > (int)s_pior) s_pior = TICKS_DISTANCE(s_antes, t); s_antes = t; s_des++; s_ult = frame_idx;
      if (s_des % 150 == 0) debugf("[FMV] t=%.1f desenhados=%d ultimo=%d pior=%lu ms\n", time_sec, s_des, s_ult, (unsigned long)(s_pior / 46875U)), s_pior = 0; }
#endif
    static int s_armed;
    if (frame_idx == 0) s_armed = 0;
    joypad_buttons_t h = joypad_get_buttons_held(JOYPAD_PORT_1);
    if (time_sec > 3.0f && !h.start) s_armed = 1;
    if (s_armed && b.start) ctrl->stop(ctrl);
#ifdef CT_DEV_FMV_SECS
    if (time_sec > CT_DEV_FMV_SECS) ctrl->stop(ctrl);   /* so para testes: corta o filme para ver o que vem depois */
#endif
}

void ct_fmv_play(uint32_t id) {
    uint32_t idx = (id >= 100U) ? id - 100U : id;
    if (idx > 11U) idx = 11U;
    char vp[48], ap[48];
    snprintf(vp, sizeof(vp), "rom:/movie/%s.h264", s_names[idx]);
    snprintf(ap, sizeof(ap), "rom:/movie/%s.wav64", s_names[idx]);
    FILE *f = fopen(vp, "rb");
    if (!f) { debugf("[FMV] id=%lu: %s nao esta na ROM, pulando\n", (unsigned long)id, vp); return; }
    fclose(f);

    static int s_init;
    if (!s_init) { wav64_init_compression(2); s_init = 1; }
    debugf("[FMV] id=%lu -> %s\n", (unsigned long)id, vp);

    { struct mallinfo mi = mallinfo(); debugf("[FMV] heap usado=%d livre(arena-usado)=%d\n", mi.uordblks, mi.arena - mi.uordblks); }
    { extern void *g_ct_ballast; if (g_ct_ballast) { free(g_ct_ballast); g_ct_ballast = NULL; } }   /* ver ct_native_init: as alocacoes permanentes do 1o filme caem neste buraco baixo */
    ct_spu_silence();
    hal_gfx_suspend();
    { struct mallinfo mi = mallinfo(); debugf("[FMV] apos suspend: usado=%d arena=%d livre=%d fordblks=%d keepcost=%d brk=%p\n", mi.uordblks, mi.arena, mi.arena - mi.uordblks, mi.fordblks, mi.keepcost, sbrk(0)); }
    /* o desenho do jogo deixa TLUT e alpha-compare ligados no RDP; o blitter YUV nao os reseta */
    rdpq_set_mode_standard();
    rdpq_mode_tlut(TLUT_NONE);
    rdpq_mode_alphacompare(0);
    rspq_wait();
    /* o canal pode ter ficado com volume 0 do mixer das vozes do SPU */
    mixer_ch_set_limits(22, 16, 88200.0f, 0);
    mixer_ch_set_limits(23, 16, 88200.0f, 0);
    mixer_ch_set_vol(22, 1.0f, 1.0f);
    mixer_ch_set_vol(23, 1.0f, 1.0f);
    fmv_parms_t p = {
        .disable_display_init = true,   /* usa o video do jogo: poupa memoria e nao pisca */
        .audio_fn = ap,
        .audio_mixer_channel = 22,
        .osd_callback = osd,
        .decode_ahead_pics = CT_FMV_FILA,
    };
    ct_fmv_ram(1);
    fmv_play(vp, &p);
    ct_fmv_ram(0);
    hal_gfx_resume();
    ct_spu_resume();
    debugf("[FMV] fim\n");
}
