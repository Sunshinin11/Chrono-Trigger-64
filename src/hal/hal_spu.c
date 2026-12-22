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
#include <mixer.h>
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
    uint32_t t_us;        /* ultimo avanco virtual (voz muda) */
    int16_t  s0, s1;      /* par de amostras de origem em volta da posicao de reamostragem */
    uint32_t frac;        /* fracao 16.16 entre s0 e s1 */
    int      primed;
} voice_t;

static voice_t s_v[SPU_NVOICES];
#ifdef CT_DIAG_SPU
/* medicao por componente (us acumulados): so diagnostico, desligado por padrao */
static uint32_t d_hist[SPU_NVOICES + 1], d_hn, d_hmax, d_hgt6, d_hsum, d_mixus;
static uint32_t d_dec, d_fill, d_res, d_clip, d_prep, d_wr, d_bufs, d_act, d_dn, d_calls, d_frames;
#define DT(v) uint32_t v = TICKS_READ()
#define DA(acc, v) ((acc) += TICKS_READ() - (v))
#else
#define DT(v) (void)0
#define DA(acc, v) (void)0
#endif

static inline uint16_t vreg(int v, int off) { return s_reg[(v * 16 + off) / 2]; }

/* ---------------- ADPCM do PSX ---------------- */
static const int8_t F0[5] = {0, 60, 115, 98, 122};
static const int8_t F1[5] = {0, 0, -52, -55, -60};

/* cache de blocos ADPCM ja decodificados: chave = endereco do bloco + historico de entrada (h1,h2),
   entao o resultado e identico ao decodificar de novo. Invalidado por escrita na RAM do SPU. */
#define BC_N 2048
typedef struct { uint32_t addr; int16_t ih1, ih2, oh1, oh2; int16_t blk[28]; } bcache_t;
static bcache_t s_bc[BC_N];
static void bc_invalidate(uint32_t a, uint32_t len) {
    if (len >= 16U * BC_N) { for (int i = 0; i < BC_N; i++) s_bc[i].addr = 0xFFFFFFFFU; return; }
    uint32_t b0 = (a & ~15U), b1 = a + len;
    for (uint32_t x = b0; x < b1; x += 16) { bcache_t *c = &s_bc[(x >> 4) & (BC_N - 1)]; if (c->addr == (x & (SPU_RAM_SIZE - 1))) c->addr = 0xFFFFFFFFU; }
}

static void decode_block(voice_t *v) {
    const uint8_t *b = &g_spu_ram[v->addr & (SPU_RAM_SIZE - 1)];
    int shift = b[0] & 0x0F, filter = (b[0] >> 4) & 7, flags = b[1];
    bcache_t *bc = &s_bc[((v->addr & (SPU_RAM_SIZE - 1)) >> 4) & (BC_N - 1)];
    int hit = (bc->addr == (v->addr & (SPU_RAM_SIZE - 1)) && bc->ih1 == v->h1 && bc->ih2 == v->h2);
    if (hit) {
        memcpy(v->blk, bc->blk, sizeof(v->blk)); v->h1 = bc->oh1; v->h2 = bc->oh2;
        if (flags & 4) v->rep = v->addr;
        goto done;
    }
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
        bc->addr = v->addr & (SPU_RAM_SIZE - 1); bc->ih1 = v->h1; bc->ih2 = v->h2;
        bc->oh1 = (int16_t)h1; bc->oh2 = (int16_t)h2; memcpy(bc->blk, blk, sizeof(bc->blk));
        v->h1 = (int16_t)h1; v->h2 = (int16_t)h2;
    }
done:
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
#endif
/* gera wlen amostras de origem (taxa da voz, sem reamostrar) em out */
static void voice_fill(int vi, int16_t *out, int wlen, int gain) {
    voice_t *v = &s_v[vi];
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
#if defined(CT_DIAG_SPU)
            { DT(_d0); decode_block(v); DA(d_dec, _d0); d_dn++; }
#elif defined(CT_DIAG_RDP)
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
        int lev = (int)(((int64_t)v->level * gain) >> 15); const int16_t *src = &v->blk[v->bpos];
        for (int k = 0; k < n; k++) out[i + k] = (int16_t)((src[k] * lev) >> 15);
        v->bpos += n; i += n;
    }
}

