/*
 * hal_spu.c - audio nativo do Chrono Trigger.
 *
 * O driver de som e a libspu do proprio jogo rodam como codigo nativo (traduzidos). Eles configuram as vozes escrevendo nos registradores
 * 0x1F801C00..0x1F801DFF e transferem amostras por DMA (canal 4). A cada tique do sequenciador (60 por segundo) os registradores sao
 * fotografados e viram comandos do RSP para UM trecho de ~1/60 s: notas, pitch e volume mudam no instante certo, como no console.
 * No RSP: ADPCM, envelope ADSR, reamostragem, ruido, volumes e soma (rsp_spu.S); eco e soma final (rsp_rev.S).
 * Modulacao de frequencia e entrada de CD/XA nao existem.
 */
#include <malloc.h>
#include <libdragon.h>
#include <rspq.h>
#include <string.h>
#include "hal_native_rt.h"


#define SPU_RAM_SIZE   0x80000U
#define SPU_NVOICES    24
#define SPU_BASE       0x1F801C00U
#define CHUNK_MAX      768                   /* quadros por trecho: 10 a 12 segmentos de 64 (em media 735 = 1/60 s) */
#define NCHUNK         16
#define SEG_FRAMES     64
#ifndef CT_AUDIO_RATE
#define CT_AUDIO_RATE 44100
#endif
#define SPU_STEP16(pit) ((pit) << 4)           /* passo de reamostragem 16.16: pitch 0x1000 = 44,1 kHz */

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
    uint16_t a1, a2; int16_t s3, last;  /* 30 */
    uint32_t endx; int16_t s2, pad0;    /* 38 */
    int16_t  blk[28];                   /* 40 */
    uint8_t  pad1[8];
} __attribute__((aligned(128))) rvstate_t;
_Static_assert(sizeof(rvstate_t) == 128, "estado de voz do RSP");
static rvstate_t s_rv[SPU_NVOICES];
static uint8_t  s_m_on[SPU_NVOICES];    /* espelho (lido do RSP na sincronizacao) */
static int16_t  s_m_level[SPU_NVOICES];

