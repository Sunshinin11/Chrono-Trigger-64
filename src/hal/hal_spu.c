/*
 * hal_spu.c - audio nativo do Chrono Trigger.
 *
 * O driver AKAO e a libspu do proprio jogo rodam como codigo nativo (traduzidos). Eles configuram
 * as vozes escrevendo nos registradores 0x1F801C00..0x1F801DFF e transferem amostras por DMA
 * (canal 4). Aqui esses registradores e a RAM de amostras (512 KiB) sao apenas DADOS, como a VRAM:
 * nao ha ciclo de SPU nem emulacao de chip. Um mixer nativo (libdragon, 24 canais) le o estado das
 * vozes, decodifica o ADPCM no momento da reproducao, aplica o envelope ADSR e toca no AI do N64.
 * Reverb, ruido, modulacao de frequencia e entrada de CD/XA ainda nao existem (ver README).
 */
#include <libdragon.h>
#include <string.h>
#include "hal_native_rt.h"

#define SPU_RAM_SIZE   0x80000U
#define SPU_NVOICES    24
#define SPU_BASE       0x1F801C00U

uint8_t g_spu_ram[SPU_RAM_SIZE] __attribute__((aligned(16)));
static uint16_t s_reg[0x100];          /* 0x1F801C00..0x1F801DFF, indice = (addr - base) / 2 */
static uint32_t s_taddr;               /* endereco de transferencia (bytes) */
static uint32_t s_madr, s_bcr, s_chcr, s_dpcr, s_dicr;
static uint32_t s_endx;                /* voz terminou (bit por voz) */
static int      s_audio_ready;

typedef struct {
    int      on;
    uint32_t addr;        /* proximo bloco a decodificar (bytes na RAM do SPU) */
    uint32_t rep;         /* endereco de repeticao */
    int16_t  h1, h2;
    int16_t  blk[28];
    int      bpos;        /* proxima amostra no bloco (28 = precisa decodificar) */
    int      ended;       /* flag de fim sem repeticao: so silencio */
    int      phase;       /* 0 attack 1 decay 2 sustain 3 release */
    int      level;       /* envelope 0..0x7FFF */
    int      cnt;         /* contador de ticks do envelope */
    uint32_t macc;        /* acumulador de passo de envelope (16.16 ticks por amostra) */
    int      cycles, delta, expo, inc, sustlvl, slow;
    uint32_t t_us;        /* ultimo avanco virtual (voz muda, fora do mixer) */
} voice_t;

static voice_t s_v[SPU_NVOICES];
static waveform_t s_wave[SPU_NVOICES];

static inline uint16_t vreg(int v, int off) { return s_reg[(v * 16 + off) / 2]; }

/* ---------------- ADPCM do PSX ---------------- */
static const int8_t F0[5] = {0, 60, 115, 98, 122};
static const int8_t F1[5] = {0, 0, -52, -55, -60};

static void decode_block(voice_t *v) {
    const uint8_t *b = &g_spu_ram[v->addr & (SPU_RAM_SIZE - 1)];
    int shift = b[0] & 0x0F, filter = (b[0] >> 4) & 7, flags = b[1];
    if (shift > 12) shift = 9;
    if (filter > 4) filter = 4;
    if (flags & 4) v->rep = v->addr;                       /* inicio de loop */
    {
        const int f0 = F0[filter], f1 = F1[filter];
        int h1 = v->h1, h2 = v->h2;
        int16_t *blk = v->blk;
        const uint8_t *d = b + 2;
        for (int i = 0; i < 28; i += 2) {
            uint32_t byte = *d++;
            int s0 = (int)(int16_t)((byte & 0xF) << 12) >> shift;
            s0 += (f0 * h1 + f1 * h2 + 32) >> 6;
            if (s0 > 32767) s0 = 32767; else if (s0 < -32768) s0 = -32768;
            h2 = h1; h1 = s0;
            int s1 = (int)(int16_t)((byte >> 4) << 12) >> shift;
            s1 += (f0 * h1 + f1 * h2 + 32) >> 6;
            if (s1 > 32767) s1 = 32767; else if (s1 < -32768) s1 = -32768;
            h2 = h1; h1 = s1;
            blk[i] = (int16_t)s0; blk[i + 1] = (int16_t)s1;
        }
        v->h1 = (int16_t)h1; v->h2 = (int16_t)h2;
    }
    v->bpos = 0;
    if (flags & 1) {                                       /* fim de bloco de loop */
        s_endx |= 1U << (int)(v - s_v);
        if (flags & 2) v->addr = v->rep;
        else v->ended = 1;
    } else {
        v->addr = (v->addr + 16) & (SPU_RAM_SIZE - 1);
    }
}

