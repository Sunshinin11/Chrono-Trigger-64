#include "hal.h"
#include "ct_lang.h"
#include "hal_native_rt.h"
#include <libdragon.h>
#include <string.h>
#include <ctype.h>
extern void ct_ram_write(uint32_t addr, const void *src, uint32_t n);
/* Leitura do DFS direto para a RAM do PSX, em blocos (a RAM guarda palavras nativas, nao bytes na ordem do PSX). */
static int dfs_read_ram(uint32_t dst, int n, int fd) {
    static uint8_t blk[0x4000]; int total = 0;
    while (n > 0) { int k = n < (int)sizeof blk ? n : (int)sizeof blk; int g = dfs_read(blk, 1, k, fd); if (g <= 0) break; ct_ram_write(dst + (uint32_t)total, blk, (uint32_t)g); total += g; n -= g; if (g < k) break; }
    return total;
}

static void build_disc_path(const char *psx_path, char *out, size_t out_sz) {
    snprintf(out, out_sz, "/disc/%s", psx_path);
    for (size_t i = 6; out[i]; i++) {
        if (out[i] == '\\') out[i] = '/';
        else out[i] = (char)tolower((unsigned char)out[i]);
    }
}

/* ---- arquivos em blocos LZ4 (tools/pak.py): cada registro de N setores e um bloco independente, entao a leitura por setor continua direta ---- */
#define PAK_REC   (32 * 2048)
#define PAK_FOLGA 1024                      /* descompressao no proprio buffer: a origem fica no fim, com folga */
static uint8_t s_rec[PAK_REC + PAK_FOLGA + 16] __attribute__((aligned(16)));
static inline void cp8(uint8_t *d, const uint8_t *s) { uint64_t v; memcpy(&v, s, 8); memcpy(d, &v, 8); }
static uint32_t lz4_dec(uint8_t *d0, const uint8_t *s, uint32_t n) {
    uint8_t *d = d0; const uint8_t *e = s + n;
    for (;;) {
        const uint32_t t = *s++; uint32_t l = t >> 4;
        if (l == 15) { uint32_t b; do { b = *s++; l += b; } while (b == 255); }
        if (l) {
            if (s + l + 8 <= e && d + l + 8 <= s) { uint8_t *f = d + l; const uint8_t *q = s; do { cp8(d, q); d += 8; q += 8; } while (d < f); d = f; s += l; }
            else while (l--) *d++ = *s++;
        }
        if (s >= e) return (uint32_t)(d - d0);
        const uint32_t o = s[0] | ((uint32_t)s[1] << 8); s += 2;
        uint32_t m = t & 15; if (m == 15) { uint32_t b; do { b = *s++; m += b; } while (b == 255); }
        m += 4; const uint8_t *q = d - o;
        if (o >= 8 && d + m + 8 <= s) { uint8_t *f = d + m; do { cp8(d, q); d += 8; q += 8; } while (d < f); d = f; }   /* nao passa por cima da origem */
        else while (m--) *d++ = *q++;
    }
}
static void le32(int fd, uint32_t *v, int n) { dfs_read(v, 1, 4 * n, fd); for (int i = 0; i < n; i++) { const uint8_t *b = (const uint8_t *)&v[i]; v[i] = ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3]; } }   /* big-endian no arquivo */
static int pak_open(const char *rom_path, uint32_t hdr[5]) {
    char p[136]; snprintf(p, sizeof p, "%s.pak", rom_path);
    const int fd = dfs_open(p); if (fd < 0) return -1;
    le32(fd, hdr, 5); if (hdr[0] != 0x4354504CU || hdr[1] > 32U) { dfs_close(fd); return -1; }
    return fd;
}
static int pak_load(int fd, const uint32_t *hdr, uint32_t dst, int32_t nsect, int32_t off_sect) {
    const uint32_t rs = hdr[1], nrec = hdr[2], tam = hdr[4];
    uint32_t pos = nsect > 0 ? (uint32_t)off_sect * 2048U : 0U, falta = nsect > 0 ? (uint32_t)nsect * 2048U : tam;
    if (pos >= tam) return 0;
    if (falta > tam - pos) falta = tam - pos;
    int total = 0;
    while (falta) {
        const uint32_t r = pos / (rs * 2048U), ini = pos % (rs * 2048U); uint32_t k = rs * 2048U - ini; if (k > falta) k = falta;
        if (r >= nrec) break;
        uint32_t u, t[3];
        dfs_seek(fd, (int)(20U + 4U * r), SEEK_SET); le32(fd, &u, 1);
        dfs_seek(fd, (int)(20U + 4U * nrec + 12U * u), SEEK_SET); le32(fd, t, 3);
        uint32_t cheio = t[2];
        if (t[1]) {
            dfs_seek(fd, (int)t[0], SEEK_SET);
            if (t[1] == t[2]) dfs_read(s_rec, 1, (int)t[1], fd);
            else { uint8_t *o = s_rec + ((sizeof s_rec - t[1]) & ~15U); dfs_read(o, 1, (int)t[1], fd); cheio = lz4_dec(s_rec, o, t[1]); }
        }
        if (cheio < ini + k) memset(s_rec + cheio, 0, ini + k - cheio);
        ct_ram_write(dst + (uint32_t)total, s_rec + ini, k);
        total += (int)k; pos += k; falta -= k;
    }
    return total;
}

