#include "event_vm.h"
#include <libdragon.h>
#include <stdio.h>
#include <string.h>

static const ctn_loaded_actor_t *load_cached_npc(evt_vm_t *vm, uint8_t npc_id) {
    if (npc_id < 7) return NULL;
    for (uint8_t i = 0; i < vm->npc_cache_count; i++) {
        if (vm->npc_cache_ids[i] == npc_id) {
            return &vm->npc_cache_data[i];
        }
    }
    if (vm->npc_cache_count >= EVT_MAX_NPC_CACHE) return NULL;

    char path[64];
    snprintf(path, sizeof(path), "rom:/native/actors/npc_%03u.ctn", (unsigned)npc_id);
    uint8_t idx = vm->npc_cache_count;
    if (!ctn_load_actor(path, &vm->npc_cache_data[idx])) {
        return NULL;
    }
    vm->npc_cache_ids[idx] = npc_id;
    vm->npc_cache_count++;
    return &vm->npc_cache_data[idx];
}

static uint16_t get_handler(const evt_vm_t *vm, uint8_t actor_idx, uint8_t h_idx) {
    if (!vm->evt || actor_idx >= vm->evt->n_actors || h_idx >= 16) return 0xFFFFU;
    return vm->evt->actor_handlers[(size_t)actor_idx * 16U + h_idx];
}

static bool eval_cmp(int32_t lhs, int32_t rhs, uint8_t cmp) {
    switch (cmp) {
        case 0: return lhs == rhs;
        case 1: return lhs != rhs;
        case 2: return lhs > rhs;
        case 3: return lhs < rhs;
        case 4: return lhs >= rhs;
        case 5: return lhs <= rhs;
        case 6: return (lhs & rhs) != 0;
        case 7: return (lhs & rhs) == 0;
        default: return false;
    }
}

static int op_operand_len(const uint8_t *s, uint32_t p, uint32_t len) {
    static const int8_t fixed[256] = {
        /* 00 */ 0, 0, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 0,
        /* 10 */ 1, 1, 4, 5, 4, 4, 4, 0, 2, 1, 2, 0, 1, 0, 1, 1,
        /* 20 */ 2, 2, 2, 2, 1, 1, 1, 2, 2, 1, 0, 0, 2, 2,-1, 2,
        /* 30 */ 2, 2, 0, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
        /* 40 */ 2, 2, 2, 2, 2, 2, 2, 0, 2, 2, 2, 2, 3, 3, 3, 2,
        /* 50 */ 2, 2, 2, 3, 3, 3, 2, 1, 2, 2, 2, 2, 1, 2, 2, 2,
        /* 60 */ 2, 2, 1, 2, 2, 2, 2, 2, 1, 2, 1, 2, 1, 1, 2, 2,
        /* 70 */ 2, 2, 2, 2, 2, 2, 2, 2, 2,-1, 2, 2, 1, 1, 1, 1,
        /* 80 */ 1, 1, 1, 1, 1,-1,-1, 1,-1, 1, 1, 2, 2, 2, 1, 1,
        /* 90 */ 1, 1, 2,-1, 2, 2, 2, 2, 2, 2, 2,-1, 2, 2, 2, 2,
        /* A0 */ 2, 2,-1,-1,-1,-1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0,
        /* B0 */ 0, 0, 0, 1, 1, 1, 1, 1, 3, 0, 0, 1, 0, 0,-1,-1,
        /* C0 */ 2, 1, 1, 2, 2,-1,-1, 1, 2, 2, 1, 1, 2, 1, 1, 2,
        /* D0 */ 1, 1, 2, 1, 1, 1, 1, 1, 2, 2, 2,-1, 5, 4, 4, 4,
        /* E0 */ 4, 4, 0, 1, 7, 7, 4, 2, 1,-1, 1, 2, 2, 0, 0,-1,
        /* F0 */ 1,-1, 0, 0, 1,-1,-1,-1, 2, 2, 2,-1,-1,-1,17,-1
    };
    uint8_t op = s[p];
    if (fixed[op] >= 0) return fixed[op];
    if (op == 0x2E && p + 2 < len) {
        uint8_t m = s[p + 1];
        if (m & 0x40) return 5;
        if (m & 0x80) return (p + 3 < len) ? (3 + s[p + 3]) : 3;
        return 1;
    }
    if (op == 0x88 && p + 2 < len) {
        uint8_t c = s[p + 1];
        if (c == 0) return 1;
        if (c == 0x20 || c == 0x30) return 3;
        if (c >= 0x40 && c < 0x60) return 4;
        if (c >= 0x80 && c < 0x90) return (p + 2 < len) ? (2 + s[p + 2]) : 2;
        return 1;
    }
    if (op == 0xF1 && p + 1 < len) {
        return (s[p + 1] == 0) ? 1 : 2;
    }
    if (op == 0xFF && p + 1 < len) {
        uint8_t m = s[p + 1];
        return (m == 0x90 || m == 0x97) ? 4 : 1;
    }
    return 0;
}