/* ---------------- envelope ADSR (por amostra de origem) ---------------- */
/* parametros da fase atual ficam em cache no voice_t; recalculados no inicio de cada leitura e a cada troca de fase */
static void env_params(voice_t *v, int vi) {
    uint16_t a1 = vreg(vi, 8), a2 = vreg(vi, 10);
    int shift, step, inc, expo;
    switch (v->phase) {
        case 0: expo = (a1 >> 15) & 1; shift = (a1 >> 10) & 31; step = 7 - ((a1 >> 8) & 3); inc = 1; break;
        case 1: expo = 1; shift = (a1 >> 4) & 15; step = -8; inc = 0; break;
        case 2: expo = (a2 >> 15) & 1; inc = !((a2 >> 14) & 1); shift = (a2 >> 8) & 31;
                step = inc ? 7 - ((a2 >> 6) & 3) : -8 + ((a2 >> 6) & 3); break;
        default: expo = (a2 >> 5) & 1; shift = a2 & 31; step = -8; inc = 0; break;
    }
    v->cycles = 1 << (shift > 11 ? shift - 11 : 0);
    v->delta = step << (shift < 11 ? 11 - shift : 0);
    v->expo = expo; v->inc = inc;
    v->sustlvl = (((a1 & 0xF) + 1) << 11);
}

static void env_apply(voice_t *v, int vi) {
    int delta = v->delta, cycles = v->cycles;
    if (v->expo && v->inc && v->level > 0x6000) { /* subida exponencial desacelera acima de 0x6000 */
        if (++v->slow < 4) return;
        v->slow = 0;
    }
    (void)cycles;
    if (v->expo && !v->inc) delta = (delta * v->level) >> 15;
    int l = v->level + delta;
    if (l < 0) l = 0; else if (l > 0x7FFF) l = 0x7FFF;
    v->level = l;
    if (v->phase == 0 && l >= 0x7FFF) { v->phase = 1; env_params(v, vi); }
    else if (v->phase == 1 && l <= v->sustlvl) { v->phase = 2; env_params(v, vi); }
    else if (v->phase == 3 && l == 0) v->on = 0;
}

