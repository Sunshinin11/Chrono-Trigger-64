#include "sram.h"
#include "../platform/platform.h"
#include <libdragon.h>
#include <string.h>

#define SRAM_SLOT_STRIDE 2048U
#define SRAM_SYS_OFFSET  (CT_SAVE_SLOTS * SRAM_SLOT_STRIDE)

static bool g_sram_present = false;

static uint32_t calc_slot_crc(const ct_save_slot_t *s) {
    return plat_fnv1a_32(s, offsetof(ct_save_slot_t, checksum));
}

static uint32_t calc_sys_crc(const ct_sys_save_t *s) {
    return plat_fnv1a_32(s, offsetof(ct_sys_save_t, checksum));
}

void ct_sram_init(void) {
    sram_init();
    int det = sram_detect();
    g_sram_present = (det > 0);
    debugf("[SRAM] detect=%d bytes present=%d\n", det, g_sram_present ? 1 : 0);
}

void ct_save_slot_init_new_game(ct_save_slot_t *out, const char *crono_name) {
    memset(out, 0, sizeof(*out));
    out->magic = CT_SAVE_MAGIC;
    out->version = 1;
    out->map_id = 0x0002; /* Crono's Room */
    out->storyline = 0;
    out->party[0] = 0;    /* Crono */
    out->party[1] = 0xFF;
    out->party[2] = 0xFF;
    out->gold = 0;

    static const char *k_defaults[7] = {
        "Crono", "Marle", "Lucca", "Frog", "Robo", "Ayla", "Magus"
    };
    static const uint16_t k_hp[7] = { 70, 65, 62, 74, 130, 88, 110 };
    static const uint16_t k_mp[7] = { 8, 12, 12, 10, 6, 4, 18 };
    for (int i = 0; i < 7; i++) {
        snprintf(out->char_names[i], 8, "%s", (i == 0 && crono_name && crono_name[0]) ? crono_name : k_defaults[i]);
        out->char_lv[i] = 1;
        out->char_hp[i] = k_hp[i];
        out->char_max_hp[i] = k_hp[i];
        out->char_mp[i] = k_mp[i];
        out->char_max_mp[i] = k_mp[i];
    }
    out->checksum = calc_slot_crc(out);
}

bool ct_sram_load_slot(int slot, ct_save_slot_t *out) {
    if (!g_sram_present || slot < 0 || slot >= CT_SAVE_SLOTS || !out) return false;
    ct_save_slot_t tmp;
    sram_read(&tmp, (size_t)slot * SRAM_SLOT_STRIDE, sizeof(tmp));
    if (tmp.magic != CT_SAVE_MAGIC || tmp.version != 1) return false;
    if (tmp.checksum != calc_slot_crc(&tmp)) return false;
    *out = tmp;
    return true;
}

bool ct_sram_save_slot(int slot, const ct_save_slot_t *in) {
    if (!g_sram_present || slot < 0 || slot >= CT_SAVE_SLOTS || !in) return false;
    ct_save_slot_t tmp = *in;
    tmp.magic = CT_SAVE_MAGIC;
    tmp.version = 1;
    tmp.checksum = calc_slot_crc(&tmp);
    sram_write(&tmp, (size_t)slot * SRAM_SLOT_STRIDE, sizeof(tmp));

    ct_save_slot_t verify;
    sram_read(&verify, (size_t)slot * SRAM_SLOT_STRIDE, sizeof(verify));
    return verify.magic == CT_SAVE_MAGIC && verify.checksum == tmp.checksum;
}

bool ct_sram_has_any_save(void) {
    ct_save_slot_t tmp;
    for (int i = 0; i < CT_SAVE_SLOTS; i++) {
        if (ct_sram_load_slot(i, &tmp)) return true;
    }
    return false;
}

bool ct_sram_load_sys(ct_sys_save_t *out) {
    if (!g_sram_present || !out) return false;
    ct_sys_save_t tmp;
    sram_read(&tmp, SRAM_SYS_OFFSET, sizeof(tmp));
    if (tmp.magic != CT_SYS_SAVE_MAGIC || tmp.version != 1) return false;
    if (tmp.checksum != calc_sys_crc(&tmp)) return false;
    *out = tmp;
    return true;
}

bool ct_sram_save_sys(const ct_sys_save_t *in) {
    if (!g_sram_present || !in) return false;
    ct_sys_save_t tmp = *in;
    tmp.magic = CT_SYS_SAVE_MAGIC;
    tmp.version = 1;
    tmp.checksum = calc_sys_crc(&tmp);
    sram_write(&tmp, SRAM_SYS_OFFSET, sizeof(tmp));
    return true;
}
