#ifndef CT_AUDIO_RATE
#define CT_AUDIO_RATE 44100
#endif
#include <libdragon.h>
#ifdef CT_NATIVE_FIELD
#include "hal/hal_native_rt.h"
#else
#include "psx_aot_rt.h"
#endif
#include "save/sram.h"
#include "hal/ct_lang.h"

void ct64_play_intro_logo(void);

int main(void) {
    debug_init_isviewer();
    assert_memory_expanded();
#ifdef CT_NATIVE_FIELD
    display_init(RESOLUTION_320x240, DEPTH_16_BPP, 2, GAMMA_NONE, FILTERS_DISABLED);
#else
    display_init(RESOLUTION_320x240, DEPTH_16_BPP, 2, GAMMA_NONE, FILTERS_DISABLED);
#endif
    rdpq_init();
    dfs_init(DFS_DEFAULT_LOCATION);
    joypad_init();
    ct_sram_init(); ct_lang_init();

    ct64_play_intro_logo();
    debugf("[BOOT] intro_done\n");

    audio_init(CT_AUDIO_RATE, 4);
    mixer_init(24);
    video_register_codec(&h264_codec);

#ifdef CT_NATIVE_FIELD
    debugf("[BOOT] calling ct_native_boot_kok_field\n");
    ct_native_boot_kok_field();
#else
    /* Boot the real translated PlayStation SLUS_013.63 executable */
    debugf("[BOOT] calling psx_boot_slus\n");
    psx_boot_slus();
#endif

    while (1) {}
    return 0;
}