static uint32_t s_own;                                  /* canais do mixer que o SPU esta usando */
static void voice_keyon(int vi) {
    voice_t *v = &s_v[vi];
#ifdef CT_SPU_RSPMIX
    if (s_own & (1U << vi)) { mixer_ch_stop(vi); s_own &= ~(1U << vi); }
#endif
    memset(v, 0, sizeof(*v));
    v->on = 1; v->addr = (uint32_t)vreg(vi, 6) * 8U; v->rep = v->addr; v->bpos = 28;
    s_endx &= ~(1U << vi);
#ifdef CT_DIAG_SPU
    { static int n; if (n++ >= 24 && n < 120) debugf("[SPUV] keyon v=%d addr=%05lX pitch=%04X vol=%04X/%04X adsr=%04X/%04X\n", vi, (unsigned long)v->addr, vreg(vi,4), vreg(vi,0), vreg(vi,2), vreg(vi,8), vreg(vi,10)); }
#endif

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
        bc_invalidate(s_taddr, words * 4U);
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
        case 0x1A8: bc_invalidate(s_taddr, 2); g_spu_ram[s_taddr] = (uint8_t)v; g_spu_ram[(s_taddr + 1) & (SPU_RAM_SIZE - 1)] = (uint8_t)(v >> 8);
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
    for (int i = 0; i < BC_N; i++) s_bc[i].addr = 0xFFFFFFFFU;
    memset(s_reg, 0, sizeof(s_reg)); memset(s_v, 0, sizeof(s_v)); s_endx = 0;
    s_audio_ready = 1;
}

/* usado pelas cutscenes: para as 24 vozes antes do player de video usar o mixer e as devolve depois */
void ct_spu_silence(void) {
    for (int i = 0; i < SPU_NVOICES; i++) s_v[i].on = 0;
}
void ct_spu_resume(void) {
}

/* chamado uma vez por quadro (e a cada tick do AKAO): volumes, pitch e fim de voz */
/* Mixagem na CPU direto para o buffer de audio (sem o mixer do libdragon: as rodadas curtas dele por canal
 * custavam 60-80 ms por quadro). Cada voz: ADPCM -> reamostragem linear pelo pitch -> volumes L/R. */
#define MIX_CHUNK 256
#ifndef CT_AUDIO_RATE
#define CT_AUDIO_RATE 44100
#endif
/* passo de reamostragem 16.16 por amostra de saida: pitch 0x1000 = 44,1 kHz do SPU original; a taxa de saida e CT_AUDIO_RATE */
#define SPU_STEP16(pit) ((CT_AUDIO_RATE == 44100) ? ((pit) << 4) : (uint32_t)(((uint64_t)(pit) * 16U * 44100U) / CT_AUDIO_RATE))
static int32_t s_acc[MIX_CHUNK * 2];
static int16_t s_src[2 + 2200];

static int voice_muted(voice_t *v, int vi) {
    env_params(v, vi);
    return v->level == 0 && (v->phase == 3 || (v->phase == 2 && !v->inc));
}

static void spu_advance_muted(voice_t *v, int vi, uint32_t now) {
    uint32_t pit0 = vreg(vi, 4); if (pit0 > 0x2000) pit0 = 0x2000;
    if (!v->t_us) v->t_us = now;
    uint32_t dtu = now - v->t_us;
    /* mesma conta em 32 bits quando cabe (dt < 97 ms): evita divisao de 64 bits no VR4300 */
    uint64_t samples = (dtu < 90000U) ? (uint64_t)(((dtu * 44100U) / 1000000U) * pit0 / 4096U)
                                       : (uint64_t)dtu * 44100ULL / 1000000ULL * pit0 / 4096ULL;
    v->t_us = now;
    uint32_t blocks = (uint32_t)((samples + v->bpos) / 28); v->bpos = (int)((samples + v->bpos) % 28);
    for (uint32_t b = 0; b < blocks && b < 20000 && v->on; b++) {
        const uint8_t *bb = &g_spu_ram[v->addr & (SPU_RAM_SIZE - 1)];
        int flags = bb[1];
        if (flags & 4) v->rep = v->addr;
        if (flags & 1) { s_endx |= 1U << vi; if (flags & 2) v->addr = v->rep; else { v->ended = 1; v->on = 0; } }
        else v->addr = (v->addr + 16) & (SPU_RAM_SIZE - 1);
    }
}

