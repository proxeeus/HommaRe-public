/* native/ai_jumps.c - where a hero with a jump spell can land, worked out
 * once a search (Tribes of the East).
 *
 * The path search (00bfc790) of a hero who can jump across the map asks, for
 * every tile a jump reaches, whether the hero can land there (00c63030). The
 * game then goes through everything that stands on the map, three times: is
 * it on the tile, is the tile its entrance, does it guard the tile. Thousands
 * of tiles by hundreds of objects: 218 ms for one such hero, where any other
 * takes 1 or 2. On Hard and above, computer players search every enemy hero's
 * reach before each move of their own: one hero who learned the spell made
 * every round 5 s longer (2026-12-13).
 *
 * What stands on the map does not change during a search. Here the first
 * question of a search goes through the objects once and marks the tiles they
 * hold; the others read the mark. The marks follow the game's three tests:
 *   00ad9ca0  the object's own tile and the tiles it blocks
 *   00ad9fc0  its entrance
 *   00ada1a0  the tiles around it, when it attacks whoever comes near
 * An object that is gone but still listed makes the answer depend on the
 * order of the list: the game's own test answers for its tiles, as it does
 * for tiles out of the map and for whoever asks outside a search. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "x86.h"

#ifdef RECOMP_OVERRIDE_HEADER
#include RECOMP_OVERRIDE_HEADER
#endif
#ifdef RECOMP_ADDRESS_HEADER
#include RECOMP_ADDRESS_HEADER
#endif
#ifndef HOMM5_PATH_SEARCH_ORIG
#error "native/ai_jumps.c needs the game's path search (native/addresses.h)"
#endif

void HOMM5_PATH_SEARCH_ORIG(X86 *c);
void HOMM5_CAN_LAND_ORIG(X86 *c);

uint32_t homm5_guest_call_regs(X86 *c, uint32_t fn, uint32_t ecx, uint32_t edx,
                               const uint32_t *args, int nargs, uint32_t stack_top);

enum { LEVELS = 16 };         /* a tile's level has four bits */
enum { HELD = 1, UNSURE = 2 }; /* a tile's marks */

typedef struct {
    uint8_t *marks; /* a byte a tile, row by row */
    uint32_t size;  /* allocated */
    int made;       /* for this search */
} Level;

static int g_searching;
static uint32_t g_world, g_map; /* of this search, once it has asked */
static uint32_t g_width, g_height, g_depth;
static Level g_levels[LEVELS];

static uint32_t call(X86 *c, uint32_t fn, uint32_t ecx, uint32_t edx, const uint32_t *args,
                     int nargs) {
    return homm5_guest_call_regs(c, fn, ecx, edx, args, nargs, (c->r[R_ESP] - 0x100u) & ~15u);
}

static uint32_t call_slot(X86 *c, uint32_t object, uint32_t slot, const uint32_t *args, int nargs) {
    return call(c, rd32(rd32(object) + slot), object, 0, args, nargs);
}

static int gone(uint32_t object) {
    return (int32_t)rd32(object + rd32(rd32(object + 4u) + 4u) + 8u) < 0;
}

static uint32_t tile_x(uint32_t tile) { return tile & 0x3ffu; }
static uint32_t tile_y(uint32_t tile) { return tile >> 10 & 0x3ffu; }
static uint32_t tile_level(uint32_t tile) { return tile >> 20 & 0xfu; }

static void mark(Level *level, uint32_t x, uint32_t y, uint8_t how) {
    if (x < g_width && y < g_height)
        level->marks[y * g_width + x] |= how;
}

/* Marks a list of tiles around `at`: a vector of (int8 x, int8 y). `except`
 * leaves out `at` itself. */
static void mark_list(Level *level, uint32_t list, uint32_t at, int except, uint8_t how) {
    if (!list)
        return;
    const uint32_t first = rd32(list);
    const int32_t count = (int32_t)(rd32(list + 4u) - first) >> 1;
    for (int32_t i = 0; i < count; ++i) {
        const uint32_t p = first + 2u * (uint32_t)i;
        const uint32_t x = (tile_x(at) + (uint32_t)(int32_t)(int8_t)rd8(p)) & 0x3ffu;
        const uint32_t y = (tile_y(at) + (uint32_t)(int32_t)(int8_t)rd8(p + 1u)) & 0x3ffu;
        if (!except || x != tile_x(at) || y != tile_y(at))
            mark(level, x, y, how);
    }
}

/* What 00ad9ca0 makes of the tile the object stands on: 1 held, 0 not, -1
 * not, and it doesn't look at the object's other tiles either. */
static int holds_own_tile(X86 *c, uint32_t object) {
    const uint32_t army = call_slot(c, object, 0x2cu, 0, 0);
    const uint32_t owner = army ? call_slot(c, army, 0x14u, 0, 0) : 0u;
    if (owner) {
        const uint32_t peace = call_slot(c, owner, 0x218u, 0, 0);
        return !peace || (call_slot(c, peace, 0xcu, 0, 0) & 0xffu) ? 1 : -1;
    }
    return call_slot(c, object, 0x1cu, 0, 0) != 0;
}