#ifdef CT_DIAG_RDP
uint32_t g_vr_ticks, g_vr_n, g_vr_samp, g_dec_ticks, g_dec_n;
static void voice_read_impl(void *ctx, samplebuffer_t *sbuf, int wpos, int wlen, bool seeking);
static void voice_read(void *ctx, samplebuffer_t *sbuf, int wpos, int wlen, bool seeking) {
    uint32_t t0 = TICKS_READ(); voice_read_impl(ctx, sbuf, wpos, wlen, seeking); g_vr_ticks += TICKS_READ() - t0; g_vr_n++; g_vr_samp += wlen;
}
static void voice_read_impl(void *ctx, samplebuffer_t *sbuf, int wpos, int wlen, bool seeking) {
#else
static void voice_read(void *ctx, samplebuffer_t *sbuf, int wpos, int wlen, bool seeking) {
#endif
    (void)wpos; (void)seeking;
    int vi = (int)(intptr_t)ctx;
    voice_t *v = &s_v[vi];
    int16_t *out = (int16_t *)samplebuffer_append(sbuf, wlen);
    if (!out) return;
    if (!v->on) { memset(out, 0, (size_t)wlen * 2); return; }
    env_params(v, vi);
    /* passos de envelope (a 44.1 kHz) por amostra de origem = pitch / 0x1000 */
    uint32_t pit = vreg(vi, 4); if (pit > 0x2000) pit = 0x2000;
    uint32_t inc16 = (pit << 16) / 0x1000U;
    int i = 0;
    while (i < wlen) {
        if (!v->on) { memset(out + i, 0, (size_t)(wlen - i) * 2); return; }
        if (v->level == 0 && (v->phase == 3 || (v->phase == 2 && !v->inc))) {
            /* voz muda (envelope em 0 e sem como subir): avanca os blocos sem decodificar, so respeitando flags de fim/loop */
            if (v->bpos >= 28) {
                const uint8_t *bb = &g_spu_ram[v->addr & (SPU_RAM_SIZE - 1)];
                int flags = bb[1];
                if (flags & 4) v->rep = v->addr;
                v->bpos = 0;
                if (flags & 1) { s_endx |= 1U << (int)(v - s_v); if (flags & 2) v->addr = v->rep; else { v->ended = 1; v->on = 0; v->level = 0; } }
                else v->addr = (v->addr + 16) & (SPU_RAM_SIZE - 1);
            }
            int n = 28 - v->bpos; if (n > wlen - i) n = wlen - i;
            memset(out + i, 0, (size_t)n * 2);
            v->bpos += n; i += n;
            v->macc += inc16 * (uint32_t)n; v->macc &= 0xFFFFU;
            continue;
        }
        if (v->bpos >= 28) {
            if (v->ended) { v->on = 0; v->level = 0; continue; }
#ifdef CT_DIAG_RDP
            { uint32_t _d0 = TICKS_READ(); decode_block(v); g_dec_ticks += TICKS_READ() - _d0; g_dec_n++; }
#else
            decode_block(v);
#endif
        }
        int n = 28 - v->bpos; if (n > wlen - i) n = wlen - i;
        /* envelope em passos por bloco: <= 28 amostras (~0,6 ms), inaudivel */
        v->macc += inc16 * (uint32_t)n;
        for (uint32_t t = v->macc >> 16; t; t--) {
            if (++v->cnt >= v->cycles) { v->cnt = 0; env_apply(v, vi); if (!v->on) break; }
        }
        v->macc &= 0xFFFFU;
        int lev = v->level; const int16_t *src = &v->blk[v->bpos];
        for (int k = 0; k < n; k++) out[i + k] = (int16_t)((src[k] * lev) >> 15);
        v->bpos += n; i += n;
    }
}

static void voice_keyon(int vi) {
    voice_t *v = &s_v[vi];
    memset(v, 0, sizeof(*v));
    v->on = 1; v->addr = (uint32_t)vreg(vi, 6) * 8U; v->rep = v->addr; v->bpos = 28;
    s_endx &= ~(1U << vi);
#ifdef CT_DIAG_SPU
    { static int n; if (n++ >= 24 && n < 120) debugf("[SPUV] keyon v=%d addr=%05lX pitch=%04X vol=%04X/%04X adsr=%04X/%04X\n", vi, (unsigned long)v->addr, vreg(vi,4), vreg(vi,0), vreg(vi,2), vreg(vi,8), vreg(vi,10)); }
#endif
    if (!s_audio_ready) return;
    waveform_t *w = &s_wave[vi];
    w->name = "spu"; w->bits = 16; w->channels = 1; w->frequency = 44100.0f;
    w->len = WAVEFORM_MAX_LEN; w->loop_len = 0; w->read = voice_read; w->ctx = (void *)(intptr_t)vi;
    mixer_ch_play(vi, w);
}

static void voice_keyoff(int vi) {
    voice_t *v = &s_v[vi];
    if (v->on && v->phase != 3) { v->phase = 3; v->cnt = 0; env_params(v, vi); }
}

/* ---------------- I/O ---------------- */
static void dma_spu(void) {
    uint32_t words = (s_bcr & 0xFFFFU) * (s_bcr >> 16);
    if (!(s_bcr >> 16)) words = s_bcr & 0xFFFFU;
#ifdef CT_DIAG_SPU
    { static int n; if (n++ < 400 && words != 256) debugf("[SPUD] dma %s madr=%08lX words=%lu taddr=%05lX\n", (s_chcr & 1U) ? "w" : "r", (unsigned long)s_madr, (unsigned long)words, (unsigned long)s_taddr); }
#endif
    if (s_chcr & 1U) {                                     /* RAM -> SPU */
        for (uint32_t i = 0; i < words; i++) {
            uint32_t w = ct_rd32(s_madr + i * 4U);
            uint32_t a = (s_taddr + i * 4U) & (SPU_RAM_SIZE - 1);
            g_spu_ram[a] = (uint8_t)w; g_spu_ram[(a + 1) & (SPU_RAM_SIZE - 1)] = (uint8_t)(w >> 8);
            g_spu_ram[(a + 2) & (SPU_RAM_SIZE - 1)] = (uint8_t)(w >> 16); g_spu_ram[(a + 3) & (SPU_RAM_SIZE - 1)] = (uint8_t)(w >> 24);
        }
    } else {                                               /* SPU -> RAM */
        for (uint32_t i = 0; i < words; i++) {
            uint32_t a = (s_taddr + i * 4U) & (SPU_RAM_SIZE - 1);
            uint32_t w = g_spu_ram[a] | (g_spu_ram[(a + 1) & (SPU_RAM_SIZE - 1)] << 8) |
                         (g_spu_ram[(a + 2) & (SPU_RAM_SIZE - 1)] << 16) | ((uint32_t)g_spu_ram[(a + 3) & (SPU_RAM_SIZE - 1)] << 24);
            ct_wr32(s_madr + i * 4U, w);
        }
    }
    s_taddr = (s_taddr + words * 4U) & (SPU_RAM_SIZE - 1);
    s_reg[(0x1A6) / 2] = (uint16_t)(s_taddr >> 3);
}

static uint32_t io_rd16(uint32_t addr) {
    if (addr >= SPU_BASE && addr < SPU_BASE + 0x200U) {
        uint32_t o = addr - SPU_BASE;
        if (o == 0x1AE) return s_reg[0x1AA / 2] & 0x3FU;               /* SPUSTAT: modo = SPUCNT, sem transferencia pendente */
        if (o == 0x19C) return s_endx & 0xFFFFU;
        if (o == 0x19E) return (s_endx >> 16) & 0xFFU;
        if (o < 0x180 && (o & 0xF) == 12) {                            /* volume atual do envelope */
            int vi = (int)(o >> 4);
            return (uint32_t)s_v[vi].level;
        }
        return s_reg[o / 2];
    }
    return 0;
}

static void io_wr16(uint32_t addr, uint16_t v) {
    if (addr < SPU_BASE || addr >= SPU_BASE + 0x200U) return;
    uint32_t o = addr - SPU_BASE;
    s_reg[o / 2] = v;
    switch (o) {
        case 0x1A6: s_taddr = ((uint32_t)v * 8U) & (SPU_RAM_SIZE - 1); break;
        case 0x1A8: g_spu_ram[s_taddr] = (uint8_t)v; g_spu_ram[(s_taddr + 1) & (SPU_RAM_SIZE - 1)] = (uint8_t)(v >> 8);
                    s_taddr = (s_taddr + 2) & (SPU_RAM_SIZE - 1); s_reg[0x1A6 / 2] = (uint16_t)(s_taddr >> 3); break;
        case 0x188: for (int i = 0; i < 16; i++) if (v & (1U << i)) voice_keyon(i); break;
        case 0x18A: for (int i = 0; i < 8; i++)  if (v & (1U << i)) voice_keyon(16 + i); break;
        case 0x18C: for (int i = 0; i < 16; i++) if (v & (1U << i)) voice_keyoff(i); break;
        case 0x18E: for (int i = 0; i < 8; i++)  if (v & (1U << i)) voice_keyoff(16 + i); break;
        default: break;
    }
}

uint32_t ct_io_rd(uint32_t addr, int bytes) {
    if (addr >= 0x1F8010C0U && addr < 0x1F8010D0U) {
        switch (addr & 0xCU) {
            case 0: return s_madr; case 4: return s_bcr; case 8: return s_chcr & ~0x01000000U;
        }
    }
    if (addr == 0x1F8010F0U) return s_dpcr;
    if (addr == 0x1F8010F4U) return s_dicr;
    if (bytes == 4) return io_rd16(addr) | (io_rd16(addr + 2) << 16);
    if (bytes == 1) { uint32_t w = io_rd16(addr & ~1U); return (addr & 1U) ? (w >> 8) & 0xFF : w & 0xFF; }
    return io_rd16(addr);
}

void ct_io_wr(uint32_t addr, uint32_t v, int bytes) {
    if (addr >= 0x1F8010C0U && addr < 0x1F8010D0U) {
        switch (addr & 0xCU) {
            case 0: s_madr = v & 0x1FFFFFU; s_madr |= 0x80000000U; break;
            case 4: s_bcr = v; break;
            case 8: s_chcr = v; if (v & 0x01000000U) dma_spu(); break;
        }
        return;
    }
    if (addr == 0x1F8010F0U) { s_dpcr = v; return; }
    if (addr == 0x1F8010F4U) { s_dicr = v; return; }
    if (bytes == 4) { io_wr16(addr, (uint16_t)v); io_wr16(addr + 2, (uint16_t)(v >> 16)); return; }
    if (bytes == 2) { io_wr16(addr, (uint16_t)v); return; }
    uint32_t o = addr & ~1U; uint16_t w = (uint16_t)io_rd16(o);
    w = (addr & 1U) ? (uint16_t)((w & 0x00FF) | (v << 8)) : (uint16_t)((w & 0xFF00) | (v & 0xFF));
    io_wr16(o, w);
}

/* ---------------- ligacao com o mixer ---------------- */
void ct_spu_init(void) {
    memset(s_reg, 0, sizeof(s_reg)); memset(s_v, 0, sizeof(s_v)); s_endx = 0;
    for (int i = 0; i < SPU_NVOICES; i++) mixer_ch_set_limits(i, 16, 88200.0f, 0);
    s_audio_ready = 1;
}

/* usado pelas cutscenes: para as 24 vozes antes do player de video usar o mixer e as devolve depois */
void ct_spu_silence(void) {
    for (int i = 0; i < SPU_NVOICES; i++) { mixer_ch_stop(i); s_v[i].on = 0; }
}
void ct_spu_resume(void) {
    for (int i = 0; i < SPU_NVOICES; i++) mixer_ch_set_limits(i, 16, 88200.0f, 0);
}

/* chamado uma vez por quadro (e a cada tick do AKAO): volumes, pitch e fim de voz */
void ct_spu_update(void) {
    if (!s_audio_ready) return;
    /* a BIOS deixa o volume principal em 0x3FFF; a libspu zera no SpuInit e o jogo nao o reescreve:
     * com ambos em 0 usamos o valor padrao do hardware */
    uint16_t mlr = s_reg[0x180 / 2], mrr = s_reg[0x182 / 2];
    if (!mlr && !mrr) { mlr = mrr = 0x3FFF; }
    float mvl = (float)(int16_t)(mlr << 1) / 32768.0f;
    float mvr = (float)(int16_t)(mrr << 1) / 32768.0f;
    if (mvl < 0) mvl = -mvl;
    if (mvr < 0) mvr = -mvr;
    for (int i = 0; i < SPU_NVOICES; i++) {
        voice_t *v = &s_v[i];
        if (!v->on) { if (mixer_ch_playing(i)) mixer_ch_stop(i); continue; }
        env_params(v, i);
        if (v->level == 0 && (v->phase == 3 || (v->phase == 2 && !v->inc))) {
            /* voz muda: so volta com novo key-on. Sai do mixer e avanca virtualmente (flags de fim/loop e ENDX) */
            uint32_t now = get_ticks_us();
            if (mixer_ch_playing(i)) { mixer_ch_stop(i); v->t_us = now; }
            uint32_t pit0 = vreg(i, 4); if (pit0 > 0x2000) pit0 = 0x2000;
            uint64_t samples = (uint64_t)(now - v->t_us) * 44100ULL / 1000000ULL * pit0 / 4096ULL;
            v->t_us = now;
            uint32_t blocks = (uint32_t)((samples + v->bpos) / 28); v->bpos = (int)((samples + v->bpos) % 28);
            for (uint32_t b = 0; b < blocks && b < 20000 && v->on; b++) {
                const uint8_t *bb = &g_spu_ram[v->addr & (SPU_RAM_SIZE - 1)];
                int flags = bb[1];
                if (flags & 4) v->rep = v->addr;
                if (flags & 1) { s_endx |= 1U << i; if (flags & 2) v->addr = v->rep; else { v->ended = 1; v->on = 0; } }
                else v->addr = (v->addr + 16) & (SPU_RAM_SIZE - 1);
            }
            continue;
        }
        uint16_t lr = vreg(i, 0), rr = vreg(i, 2), pit = vreg(i, 4);
        float l = (float)(int16_t)(lr << 1) / 32768.0f, r = (float)(int16_t)(rr << 1) / 32768.0f;
        if (l < 0) l = -l;
        if (r < 0) r = -r;
        if (pit > 0x2000) pit = 0x2000;
        if (pit < 1) pit = 1;
        mixer_ch_set_vol(i, l * mvl, r * mvr);
        mixer_ch_set_freq(i, (float)pit * 44100.0f / 4096.0f);
    }
#ifdef CT_DIAG_SPU
    { static int f; if ((++f % 120) == 0) { int on = 0, pl = 0; for (int i = 0; i < SPU_NVOICES; i++) { on += s_v[i].on; pl += mixer_ch_playing(i); }
        debugf("[SPUM] master=%04X/%04X cnt=%04X on=%d playing=%d v4: vol=%04X/%04X pit=%04X lvl=%d ph=%d\n", s_reg[0x180/2], s_reg[0x182/2], s_reg[0x1AA/2], on, pl, vreg(4,0), vreg(4,2), vreg(4,4), s_v[4].level, s_v[4].phase); } }
#endif
#ifdef CT_DIAG_NOMIX
    return;
#endif
    { 
#ifdef CT_DIAG_RDP
      uint32_t t0 = TICKS_READ(); mixer_try_play(); static uint32_t k, acc; acc += TICKS_READ() - t0; if ((++k % 60) == 0) { extern uint32_t g_vr_ticks, g_vr_n, g_vr_samp, g_dec_ticks, g_dec_n; debugf("[MIX] %lu us/frame voice_read=%lu us calls=%lu samples=%lu dec=%lu us n=%lu\n", (unsigned long)(acc / 60 / 47), (unsigned long)(g_vr_ticks / 60 / 47), (unsigned long)(g_vr_n/60), (unsigned long)(g_vr_samp/60), (unsigned long)(g_dec_ticks/60/47), (unsigned long)(g_dec_n/60)); g_dec_ticks = g_dec_n = 0; acc = 0; g_vr_ticks = g_vr_n = g_vr_samp = 0; }
#else
      mixer_try_play();
#endif
    }
#ifdef CT_DIAG_RDP
    { static int f; if ((++f % 60) == 0) { for (int i = 0; i < SPU_NVOICES; i++) if (s_v[i].on) debugf("[VOX] v%d vol=%04X/%04X pit=%04X lvl=%d ph=%d\n", i, vreg(i,0), vreg(i,2), vreg(i,4), s_v[i].level, s_v[i].phase); debugf("[VOX] ---\n"); } }
#endif
}

/* Quantos ticks do AKAO estao devidos no tempo real. O jogo roda abaixo de 60 quadros/s, mas o
 * sequenciador musical tem de seguir o relogio (senao a musica toca lenta). CT_AKAO_HZ: padrao 60. */
#ifndef CT_AKAO_HZ
#define CT_AKAO_HZ 60
#endif
uint32_t ct_akao_ticks_due(void) {
    static uint64_t t0, done;
    uint64_t now = get_ticks_us();
    if (!t0) { t0 = now; done = 0; }
    uint64_t due = (now - t0) * CT_AKAO_HZ / 1000000ULL;
    if (due <= done) return 0;
    uint64_t n = due - done;
    if (n > 8) { done = due - 1; n = 1; }          /* travou (carregamento): ressincroniza, sem rajada de ticks */
    else done = due;
    return (uint32_t)n;
}
