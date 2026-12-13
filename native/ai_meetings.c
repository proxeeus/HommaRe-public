/* native/ai_meetings.c - computer players' heroes don't meet over and over
 * for nothing (Tribes of the East).
 *
 * A hero in danger where it stands may go anywhere at least 300 points of
 * travel away, even when the trip is worth nothing: it gets the hero out of
 * danger (00d92870). Meeting another of the player's heroes is such a trip,
 * but it doesn't move a hero who stands next to the other one. So the danger
 * stayed, and the AI chose the same meeting again: two heroes met 23 times
 * in one turn, each time passing an artifact over and back, and before each
 * meeting searched the whole map. It took 16 of the turn's 24 seconds
 * ("Windrose", 2026-12-13).
 *
 * Here a meeting worth nothing is no destination when the two heroes have
 * already met that day. The hero then chooses among the others, as it does
 * when there is nobody to meet. A meeting worth something stays, and so does
 * the first one worth nothing.
 *   00d96800  two heroes of a computer player meet
 *   00d94250  whether a thing on the map is a destination, and its value
 */
#include <stdint.h>

#include "x86.h"

#ifdef RECOMP_OVERRIDE_HEADER
#include RECOMP_OVERRIDE_HEADER
#endif
#ifdef RECOMP_ADDRESS_HEADER
#include RECOMP_ADDRESS_HEADER
#endif
#ifndef HOMM5_AI_MEET_RET_EVENT
#error "native/ai_meetings.c needs the game's meeting addresses (native/addresses.h)"
#endif

void HOMM5_AI_MEET_ORIG(X86 *c);
void HOMM5_AI_DESTINATION_ORIG(X86 *c);

uint32_t homm5_guest_call_regs(X86 *c, uint32_t fn, uint32_t ecx, uint32_t edx,
                               const uint32_t *args, int nargs, uint32_t stack_top);

enum { MEETINGS = 64 };

/* The day's meetings, the latest over the oldest. A hero's address is only
 * compared, never followed: it may be gone. */
static struct {
    uint32_t a, b;
} g_met[MEETINGS];
static uint32_t g_count;
static uint32_t g_world, g_day; /* whose they are */

static uint32_t call_slot(X86 *c, uint32_t object, uint32_t slot) {
    return homm5_guest_call_regs(c, rd32(rd32(object) + slot), object, 0, 0, 0,
                                 (c->r[R_ESP] - 0x100u) & ~15u);
}

static int gone(uint32_t object) {
    return (int32_t)rd32(object + rd32(rd32(object + 4u) + 4u) + 8u) < 0;
}

/* Forgets the meetings of another day or another game. */
static void keep_today(X86 *c, uint32_t world) {
    const uint32_t day = rd32(call_slot(c, world, 0xa8u));
    if (world != g_world || day != g_day)
        g_count = 0;
    g_world = world;
    g_day = day;
}

static int have_met(uint32_t a, uint32_t b) {
    const uint32_t n = g_count < MEETINGS ? g_count : MEETINGS;
    for (uint32_t i = 0; i < n; ++i)
        if ((g_met[i].a == a && g_met[i].b == b) || (g_met[i].a == b && g_met[i].b == a))
            return 1;
    return 0;
}

/* `target` is a hero that `mover` has already met today. */
static int met_today(X86 *c, uint32_t world, uint32_t mover, uint32_t target) {
    if (!g_count || !target || gone(target))
        return 0;
    const uint32_t other = call_slot(c, target, 0x2cu); /* the hero standing there */
    if (!other || gone(other))
        return 0;
    keep_today(c, world);
    return g_count && have_met(call_slot(c, mover, 0x14u), call_slot(c, other, 0x14u));
}

/* 00d96800 (fastcall: ECX the world, EDX a hero; the other; RET 4). The AI
 * also tries meetings out, to value them, and takes them back: the world then
 * says so (vt+0x138), and the game doesn't log them as met either. */
void homm5_ai_meet(X86 *c) {
    const uint32_t esp = c->r[R_ESP];
    if (rd32(esp) == HOMM5_AI_MEET_RET_EVENT) {
        const uint32_t eax = c->r[R_EAX], expect = c->ret_expect;
        const uint32_t world = c->r[R_ECX], a = c->r[R_EDX], b = rd32(esp + 4u);
        if (!(call_slot(c, world, 0x138u) & 0xffu)) {
            keep_today(c, world);
            if (!have_met(a, b)) {
                g_met[g_count % MEETINGS].a = a;
                g_met[g_count % MEETINGS].b = b;
                ++g_count;
            }
        }
        c->r[R_EAX] = eax;
        c->ret_expect = expect;
    }
    HOMM5_AI_MEET_ORIG(c);
}

/* 00d94250 (fastcall: ECX the destination, EDX what stands there; the world,
 * the hero on the move, and five more; RET 0x1c): AL, whether it is one. */
void homm5_ai_destination(X86 *c) {
    const uint32_t destination = c->r[R_ECX], target = c->r[R_EDX], esp = c->r[R_ESP];
    const uint32_t world = rd32(esp + 4u), mover = rd32(esp + 8u);
    HOMM5_AI_DESTINATION_ORIG(c);
    if (!(c->r[R_EAX] & 0xffu) || rd32(destination + 8u) || rd32(destination + 0x10u) ||
        rd32(destination + 0x14u)) /* its value, worth something or a danger */
        return;
    const uint32_t eax = c->r[R_EAX], expect = c->ret_expect;
    const int met = met_today(c, world, mover, target);
    c->r[R_EAX] = met ? eax & ~0xffu : eax;
    c->ret_expect = expect;
}
