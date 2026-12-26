#include <string.h>
#include <libdragon.h>
#include "hal_native_rt.h"
#include "hal_mcard.h"
#include "ct_lang.h"

/* Cartao de memoria nativo: a libmcrd do jogo (SLUS 0x8004B958..0x8004E4FF, que fala com o cartao pela BIOS do PSX)
 * e substituida, no nivel da API que o MC_READ/MC_WRITE/MC_SYSTM chamam, por um cartao virtual de 32 KB na SRAM do cartucho.
 * Formato nativo (nao e a imagem de 128 KB do PSX; ver hal_mcard.h):
 *   0x0000  cabecalho  'CTMC', versao, crc32 da tabela
 *   0x0010  tabela de 3 arquivos (32 bytes: nome[20], tamanho, bloco inicial, blocos, em uso)
 *   0x2000  3 blocos de dados de 8 KB (0x2000, 0x4000, 0x6000), como os blocos do cartao do PSX
 * Todo comando e concluido na hora; MemCardSync entrega comando/resultado como a libmcrd (McErr*). */

#define MC_MAGIC   0x43544D43U
#define MC_NFILE   3
#define MC_BLK     0x2000U
#define MC_DATA    0x2000U
#define MC_DIR     0x10U

typedef struct { char name[20]; uint32_t size; uint8_t first, nblk, used, pad; uint32_t pad2; } mc_ent_t;   /* 32 bytes */

static mc_ent_t s_dir[MC_NFILE];
static int s_ready, s_present, s_fd = -1, s_new = 1;
static uint32_t s_cmd, s_rslt;
static uint8_t s_buf[MC_BLK] __attribute__((aligned(16)));

static uint32_t crc_dir(void) {
    uint32_t h = 2166136261U; const uint8_t *p = (const uint8_t *)s_dir;
    for (unsigned i = 0; i < sizeof s_dir; i++) { h ^= p[i]; h *= 16777619U; }
    return h;
}
static void flush_dir(void) {
    static uint8_t hdr[16 + sizeof s_dir] __attribute__((aligned(16)));
    uint32_t v[4] = { MC_MAGIC, 1U, crc_dir(), 0 };
    memcpy(hdr, v, 16); memcpy(hdr + 16, s_dir, sizeof s_dir);
    sram_write(hdr, 0, (int)sizeof hdr);
}
static void fmt(void) { memset(s_dir, 0, sizeof s_dir); flush_dir(); }
static void init(void) {
    if (s_ready) return;
    s_ready = 1;
    s_present = sram_detect() > 0;
    if (!s_present) return;
    static uint8_t hdr[16 + sizeof s_dir] __attribute__((aligned(16)));
    sram_read(hdr, 0, (int)sizeof hdr);
    uint32_t v[4]; memcpy(v, hdr, 16); memcpy(s_dir, hdr + 16, sizeof s_dir);
    if (v[0] != MC_MAGIC || v[1] != 1U || v[2] != crc_dir()) fmt();   /* cartucho novo: sai de fabrica formatado e vazio */
}