static void mark_object(X86 *c, Level *level, uint32_t z, uint32_t object) {
    const uint32_t nobody = 0;
    if (call_slot(c, object, 0x100u, &nobody, 1) & 0xffu)
        return;
    const uint32_t at = rd32(call_slot(c, object, 0xa4u, 0, 0));
    if (tile_level(at) != z)
        return;
    const int lost = gone(object);
    const uint8_t how = lost ? UNSURE : HELD;
    if (call_slot(c, object, 0xecu, 0, 0) & 0xffu) {
        const int own = lost ? 1 : holds_own_tile(c, object);
        if (own > 0)
            mark(level, tile_x(at), tile_y(at), how);
        mark_list(level, call_slot(c, object, 0xb8u, 0, 0), at, own < 0, how);
        mark_list(level, call_slot(c, object, 0xb4u, 0, 0), at, 0, how);
    }
    if (lost || tile_x(at) >= g_width || tile_y(at) >= g_height)
        return;
    const int32_t reach = (int32_t)call(c, HOMM5_FN_GUARD_REACH, g_world, object, &nobody, 1);
    for (int32_t dy = -reach; dy <= reach; ++dy)
        for (int32_t dx = -reach; dx <= reach; ++dx)
            mark(level, tile_x(at) + (uint32_t)dx, tile_y(at) + (uint32_t)dy, HELD);
}

/* The marks of level `z`, or none when the world doesn't have it. */
static Level *level_marks(X86 *c, uint32_t z) {
    Level *level = &g_levels[z];
    if (level->made)
        return level;
    if (!(call_slot(c, g_world, 0x2cu, &z, 1) & 0xffu))
        return NULL;
    const uint32_t size = g_width * g_height;
    if (level->size < size) {
        uint8_t *marks = realloc(level->marks, size);
        if (!marks)
            return NULL;
        level->marks = marks;
        level->size = size;
    }
    memset(level->marks, 0, size);
    const uint32_t list = call_slot(c, call_slot(c, g_world, 0x28u, &z, 1), 0x38u, 0, 0);
    for (uint32_t p = rd32(list); p != rd32(list + 4u); p += 4u)
        if (rd32(p))
            mark_object(c, level, z, rd32(p));
    level->made = 1;
    return level;
}

/* 00c63030's answer; -1 to have the game give it. */
static int can_land(X86 *c, uint32_t world, uint32_t mover, uint32_t tile, int sails) {
    if (!g_map) {
        g_world = world;
        g_map = call_slot(c, world, 0x160u, 0, 0);
        const uint32_t size = rd32(g_map + 0x1cu);
        g_width = tile_x(size);
        g_height = tile_y(size);
        g_depth = tile_level(size);
    }
    const uint32_t x = tile_x(tile), y = tile_y(tile), z = tile_level(tile);
    if (world != g_world || x >= g_width || y >= g_height || z >= g_depth)
        return -1;
    const uint32_t ground = rd32(rd32(rd32(g_map + 0x20u) + z * 0x58u + 4u) + y * 4u) + x * 0x24u;
    const uint32_t kind = rd32(ground + 8u);
    if (rd32(ground + 0x10u) != 0 || (sails ? kind != 2 : kind != 1 && kind != 4))
        return 0;
    const Level *level = level_marks(c, z);
    if (!level || (level->marks[y * g_width + x] & UNSURE))
        return -1;
    if (level->marks[y * g_width + x])
        return 0;
    const uint32_t zone = rd32(ground + 0x18u);
    return !zone || !(call_slot(c, zone, 0x14u, &mover, 1) & 0xffu);
}

static void forget_marks(void) {
    g_map = 0;
    for (int z = 0; z < LEVELS; ++z)
        g_levels[z].made = 0;
}

/* 00bfc790 (thiscall: ECX the search; its limit; RET 4). */
void homm5_path_search(X86 *c) {
    const int outer = g_searching;
    g_searching = 1;
    forget_marks();
    HOMM5_PATH_SEARCH_ORIG(c);
    g_searching = outer;
    forget_marks();
}

/* 00c63030 (fastcall: ECX the world, EDX who moves; a pointer to the tile,
 * over water?; RET 8). */
void homm5_can_land(X86 *c) {
    const uint32_t esp = c->r[R_ESP];
    if (g_searching && rd32(esp) == HOMM5_CAN_LAND_RET_SEARCH) {
        const uint32_t eax = c->r[R_EAX], ecx = c->r[R_ECX], edx = c->r[R_EDX];
        const uint32_t expect = c->ret_expect;
        const int lands = can_land(c, ecx, edx, rd32(rd32(esp + 4u)), rd8(esp + 8u) != 0);
        c->ret_expect = expect;
        if (lands >= 0) {
            c->r[R_EAX] = (uint32_t)lands;
            c->eip = rd32(esp);
            c->r[R_ESP] = esp + 12u;
            recomp_return(c);
            return;
        }
        c->r[R_EAX] = eax;
        c->r[R_ECX] = ecx;
        c->r[R_EDX] = edx;
    }
    HOMM5_CAN_LAND_ORIG(c);
}
