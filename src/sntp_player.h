#ifndef SNTP_PLAYER_H
#define SNTP_PLAYER_H

#include <stdbool.h>
#include <stdint.h>

/**
 * Initialize and load CROBGM Song 0 ("SNTp" sequence) + CHRONO.VB VADPCM instruments.
 */
bool sntp_init(const char *song_path);
void sntp_start(void);
void sntp_stop(void);
bool sntp_is_playing(void);
void sntp_tick_60hz(void);
uint32_t sntp_get_song_bytes(void);
uint32_t sntp_get_inst_bytes(void);
uint32_t sntp_get_tick_count(void);

#endif
