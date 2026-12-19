#include "menu.h"
#include "../render2d/render2d.h"
#include <libdragon.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    const char *name;
    uint8_t     kind; /* 0=consumable, 1=weapon, 2=helm, 3=armor, 4=acc */
    uint16_t    power;
    uint16_t    price;
} ct_item_def_t;

static const ct_item_def_t k_items[] = {
    {"None",         0,   0,    0},
    {"Tonic",        0,  50,   10},
    {"Mid Tonic",    0, 200,  100},
    {"Full Tonic",   0, 500,  700},
    {"Ether",        0,  10,  800},
    {"Mid Ether",    0,  30, 2000},
    {"Revive",       0, 100,  200},
    {"Shelter",      0, 255,  150},
    {"Wood Sword",   1,   3,  100},
    {"Iron Blade",   1,   7,  350},
    {"Steel Saber",  1,  15,  800},
    {"Bronze Bow",   1,   4,  150},
    {"Air Gun",      1,   5,  200},
    {"Hide Cap",     2,   3,   50},
    {"Bronze Helm",  2,   6,  200},
    {"Hide Tunic",   3,   5,   80},
    {"Karate Gi",    3,  10,  300},
    {"Power Glove",  4,   2, 1000},
    {"Silver Stud",  4,   0, 2000},
};
#define NUM_ITEMS (sizeof(k_items) / sizeof(k_items[0]))

static const char *k_techs[7][3] = {
    {"Cyclone (2 MP)",    "Slash (2 MP)",       "Lightning (2 MP)"},
    {"Aura (1 MP)",       "Provoke (1 MP)",     "Ice (2 MP)"},
    {"Flame Toss (1 MP)", "Hypno Wave (1 MP)",  "Fire (2 MP)"},
    {"Slurp (1 MP)",      "Slurp Cut (2 MP)",   "Water (2 MP)"},
    {"Rocket Punch (1)",  "Cure Beam (2 MP)",   "Laser Spin (3 MP)"},
    {"Kiss (1 MP)",       "Rollo Kick (2 MP)",  "Cat Attack (3 MP)"},
    {"Lightning 2 (8)",   "Ice 2 (8 MP)",       "Fire 2 (8 MP)"},
};

static const char *get_item_name(uint8_t id) {
    return (id < NUM_ITEMS) ? k_items[id].name : "Item";
}