static void spu_mix(int16_t *buf, int nframes) {
    uint16_t mlr = s_reg[0x180 / 2], mrr = s_reg[0x182 / 2];
    if (!mlr && !mrr) { mlr = mrr = 0x3FFF; }
    float mvl = (float)(int16_t)(mlr << 1) / 32768.0f, mvr = (float)(int16_t)(mrr << 1) / 32768.0f;
    if (mvl < 0) mvl = -mvl;
    if (mvr < 0) mvr = -mvr;
    DT(tp0);
    uint32_t now = get_ticks_us();
    int gl[SPU_NVOICES], gr[SPU_NVOICES], gmx[SPU_NVOICES], act[SPU_NVOICES], nact = 0;
    for (int i = 0; i < SPU_NVOICES; i++) {
        voice_t *v = &s_v[i];
        if (!v->on) continue;
        if (voice_muted(v, i)) { spu_advance_muted(v, i, now); continue; }
        uint16_t lr = vreg(i, 0), rr = vreg(i, 2);
        float l = (float)(int16_t)(lr << 1) / 32768.0f, r = (float)(int16_t)(rr << 1) / 32768.0f;
        if (l < 0) l = -l;
        if (r < 0) r = -r;
        { /* o ganho do canal mais alto vai para dentro da voz (voice_fill); o outro canal so escala por razao: 1 multiplicacao por amostra no laco de mistura */
          int a_l = (int)(l * mvl * 32768.0f), a_r = (int)(r * mvr * 32768.0f);
          a_l = a_l > 32768 ? 32768 : a_l; a_r = a_r > 32768 ? 32768 : a_r;
          int mx = a_l > a_r ? a_l : a_r;
          gmx[nact] = mx; gl[nact] = mx ? (int)(((int64_t)a_l << 15) / mx) : 0; gr[nact] = mx ? (int)(((int64_t)a_r << 15) / mx) : 0; }
        act[nact++] = i;
    }
#ifdef CT_DIAG_SPU
    d_act += nact; DA(d_prep, tp0);
    d_hist[nact]++; d_hn++; d_hsum += nact; if ((uint32_t)nact > d_hmax) d_hmax = (uint32_t)nact; if (nact > 6) d_hgt6++;
#endif
    for (int off = 0; off < nframes; off += MIX_CHUNK) {
        int n = nframes - off; if (n > MIX_CHUNK) n = MIX_CHUNK;
        memset(s_acc, 0, (size_t)n * 2 * sizeof(int32_t));
        for (int a = 0; a < nact; a++) {
            int vi = act[a]; voice_t *v = &s_v[vi];
            if (!v->on) continue;
            uint32_t pit = vreg(vi, 4); if (pit > 0x2000) pit = 0x2000; if (pit < 1) pit = 1;
            uint32_t step16 = SPU_STEP16(pit);
            if (!v->primed) { voice_fill(vi, s_src, 2, gmx[a]); v->s0 = s_src[0]; v->s1 = s_src[1]; v->primed = 1; }
            uint32_t total = v->frac + step16 * (uint32_t)n;
            int adv = (int)(total >> 16);
            s_src[0] = v->s0; s_src[1] = v->s1;
            { DT(tf0); if (adv > 0) voice_fill(vi, s_src + 2, adv, gmx[a]); DA(d_fill, tf0); }
            DT(tr0);
            uint32_t pos = v->frac; int g_l = gl[a], g_r = gr[a];
            int32_t *acc = s_acc;
            if (step16 == 0x10000U && pos == 0) {              /* pitch 0x1000 sem fracao: sem interpolacao */
                if (g_l == 32768 && g_r == 32768) for (int k = 0; k < n; k++) { int sm = s_src[k]; acc[0] += sm; acc[1] += sm; acc += 2; }
                else for (int k = 0; k < n; k++) { int sm = s_src[k]; acc[0] += (sm * g_l) >> 15; acc[1] += (sm * g_r) >> 15; acc += 2; }
                pos = (uint32_t)n << 16;
            } else {
                const int16_t *sp = s_src;
                int k = n;
                if (g_l == 32768 && g_r == 32768) {          /* centro: ganho ja esta na voz */
                  while (k > 1) {
                    int i0 = (int)(pos >> 16), f0 = (int)(pos & 0xFFFF); pos += step16;
                    int i1 = (int)(pos >> 16), f1 = (int)(pos & 0xFFFF); pos += step16;
                    int a0 = sp[i0], a1 = sp[i1];
                    int m0 = a0 + (((sp[i0 + 1] - a0) * f0) >> 16);
                    int m1 = a1 + (((sp[i1 + 1] - a1) * f1) >> 16);
                    acc[0] += m0; acc[1] += m0; acc[2] += m1; acc[3] += m1;
                    acc += 4; k -= 2;
                  }
                  if (k) { int i0 = (int)(pos >> 16), f0 = (int)(pos & 0xFFFF); pos += step16; int a0 = sp[i0]; int m0 = a0 + (((sp[i0 + 1] - a0) * f0) >> 16); acc[0] += m0; acc[1] += m0; }
                  k = 0;
                }
                while (k > 1) {                                /* desenrolado 2x, indices em ponteiro */
                    int i0 = (int)(pos >> 16), f0 = (int)(pos & 0xFFFF); pos += step16;
                    int i1 = (int)(pos >> 16), f1 = (int)(pos & 0xFFFF); pos += step16;
                    int a0 = sp[i0], a1 = sp[i1];
                    int m0 = a0 + (((sp[i0 + 1] - a0) * f0) >> 16);
                    int m1 = a1 + (((sp[i1 + 1] - a1) * f1) >> 16);
                    acc[0] += (m0 * g_l) >> 15; acc[1] += (m0 * g_r) >> 15;
                    acc[2] += (m1 * g_l) >> 15; acc[3] += (m1 * g_r) >> 15;
                    acc += 4; k -= 2;
                }
                if (k) {
                    int i0 = (int)(pos >> 16), f0 = (int)(pos & 0xFFFF); pos += step16;
                    int a0 = sp[i0]; int m0 = a0 + (((sp[i0 + 1] - a0) * f0) >> 16);
                    acc[0] += (m0 * g_l) >> 15; acc[1] += (m0 * g_r) >> 15;
                }
            }
            v->s0 = s_src[adv]; v->s1 = s_src[adv + 1]; v->frac = total & 0xFFFF;
            DA(d_res, tr0);
        }
        DT(tc0);
        int16_t *o = buf + off * 2;
        for (int k = 0; k < n * 2; k++) { int32_t x = s_acc[k]; o[k] = (int16_t)(x > 32767 ? 32767 : (x < -32768 ? -32768 : x)); }
        DA(d_clip, tc0);
    }
}


