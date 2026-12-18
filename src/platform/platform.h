#ifndef CT64_PLATFORM_H
#define CT64_PLATFORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    ARENA_STATE = 0,     /* 0.25 MiB */
    ARENA_MAP,           /* 0.75 MiB */
    ARENA_ATLAS,         /* 1.00 MiB */
    ARENA_ACTORS,        /* 0.50 MiB */
    ARENA_CACHE,         /* 1.00 MiB */
    ARENA_STACK_DIAG,    /* 0.25 MiB */
    ARENA_COUNT
} plat_arena_id_t;

void     plat_arenas_init(void);
void    *plat_arena_alloc(plat_arena_id_t id, size_t size, size_t align);
void     plat_arena_reset(plat_arena_id_t id);
size_t   plat_arena_used(plat_arena_id_t id);
size_t   plat_arena_cap(plat_arena_id_t id);
const char *plat_arena_name(plat_arena_id_t id);

bool     plat_read_file(const char *path, void *dst, size_t max_bytes, size_t *out_size);
uint32_t plat_fnv1a_32(const void *data, size_t len);
uint64_t plat_ticks_now(void);
double   plat_ticks_to_ms(uint64_t dt);

#endif
