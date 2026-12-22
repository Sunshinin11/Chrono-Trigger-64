/*
 * hal_spu.c - audio nativo do Chrono Trigger.
 *
 * O driver AKAO e a libspu do proprio jogo rodam como codigo nativo (traduzidos). Eles configuram
 * as vozes escrevendo nos registradores 0x1F801C00..0x1F801DFF e transferem amostras por DMA
 * (canal 4). Os eventos de voz (key on/off) viram comandos do RSP na mesma ordem em que o jogo os emite;
 * o ADPCM, o envelope ADSR, a reamostragem pelo pitch, os volumes e a soma das vozes rodam no RSP
 * (rsp_spu.S). A CPU so mantem os registradores como dados, calcula parametros por buffer e entrega o PCM.
 * Reverb, ruido, modulacao de frequencia e entrada de CD/XA ainda nao existem (ver README).
 *
 * CT_SPU_CPUMIX / CT_DIAG_MIXCMP: ligam a referencia em C (mesma aritmetica do RSP), so para medir/provar equivalencia.
 */
#include <malloc.h>
#include <libdragon.h>
#include <rspq.h>
#include <string.h>
#include "hal_native_rt.h"

#if defined(CT_SPU_CPUMIX) || defined(CT_DIAG_MIXCMP)
#define SPU_REF 1
#endif

#define SPU_RAM_SIZE   0x80000U
#define SPU_NVOICES    24
#define SPU_BASE       0x1F801C00U
#define MIX_FRAMES     1024                  /* tamanho do buffer de audio (frames) */
#define SEG_FRAMES     64
#ifndef CT_AUDIO_RATE
#define CT_AUDIO_RATE 44100
#endif
/* passo de reamostragem 16.16 por amostra de saida: pitch 0x1000 = 44,1 kHz do SPU original; a taxa de saida e CT_AUDIO_RATE */
#define SPU_STEP16(pit) ((CT_AUDIO_RATE == 44100) ? ((pit) << 4) : (uint32_t)(((uint64_t)(pit) * 16U * 44100U) / CT_AUDIO_RATE))

uint8_t g_spu_ram[SPU_RAM_SIZE] __attribute__((aligned(16)));
static uint16_t s_reg[0x100];          /* 0x1F801C00..0x1F801DFF, indice = (addr - base) / 2 */
static uint32_t s_taddr;               /* endereco de transferencia (bytes) */
static uint32_t s_madr, s_bcr, s_chcr, s_dpcr, s_dicr;
static uint32_t s_endx;                /* voz terminou (bit por voz) */
static int      s_audio_ready;

/* estado de uma voz no RSP (128 bytes; os mesmos deslocamentos de rsp_spu.S) */
typedef struct {
    uint32_t addr, rep;                 /* 00 */
    int16_t  h1, h2;                    /* 08 */
    uint8_t  on, ended, phase, primed;  /* 0C */
    int16_t  level; uint16_t sust; int16_t s0, s1; /* 10 */
    uint32_t cnt, macc;                 /* 18 */
    uint32_t cycles; int32_t delta;     /* 20 */
    uint8_t  expo, inc, slow, bpos;     /* 28 */
    uint32_t frac;                      /* 2C */
    uint16_t a1, a2, pitch, gain;       /* 30 */
    uint32_t endx, pad0;                /* 38 */
    int16_t  blk[28];                   /* 40 */
    uint8_t  pad1[8];
} __attribute__((aligned(128))) rvstate_t;
_Static_assert(sizeof(rvstate_t) == 128, "estado de voz do RSP");
static rvstate_t s_rv[SPU_NVOICES];
static uint8_t  s_m_on[SPU_NVOICES];    /* espelho (lido do RSP na sincronizacao) */
static int16_t  s_m_level[SPU_NVOICES];
static uint32_t s_m_tus[SPU_NVOICES];   /* ultimo avanco de voz muda (tempo) */

static inline uint16_t vreg(int v, int off) { return s_reg[(v * 16 + off) / 2]; }

#ifdef CT_DIAG_SPU
/* medicao por componente (us acumulados): so diagnostico, desligado por padrao */
static uint32_t d_hist[SPU_NVOICES + 1], d_hn, d_hmax, d_hgt6, d_hsum, d_mixus;
static uint32_t d_under, d_skip, d_prep, d_wait, d_calls, d_frames, d_bufs, d_act, d_cpu;
#define DT(v) uint32_t v = TICKS_READ()
#define DA(acc, v) ((acc) += TICKS_READ() - (v))
#else
#define DT(v) (void)0
#define DA(acc, v) (void)0
#endif