static void cstr(char *o, uint32_t a, int n) { int i = 0; for (; i < n - 1; i++) { char c = (char)ct_rd8(a + i); o[i] = c; if (!c) return; } o[i] = 0; }
static int find(const char *nm) { for (int i = 0; i < MC_NFILE; i++) if (s_dir[i].used && !strncmp(s_dir[i].name, nm, 20)) return i; return -1; }
static int wild(const char *pat, const char *s) {   /* '*' e '?' como o firstfile da BIOS */
    for (; *pat; pat++, s++) {
        if (*pat == '*') return 1;
        if (*pat != '?' && *pat != *s) return 0;
        if (!*s) return 0;
    }
    return !*s;
}
static int create(const char *nm, int nblk) {   /* 0 ok, 6 ja existe, 7 cartao cheio, 4 sem formato */
    if (!s_present) return 4;
    if (find(nm) >= 0) return 6;
    if (nblk < 1 || nblk > 3) return 7;
    for (int b = 0; b + nblk <= 3; b++) {
        int ok = 1;
        for (int i = 0; i < MC_NFILE && ok; i++) if (s_dir[i].used && b < s_dir[i].first + s_dir[i].nblk && s_dir[i].first < b + nblk) ok = 0;
        if (!ok) continue;
        for (int i = 0; i < MC_NFILE; i++) if (!s_dir[i].used) {
            memset(&s_dir[i], 0, sizeof s_dir[i]);
            strncpy(s_dir[i].name, nm, 19); s_dir[i].size = (uint32_t)nblk * MC_BLK; s_dir[i].first = (uint8_t)b; s_dir[i].nblk = (uint8_t)nblk; s_dir[i].used = 1;
            memset(s_buf, 0, MC_BLK);
            for (int k = 0; k < nblk; k++) sram_write(s_buf, (int)(MC_DATA + (uint32_t)(b + k) * MC_BLK), (int)MC_BLK);
            flush_dir();
            return 0;
        }
        return 7;
    }
    return 7;
}
/* transferencia entre a RAM do jogo e o arquivo (ofs/bytes ja multiplos de 128 como exige a libmcrd) */
static int xfer(int f, uint32_t ram, uint32_t ofs, uint32_t n, int wr) {
    if (f < 0 || !s_dir[f].used || ofs + n > s_dir[f].size) return 5;
    uint32_t base = MC_DATA + (uint32_t)s_dir[f].first * MC_BLK + ofs;
    for (uint32_t d = 0; d < n; ) {
        uint32_t k = n - d > sizeof s_buf ? (uint32_t)sizeof s_buf : n - d;
        if (wr) { for (uint32_t i = 0; i < k; i++) s_buf[i] = (uint8_t)ct_rd8(ram + d + i); sram_write(s_buf, (int)(base + d), (int)k); }
        else { sram_read(s_buf, (int)(base + d), (int)k); for (uint32_t i = 0; i < k; i++) ct_wr8(ram + d + i, s_buf[i]); }
        d += k;
    }
    return 0;
}
static void queue(uint32_t cmd, uint32_t rslt) { s_cmd = cmd; s_rslt = rslt; g_ct_regs.r[2] = 1; }

