#ifndef CT64_MENU_H
#define CT64_MENU_H

#include "../save/sram.h"
#include "../data/ctn_data.h"
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    MENU_UI_PAUSE = 0,
    MENU_UI_SAVE,
    MENU_UI_LOAD,
    MENU_UI_SHOP,
} ct_menu_mode_t;

void ct_menu_run(ct_menu_mode_t mode, ct_save_slot_t *state, bool can_save);

#endif
