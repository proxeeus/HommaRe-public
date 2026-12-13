/* native/ai_speed.c - computer players' turns without the dead time (Tribes
 * of the East).
 *
 * A single player game sends its orders through a queue made for network
 * play (NWorld::CSinglePlayerTransceiver). It runs the world in steps of
 * 200 ms on a clock that follows real time, and an order takes two of them:
 * one to be carried out, one for the world to come to rest. So the turn's
 * loop (006d8830) asked the AI for its next order every 400 ms, whatever the
 * AI needed. On a map with three computer players that was 93% of their
 * turns: 315 s over 18 days, 23 s of them spent thinking (2026-12-13).
 *
 * Here the clock does not wait for real time while the world only waits for
 * the AI: each frame runs one step.
 *   00c37590  the AI is asked for orders: its wait begins
 *   00740130  once a frame, the clock follows real time: it reaches at least
 *             the next step
 * One step a frame, never two: the rest of the game follows the steps frame
 * by frame, and the turn's loop does not ask the AI before that is done. Two
 * steps in one frame had the AI asked after one step or three, instead of the
 * game's two, and now and then it decided otherwise. This way it is asked
 * after the same steps, and sees the same world, as without it.
 *
 * The clock keeps to real time while one of the player's heroes walks on the
 * map or fights, and once the two steps have run: a hero who takes a
 * teleporter keeps the world waiting longer, for the player to see. The
 * map's animations have a clock of their own (006b1dc0). Network games have
 * another queue and are left alone. */
#include <stdint.h>

#include "x86.h"

#ifdef RECOMP_OVERRIDE_HEADER
#include RECOMP_OVERRIDE_HEADER
#endif
#ifdef RECOMP_ADDRESS_HEADER
#include RECOMP_ADDRESS_HEADER
#endif
#ifndef HOMM5_VT_QUEUE
#error "native/ai_speed.c needs the game's order queue (native/addresses.h)"
#endif

void HOMM5_AI_STEP_ORIG(X86 *c);
void HOMM5_QUEUE_CLOCK_ORIG(X86 *c);

uint32_t homm5_guest_call_regs(X86 *c, uint32_t fn, uint32_t ecx, uint32_t edx,
                               const uint32_t *args, int nargs, uint32_t stack_top);

enum {
    WAIT_MS = 400, /* an order's two steps of 200 */
};

static uint32_t g_queue;           /* the single player game's, seen this frame */
static uint32_t g_world, g_player; /* whose AI was asked last, */
static uint32_t g_asked;           /* at this time of the queue's, */
static int g_waiting;              /* and the world has waited for it since */

/* One of the player's heroes walks, or the player is in a battle. The test
 * also counts a hero who arrived after the given time: here, none. */
static int world_shows_a_move(X86 *c) {
    if (rd32(g_world) != HOMM5_VT_WORLD || rd32(g_player) != HOMM5_VT_PLAYER)
        return 1;
    const uint32_t args[2] = {0xffffffffu, g_player};
    const uint32_t eax = c->r[R_EAX], expect = c->ret_expect;
    const uint32_t busy = homm5_guest_call_regs(c, rd32(HOMM5_VT_WORLD + 0xa4u), g_world, 0, args, 2,
                                                (c->r[R_ESP] - 0x100u) & ~15u);
    c->r[R_EAX] = eax;
    c->ret_expect = expect;
    return (busy & 0xffu) != 0;
}

/* Makes the queue's next step due, when the world only waits for the AI: far
 * enough for the one step. */
static void skip_dead_time(X86 *c) {
    if (!g_waiting)
        return;
    const uint32_t now = rd32(g_queue + HOMM5_QUEUE_TIME);
    if (now - g_asked >= WAIT_MS || world_shows_a_move(c)) {
        g_waiting = 0;
        return;
    }
    const uint32_t clock = rd32(g_queue + HOMM5_QUEUE_CLOCK) + HOMM5_CLOCK_TIME;
    if ((int32_t)(rd32(clock) - now) <= 0)
        wr32(clock, now + 1u);
}

/* 00c37590 (thiscall: ECX the CPlayerAI; its orders, a flag; RET 8). */
void homm5_ai_step(X86 *c) {
    g_world = rd32(c->r[R_ECX] + 0xcu);
    g_player = rd32(c->r[R_ECX] + 8u);
    HOMM5_AI_STEP_ORIG(c);
    if (g_queue) {
        g_asked = rd32(g_queue + HOMM5_QUEUE_TIME);
        g_waiting = 1;
    }
}

/* 00740130 (thiscall: ECX the queue; the speed, 0 when the game is paused,
 * and the real time; RET 8). */
void homm5_queue_clock(X86 *c) {
    const uint32_t queue = c->r[R_ECX], speed = rd32(c->r[R_ESP] + 4u);
    HOMM5_QUEUE_CLOCK_ORIG(c);
    const uint32_t own = rd32(queue) == HOMM5_VT_QUEUE ? queue : 0u;
    if (own != g_queue) {
        g_queue = own;
        g_waiting = 0;
    }
    if (own && speed)
        skip_dead_time(c);
}