static inline bool actors_overlap(int x0, int y0, int x1, int y1) {
    int dx = x0 - x1;
    int dy = y0 - y1;
    return (dx > -12 && dx < 12 && dy > -9 && dy < 9);
}

static bool call_actor_fn(evt_vm_t *vm, uint8_t tgt, uint8_t fn, uint8_t prio) {
    if (!vm || !vm->evt || tgt >= EVT_MAX_ACTORS) return true;
    evt_actor_t *ta = &vm->actors[tgt];
    if (!ta->used || !ta->script_enabled) return true;
    uint16_t hp = get_handler(vm, tgt, fn);
    if (hp >= vm->evt->script_len) return true;
    if (ta->cur_prio == prio) return true;
    if (ta->cur_prio < prio) {
        if (ta->prio_ret_pc[ta->cur_prio] == 0) {
            ta->prio_ret_pc[prio] = hp;
        }
        return true;
    }
    ta->prio_ret_pc[ta->cur_prio] = ta->pc;
    ta->pc = hp;
    ta->cur_prio = prio;
    ta->wait_ticks = 0;
    ta->yielding = false;
    ta->move_steps = 0;
    ta->move_to_target = false;
    return true;
}

static void step_actor(evt_vm_t *vm, uint8_t ai, int player_x, int player_y, uint8_t player_facing) {
    evt_actor_t *a = &vm->actors[ai];
    const uint8_t *s = vm->evt->script;
    uint32_t slen = vm->evt->script_len;

    if (a->waiting_on_actor >= 0) {
        uint8_t wi = (uint8_t)a->waiting_on_actor;
        if (wi < EVT_MAX_ACTORS && vm->actors[wi].used && vm->actors[wi].cur_prio <= a->waiting_prio) {
            return;
        }
        a->waiting_on_actor = -1;
    }

    /* Advance active movement */
    if (a->move_to_target) {
        int dx = (int)a->move_target_x - (int)a->x;
        int dy = (int)a->move_target_y - (int)a->y;
        int spd = a->speed ? (int)a->speed : 1;
        if (dx == 0 && dy == 0) {
            a->move_to_target = false;
            a->anim_frame = 0;
            a->anim_timer = 0;
        } else {
            if (dx * dx >= dy * dy) a->facing = (dx < 0) ? 2 : 3;
            else a->facing = (dy < 0) ? 1 : 0;
            int sx = (dx > spd) ? spd : (dx < -spd) ? -spd : dx;
            int sy = (dy > spd) ? spd : (dy < -spd) ? -spd : dy;
            a->x = (int16_t)(a->x + sx);
            a->y = (int16_t)(a->y + sy);
            uint8_t delay = (a->sprite && a->sprite->anim_delays[1] > 0) ? a->sprite->anim_delays[1] : 8U;
            a->anim_timer++;
            if (a->anim_timer >= delay) {
                a->anim_timer = 0;
                a->anim_frame ^= 1U;
            }
            return;
        }
    }

    if (a->move_steps > 0) {
        int nx = a->x + a->move_dx;
        int ny = a->y + a->move_dy;
        if (a->solid && !a->is_pc) {
            if (actors_overlap(nx, ny, player_x, player_y)) {
                int cd2 = (a->x - player_x) * (a->x - player_x) + (a->y - player_y) * (a->y - player_y);
                int nd2 = (nx - player_x) * (nx - player_x) + (ny - player_y) * (ny - player_y);
                if (nd2 <= cd2) return;
            }
            for (int j = 0; j < EVT_MAX_ACTORS; j++) {
                if (j == (int)ai) continue;
                const evt_actor_t *b = &vm->actors[j];
                if (!b->used || !b->visible || !b->solid || b->is_pc) continue;
                if (actors_overlap(nx, ny, b->x, b->y)) {
                    int cd2 = (a->x - b->x) * (a->x - b->x) + (a->y - b->y) * (a->y - b->y);
                    int nd2 = (nx - b->x) * (nx - b->x) + (ny - b->y) * (ny - b->y);
                    if (nd2 <= cd2) return;
                }
            }
        }
        a->x = (int16_t)nx;
        a->y = (int16_t)ny;
        a->move_steps--;
        uint8_t delay = (a->sprite && a->sprite->anim_delays[1] > 0) ? a->sprite->anim_delays[1] : 8U;
        a->anim_timer++;
        if (a->anim_timer >= delay) {
            a->anim_timer = 0;
            a->anim_frame ^= 1U;
        }
        if (a->move_steps == 0) {
            a->anim_frame = 0;
            a->anim_timer = 0;
        }
        return;
    }

    if (!a->script_enabled || a->pc >= slen) return;
    if (a->wait_ticks > 0) {
        a->wait_ticks--;
        return;
    }
    if (a->yielding) {
        a->yielding = false;
        return;
    }

    for (int budget = 0; budget < 64 && a->pc < slen; budget++) {
        uint32_t p = a->pc;
        uint8_t op = s[p];
        int oplen = op_operand_len(s, p, slen);
        if (p + 1U + (uint32_t)oplen > slen) {
            a->script_enabled = false;
            return;
        }
        vm->ops_executed++;
        const uint8_t *arg = &s[p + 1];
        uint32_t next_pc = p + 1U + (uint32_t)oplen;

        switch (op) {
            case 0x00: /* Return (or Yield if cur_prio == 7) [exec/call.rs:4] */
                if (a->cur_prio >= 7U) {
                    a->yielding = true;
                    return;
                }
                a->prio_ret_pc[a->cur_prio] = 0;
                for (uint8_t pr = (uint8_t)(a->cur_prio + 1U); pr < 8U; pr++) {
                    a->cur_prio = pr;
                    if (a->prio_ret_pc[pr] != 0 || pr == 7U) {
                        a->pc = a->prio_ret_pc[pr];
                        break;
                    }
                }
                continue;

            case 0x01: /* Yield */
                a->pc = (uint16_t)next_pc;
                a->yielding = true;
                return;

            case 0xB0:
            case 0xB1:
            case 0xB2:
                a->pc = (uint16_t)next_pc;
                a->yielding = true;
                return;

            case 0xAD:
                a->wait_ticks = arg[0];
                a->pc = (uint16_t)next_pc;
                return;
            case 0xB9: a->wait_ticks = 4;  a->pc = (uint16_t)next_pc; return;
            case 0xBA: a->wait_ticks = 8;  a->pc = (uint16_t)next_pc; return;
            case 0xBC: a->wait_ticks = 16; a->pc = (uint16_t)next_pc; return;
            case 0xBD: a->wait_ticks = 32; a->pc = (uint16_t)next_pc; return;

            case 0x02: case 0x05: { /* Call */
                uint8_t tgt = arg[0] >> 1;
                uint8_t fn  = arg[1] & 0x0FU;
                uint8_t pr  = (arg[1] >> 4) & 0x07U;
                call_actor_fn(vm, tgt, fn, pr);
                break;
            }
            case 0x03: case 0x06: { /* CallWaitCompletion */
                uint8_t tgt = arg[0] >> 1;
                uint8_t fn  = arg[1] & 0x0FU;
                uint8_t pr  = (arg[1] >> 4) & 0x07U;
                if (tgt < EVT_MAX_ACTORS && vm->actors[tgt].used && vm->actors[tgt].cur_prio <= pr) {
                    return; /* wait before calling */
                }
                call_actor_fn(vm, tgt, fn, pr);
                break;
            }
            case 0x04: case 0x07: { /* CallWaitReturn */
                uint8_t tgt = arg[0] >> 1;
                uint8_t fn  = arg[1] & 0x0FU;
                uint8_t pr  = (arg[1] >> 4) & 0x07U;
                if (tgt < EVT_MAX_ACTORS && vm->actors[tgt].used && vm->actors[tgt].cur_prio <= pr) {
                    return; /* wait before calling */
                }
                call_actor_fn(vm, tgt, fn, pr);
                a->waiting_on_actor = (int8_t)tgt;
                a->waiting_prio = pr;
                a->pc = (uint16_t)next_pc;
                return;
            }

            case 0x0B: {
                uint8_t tgt = arg[0] >> 1;
                if (tgt < EVT_MAX_ACTORS) vm->actors[tgt].script_enabled = false;
                break;
            }
            case 0x0C: {
                uint8_t tgt = arg[0] >> 1;
                if (tgt < EVT_MAX_ACTORS) vm->actors[tgt].script_enabled = true;
                break;
            }

            case 0x82: /* Load NPC */
                a->npc_id = arg[0];
                a->is_pc = false;
                a->sprite = load_cached_npc(vm, a->npc_id);
                a->visible = (a->sprite != NULL);
                a->solid = true;
                break;

            case 0x57: case 0x5C: case 0x62: case 0x68: case 0x6A: case 0x6C: case 0x6D:
            case 0x80: case 0x81: case 0x83:
                if (vm->pc_actor < 0) vm->pc_actor = (int8_t)ai;
                a->is_pc = true;
                a->visible = true;
                a->solid = true;
                break;

            case 0x8B: /* Set tile coords */
                a->x = (int16_t)(arg[0] * 16 + 8);
                a->y = (int16_t)(arg[1] * 16 + 15);
                if (a->is_pc) {
                    vm->pc_spawn_x = a->x;
                    vm->pc_spawn_y = a->y;
                    vm->pc_spawn_facing = a->facing;
                    vm->pc_spawn_set = true;
                }
                break;
            case 0x8C:
            case 0x8D: /* Set pixel coords */
                a->x = (int16_t)(arg[0] * 8);
                a->y = (int16_t)(arg[1] * 8);
                if (a->is_pc) {
                    vm->pc_spawn_x = a->x;
                    vm->pc_spawn_y = a->y;
                    vm->pc_spawn_facing = a->facing;
                    vm->pc_spawn_set = true;
                }
                break;

            case 0x0F: a->facing = 1; if (a->is_pc) vm->pc_spawn_facing = 1; break; /* N */
            case 0x17: a->facing = 0; if (a->is_pc) vm->pc_spawn_facing = 0; break; /* S */
            case 0x1B: a->facing = 2; if (a->is_pc) vm->pc_spawn_facing = 2; break; /* W */
            case 0x1D: a->facing = 3; if (a->is_pc) vm->pc_spawn_facing = 3; break; /* E */
            case 0x1E: if ((arg[0] >> 1) < EVT_MAX_ACTORS) vm->actors[arg[0] >> 1].facing = 1; break;
            case 0x1F: if ((arg[0] >> 1) < EVT_MAX_ACTORS) vm->actors[arg[0] >> 1].facing = 0; break;
            case 0x25: if ((arg[0] >> 1) < EVT_MAX_ACTORS) vm->actors[arg[0] >> 1].facing = 2; break;
            case 0x26: if ((arg[0] >> 1) < EVT_MAX_ACTORS) vm->actors[arg[0] >> 1].facing = 3; break;
            case 0x24: { /* Face player */
                int dx = player_x - a->x;
                int dy = player_y - a->y;
                if (dx * dx > dy * dy) a->facing = (dx < 0) ? 2 : 3;
                else a->facing = (dy < 0) ? 1 : 0;
                (void)player_facing;
                break;
            }

            case 0x89: a->speed = arg[0]; break;
            case 0x84: a->solid = (arg[0] != 0); break;
            case 0x90: a->visible = true; break;
            case 0x91: a->visible = false; break;

            case 0x96: { /* ActorMoveToTile (tx, ty) [ops_movement.rs:60] */
                a->move_target_x = (int16_t)(arg[0] * 16 + 8);
                a->move_target_y = (int16_t)(arg[1] * 16 + 15);
                a->move_to_target = true;
                a->pc = (uint16_t)next_pc;
                return;
            }
            case 0x92: { /* ActorMoveAtAngle (angle, steps) */
                static const int8_t ddx[4] = {0, 1, 0, -1};
                static const int8_t ddy[4] = {-1, 0, 1, 0};
                uint8_t ang = (arg[0] >> 6) & 3U;
                a->move_dx = ddx[ang];
                a->move_dy = ddy[ang];
                a->move_steps = (uint16_t)arg[1];
                a->pc = (uint16_t)next_pc;
                return;
            }

            case 0x10: /* skip forward */
                next_pc = p + 1U + (uint32_t)arg[0];
                break;
            case 0x11: /* back */
                next_pc = (p + 1U >= (uint32_t)arg[0]) ? (p + 1U - (uint32_t)arg[0]) : 0;
                break;
            case 0x12: {
                int32_t lhs = (int32_t)vm->local_vars[arg[0] & 63U];
                if (eval_cmp(lhs, (int32_t)arg[1], arg[2] & 7U)) {
                    next_pc = p + 4U + (uint32_t)arg[3];
                }
                break;
            }
            case 0x16: {
                uint16_t idx = (uint16_t)arg[0] + ((arg[2] & 0x80U) ? 0x100U : 0U);
                int32_t lhs = (int32_t)vm->global_mem[idx & (EVT_GLOBAL_MEM_SZ - 1U)];
                if (eval_cmp(lhs, (int32_t)arg[1], arg[2] & 0x7FU)) {
                    next_pc = p + 4U + (uint32_t)arg[3];
                }
                break;
            }
            case 0x18: { /* sif storyline < arg[0] */
                if (vm->global_mem[0] < arg[0]) {
                    next_pc = p + 2U + (uint32_t)arg[1];
                }
                break;
            }
            case 0x1A: {
                if (a->result == arg[0]) {
                    next_pc = p + 2U + (uint32_t)arg[1];
                }
                break;
            }

            case 0x48: /* Set local var */
                vm->local_vars[arg[1] & 63U] = arg[0];
                break;
            case 0x4A: /* Set global 16-bit */
            case 0x4F: /* Set local/global 8-bit */
                vm->global_mem[arg[1] & (EVT_GLOBAL_MEM_SZ - 1U)] = arg[0];
                break;
            case 0xA6: case 0xAE:
                break;
            case 0x4E: { /* Set global byte */
                uint16_t addr = (uint16_t)arg[0] | ((uint16_t)arg[1] << 8);
                vm->global_mem[addr & (EVT_GLOBAL_MEM_SZ - 1U)] = arg[2];
                break;
            }
            case 0x75: /* Increment global byte or set flag */
            case 0x76:
            case 0x77:
                vm->global_mem[arg[0] & (EVT_GLOBAL_MEM_SZ - 1U)] = arg[1];
                break;

            case 0xB8: /* TextSetTable (already pre-decoded in CTE0) */
                break;

            case 0xBB: /* mes (auto) */
            case 0xC1: /* mesu (top) */
            case 0xC2: /* mesl (bottom) */ {
                uint8_t sidx = arg[0];
                if (sidx < vm->evt->n_strings) {
                    uint32_t soff = vm->evt->str_offs[sidx];
                    vm->dialog_active   = true;
                    vm->dialog_pos      = (op == 0xC1) ? 1 : (op == 0xC2) ? 2 : 0;
                    vm->dialog_actor    = (int16_t)ai;
                    vm->dialog_text     = vm->evt->strings + soff;
                    vm->dialog_page_off = 0;
                    vm->dialog_has_choice = false;
                    a->pc = (uint16_t)next_pc;
                    return;
                }
                break;
            }

            case 0xC0: /* query (auto) */
            case 0xC3: /* queryu (top) */
            case 0xC4: /* queryl (bottom) */ {
                uint8_t sidx = arg[0];
                if (sidx < vm->evt->n_strings) {
                    uint32_t soff = vm->evt->str_offs[sidx];
                    vm->dialog_active   = true;
                    vm->dialog_pos      = (op == 0xC3) ? 1 : (op == 0xC4) ? 2 : 0;
                    vm->dialog_actor    = (int16_t)ai;
                    vm->dialog_text     = vm->evt->strings + soff;
                    vm->dialog_page_off = 0;
                    vm->dialog_has_choice = true;
                    vm->dialog_choice_lines[0] = (uint8_t)((arg[1] >> 2) & 3U);
                    vm->dialog_choice_lines[1] = (uint8_t)(arg[1] & 3U);
                    vm->dialog_choice_sel = 0;
                    a->result = vm->dialog_choice_lines[0];
                    a->pc = (uint16_t)next_pc;
                    return;
                }
                break;
            }

            case 0xDC: case 0xDD: case 0xDE:
            case 0xDF: case 0xE0: case 0xE1: { /* ChangeLocation */
                uint16_t idx_f = (uint16_t)arg[0] | ((uint16_t)arg[1] << 8);
                uint8_t f_bits = (uint8_t)((arg[1] >> 1) & 3U);
                vm->pending_map_change = true;
                vm->next_map = idx_f & 0x01FFU;
                vm->next_dir = (f_bits == 0) ? 1 : (f_bits == 1) ? 0 : f_bits;
                vm->next_tx = arg[2];
                vm->next_ty = arg[3];
                vm->next_instant = (op == 0xDD || op == 0xDE || op == 0xDF || op == 0xE1);
                a->pc = (uint16_t)next_pc;
                return;
            }

            case 0xE4: case 0xE5: { /* CopyTiles */
                if (vm->map) {
                    int left = (int)arg[0], top = (int)arg[1];
                    int right = (int)arg[2] + 1, bottom = (int)arg[3] + 1;
                    int dx = (int)arg[4], dy = (int)arg[5];
                    uint8_t fl = arg[6];
                    int vw = (int)vm->map->vw, vh = (int)vm->map->vh;
                    for (int ty = 0; ty < bottom - top; ty++) {
                        for (int tx = 0; tx < right - left; tx++) {
                            int sx = left + tx, sy = top + ty;
                            int ddx = dx + tx, ddy = dy + ty;
                            if (sx < 0 || sx >= vw || sy < 0 || sy >= vh) continue;
                            if (ddx < 0 || ddx >= vw || ddy < 0 || ddy >= vh) continue;
                            int si = sy * vw + sx, di = ddy * vw + ddx;
                            if ((fl & 0x01U) && vm->map->layer1) ((uint16_t *)vm->map->layer1)[di] = vm->map->layer1[si];
                            if ((fl & 0x02U) && vm->map->layer2) ((uint16_t *)vm->map->layer2)[di] = vm->map->layer2[si];
                            if ((fl & 0x04U) && vm->map->layer3) ((uint8_t *)vm->map->layer3)[di] = vm->map->layer3[si];
                        }
                    }
                    vm->map_tiles_dirty = true;
                }
                break;
            }

            case 0xE7: /* MoveCameraTo (tx, ty) */
                vm->cam_target_x = (int16_t)arg[0] * 16;
                vm->cam_target_y = (int16_t)arg[1] * 16;
                vm->cam_override = true;
                break;

            case 0xF0: /* ScreenFade: target = arg[0]&0x0F (0=black,15=bright), delay=(arg[0]>>4)&0x0F */
                vm->fade_target = (uint8_t)(arg[0] & 0x0FU);
                vm->fade_delay  = (uint8_t)((arg[0] >> 4) & 0x0FU);
                vm->fade_pending = true;
                break;

            case 0x08: case 0x09: case 0x0A: case 0x0D: case 0x0E:
            case 0x7E: case 0x87: case 0x8A: case 0x8E:
            case 0xAA: case 0xAB: case 0xAC: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB7:
            case 0xE3: case 0xE8: case 0xEA: case 0xEB: case 0xEC: case 0xED: case 0xEE:
            case 0xF1: case 0xF2: case 0xF3: case 0x33:
                /* Valid non-blocking visual/audio/anim ops in N3 */
                break;

            default:
                vm->ops_unhandled++;
                vm->last_unhandled_op = op;
                break;
        }
        a->pc = (uint16_t)next_pc;
    }
}

