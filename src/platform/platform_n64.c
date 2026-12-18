#include "platform.h"
#include <libdragon.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    const char *name;
    size_t      cap;
    uint8_t    *base;
    size_t      used;
} plat_arena_t;

#define ARENA_POOL_TOTAL ( \
    ( 64U * 1024U) + \
    (256U * 1024U) + \
    (512U * 1024U) + \
    (256U * 1024U) + \
    (512U * 1024U) + \
    (128U * 1024U) )

static uint8_t g_arena_pool[ARENA_POOL_TOTAL] __attribute__((aligned(16)));

static plat_arena_t g_arenas[ARENA_COUNT] = {
    [ARENA_STATE]      = { "state",       64U * 1024U,  NULL, 0 },
    [ARENA_MAP]        = { "map",        256U * 1024U,  NULL, 0 },
    [ARENA_ATLAS]      = { "atlas",      512U * 1024U,  NULL, 0 },
    [ARENA_ACTORS]     = { "actors",     256U * 1024U,  NULL, 0 },
    [ARENA_CACHE]      = { "cache",      512U * 1024U,  NULL, 0 },
    [ARENA_STACK_DIAG] = { "stack/diag", 128U * 1024U,  NULL, 0 },
};

static bool g_arenas_inited = false;

void plat_arenas_init(void) {
    if (g_arenas_inited) return;
    size_t off = 0;
    for (int i = 0; i < ARENA_COUNT; i++) {
        g_arenas[i].base = &g_arena_pool[off];
        g_arenas[i].used = 0;
        off += g_arenas[i].cap;
    }
    g_arenas_inited = true;
}

void *plat_arena_alloc(plat_arena_id_t id, size_t size, size_t align) {
    if (!g_arenas_inited) plat_arenas_init();
    if (id < 0 || id >= ARENA_COUNT) return NULL;
    if (align < 4) align = 4;
    plat_arena_t *a = &g_arenas[id];
    size_t off = (a->used + (align - 1U)) & ~(align - 1U);
    if (off + size > a->cap) return NULL;
    void *ptr = a->base + off;
    a->used = off + size;
    return ptr;
}

void plat_arena_reset(plat_arena_id_t id) {
    if (id >= 0 && id < ARENA_COUNT) {
        g_arenas[id].used = 0;
    }
}

size_t plat_arena_used(plat_arena_id_t id) {
    return (id >= 0 && id < ARENA_COUNT) ? g_arenas[id].used : 0;
}

size_t plat_arena_cap(plat_arena_id_t id) {
    return (id >= 0 && id < ARENA_COUNT) ? g_arenas[id].cap : 0;
}

const char *plat_arena_name(plat_arena_id_t id) {
    return (id >= 0 && id < ARENA_COUNT) ? g_arenas[id].name : "?";
}

bool plat_read_file(const char *path, void *dst, size_t max_bytes, size_t *out_size) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0 || (size_t)sz > max_bytes) {
        fclose(f);
        return false;
    }
    size_t rd = fread(dst, 1, (size_t)sz, f);
    fclose(f);
    if (out_size) *out_size = rd;
    return rd == (size_t)sz;
}

uint32_t plat_fnv1a_32(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t h = 0x811C9DC5U;
    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 0x01000193U;
    }
    return h;
}

uint64_t plat_ticks_now(void) {
    return (uint64_t)timer_ticks();
}

double plat_ticks_to_ms(uint64_t dt) {
    return (double)dt * 1000.0 / (double)TICKS_PER_SECOND;
}