/* origem: 0x8004BA08 MemCardExist(chan): comando 1 na libmcrd. Resultado: McErrNewCard (3) ate o Accept, depois McErrNone (0). */
void ct_mc_Exist(void) { init(); if ((g_ct_regs.r[4] & 0xF0U) == 0x10U && g_ct_pending_ovl == CT_OVL_MC_READ) ct_lang_troca(); queue(1, !s_present ? 1U : (s_new ? 3U : 0U)); }
/* origem: 0x8004BD8C MemCardAccept(chan): comando 2. Confirma o cartao novo. */
void ct_mc_Accept(void) { init(); s_new = 0; queue(2, s_present ? 0U : 1U); }
/* origem: 0x8004C734 MemCardReadFile(chan, file, adrs, ofs, bytes): comando 3 */
void ct_mc_ReadFile(void) {
    uint32_t *r = g_ct_regs.r; char nm[24]; init(); cstr(nm, r[5], sizeof nm);
    if ((r[7] | ct_rd32(r[29] + 16)) & 0x7FU) { r[2] = 0; return; }
    queue(3, s_present ? (uint32_t)xfer(find(nm), r[6], r[7], ct_rd32(r[29] + 16), 0) : 1U);
}
/* origem: 0x8004C954 MemCardWriteFile(chan, file, adrs, ofs, bytes): comando 4 */
void ct_mc_WriteFile(void) {
    uint32_t *r = g_ct_regs.r; char nm[24]; init(); cstr(nm, r[5], sizeof nm);
    if ((r[7] | ct_rd32(r[29] + 16)) & 0x7FU) { r[2] = 0; return; }
    queue(4, s_present ? (uint32_t)xfer(find(nm), r[6], r[7], ct_rd32(r[29] + 16), 1) : 1U);
}
/* origem: 0x8004C268 MemCardReadData(adrs, ofs, bytes) no arquivo aberto: comando 5 */
void ct_mc_ReadData(void) {
    uint32_t *r = g_ct_regs.r; init();
    if (s_fd < 0 || ((r[5] | r[6]) & 0x7FU)) { r[2] = 0; return; }
    queue(5, (uint32_t)xfer(s_fd, r[4], r[5], r[6], 0));
}
/* origem: 0x8004C4D0 MemCardWriteData(adrs, ofs, bytes): comando 6 */
void ct_mc_WriteData(void) {
    uint32_t *r = g_ct_regs.r; init();
    if (s_fd < 0 || ((r[5] | r[6]) & 0x7FU)) { r[2] = 0; return; }
    queue(6, (uint32_t)xfer(s_fd, r[4], r[5], r[6], 1));
}
/* origem: 0x8004C09C MemCardOpen(chan, file, flag): devolve McErr*; flag 0x200 cria com (flag>>16) blocos */
void ct_mc_Open(void) {
    uint32_t *r = g_ct_regs.r; char nm[24]; init(); cstr(nm, r[5], sizeof nm);
    if (s_fd >= 0) { r[2] = (uint32_t)-1; return; }
    if (!s_present) { r[2] = 1; return; }
    int f = find(nm);
    if (f < 0 && (r[6] & 0x200U)) { int e = create(nm, (int)(r[6] >> 16)); if (e) { r[2] = (uint32_t)e; return; } f = find(nm); }
    if (f < 0) { r[2] = 5; return; }
    s_fd = f; r[2] = 0;
}
/* origem: 0x8004C224 MemCardClose() */
void ct_mc_Close(void) { s_fd = -1; }
/* origem: 0x8004CB74 MemCardGetDirentry(chan, pattern, dir, &files, ofs, max): entradas de 40 bytes (nome[20], attr, size, next, head, system) */
void ct_mc_GetDirentry(void) {
    uint32_t *r = g_ct_regs.r; char pat[24]; init(); cstr(pat, r[5], sizeof pat);
    uint32_t ofs = ct_rd32(r[29] + 16), max = ct_rd32(r[29] + 20), n = 0, skip = 0;
    if (!s_present) { r[2] = 1; return; }
    for (int i = 0; i < MC_NFILE; i++) {
        if (!s_dir[i].used || !wild(pat, s_dir[i].name)) continue;
        if (skip++ < ofs) continue;
        if (n >= max) break;
        uint32_t e = r[6] + n * 40U;
        for (int k = 0; k < 40; k++) ct_wr8(e + (uint32_t)k, 0);
        for (int k = 0; k < 20; k++) ct_wr8(e + (uint32_t)k, (uint8_t)s_dir[i].name[k]);
        ct_wr32(e + 24, s_dir[i].size);
        n++;
    }
    if (r[7]) ct_wr32(r[7], n);
    r[2] = 0;
}
/* origem: 0x8004CF00 MemCardCreateFile(chan, file, blocks) */
void ct_mc_CreateFile(void) { uint32_t *r = g_ct_regs.r; char nm[24]; init(); cstr(nm, r[5], sizeof nm); r[2] = (uint32_t)create(nm, (int)r[6]); }
/* origem: 0x8004CFFC MemCardFormat(chan): apaga todos os arquivos */
void ct_mc_Format(void) { init(); if (!s_present) { g_ct_regs.r[2] = 1; return; } s_fd = -1; fmt(); g_ct_regs.r[2] = 0; }
/* origem: 0x8004CDE4 MemCardSync(mode, &cmds, &rslt): tudo ja terminou, entao devolve 1 com comando e resultado do ultimo pedido */
void ct_mc_Sync(void) {
    uint32_t *r = g_ct_regs.r; init();
    uint32_t cmd = s_cmd ? s_cmd : 1U, rs = s_cmd ? s_rslt : (!s_present ? 1U : (s_new ? 3U : 0U));
    if (r[5]) ct_wr32(r[5], cmd);
    if (r[6]) ct_wr32(r[6], rs);
    s_cmd = 0; r[2] = 1;
}

#ifdef CT_DEV_MCTEST
/* So para medir (-DCT_DEV_MCTEST): exercita a API como o jogo (criar, gravar, listar, reler, formatar) e mostra o resultado no log.
 * Roda antes do jogo. Na segunda execucao no mesmo SRAM, o arquivo da primeira ainda deve existir (persistencia). */