void evt_vm_init_ex(evt_vm_t *vm, const ctn_loaded_event_t *evt, ctn_loaded_map_t *map, const uint8_t *persisted_global_mem) {
    uint8_t saved_globals[EVT_GLOBAL_MEM_SZ];
    if (persisted_global_mem) {
        memcpy(saved_globals, persisted_global_mem, EVT_GLOBAL_MEM_SZ);
    } else {
        memset(saved_globals, 0, EVT_GLOBAL_MEM_SZ);
    }
    memset(vm, 0, sizeof(*vm));
    memcpy(vm->global_mem, saved_globals, EVT_GLOBAL_MEM_SZ);
    vm->evt = evt;
    vm->map = map;
    vm->pc_actor = -1;
    if (!evt) return;

    uint16_t n = evt->n_actors < EVT_MAX_ACTORS ? evt->n_actors : EVT_MAX_ACTORS;
    for (uint16_t i = 0; i < n; i++) {
        evt_actor_t *a = &vm->actors[i];
        a->used = true;
        a->speed = 1;
        a->cur_prio = 7;
        a->waiting_on_actor = -1;
        uint16_t init_pc = get_handler(vm, (uint8_t)i, 0);
        if (init_pc < evt->script_len) {
            a->pc = init_pc;
            a->prio_ret_pc[7] = init_pc;
            a->script_enabled = true;
        }
    }

    /* Run initial actor setup ticks so NPCs spawn immediately on frame 0 */
    for (int pass = 0; pass < 4; pass++) {
        for (uint16_t i = 0; i < n; i++) {
            step_actor(vm, (uint8_t)i, 0, 0, 0);
        }
    }
}

