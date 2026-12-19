#include <libdragon.h>
#include "psx_aot_rt.h"
#include "save/sram.h"

void ct64_play_intro_logo(void);

int main(void) {
    debug_init_isviewer();
    assert_memory_expanded();
    display_init(RESOLUTION_320x240, DEPTH_16_BPP, 2, GAMMA_NONE, FILTERS_DISABLED);
    rdpq_init();
    dfs_init(DFS_DEFAULT_LOCATION);
    joypad_init();
    ct_sram_init();

    ct64_play_intro_logo();
    debugf("[BOOT] intro_done\n");

    audio_init(22050, 4);
    mixer_init(16);
    video_register_codec(&mpeg1_codec);

    /* Boot the real translated PlayStation SLUS_013.63 executable */
    debugf("[BOOT] calling psx_boot_slus\n");
    psx_boot_slus();

    while (1) {}
    return 0;
}