static inline uint16_t vreg(int v, int off) { return s_reg[(v * 16 + off) / 2]; }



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
enum { SPUC_VOICE = 1, SPUC_FINISH = 2, SPUC_KEYON = 3, SPUC_KEYOFF = 4 };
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
/* lista do que ainda vai para o RSP (os tiques rodam antes do desenho; os comandos entram na fila depois dele) */
typedef struct { uint32_t op, w[8]; } spucmd_t;
#define NCMD 512
static spucmd_t s_cmd[NCMD]; static int s_ncmd;
static uint32_t s_novas;       /* vozes ligadas na lista que o RSP ainda nao viu */
static spucmd_t *cmd_new(uint32_t op) {
    if (s_ncmd == NCMD) return &s_cmd[NCMD - 1];
    s_cmd[s_ncmd].op = op; return &s_cmd[s_ncmd++];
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
/* voz de ruido: o SPU continua lendo a amostra por baixo, e o fim dela (sem repeticao) cala a voz. O RSP nao le a amostra nesse caso:
 * aqui se conta quanto falta. 0 = ainda nao medido, < 0 = acabou */
static int32_t s_rui[SPU_NVOICES];
static int32_t ruido_mede(uint32_t a) {
    for (int32_t n = 1; n < 8192; n++, a += 16U) { const uint32_t f = g_spu_ram[(a & (SPU_RAM_SIZE - 1)) + 1]; if (f & 1U) return (f & 2U) ? 0x7FFFFFFF : n * 28; }
    return 0x7FFFFFFF;
}
static void voice_keyon(int vi) {
    s_endx &= ~(1U << vi); s_novas |= 1U << vi;
    s_m_on[vi] = 1; s_m_level[vi] = 1; s_rui[vi] = 0;
    spucmd_t *c = cmd_new(SPUC_KEYON); c->w[0] = PhysicalAddr(&s_rv[vi]); c->w[1] = (uint32_t)vreg(vi, 6) * 8U;
}
static void voice_keyoff(int vi) {
    if (!s_m_on[vi]) return;
    spucmd_t *c = cmd_new(SPUC_KEYOFF); c->w[0] = PhysicalAddr(&s_rv[vi]); c->w[1] = ((uint32_t)vreg(vi, 8) << 16) | vreg(vi, 10);
}

/* ---------------- I/O ---------------- */
static void dma_spu(void) {
    uint32_t words = (s_bcr & 0xFFFFU) * (s_bcr >> 16);
    if (!(s_bcr >> 16)) words = s_bcr & 0xFFFFU;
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

/* ---------------- trechos ---------------- */
DEFINE_RSP_UCODE(rsp_rev);
static uint32_t s_rev_id;
typedef struct {          /* bloco lido por rsp_rev.S */
    uint32_t e, d, out, ring, size, cur, nseg, on;
    int16_t  iir, wall, inl, inr, c1, c2, c3, c4;
    int16_t  ap1, ap2, outl, outr, pad[4];
    uint16_t off[24];
    uint32_t pad2[4];
} revpar_t;
_Static_assert(sizeof(revpar_t) == 128, "parametros do eco");
static revpar_t s_par[NCHUNK] __attribute__((aligned(16)));
static int16_t  s_pcm[NCHUNK][CHUNK_MAX * 2] __attribute__((aligned(16)));
static int16_t  s_acc[2][2 * 1024] __attribute__((aligned(16)));     /* soma das vozes: com eco e sem eco (E em 0, D em +2048 bytes) */
static uint16_t s_clen[NCHUNK];
static uint32_t s_cw, s_cs, s_cok, s_cr, s_cpos;       /* trechos: criados, enviados, prontos, em entrega (e a posicao nele) */
static uint32_t s_revcur, s_revbase;
static rspq_syncpoint_t s_sp; static uint32_t s_spchunk; static int s_busy;

void ct_spu_init(void) {
    memset(s_reg, 0, sizeof(s_reg)); s_endx = 0;
    memset(s_m_on, 0, sizeof s_m_on); memset(s_m_level, 0, sizeof s_m_level);
    memset(s_rv, 0, sizeof s_rv);
    data_cache_hit_writeback_invalidate(s_rv, sizeof s_rv);
    data_cache_hit_writeback_invalidate(s_acc, sizeof s_acc);
    data_cache_hit_writeback_invalidate(s_pcm, sizeof s_pcm);
    rsp_spu_init();
    s_rev_id = rspq_overlay_register(&rsp_rev);
    s_audio_ready = 1;
}

/* usado pelas cutscenes: para as 24 vozes antes do player de video usar o mixer */
void ct_spu_silence(void) {
    s_ncmd = 0; s_novas = 0; s_cw = s_cs; rsp_sync(); s_busy = 0;
    for (int i = 0; i < SPU_NVOICES; i++) { rvu(i)->on = 0; s_m_on[i] = 0; s_m_level[i] = 0; }
    s_cok = s_cr = s_cs; s_cpos = 0;
}
void ct_spu_resume(void) {
}

static void mirror_from_rsp(void) {
    for (int i = 0; i < SPU_NVOICES; i++) {
        if (s_novas >> i & 1U) continue;
        volatile rvstate_t *r = rvu(i);
        const int lv = r->level, ph = r->phase;
        /* nivel 0 sem como subir (release, ou sustain que desce): a voz acabou; nao gasta mais o RSP */
        s_m_on[i] = r->on && !(lv == 0 && (ph == 3 || (ph == 2 && (vreg(i, 10) & 0x4000)))); s_m_level[i] = (int16_t)lv;
        if (r->endx) s_endx |= 1U << i;
    }
}

/* chamado depois de cada tique do sequenciador: um trecho de som com os registradores como estao agora */
void ct_spu_tick(void) {
    if (!s_audio_ready) return;
    if (s_cw - s_cr >= NCHUNK || s_ncmd > NCMD - 2 * SPU_NVOICES - 2) { s_ncmd = 0; s_novas = 0; return; }
    const int cap = audio_get_buffer_length();
    int fila = audio_get_queued_buffers() * cap - (int)s_cpos;
    for (uint32_t c = s_cr; c != s_cw; c++) fila += s_clen[c % NCHUNK];
    int nseg = fila < 3000 ? 12 : fila > 4600 ? 10 : 11;                 /* segue o relogio do AI sem estalar */
    const uint32_t k = s_cw % NCHUNK;
    const uint32_t eon = ((uint32_t)s_reg[0x19A / 2] << 16) | s_reg[0x198 / 2], non = ((uint32_t)s_reg[0x196 / 2] << 16) | s_reg[0x194 / 2];
    const uint32_t cnt = s_reg[0x1AA / 2];
    const int mvl = (int16_t)(s_reg[0x180 / 2] << 1), mvr = (int16_t)(s_reg[0x182 / 2] << 1);
    const uint32_t base = s_reg[0x1A2 / 2] * 8U, size = SPU_RAM_SIZE - base;
    const int eco = (cnt & 0x80U) && size >= 128U && (s_reg[0x184 / 2] || s_reg[0x186 / 2]);
    uint32_t prim[2] = { 1, 1 };
    for (int i = 0; i < SPU_NVOICES; i++) {
        if (!s_m_on[i]) continue;
        const uint32_t pr = vreg(i, 4), pit = pr > 0x4000U ? 0x4000U : pr < 1U ? 1U : pr;
        int l = (int16_t)(vreg(i, 0) << 1), r = (int16_t)(vreg(i, 2) << 1);
        if (l < 0) l = -l;
        if (r < 0) r = -r;
        int al = (l * (mvl < 0 ? -mvl : mvl)) >> 15, ar = (r * (mvr < 0 ? -mvr : mvr)) >> 15;
        if (!(cnt & 0x4000U)) al = ar = 0;
        const int mx = al > ar ? al : ar;
        const uint32_t gl = mx ? (uint32_t)(((int64_t)al << 16) / mx) : 0, gr = mx ? (uint32_t)(((int64_t)ar << 16) / mx) : 0;
        const int bus = (eco && (eon >> i & 1U)) ? 0 : 1, rui = (int)(non >> i & 1U);
        const uint32_t envs = 0x1000000U / pit;       /* passos do envelope (44,1 kHz) por amostra da voz, em 4.12 */
        uint32_t a2 = vreg(i, 10);
        if (rui) {
            if (!s_rui[i]) s_rui[i] = ruido_mede((uint32_t)vreg(i, 6) * 8U);
            if (s_rui[i] > 0 && s_rui[i] != 0x7FFFFFFF && (s_rui[i] -= (int32_t)(((uint32_t)nseg * 64U * pit) >> 12)) <= 0) { s_rui[i] = -1;
                spucmd_t *o = cmd_new(SPUC_KEYOFF); o->w[0] = PhysicalAddr(&s_rv[i]); o->w[1] = (uint32_t)vreg(i, 8) << 16; }
            if (s_rui[i] < 0) a2 = 0;                  /* release imediato */
        }
        spucmd_t *c = cmd_new(SPUC_VOICE);
        c->w[0] = (prim[bus] << 23) | ((uint32_t)nseg << 16) | (rui ? 1U << 15 : 0U); prim[bus] = 0;
        c->w[1] = PhysicalAddr(&s_rv[i]); c->w[2] = PhysicalAddr(s_acc[bus]); c->w[3] = SPU_STEP16(rui ? 0x1000U : pit);
        c->w[4] = gl > 65535U ? 65535U : gl; c->w[5] = gr > 65535U ? 65535U : gr;
        c->w[6] = ((rui ? (cnt >> 8) & 63U : envs > 0xFFFFU ? 0xFFFFU : envs) << 16) | (uint32_t)(mx > 32767 ? 32767 : mx);
        c->w[7] = ((uint32_t)vreg(i, 8) << 16) | a2;
    }
    revpar_t *p = (revpar_t *)UncachedAddr(&s_par[k]);
    p->e = prim[0] ? 0U : PhysicalAddr(s_acc[0]); p->d = prim[1] ? 0U : PhysicalAddr(s_acc[1]); p->out = PhysicalAddr(s_pcm[k]);
    p->nseg = (uint32_t)nseg; p->on = (uint32_t)eco;
    if (eco) {
        if (base != s_revbase) { s_revbase = base; s_revcur = 0; }
#define A(i) ((uint32_t)s_reg[(0x1C0 + 2 * (i)) / 2])
#define C(i) ((int16_t)s_reg[(0x1C0 + 2 * (i)) / 2])
        static const uint8_t lin[24] = { 16, 17, 25, 24, 12, 14, 20, 22, 13, 15, 21, 23, 26, 27, 28, 29, 10, 11, 18, 19, 26, 27, 28, 29 };
        const uint32_t n8 = size / 8U;
        for (int i = 0; i < 24; i++) {
            uint32_t o = A(lin[i]);
            if (i >= 12 && i < 16) o += n8 * 8U - A(i < 14 ? 0 : 1);
            p->off[i] = (uint16_t)(o % n8);
        }
        p->ring = PhysicalAddr(g_spu_ram) + base; p->size = size; p->cur = s_revcur;
        s_revcur = (s_revcur + (uint32_t)nseg * 64U) % size;
        p->iir = C(2); p->c1 = C(3); p->c2 = C(4); p->c3 = C(5); p->c4 = C(6); p->wall = C(7); p->ap1 = C(8); p->ap2 = C(9); p->inl = C(30); p->inr = C(31);
        p->outl = (int16_t)s_reg[0x184 / 2]; p->outr = (int16_t)s_reg[0x186 / 2];
#undef A
#undef C
    }
    spucmd_t *f = cmd_new(SPUC_FINISH); f->w[0] = PhysicalAddr(&s_par[k]);
    s_clen[k] = (uint16_t)(nseg * SEG_FRAMES);
    s_cw++;
}

/* entrega ao AI o que o RSP ja terminou. Sem espera: se ainda esta em andamento, fica para a proxima chamada */
void ct_spu_update(void) {
    if (!s_audio_ready) return;
    if (s_busy && rspq_syncpoint_check(s_sp)) { s_busy = 0; s_cok = s_spchunk; s_dirty = 0; if (s_cok == s_cs) mirror_from_rsp(); }
    const int n = audio_get_buffer_length();
    for (;;) {
        int tem = -(int)s_cpos;
        for (uint32_t c = s_cr; c != s_cok; c++) tem += s_clen[c % NCHUNK];
        if (tem < n || audio_get_queued_buffers() >= audio_get_num_buffers()) break;
        int16_t *b = audio_write_begin(); int falta = n;
        while (falta) {
            const uint32_t k = s_cr % NCHUNK; int m = (int)(s_clen[k] - s_cpos); if (m > falta) m = falta;
            data_cache_hit_invalidate(s_pcm[k], sizeof s_pcm[k]);
            memcpy(b, &s_pcm[k][s_cpos * 2U], (size_t)m * 4U);
            b += m * 2; falta -= m; s_cpos += (uint32_t)m;
            if (s_cpos == s_clen[k]) { s_cpos = 0; s_cr++; }
        }
        audio_write_end();
    }
}

/* poe na fila do RSP a lista dos tiques. Chamado DEPOIS do desenho do quadro: a fila do rspq e em ordem, e a mistura
 * enfileirada antes atrasaria os comandos do RDP. */
void ct_spu_submit(void) {
    if (!s_ncmd) return;
    for (int i = 0; i < s_ncmd; i++) {
        const uint32_t *w = s_cmd[i].w; const uint32_t op = s_cmd[i].op;
        switch (op) {
            case SPUC_VOICE: rspq_write(s_rsp_id, SPUC_VOICE, w[0] | s_gen, w[1], w[2], w[3], w[4], w[5], w[7], w[6]); break;
            case SPUC_FINISH: rspq_write(s_rev_id, 1, 0, w[0]); break;
            default: rspq_write(s_rsp_id, op, 0, w[0], w[1]); break;
        }
    }
    s_ncmd = 0; s_novas = 0; s_cs = s_cw; s_dirty = 1;
    s_sp = rspq_syncpoint_new(); rspq_flush(); s_busy = 1; s_spchunk = s_cs;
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