void evt_vm_init(evt_vm_t *vm, const ctn_loaded_event_t *evt, uint8_t storyline) {
    uint8_t gm[EVT_GLOBAL_MEM_SZ];
    memset(gm, 0, sizeof(gm));
    gm[0] = storyline;
    evt_vm_init_ex(vm, evt, NULL, gm);
}

bool evt_vm_is_cutscene_locked(const evt_vm_t *vm) {
    if (!vm || !vm->evt) return false;
    if (vm->dialog_active) return true;
    if (vm->pc_actor >= 0 && vm->actors[vm->pc_actor].used) {
        const evt_actor_t *pc = &vm->actors[vm->pc_actor];
        if (pc->move_to_target || pc->move_steps > 0) return true;
    }
    uint16_t n = vm->evt->n_actors < EVT_MAX_ACTORS ? vm->evt->n_actors : EVT_MAX_ACTORS;
    for (uint16_t i = 0; i < n; i++) {
        const evt_actor_t *a = &vm->actors[i];
        if (a->used && a->script_enabled && a->cur_prio < 7U) return true;
    }
    return false;
}

void evt_vm_tick_ex(evt_vm_t *vm, int player_x, int player_y, uint8_t player_facing,
                    bool btn_a_pressed, bool btn_up_pressed, bool btn_down_pressed) {
    if (!vm || !vm->evt) return;

    if (vm->dialog_active) {
        if (vm->dialog_has_choice && (btn_up_pressed || btn_down_pressed)) {
            vm->dialog_choice_sel ^= 1U;
            if (vm->dialog_actor >= 0 && vm->dialog_actor < EVT_MAX_ACTORS) {
                vm->actors[vm->dialog_actor].result = vm->dialog_choice_lines[vm->dialog_choice_sel];
            }
        }
        if (btn_a_pressed) {
            const char *cur = vm->dialog_text + vm->dialog_page_off;
            const char *ff = strchr(cur, '\f');
            if (ff) {
                vm->dialog_page_off = (uint16_t)((ff - vm->dialog_text) + 1);
            } else {
                vm->dialog_active = false;
                vm->dialog_text = NULL;
                vm->dialog_page_off = 0;
                vm->dialog_has_choice = false;
            }
        }
        return;
    }

    uint16_t n = vm->evt->n_actors < EVT_MAX_ACTORS ? vm->evt->n_actors : EVT_MAX_ACTORS;
    for (uint16_t i = 0; i < n; i++) {
        if (vm->actors[i].used) {
            step_actor(vm, (uint8_t)i, player_x, player_y, player_facing);
        }
    }
}

