#ifndef CT64_EVENT_VM_H
#define CT64_EVENT_VM_H

#include "../data/ctn_data.h"
#include <stdbool.h>
#include <stdint.h>

#define EVT_MAX_ACTORS    32
#define EVT_MAX_NPC_CACHE 24
#define EVT_GLOBAL_MEM_SZ 512

typedef struct {
    bool                 used;
    bool                 visible;
    bool                 solid;
    bool                 is_pc;
    bool                 script_enabled;
    bool                 yielding;
    uint8_t              npc_id;
    uint8_t              facing; /* 0=S, 1=N, 2=W, 3=E */
    uint8_t              anim_frame;
    uint8_t              anim_timer;
    uint8_t              speed;
    int16_t              x;
    int16_t              y;
    int16_t              move_dx;
    int16_t              move_dy;
    uint16_t             move_steps;
    uint16_t             wait_ticks;
    uint16_t             pc;
    uint8_t              result;
    const ctn_loaded_actor_t *sprite;
} evt_actor_t;

typedef struct {
    const ctn_loaded_event_t *evt;
    evt_actor_t               actors[EVT_MAX_ACTORS];
    uint8_t                   global_mem[EVT_GLOBAL_MEM_SZ];
    uint16_t                  local_vars[64];

    /* Cached NPC sprite assets for this map */
    uint8_t                   npc_cache_ids[EVT_MAX_NPC_CACHE];
    ctn_loaded_actor_t        npc_cache_data[EVT_MAX_NPC_CACHE];
    uint8_t                   npc_cache_count;

    /* Active dialogue box state */
    bool                      dialog_active;
    uint8_t                   dialog_pos; /* 0=auto, 1=top, 2=bottom */
    int16_t                   dialog_actor;
    const char               *dialog_text;
    uint16_t                  dialog_page_off;

    /* PC initial spawn & facing from script (0x57/0x80 + 0x8B..0x8D) */
    bool                      pc_spawn_set;
    int16_t                   pc_spawn_x;
    int16_t                   pc_spawn_y;
    uint8_t                   pc_spawn_facing;

    /* Camera override from 0xE7 (MoveCameraTo) */
    bool                      cam_override;
    int16_t                   cam_target_x;
    int16_t                   cam_target_y;

    /* Screen fade from 0xF0 (ScreenFade: target 0..15, delay 0..15) */
    uint8_t                   fade_target; /* 0=black, 15=bright */
    uint8_t                   fade_delay;
    bool                      fade_pending;

    /* Opcode coverage diagnostics */
    uint32_t                  ops_executed;
    uint32_t                  ops_unhandled;
    uint8_t                   last_unhandled_op;
} evt_vm_t;

void evt_vm_init(evt_vm_t *vm, const ctn_loaded_event_t *evt, uint8_t storyline);
void evt_vm_tick(evt_vm_t *vm, int player_x, int player_y, uint8_t player_facing, bool btn_a_pressed);
bool evt_vm_interact(evt_vm_t *vm, int player_x, int player_y, uint8_t player_facing);
bool evt_vm_is_blocked(const evt_vm_t *vm, int px, int py);
bool evt_vm_can_move(const evt_vm_t *vm, int px, int py, int nx, int ny);

#endif