static void put_str(uint32_t a, const char *s) { do ct_wr8(a++, (uint8_t)*s); while (*s++); }
static uint32_t call(void (*f)(void), uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) { uint32_t *r = g_ct_regs.r; r[4] = a0; r[5] = a1; r[6] = a2; r[7] = a3; f(); return r[2]; }
void ct_mc_selftest(void) {
    uint32_t *r = g_ct_regs.r; const uint32_t NM = 0x801E0000U, BUF = 0x801E1000U, DIR = 0x801E3000U, PAT = 0x801E0100U, CNT = 0x801E0200U;
    uint32_t sp0 = r[29]; r[29] = 0x801EFF00U;
    put_str(NM, "BASLUS-01363-00000"); put_str(PAT, "BASLUS-01363*");
    debugf("[MCTEST] Exist=%lu\n", (unsigned long)call(ct_mc_Exist, 0, 0, 0, 0));
    uint32_t cmd, rs; call(ct_mc_Sync, 1, 0x801E0300U, 0x801E0304U, 0); cmd = ct_rd32(0x801E0300U); rs = ct_rd32(0x801E0304U);
    debugf("[MCTEST] sync cmd=%lu rslt=%lu\n", (unsigned long)cmd, (unsigned long)rs);
    call(ct_mc_Accept, 0, 0, 0, 0); call(ct_mc_Sync, 1, 0x801E0300U, 0x801E0304U, 0);
    ct_wr32(r[29] + 16, 0); ct_wr32(r[29] + 20, 15);
    call(ct_mc_GetDirentry, 0, PAT, DIR, CNT);
    uint32_t had = ct_rd32(CNT);
    debugf("[MCTEST] arquivos antes=%lu (persistencia: %s)\n", (unsigned long)had, had ? "SIM" : "nao (1a execucao)");
    if (!had) {
        debugf("[MCTEST] Open(create 1 bloco)=%lu\n", (unsigned long)call(ct_mc_Open, 0, NM, 0x00010203U, 0));
        for (uint32_t i = 0; i < 1024; i++) ct_wr8(BUF + i, (uint8_t)(i * 7 + 3));
        debugf("[MCTEST] WriteData=%lu\n", (unsigned long)call(ct_mc_WriteData, BUF, 0x200, 1024, 0)); call(ct_mc_Sync, 1, 0x801E0300U, 0x801E0304U, 0);
        debugf("[MCTEST] sync cmd=%lu rslt=%lu\n", (unsigned long)ct_rd32(0x801E0300U), (unsigned long)ct_rd32(0x801E0304U));
        call(ct_mc_Close, 0, 0, 0, 0);
    }
    /* esquece o cache da tabela e relê tudo da SRAM, como depois de religar o console */
    s_ready = 0; s_fd = -1; memset(s_dir, 0, sizeof s_dir);
    call(ct_mc_Open, 0, NM, 0x1U, 0);
    debugf("[MCTEST] reabertura apos reler a SRAM: fd=%d\n", s_fd);
    for (uint32_t i = 0; i < 1024; i++) ct_wr8(BUF + i, 0);
    call(ct_mc_ReadData, BUF, 0x200, 1024, 0); call(ct_mc_Sync, 1, 0x801E0300U, 0x801E0304U, 0);
    uint32_t bad = 0; for (uint32_t i = 0; i < 1024; i++) if (ct_rd8(BUF + i) != (uint8_t)(i * 7 + 3)) bad++;
    debugf("[MCTEST] releitura: %lu bytes diferentes de 1024 (rslt=%lu)\n", (unsigned long)bad, (unsigned long)ct_rd32(0x801E0304U));
    call(ct_mc_Close, 0, 0, 0, 0);
    call(ct_mc_GetDirentry, 0, PAT, DIR, CNT);
    debugf("[MCTEST] dir: n=%lu nome=%c%c%c%c tamanho=%lu\n", (unsigned long)ct_rd32(CNT), (int)ct_rd8(DIR), (int)ct_rd8(DIR + 1), (int)ct_rd8(DIR + 2), (int)ct_rd8(DIR + 3), (unsigned long)ct_rd32(DIR + 24));
    r[29] = sp0;
}
#endif