void evt_vm_tick(evt_vm_t *vm, int player_x, int player_y, uint8_t player_facing, bool btn_a_pressed) {
    evt_vm_tick_ex(vm, player_x, player_y, player_facing, btn_a_pressed, false, false);
}

bool evt_vm_interact(evt_vm_t *vm, int player_x, int player_y, uint8_t player_facing) {
    if (!vm || !vm->evt || vm->dialog_active) return false;

    static const int8_t fdx[4] = {0, 0, -16, 16};
    static const int8_t fdy[4] = {16, -16, 0, 0};
    int tx = player_x + fdx[player_facing & 3U];
    int ty = player_y + fdy[player_facing & 3U];

    int best_i = -1;
    int best_d2 = 26 * 26;
    uint16_t n = vm->evt->n_actors < EVT_MAX_ACTORS ? vm->evt->n_actors : EVT_MAX_ACTORS;
    for (uint16_t i = 0; i < n; i++) {
        const evt_actor_t *a = &vm->actors[i];
        if (!a->used || !a->visible) continue;
        uint16_t talk_pc = get_handler(vm, (uint8_t)i, 1);
        if (talk_pc >= vm->evt->script_len) continue;
        int dx = a->x - tx;
        int dy = a->y - ty;
        int d2 = dx * dx + dy * dy;
        if (d2 < best_d2) {
            best_d2 = d2;
            best_i = (int)i;
        }
    }

    if (best_i < 0) return false;
    call_actor_fn(vm, (uint8_t)best_i, 1, 1);
    step_actor(vm, (uint8_t)best_i, player_x, player_y, player_facing);
    return true;
}

bool evt_vm_is_blocked(const evt_vm_t *vm, int px, int py) {
    if (!vm) return false;
    for (int i = 0; i < EVT_MAX_ACTORS; i++) {
        const evt_actor_t *a = &vm->actors[i];
        if (!a->used || !a->visible || !a->solid || a->is_pc) continue;
        if (actors_overlap(px, py, a->x, a->y)) {
            return true;
        }
    }
    return false;
}

bool evt_vm_can_move(const evt_vm_t *vm, int px, int py, int nx, int ny) {
    if (!vm) return true;
    for (int i = 0; i < EVT_MAX_ACTORS; i++) {
        const evt_actor_t *a = &vm->actors[i];
        if (!a->used || !a->visible || !a->solid || a->is_pc) continue;
        if (actors_overlap(nx, ny, a->x, a->y)) {
            int cd2 = (px - a->x) * (px - a->x) + (py - a->y) * (py - a->y);
            int nd2 = (nx - a->x) * (nx - a->x) + (ny - a->y) * (ny - a->y);
            if (nd2 <= cd2) return false;
        }
    }
    return true;
}