#ifdef SPU_REF
/* ==================== referencia em C (mesma aritmetica do RSP) ==================== */
typedef struct {
    int      on;
    uint32_t addr, rep;
    int16_t  h1, h2;
    int16_t  blk[28];
    int      bpos, ended, phase, level, cnt;
    uint32_t macc;
    int      cycles, delta, expo, inc, sustlvl, slow;
    int16_t  s0, s1;
    uint32_t frac;
    int      primed;
} voice_t;
static voice_t s_v[SPU_NVOICES];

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
    v->delta = step * (1 << (shift < 11 ? 11 - shift : 0));
    v->expo = expo; v->inc = inc;
    v->sustlvl = (((a1 & 0xF) + 1) << 11);
}

static void env_apply(voice_t *v, int vi) {
    int delta = v->delta;
    if (v->expo && v->inc && v->level > 0x6000) { /* subida exponencial desacelera acima de 0x6000 */
        if (++v->slow < 4) return;
        v->slow = 0;
    }
    if (v->expo && !v->inc) delta = (delta * (v->level * 2)) >> 16;
    int l = v->level + delta;
    if (l < 0) l = 0; else if (l > 0x7FFF) l = 0x7FFF;
    v->level = l;
    if (v->phase == 0 && l >= 0x7FFF) { v->phase = 1; env_params(v, vi); }
    else if (v->phase == 1 && l <= v->sustlvl) { v->phase = 2; env_params(v, vi); }
    else if (v->phase == 3 && l == 0) v->on = 0;
}

/* gera wlen amostras de origem (taxa da voz, sem reamostrar) em out (NULL = descartar) */
static void voice_fill(int vi, int16_t *out, int wlen, int gain) {
    voice_t *v = &s_v[vi];
    if (!v->on) { if (out) memset(out, 0, (size_t)wlen * 2); return; }
    env_params(v, vi);
    uint32_t pit = vreg(vi, 4); if (pit > 0x2000) pit = 0x2000;
    uint32_t inc16 = pit << 4;
    int gain2 = (gain > 32767 ? 32767 : gain) * 2;
    int i = 0;
    while (i < wlen) {
        if (!v->on) { if (out) memset(out + i, 0, (size_t)(wlen - i) * 2); return; }
        if (v->level == 0 && (v->phase == 3 || (v->phase == 2 && !v->inc))) {
            if (v->bpos >= 28) {
                int flags = g_spu_ram[(v->addr & (SPU_RAM_SIZE - 1)) + 1];
                if (flags & 4) v->rep = v->addr;
                v->bpos = 0;
                if (flags & 1) { s_endx |= 1U << (int)(v - s_v); if (flags & 2) v->addr = v->rep; else { v->ended = 1; v->on = 0; v->level = 0; } }
                else v->addr = (v->addr + 16) & (SPU_RAM_SIZE - 1);
            }
            int n = 28 - v->bpos; if (n > wlen - i) n = wlen - i;
            if (out) memset(out + i, 0, (size_t)n * 2);
            v->bpos += n; i += n;
            v->macc += inc16 * (uint32_t)n; v->macc &= 0xFFFFU;
            continue;
        }
        if (v->bpos >= 28) {
            if (v->ended) { v->on = 0; v->level = 0; continue; }
            decode_block(v);
        }
        int n = 28 - v->bpos; if (n > wlen - i) n = wlen - i;
        v->macc += inc16 * (uint32_t)n;
        for (uint32_t t = v->macc >> 16; t; t--) {
            if (++v->cnt >= v->cycles) { v->cnt = 0; env_apply(v, vi); if (!v->on) break; }
        }
        v->macc &= 0xFFFFU;
        int lev = (int)(((uint32_t)v->level * (uint32_t)gain2) >> 16);
        const int16_t *src = &v->blk[v->bpos];
        if (out) for (int k = 0; k < n; k++) out[i + k] = (int16_t)((src[k] * (lev * 2)) >> 16);
        v->bpos += n; i += n;
    }
}
#endif /* SPU_REF */

/* voz muda: nivel 0 e sem como subir (fase de release, ou sustain decrescente) */
static inline int muted_calc(int level, int phase, uint16_t a2) {
    int inc = (phase == 0) ? 1 : (phase == 2 ? !((a2 >> 14) & 1) : 0);
    return level == 0 && (phase == 3 || (phase == 2 && !inc));
}

/* voz muda: avanca blocos/flags de fim e loop no tempo, sem som. So le cabecalhos de bloco (1 byte); roda na CPU com o RSP parado
 * (o RSP so e acionado para vozes que soam: um comando de avanco por voz muda atrasava o mpeg do FMV na mesma fila). */
