#ifndef CT64_SRAM_H
#define CT64_SRAM_H

#include <stdbool.h>
#include <stdint.h>

#define CT_SAVE_SLOTS      3
#define CT_SAVE_MAGIC      0x43545331U /* "CTS1" */
#define CT_SYS_SAVE_MAGIC  0x43545359U /* "CTSY" */

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t map_id;
    int16_t  px;
    int16_t  py;
    uint8_t  dir;
    uint8_t  storyline;
    uint8_t  party[3];
    uint8_t  pad0;
    uint32_t gold;
    uint32_t play_seconds;
    char     char_names[7][8];
    uint8_t  char_lv[7];
    uint8_t  pad1;
    uint16_t char_hp[7];
    uint16_t char_max_hp[7];
    uint16_t char_mp[7];
    uint16_t char_max_mp[7];
    uint32_t char_xp[7];
    uint8_t  global_mem[512];
    uint8_t  inv_id[64];
    uint8_t  inv_qty[64];
    uint32_t checksum;
} ct_save_slot_t;

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t endings_mask;
    uint32_t extras_flags;
    uint8_t  bestiary_bits[64];
    uint8_t  item_bits[32];
    uint32_t checksum;
} ct_sys_save_t;

void ct_sram_init(void);
void ct_save_slot_init_new_game(ct_save_slot_t *out, const char *crono_name);
bool ct_sram_load_slot(int slot, ct_save_slot_t *out);
bool ct_sram_save_slot(int slot, const ct_save_slot_t *in);
bool ct_sram_has_any_save(void);
bool ct_sram_load_sys(ct_sys_save_t *out);
bool ct_sram_save_sys(const ct_sys_save_t *in);

#endif