int hal_cd_load_rom(const char *rom_path, uint32_t dst) {   /* arquivo da propria ROM (nao do disco), inteiro */
    uint32_t h[5]; const int pk = pak_open(rom_path, h); if (pk < 0) return -1;
    const int g = pak_load(pk, h, dst, -1, 0); dfs_close(pk); return g;
}

int hal_cd_file_sectors(const char *psx_path) {   /* tamanho do arquivo em setores de 2048 */
    char p[128]; build_disc_path(psx_path, p, sizeof p);
    uint32_t h[5]; int fp = pak_open(p, h);
    if (fp >= 0) { dfs_close(fp); return (int)((h[4] + 2047U) / 2048U); }
    fp = dfs_open(p); if (fp < 0) return 0;
    const int n = (dfs_size(fp) + 2047) / 2048; dfs_close(fp); return n;
}

int hal_cd_load_sectors(const char *psx_path, uint32_t dst, int32_t nsect, int32_t off_sect) {
    if (!psx_path || !dst) return -1;

    char rom_path[128];
    build_disc_path(psx_path, rom_path, sizeof(rom_path));

    uint32_t h[5];
    if (!strncmp(rom_path + 6, "game", 4) || !strncmp(rom_path + 6, "imai", 4)) {   /* versao do arquivo no idioma escolhido, se houver */
        char lp[144]; snprintf(lp, sizeof lp, "/lang/%s/%s", ct_lang ? "pt" : "en", rom_path + 6);
        const int fonte = strstr(lp, "read0") != NULL;   /* o campo le a mesma imagem de letras, mas la os acentos vem de ct_lang_glifo */
        if (fonte && g_ct_pending_ovl == CT_OVL_MC_READ) ct_lang_fonte = dst;
        const int lk = fonte && g_ct_pending_ovl != CT_OVL_MC_READ ? -1 : pak_open(lp, h); if (lk >= 0) { const int g = pak_load(lk, h, dst, nsect, off_sect); dfs_close(lk); return g; }
    }
    const int pk = pak_open(rom_path, h);
    if (pk >= 0) { const int g = pak_load(pk, h, dst, nsect, off_sect); dfs_close(pk); return g; }

    int fp = dfs_open(rom_path);
    if (fp < 0) {
        debugf("[HAL_CD] Missing rom:%s (orig=%s)\n", rom_path, psx_path);
        return -1;
    }

    uint32_t fsize = (uint32_t)dfs_size(fp);
    int got = 0;
    if (nsect <= 0) {
        got = dfs_read_ram(dst, (int)fsize, fp);
    } else {
        uint32_t byte_off = (uint32_t)off_sect * 2048U;
        uint32_t want = (uint32_t)nsect * 2048U;
        if (byte_off < fsize) {
            if (byte_off + want > fsize) want = fsize - byte_off;
            dfs_seek(fp, (int)byte_off, SEEK_SET);
            got = dfs_read_ram(dst, (int)want, fp);
        }
    }
    dfs_close(fp);
    return got;
}

int hal_cd_load(const char *psx_path, uint32_t dst, uint32_t max_bytes) {
    (void)max_bytes;
    return hal_cd_load_sectors(psx_path, dst, -1, 0);
}

/* arquivo da ROM inteiro num bloco do heap (quem chama devolve com free) */
uint8_t *hal_cd_le(const char *rom_path, uint32_t *tam) {
    uint32_t h[5]; const int fd = pak_open(rom_path, h); if (fd < 0) return NULL;
    uint8_t *v = calloc(1, h[4]);
    for (uint32_t r = 0, pos = 0; v && r < h[2]; r++) {
        uint32_t u, t[3], q = h[4] - pos; if (q > h[1] * 2048U) q = h[1] * 2048U;
        dfs_seek(fd, (int)(20U + 4U * r), SEEK_SET); le32(fd, &u, 1); dfs_seek(fd, (int)(20U + 4U * h[2] + 12U * u), SEEK_SET); le32(fd, t, 3);
        uint32_t cheio = t[2]; dfs_seek(fd, (int)t[0], SEEK_SET);
        if (t[1] == t[2]) dfs_read(s_rec, 1, (int)t[1], fd);
        else { uint8_t *o = s_rec + ((sizeof s_rec - t[1]) & ~15U); dfs_read(o, 1, (int)t[1], fd); cheio = lz4_dec(s_rec, o, t[1]); }
        memcpy(v + pos, s_rec, cheio < q ? cheio : q); pos += q;
    }
    dfs_close(fd); *tam = h[4]; return v;
}