static void advance_muted_cpu(volatile rvstate_t *r, uint32_t samples, uint32_t pit, uint16_t a1, uint16_t a2) {
    r->a1 = a1; r->a2 = a2; r->pitch = (uint16_t)pit;
    const uint32_t inc16 = pit << 4;
    uint32_t s1 = samples;
    /* o estado vive em memoria sem cache: trabalha em copias locais e grava uma vez */
    uint32_t addr = r->addr, rep = r->rep, bpos = r->bpos, macc = r->macc;
    uint32_t on = r->on, ended = r->ended, endx = r->endx, level = (uint16_t)r->level;
    while (s1 > 0 && on) {
        if (bpos >= 28) {
            uint8_t flags = g_spu_ram[(addr & (SPU_RAM_SIZE - 1)) + 1];
            if (flags & 4) rep = addr;
            bpos = 0;
            if (flags & 1) {
                endx = 1;
                if (flags & 2) addr = rep;
                else { ended = 1; on = 0; level = 0; }
            } else addr = (addr + 16) & (SPU_RAM_SIZE - 1);
        }
        uint32_t n = 28U - bpos; if (n > s1) n = s1;
        bpos += n; s1 -= n;
        macc = (macc + inc16 * n) & 0xFFFFU;
    }
    r->addr = addr; r->rep = rep; r->bpos = (uint8_t)bpos; r->macc = macc;
    r->on = (uint8_t)on; r->ended = (uint8_t)ended; r->endx = endx; r->level = (int16_t)level;
}

/* ==================== comandos do RSP ==================== */
DEFINE_RSP_UCODE(rsp_spu);
static uint32_t s_rsp_id;
static int s_dirty;            /* ha comandos do mixer enfileirados desde o ultimo sync */
#define DCACHE_ENTRIES 4096
/* cache de blocos ADPCM decodificados (RDRAM, escrita so pelo RSP). Fica no BSS e nao no heap: a posicao dela no meio do heap
 * (acima dos buffers de textura devolvidos no dlopen) impedia juntar o espaco livre que o DSO grande da batalha precisa (2,5 MB) */
static uint8_t s_dcache_mem[DCACHE_ENTRIES * 64U] __attribute__((aligned(64)));
static uint8_t *s_dcache = s_dcache_mem;
static uint32_t s_gen = 1;     /* geracao do conteudo da RAM do SPU: troca quando a RAM de amostras muda */
enum { SPUC_VOICE = 1, SPUC_FINISH = 2, SPUC_KEYON = 3, SPUC_KEYOFF = 4, SPUC_ADVANCE = 5 };
static void rsp_spu_init(void) {
    if (s_rsp_id) return;
    rspq_init();
    s_rsp_id = rspq_overlay_register(&rsp_spu);
    uint32_t *st = (uint32_t *)rspq_overlay_get_state(&rsp_spu);
    st = UncachedAddr(st);
    st[0] = PhysicalAddr(g_spu_ram);
    memset(UncachedAddr(s_dcache), 0, (size_t)DCACHE_ENTRIES * 64U);
    data_cache_hit_invalidate(s_dcache, (size_t)DCACHE_ENTRIES * 64U);   /* o zero do BSS pode ter ficado sujo na cache de dados da CPU */
    st[1] = PhysicalAddr(s_dcache);
}
static void dcache_bump(void) {
    if (++s_gen > 0x1FFF) { memset(UncachedAddr(s_dcache), 0, (size_t)DCACHE_ENTRIES * 64U); s_gen = 1; }
}
static inline void rsp_voice(uint32_t first, uint32_t nseg, int vi, void *acc, uint32_t step16, uint32_t gl16, uint32_t gr16,
                             uint32_t a1a2, uint32_t pitchgain) {
    s_dirty = 1; rspq_write(s_rsp_id, SPUC_VOICE, (first << 23) | (nseg << 16) | s_gen, PhysicalAddr(&s_rv[vi]), PhysicalAddr(acc), step16, gl16, gr16, a1a2, pitchgain);
}
static inline void rsp_finish(uint32_t nseg, const void *acc, void *out) {
    s_dirty = 1; rspq_write(s_rsp_id, SPUC_FINISH, nseg << 16, PhysicalAddr(acc), PhysicalAddr(out));
}
static inline void rsp_keyon(int vi, uint32_t addr) {
    s_dirty = 1; rspq_write(s_rsp_id, SPUC_KEYON, 0, PhysicalAddr(&s_rv[vi]), addr);
}
static inline void rsp_keyoff(int vi, uint32_t a1a2) {
    s_dirty = 1; rspq_write(s_rsp_id, SPUC_KEYOFF, 0, PhysicalAddr(&s_rv[vi]), a1a2);
}
static inline void rsp_advance(int vi, uint32_t samples, uint32_t a1a2, uint32_t pitch) {
    s_dirty = 1; rspq_write(s_rsp_id, SPUC_ADVANCE, s_gen, PhysicalAddr(&s_rv[vi]), samples, a1a2, pitch);
}
/* espera o RSP terminar tudo que foi enfileirado (estados das vozes ficam legiveis na RDRAM) */
static void rsp_sync(void) {
    if (!s_dirty) return;      /* nada do mixer na fila: nao espera trabalho alheio (FMV, RDP) */
    s_dirty = 0;
    rspq_syncpoint_t sp = rspq_syncpoint_new();
    rspq_flush();
    rspq_syncpoint_wait(sp);
}
static inline volatile rvstate_t *rvu(int vi) { return (volatile rvstate_t *)UncachedAddr(&s_rv[vi]); }