void ct_menu_run(ct_menu_mode_t mode, ct_save_slot_t *state, bool can_save) {
    if (!state) return;
    int sub = (mode == MENU_UI_SAVE) ? 6 : 0;
    int sel = 0;
    int item_sel = 0;
    int char_sel = 0;
    uint32_t frame = 0;
    char status_msg[48] = "";

    for (;;) {
        joypad_poll();
        joypad_buttons_t btn = joypad_get_buttons_pressed(JOYPAD_PORT_1);

        if (sub == 0) {
            /* Main Pause Menu */
            if (btn.d_up)   sel = (sel + 6) % 7;
            if (btn.d_down) sel = (sel + 1) % 7;
            if (btn.b || btn.start) break;
            if (btn.a) {
                if (sel == 6 && !can_save) {
                    snprintf(status_msg, sizeof(status_msg), "Save only at Save Point or World Map");
                } else {
                    sub = sel + 1;
                    item_sel = 0;
                    char_sel = 0;
                    status_msg[0] = '\0';
                }
            }
        } else if (sub == 1) {
            /* Items */
            if (btn.b) sub = 0;
            if (btn.d_up && item_sel > 0) item_sel--;
            if (btn.d_down && item_sel < 15) item_sel++;
            if (btn.a && state->inv_id[item_sel] != 0 && state->inv_qty[item_sel] > 0) {
                uint8_t iid = state->inv_id[item_sel];
                if (iid < NUM_ITEMS && k_items[iid].kind == 0) {
                    uint8_t ch = state->party[0] < 7 ? state->party[0] : 0;
                    if (iid == 4 || iid == 5) {
                        uint16_t nmp = state->char_mp[ch] + k_items[iid].power;
                        state->char_mp[ch] = (nmp > state->char_max_mp[ch]) ? state->char_max_mp[ch] : nmp;
                    } else {
                        uint16_t nhp = state->char_hp[ch] + k_items[iid].power;
                        state->char_hp[ch] = (nhp > state->char_max_hp[ch]) ? state->char_max_hp[ch] : nhp;
                    }
                    state->inv_qty[item_sel]--;
                    if (state->inv_qty[item_sel] == 0) state->inv_id[item_sel] = 0;
                    snprintf(status_msg, sizeof(status_msg), "Used %s on %s", get_item_name(iid), state->char_names[ch]);
                }
            }
        } else if (sub == 2 || sub == 3 || sub == 4) {
            /* Techs / Equip / Status */
            if (btn.b) sub = 0;
            if (btn.d_left || btn.d_up)   char_sel = (char_sel + 2) % 3;
            if (btn.d_right || btn.d_down) char_sel = (char_sel + 1) % 3;
        } else if (sub == 5 || sub == 6) {
            /* Order / Config */
            if (btn.b || btn.a) sub = 0;
        } else if (sub == 7) {
            /* Save to SRAM */
            if (btn.b) {
                if (mode == MENU_UI_SAVE) break;
                sub = 0;
            }
            if (btn.d_up)   item_sel = (item_sel + 2) % 3;
            if (btn.d_down) item_sel = (item_sel + 1) % 3;
            if (btn.a) {
                if (ct_sram_save_slot(item_sel, state)) {
                    snprintf(status_msg, sizeof(status_msg), "Saved to File %d!", item_sel + 1);
                } else {
                    snprintf(status_msg, sizeof(status_msg), "SRAM Save Failed!");
                }
            }
        }

        /* Draw using authentic CTU0 UI renderer */
        char body[256];
        if (sub == 0) {
            uint8_t p0 = state->party[0] < 7 ? state->party[0] : 0;
            uint32_t mins = state->play_seconds / 60U;
            uint32_t secs = state->play_seconds % 60U;
            snprintf(body, sizeof(body),
                     "%s  LV%u  HP %u/%u  MP %u/%u\n"
                     "Gold: %lu G   Time: %02lu:%02lu\n"
                     "%s",
                     state->char_names[p0], (unsigned)state->char_lv[p0],
                     (unsigned)state->char_hp[p0], (unsigned)state->char_max_hp[p0],
                     (unsigned)state->char_mp[p0], (unsigned)state->char_max_mp[p0],
                     (unsigned long)state->gold, (unsigned long)mins, (unsigned long)secs,
                     status_msg);
        } else if (sub == 1) {
            uint8_t iid = state->inv_id[item_sel];
            snprintf(body, sizeof(body), "ITEMS [%d]: %s x%u\n%s",
                     item_sel + 1, get_item_name(iid), (unsigned)state->inv_qty[item_sel], status_msg);
        } else if (sub == 2) {
            uint8_t ch = state->party[char_sel] < 7 ? state->party[char_sel] : 0;
            snprintf(body, sizeof(body), "%s TECHS:\n%s\n%s",
                     state->char_names[ch], k_techs[ch][0], k_techs[ch][1]);
        } else if (sub == 4) {
            uint8_t ch = state->party[char_sel] < 7 ? state->party[char_sel] : 0;
            snprintf(body, sizeof(body), "%s LV%u  HP %u/%u  MP %u/%u\nEXP %lu  G %lu",
                     state->char_names[ch], (unsigned)state->char_lv[ch],
                     (unsigned)state->char_hp[ch], (unsigned)state->char_max_hp[ch],
                     (unsigned)state->char_mp[ch], (unsigned)state->char_max_mp[ch],
                     (unsigned long)state->char_xp[ch], (unsigned long)state->gold);
        } else if (sub == 7) {
            snprintf(body, sizeof(body), "SAVE TO FILE %d\nA: Save   B: Back\n%s",
                     item_sel + 1, status_msg);
        } else {
            snprintf(body, sizeof(body), "EQUIP / ORDER\nB: Back");
        }

        render2d_draw_menu_overlay(sub == 0 ? sel : -1, body, (uint8_t)((frame >> 4) & 1U));
        frame++;
    }
}