/* ---- mistura no RSP (mixer da libdragon): a CPU so decodifica ADPCM (cache) e aplica o envelope ADSR na taxa de origem;
   reamostragem pelo pitch, volumes L/R e soma das 24 vozes rodam no RSP. ---- */
#ifdef CT_SPU_RSPMIX
static void wv_read(void *ctx, samplebuffer_t *sbuf, int wpos, int wlen, bool seeking) {
    (void)wpos; (void)seeking;
    int vi = (int)(intptr_t)ctx;
    int16_t *p = samplebuffer_append(sbuf, wlen);
    voice_fill(vi, p, wlen, 32768);
}
static waveform_t s_wv[SPU_NVOICES];
#endif

#ifdef CT_SPU_RSPMIX
static void spu_mix_rsp(int16_t *buf, int nframes) {
    uint16_t mlr = s_reg[0x180 / 2], mrr = s_reg[0x182 / 2];
    if (!mlr && !mrr) { mlr = mrr = 0x3FFF; }
    float mvl = (float)(int16_t)(mlr << 1) / 32768.0f, mvr = (float)(int16_t)(mrr << 1) / 32768.0f;
    if (mvl < 0) mvl = -mvl;
    if (mvr < 0) mvr = -mvr;
    DT(tp0);
    uint32_t now = get_ticks_us();
    for (int i = 0; i < SPU_NVOICES; i++) {
        voice_t *v = &s_v[i];
        uint32_t bit = 1U << i;
        if (!v->on || voice_muted(v, i)) {
            if (s_own & bit) { mixer_ch_stop(i); s_own &= ~bit; }
            if (v->on) spu_advance_muted(v, i, now);
            continue;
        }
        uint16_t lr = vreg(i, 0), rr = vreg(i, 2);
        float l = (float)(int16_t)(lr << 1) / 32768.0f, r = (float)(int16_t)(rr << 1) / 32768.0f;
        if (l < 0) l = -l;
        if (r < 0) r = -r;
        uint32_t pit = vreg(i, 4); if (pit > 0x2000) pit = 0x2000; if (pit < 1) pit = 1;
        if (!(s_own & bit)) {
            s_wv[i].name = "spu"; s_wv[i].bits = 16; s_wv[i].channels = 1; s_wv[i].frequency = 44100.0f;
            s_wv[i].len = WAVEFORM_UNKNOWN_LEN; s_wv[i].read = wv_read; s_wv[i].ctx = (void *)(intptr_t)i;
            mixer_ch_set_limits(i, 16, 88200.0f, 0);
            mixer_ch_play(i, &s_wv[i]);
            s_own |= bit;
        }
        mixer_ch_set_freq(i, (float)pit * (44100.0f / 4096.0f));
        mixer_ch_set_vol(i, l * mvl, r * mvr);
#ifdef CT_DIAG_SPU
        d_act++;
#endif
    }
#ifdef CT_DIAG_SPU
    DA(d_prep, tp0);
    { DT(tm0); mixer_poll(buf, nframes); DA(d_res, tm0); }
#else
    mixer_poll(buf, nframes);
#endif
}
#endif