/* ---------------- eventos de voz (como o SPU recebe os registradores KON/KOFF) ---------------- */
static void voice_keyon(int vi) {
    s_endx &= ~(1U << vi);
    s_m_on[vi] = 1; s_m_level[vi] = 0; s_m_tus[vi] = 0;
    rsp_keyon(vi, (uint32_t)vreg(vi, 6) * 8U);
#ifdef SPU_REF
    {
        voice_t *v = &s_v[vi];
        memset(v, 0, sizeof(*v));
        v->on = 1; v->addr = (uint32_t)vreg(vi, 6) * 8U; v->rep = v->addr; v->bpos = 28;
    }
#endif
#ifdef CT_DIAG_SPU
    { static int n; if (n++ >= 24 && n < 120) debugf("[SPUV] keyon v=%d addr=%05lX pitch=%04X vol=%04X/%04X adsr=%04X/%04X\n", vi, (unsigned long)vreg(vi,6) * 8UL, vreg(vi,4), vreg(vi,0), vreg(vi,2), vreg(vi,8), vreg(vi,10)); }
#endif
}

static void voice_keyoff(int vi) {
    rsp_keyoff(vi, ((uint32_t)vreg(vi, 8) << 16) | vreg(vi, 10));
#ifdef SPU_REF
    {
        voice_t *v = &s_v[vi];
        if (v->on && v->phase != 3) { v->phase = 3; v->cnt = 0; env_params(v, vi); }
    }
#endif
}

