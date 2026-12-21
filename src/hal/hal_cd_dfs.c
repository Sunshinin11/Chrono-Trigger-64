#include "hal.h"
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

static int load_ctpk_sectors(const char *pak_path, uint32_t dst, int32_t nsect, int32_t off_sect) {
    int fd = dfs_open(pak_path);
    if (fd < 0) {
        debugf("[HAL_CD] Missing CTPK: %s\n", pak_path);
        return -1;
    }
    uint32_t hdr[4];
    if (dfs_read(hdr, 1, 16, fd) != 16 || hdr[0] != 0x4354504BU) {
        dfs_close(fd);
        debugf("[HAL_CD] Invalid CTPK: %s\n", pak_path);
        return -1;
    }
    uint32_t rec_sect = hdr[1];
    uint32_t nrec     = hdr[2];
    uint32_t uniq_cnt = hdr[3];
    uint32_t rec_bytes = rec_sect * 2048U;
    static uint8_t s_pak_raw[23 * 2048];

    int loaded = 0;
    if (nsect > 0 && rec_sect > 0) {
        uint32_t req_off = (uint32_t)off_sect;
        uint32_t rem_sect = (uint32_t)nsect;
        while (rem_sect > 0) {
            uint32_t rec_idx = req_off / rec_sect;
            uint32_t sub_sect = req_off % rec_sect;
            uint32_t take_sect = rec_sect - sub_sect;
            if (take_sect > rem_sect) take_sect = rem_sect;
            if (rec_idx >= nrec) break;

            uint32_t uidx = 0;
            dfs_seek(fd, (int)(16U + rec_idx * 4U), SEEK_SET);
            dfs_read(&uidx, 1, 4, fd);

            uint32_t uoff = 0, ucsize = 0;
            uint32_t tbl_base = 16U + nrec * 4U;
            dfs_seek(fd, (int)(tbl_base + uidx * 4U), SEEK_SET);
            dfs_read(&uoff, 1, 4, fd);
            dfs_seek(fd, (int)(tbl_base + uniq_cnt * 4U + uidx * 4U), SEEK_SET);
            dfs_read(&ucsize, 1, 4, fd);

            memset(s_pak_raw, 0, rec_bytes);
            if (ucsize > 0 && ucsize <= rec_bytes) {
                dfs_seek(fd, (int)uoff, SEEK_SET);
                dfs_read(s_pak_raw, 1, (int)ucsize, fd);
            }
            size_t copy_bytes = take_sect * 2048U;
            ct_ram_write(dst + (uint32_t)loaded, s_pak_raw + sub_sect * 2048U, (uint32_t)copy_bytes);
            loaded += (int)copy_bytes;
            req_off += take_sect;
            rem_sect -= take_sect;
        }
    }
    dfs_close(fd);
    return loaded;
}

int hal_cd_load_sectors(const char *psx_path, uint32_t dst, int32_t nsect, int32_t off_sect) {
    if (!psx_path || !dst) return -1;

    char rom_path[128];
    build_disc_path(psx_path, rom_path, sizeof(rom_path));

    if (strstr(rom_path, "/submap.dat")) {
        return load_ctpk_sectors("/disc/data/submap.pak", dst, nsect, off_sect);
    }
    if (strstr(rom_path, "/monster.dat")) {
        return load_ctpk_sectors("/disc/data/monster.pak", dst, nsect, off_sect);
    }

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