/* chamado uma vez por quadro (e a cada tick do AKAO): enche os buffers de audio livres */
void ct_spu_update(void) {
    if (!s_audio_ready) return;
#ifdef CT_DIAG_NOMIX
    return;
#endif
    int free_buffers = audio_get_num_buffers() - audio_get_queued_buffers();
    if (free_buffers <= 0) return;
    int fill = free_buffers - 1; if (fill < 1) fill = 1;
#ifdef CT_DIAG_RDP
    uint32_t t0 = TICKS_READ();
#endif
#ifdef CT_DIAG_SPU
    DT(tu0); d_calls++;
#endif
    while (fill-- > 0) {
#ifdef CT_DIAG_SPU
        DT(tw0);
#endif
        int16_t *buf = audio_write_begin();
#ifdef CT_SPU_RSPMIX
        spu_mix_rsp(buf, audio_get_buffer_length());   /* experimental: no ares-64 media 16-30 ms/quadro, pior que a CPU; falta medir em hardware real */
#else
        spu_mix(buf, audio_get_buffer_length());
#endif
        audio_write_end();
#ifdef CT_DIAG_SPU
        d_bufs++; d_mixus += (TICKS_READ() - tw0) / 47;
#endif
    }
#ifdef CT_DIAG_SPU
    DA(d_wr, tu0);
    if (++d_frames % 120 == 0) {
        debugf("[SPU] /chamada(%lu ch,%lu buf, buflen=%d) total=%lu us | prep=%lu fill(env+dec)=%lu (dec=%lu, %lu blocos) resample+mix=%lu clip=%lu | vozes ativas/buf=%lu\n",
            (unsigned long)d_calls, (unsigned long)d_bufs, audio_get_buffer_length(), (unsigned long)(d_wr / 47 / d_calls),
            (unsigned long)(d_prep / 47 / d_calls), (unsigned long)(d_fill / 47 / d_calls), (unsigned long)(d_dec / 47 / d_calls), (unsigned long)(d_dn / d_calls),
            (unsigned long)(d_res / 47 / d_calls), (unsigned long)(d_clip / 47 / d_calls), (unsigned long)(d_bufs ? d_act / d_bufs : 0));
        { uint32_t hn = d_hn ? d_hn : 1;
          debugf("[SPUH] bufs=%lu vozes: media=%lu.%02lu max=%lu >6vozes=%lu%% | custo por voz=%lu us/voz/buffer (mix total %lu us/buffer) | hist:", (unsigned long)d_hn, (unsigned long)(d_hsum / hn), (unsigned long)((d_hsum * 100 / hn) % 100), (unsigned long)d_hmax, (unsigned long)(d_hgt6 * 100 / hn), (unsigned long)(d_hsum ? d_mixus / d_hsum : 0), (unsigned long)(d_mixus / hn));
          for (int q = 0; q <= SPU_NVOICES; q++) if (d_hist[q]) debugf(" %d:%lu", q, (unsigned long)d_hist[q]);
          debugf("\n");
          memset(d_hist, 0, sizeof d_hist); d_hn = d_hmax = d_hgt6 = d_hsum = d_mixus = 0; }
        d_dec = d_fill = d_res = d_clip = d_prep = d_wr = d_bufs = d_act = d_dn = d_calls = 0;
    }
#endif
#ifdef CT_DIAG_RDP
    { static uint32_t k, acc; acc += TICKS_READ() - t0; if ((++k % 60) == 0) { debugf("[MIX] %lu us/frame (cpu mixer)\n", (unsigned long)(acc / 60 / 47)); acc = 0; } }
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