/* ---------------- I/O ---------------- */
static void dma_spu(void) {
    uint32_t words = (s_bcr & 0xFFFFU) * (s_bcr >> 16);
    if (!(s_bcr >> 16)) words = s_bcr & 0xFFFFU;
#ifdef CT_DIAG_SPU
    { static int n; if (n++ < 400 && words != 256) debugf("[SPUD] dma %s madr=%08lX words=%lu taddr=%05lX\n", (s_chcr & 1U) ? "w" : "r", (unsigned long)s_madr, (unsigned long)words, (unsigned long)s_taddr); }
#endif
    if (s_chcr & 1U) {                                     /* RAM -> SPU */
        rsp_sync();                                        /* o RSP pode estar lendo a RAM de amostras */
        dcache_bump();
        for (uint32_t i = 0; i < words; i++) {
            uint32_t w = ct_rd32(s_madr + i * 4U);
            uint32_t a = (s_taddr + i * 4U) & (SPU_RAM_SIZE - 1);
            g_spu_ram[a] = (uint8_t)w; g_spu_ram[(a + 1) & (SPU_RAM_SIZE - 1)] = (uint8_t)(w >> 8);
            g_spu_ram[(a + 2) & (SPU_RAM_SIZE - 1)] = (uint8_t)(w >> 16); g_spu_ram[(a + 3) & (SPU_RAM_SIZE - 1)] = (uint8_t)(w >> 24);
        }
        {   /* o RSP le a RAM de amostras pela RDRAM: devolve ao ponto de coerencia so o trecho escrito (com volta ao inicio) */
            uint32_t a0 = s_taddr & ~15U, nb = (words * 4U + (s_taddr & 15U) + 15U) & ~15U;
            if (a0 + nb <= SPU_RAM_SIZE) data_cache_hit_writeback(&g_spu_ram[a0], nb);
            else { data_cache_hit_writeback(&g_spu_ram[a0], SPU_RAM_SIZE - a0); data_cache_hit_writeback(g_spu_ram, nb - (SPU_RAM_SIZE - a0)); }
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
            return (uint32_t)(uint16_t)s_m_level[vi];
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
        case 0x1A8: rsp_sync(); dcache_bump(); g_spu_ram[s_taddr] = (uint8_t)v; g_spu_ram[(s_taddr + 1) & (SPU_RAM_SIZE - 1)] = (uint8_t)(v >> 8);
                    data_cache_hit_writeback(&g_spu_ram[s_taddr & ~15U], 32);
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
#define RSP_STAGES 4
static int16_t s_stage[RSP_STAGES][MIX_FRAMES * 2] __attribute__((aligned(16)));
static int16_t s_racc[2 * MIX_FRAMES] __attribute__((aligned(16)));
static int s_st_head, s_st_cnt;          /* fila de buffers ja mixados (ou em mixagem) e ainda nao entregues ao AI */
void ct_spu_init(void) {
    memset(s_reg, 0, sizeof(s_reg)); s_endx = 0;
    memset(s_m_on, 0, sizeof s_m_on); memset(s_m_level, 0, sizeof s_m_level); memset(s_m_tus, 0, sizeof s_m_tus);
    memset(s_rv, 0, sizeof s_rv);
    data_cache_hit_writeback_invalidate(s_rv, sizeof s_rv);
    data_cache_hit_writeback_invalidate(s_racc, sizeof s_racc);
    data_cache_hit_writeback_invalidate(s_stage, sizeof s_stage);
#ifdef SPU_REF
    memset(s_v, 0, sizeof(s_v));
#endif
    rsp_spu_init();
    s_audio_ready = 1;
}

/* usado pelas cutscenes: para as 24 vozes antes do player de video usar o mixer e as devolve depois */
void ct_spu_silence(void) {
    rsp_sync();
    for (int i = 0; i < SPU_NVOICES; i++) { rvu(i)->on = 0; s_m_on[i] = 0; s_m_level[i] = 0; }
#ifdef SPU_REF
    for (int i = 0; i < SPU_NVOICES; i++) s_v[i].on = 0;
#endif
}
void ct_spu_resume(void) {
}

/* ---------------- mistura ---------------- */

static void mirror_from_rsp(void) {
    for (int i = 0; i < SPU_NVOICES; i++) {
        volatile rvstate_t *r = rvu(i);
        s_m_on[i] = r->on; s_m_level[i] = r->level;
        if (r->endx) s_endx |= 1U << i;
    }
}

#ifdef SPU_REF
/* referencia em C do RSP, em um buffer: devolve em ref o PCM esperado */
static void spu_mix_ref(int16_t *ref, int nframes, const int *act, int nact, const int *gl, const int *gr, const int *gmx) {
    static int16_t accl[MIX_FRAMES], accr[MIX_FRAMES];
    static int16_t src[2 + 2 * SEG_FRAMES + 8];
    memset(accl, 0, sizeof accl); memset(accr, 0, sizeof accr);
    for (int a = 0; a < nact; a++) {
        int vi = act[a]; voice_t *v = &s_v[vi];
        uint32_t pit = vreg(vi, 4); if (pit > 0x2000) pit = 0x2000; if (pit < 1) pit = 1;
        uint32_t step16 = SPU_STEP16(pit);
        uint32_t g_l = (uint32_t)gl[a] * 2U, g_r = (uint32_t)gr[a] * 2U;
        if (g_l > 65535U) g_l = 65535U;
        if (g_r > 65535U) g_r = 65535U;
        if (!v->primed) { voice_fill(vi, src, 2, gmx[a]); v->s0 = src[0]; v->s1 = src[1]; v->primed = 1; }
        for (int seg = 0; seg < nframes / SEG_FRAMES; seg++) {
            uint32_t frac = v->frac;
            uint32_t total = frac + step16 * SEG_FRAMES;
            int adv = (int)(total >> 16);
            src[0] = v->s0; src[1] = v->s1;
            if (adv > 0) voice_fill(vi, src + 2, adv, gmx[a]);
            v->s0 = src[adv]; v->s1 = src[adv + 1]; v->frac = total & 0xFFFF;
            uint32_t pos = frac;
            for (int k = 0; k < SEG_FRAMES; k++) {
                int i0 = (int)(pos >> 16), f = (int)(pos & 0xFFFF); pos += step16;
                int a0 = src[i0], a1 = src[i0 + 1];
                int m = (int)(((int64_t)a0 * (65535 - f) + a0 + (int64_t)a1 * f) >> 16);
                int l = (m * (int)g_l) >> 16, r = (m * (int)g_r) >> 16;
                int idx = seg * SEG_FRAMES + k;
                int x = accl[idx] + l; accl[idx] = (int16_t)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
                x = accr[idx] + r; accr[idx] = (int16_t)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
            }
        }
    }
    for (int k = 0; k < nframes; k++) { ref[2 * k] = accl[k]; ref[2 * k + 1] = accr[k]; }
}
#endif

static rspq_syncpoint_t s_sp; static int s_busy;
static int s_pend_fill, s_pend_nact, s_pend_nseg, s_pend_nframes;
static int s_pend_gl[SPU_NVOICES], s_pend_gr[SPU_NVOICES], s_pend_gmx[SPU_NVOICES], s_pend_act[SPU_NVOICES];
void ct_spu_update(void) {
    if (!s_audio_ready) return;
#ifdef CT_DIAG_NOMIX
    return;
#endif
#ifdef CT_DIAG_SPU
    DT(tu0); d_calls++;
#endif
    /* 1. so segue quando o RSP ja terminou a mistura anterior (sem a CPU esperar); depois sincroniza o resto (eventos curtos) */
#ifdef CT_DIAG_SPU
    if (audio_get_queued_buffers() == 0 && d_frames > 200) d_under++;   /* AI sem nada na fila no inicio da chamada: risco de buffer vazio */
#endif
    s_pend_fill = 0;
    if (s_busy) {
        if (!rspq_syncpoint_check(s_sp)) {
#ifdef CT_DIAG_SPU
            d_skip++;
#endif
            return;
        }
        s_busy = 0;
    }
    if (s_dirty) {   /* comandos novos (eventos, avancos de voz muda): so segue se o RSP ja terminou, senao tenta no proximo quadro */
        s_dirty = 0;
        s_sp = rspq_syncpoint_new(); rspq_flush();
        if (!rspq_syncpoint_check(s_sp)) {
            s_busy = 1;
#ifdef CT_DIAG_SPU
            d_skip++;
#endif
            return;
        }
    }
    mirror_from_rsp();
    /* 2. entrega ao AI os buffers que o RSP terminou */
    while (s_st_cnt > 0 && audio_get_num_buffers() - audio_get_queued_buffers() > 0) {
        int16_t *st = s_stage[s_st_head];
        data_cache_hit_invalidate(st, sizeof s_stage[0]);
        int16_t *buf = audio_write_begin();
        memcpy(buf, st, (size_t)audio_get_buffer_length() * 4U);
        audio_write_end();
        s_st_head = (s_st_head + 1) % RSP_STAGES; s_st_cnt--;
#ifdef CT_DIAG_SPU
        d_bufs++;
#endif
    }
    /* 3. quantos buffers novos mixar */
    int free_buffers = audio_get_num_buffers() - audio_get_queued_buffers() - s_st_cnt;
    int fill = free_buffers - 1; if (fill < 1) fill = 1;
    if (fill > RSP_STAGES - s_st_cnt) fill = RSP_STAGES - s_st_cnt;
    if (fill <= 0) goto done;
    {
        DT(tp0);
        const int nframes = audio_get_buffer_length();
        const uint32_t nseg = (uint32_t)nframes / SEG_FRAMES;
        uint16_t mlr = s_reg[0x180 / 2], mrr = s_reg[0x182 / 2];
        if (!mlr && !mrr) { mlr = mrr = 0x3FFF; }
        float mvl = (float)(int16_t)(mlr << 1) / 32768.0f, mvr = (float)(int16_t)(mrr << 1) / 32768.0f;
        if (mvl < 0) mvl = -mvl;
        if (mvr < 0) mvr = -mvr;
        uint32_t now = get_ticks_us();
        int gl[SPU_NVOICES], gr[SPU_NVOICES], gmx[SPU_NVOICES], act[SPU_NVOICES], nact = 0;
        for (int i = 0; i < SPU_NVOICES; i++) {
            if (!s_m_on[i]) continue;
            volatile rvstate_t *r = rvu(i);
            if (muted_calc(r->level, r->phase, vreg(i, 10))) {
                /* voz muda: avanca os blocos/flags de fim e loop no tempo (sem som) */
                uint32_t pit0 = vreg(i, 4); if (pit0 > 0x2000) pit0 = 0x2000;
                if (!s_m_tus[i]) s_m_tus[i] = now;
                uint32_t dtu = now - s_m_tus[i];
                uint64_t samples = (dtu < 90000U) ? (uint64_t)(((dtu * 44100U) / 1000000U) * pit0 / 4096U)
                                                   : (uint64_t)dtu * 44100ULL / 1000000ULL * pit0 / 4096ULL;
                s_m_tus[i] = now;
                if (samples > 4096) samples = 4096;
                if (samples) {
                    advance_muted_cpu(r, (uint32_t)samples, pit0, vreg(i, 8), vreg(i, 10));
#ifdef SPU_REF
                    { static int16_t dummy[1]; (void)dummy; voice_t *v = &s_v[i]; (void)v; voice_fill(i, NULL, (int)samples, 0); }
#endif
                }
                continue;
            }
            s_m_tus[i] = now;
            uint16_t lr = vreg(i, 0), rr = vreg(i, 2);
            float l = (float)(int16_t)(lr << 1) / 32768.0f, rf = (float)(int16_t)(rr << 1) / 32768.0f;
            if (l < 0) l = -l;
            if (rf < 0) rf = -rf;
            int a_l = (int)(l * mvl * 32768.0f), a_r = (int)(rf * mvr * 32768.0f);
            a_l = a_l > 32768 ? 32768 : a_l; a_r = a_r > 32768 ? 32768 : a_r;
            int mx = a_l > a_r ? a_l : a_r;
            gmx[nact] = mx; gl[nact] = mx ? (int)(((int64_t)a_l << 15) / mx) : 0; gr[nact] = mx ? (int)(((int64_t)a_r << 15) / mx) : 0;
            act[nact++] = i;
        }
#ifdef CT_DIAG_SPU
        d_act += (uint32_t)nact * (uint32_t)fill; DA(d_prep, tp0);
        for (int q = 0; q < fill; q++) { d_hist[nact]++; d_hn++; d_hsum += (uint32_t)nact; if ((uint32_t)nact > d_hmax) d_hmax = (uint32_t)nact; if (nact > 6) d_hgt6++; }
#endif
        s_pend_fill = fill; s_pend_nact = nact; s_pend_nseg = nseg; s_pend_nframes = nframes;
        memcpy(s_pend_gl, gl, sizeof gl); memcpy(s_pend_gr, gr, sizeof gr); memcpy(s_pend_gmx, gmx, sizeof gmx); memcpy(s_pend_act, act, sizeof act);
    }
done:
#ifdef CT_DIAG_SPU
    DA(d_cpu, tu0);
    if (++d_frames % 120 == 0) {
        uint32_t hn = d_hn ? d_hn : 1;
        debugf("[SPU] /chamada: cpu=%lu us (espera do RSP=%lu, preparo=%lu) bufs=%lu vozes/buf=%lu puladas=%lu fila_vazia=%lu\n",
            (unsigned long)(d_cpu / 47 / d_calls), (unsigned long)(d_wait / 47 / d_calls), (unsigned long)(d_prep / 47 / d_calls),
            (unsigned long)d_bufs, (unsigned long)(d_bufs ? d_act / d_bufs : 0), (unsigned long)d_skip, (unsigned long)d_under);
        debugf("[SPUH] bufs=%lu vozes: media=%lu.%02lu max=%lu >6vozes=%lu%% | hist:", (unsigned long)d_hn, (unsigned long)(d_hsum / hn), (unsigned long)((d_hsum * 100 / hn) % 100), (unsigned long)d_hmax, (unsigned long)(d_hgt6 * 100 / hn));
        for (int q = 0; q <= SPU_NVOICES; q++) if (d_hist[q]) debugf(" %d:%lu", q, (unsigned long)d_hist[q]);
        debugf("\n");
        memset(d_hist, 0, sizeof d_hist);
        d_hn = d_hmax = d_hgt6 = d_hsum = d_mixus = 0; d_prep = d_wait = d_calls = d_bufs = d_act = d_cpu = 0;
    }
#endif
}


/* enfileira no RSP os buffers preparados por ct_spu_update. Chamado DEPOIS do desenho do quadro: a fila do rspq e em
 * ordem, e a mistura enfileirada antes do desenho atrasava os comandos do RDP (laco de desenho 13 -> 45 ms). */
void ct_spu_submit(void) {
    if (!s_pend_fill) return;
    const int s_pend_fill_n = s_pend_fill; (void)s_pend_fill_n;
    for (int b = 0; b < s_pend_fill; b++) {
            int sidx = (s_st_head + s_st_cnt) % RSP_STAGES;
            int16_t *st = s_stage[sidx];
            if (!s_pend_nact) {
                memset(st, 0, (size_t)s_pend_nframes * 4U);
                data_cache_hit_writeback_invalidate(st, (size_t)s_pend_nframes * 4U);
            } else {
                for (int a = 0; a < s_pend_nact; a++) {
                    int vi = s_pend_act[a];
                    uint32_t pit = vreg(vi, 4); if (pit > 0x2000) pit = 0x2000;
                    uint32_t pitmix = pit < 1 ? 1 : pit;
                    uint32_t g_l = (uint32_t)s_pend_gl[a] * 2U, g_r = (uint32_t)s_pend_gr[a] * 2U;
                    if (g_l > 65535U) g_l = 65535U;
                    if (g_r > 65535U) g_r = 65535U;
                    rsp_voice(a == 0, s_pend_nseg, vi, s_racc, SPU_STEP16(pitmix), g_l, g_r,
                              ((uint32_t)vreg(vi, 8) << 16) | vreg(vi, 10), (pit << 16) | (uint32_t)s_pend_gmx[a]);
                }
                data_cache_hit_writeback_invalidate(st, (size_t)s_pend_nframes * 4U);
                rsp_finish(s_pend_nseg, s_racc, st);
            }
#ifdef CT_DIAG_MIXCMP
            if (s_pend_nact) {
                static int16_t ref[MIX_FRAMES * 2];
                spu_mix_ref(ref, s_pend_nframes, s_pend_act, s_pend_nact, s_pend_gl, s_pend_gr, s_pend_gmx);
                rsp_sync();
                data_cache_hit_invalidate(st, (size_t)s_pend_nframes * 4U);
                static unsigned cmp_n, cmp_bad, cmp_stbad;
                int bad = 0, first = -1;
                for (int k = 0; k < s_pend_nframes * 2; k++) if (st[k] != ref[k]) { if (first < 0) first = k; bad++; }
                int stbad = 0;
                for (int i = 0; i < SPU_NVOICES; i++) {
                    volatile rvstate_t *r = rvu(i); voice_t *v = &s_v[i];
                    if ((int)r->on != v->on || r->level != v->level || r->addr != v->addr || r->bpos != v->bpos || r->h1 != v->h1 || r->h2 != v->h2 ||
                        r->phase != v->phase || (int)r->frac != (int)v->frac || r->s0 != v->s0 || r->s1 != v->s1 || (int)r->cnt != v->cnt || r->macc != v->macc) {
                        if (stbad < 2) debugf("[MIXCMP] voz %d estado: on %d/%d lev %d/%d addr %lX/%lX bpos %d/%d h1 %d/%d h2 %d/%d ph %d/%d frac %lX/%lX s0 %d/%d cnt %d/%d macc %lX/%lX\n", i, r->on, v->on, r->level, v->level,
                            (unsigned long)r->addr, (unsigned long)v->addr, r->bpos, v->bpos, r->h1, v->h1, r->h2, v->h2, r->phase, v->phase, (unsigned long)r->frac, (unsigned long)v->frac, r->s0, v->s0, (int)r->cnt, v->cnt, (unsigned long)r->macc, (unsigned long)v->macc);
                        if (stbad < 2) debugf("[MIXCMP]   a1=%04X a2=%04X pitch=%u sust %d/%d cycles %lu/%d delta %ld/%d expo %d/%d inc %d/%d slow %d/%d\n", r->a1, r->a2, r->pitch, r->sust, v->sustlvl, (unsigned long)r->cycles, v->cycles, (long)r->delta, v->delta, r->expo, v->expo, r->inc, v->inc, r->slow, v->slow);
                        stbad++;
                    }
                }
                cmp_n++; if (bad) cmp_bad++; if (stbad) cmp_stbad++;
                if (bad && cmp_bad <= 3) debugf("[MIXCMP] buffer %u: %d amostras diferentes (primeira %d: rsp=%d ref=%d) s_pend_nact=%d\n", cmp_n, bad, first, st[first], ref[first], s_pend_nact);
                if ((cmp_n % 60) == 0) debugf("[MIXCMP] %u buffers: %u com PCM diferente, %u com estado de voz diferente\n", cmp_n, cmp_bad, cmp_stbad);
                mirror_from_rsp();
            }
#endif
#ifdef CT_DIAG_RSPT
            { uint32_t t0 = TICKS_READ(); rsp_sync(); static uint32_t acc, nb, nv; acc += TICKS_READ() - t0; nb++; nv += (uint32_t)s_pend_nact;
              if (nb == 200) { debugf("[RSPT] %lu us por buffer, %lu vozes/buf, %lu us por voz\n", (unsigned long)(acc / 47 / nb), (unsigned long)(nv / nb), (unsigned long)(nv ? acc / 47 / nv : 0)); acc = nb = nv = 0; } }
#endif
            s_st_cnt++;
        }
    s_pend_fill = 0;
    if (s_dirty) { s_dirty = 0; s_sp = rspq_syncpoint_new(); rspq_flush(); s_busy = 1; }
}

/* Quantos ticks do AKAO estao devidos no tempo real. O jogo roda abaixo de 60 quadros/s, mas o
 * sequenciador musical tem de seguir o relogio (senao a musica toca lenta). CT_AKAO_HZ: padrao 60. */
#ifndef CT_AKAO_HZ
#define CT_AKAO_HZ 60
#endif
uint32_t ct_akao_ticks_due(void) {
#ifdef CT_DEV_TICKS_FRAME
    return CT_DEV_TICKS_FRAME;   /* SO medicao: ticks fixos por chamada, para hash independente do relogio; nunca na release */
#endif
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
