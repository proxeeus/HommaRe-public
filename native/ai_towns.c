/* native/ai_towns.c - computer players' other towns don't stop building
 * (Tribes of the East).
 *
 * Each day the AI goes through a computer player's towns, the best first
 * (00d16f00). Once one has had its turn, the rest get a "leftovers" flag: no
 * dwellings, no trading, and nothing for a building whose requirement is
 * missing. But the AI still picks such a building (00d190c0), and the same
 * one the next day: the town never built again. On Easy, "Windrose", one
 * town stood still for 23 days, another for 18, while their owner held
 * 108,000 gold (2026-12-13). And a town with nothing to build ended the round
 * for the towns after it.
 *
 * Here a leftovers town works towards the missing requirement, a dwelling
 * too, but only with what the player can pay for at once: still no trading.
 * And every town gets its turn. Easy stays as it is: there a town of a
 * computer player builds every other day at most, and slow is the point.
 *   00d17df0  one town's turn: choose a building and order it
 *   00acaf50  whether a town can build something: 0 yes, 4 a requirement is
 *             missing, 5 it costs too much
 * The flag is the first function's argument, which it reads again after each
 * answer of the second: it is lifted for a missing requirement only. */
#include <stdint.h>

#include "x86.h"

#ifdef RECOMP_OVERRIDE_HEADER
#include RECOMP_OVERRIDE_HEADER
#endif
#ifdef RECOMP_ADDRESS_HEADER
#include RECOMP_ADDRESS_HEADER
#endif
#ifndef HOMM5_AI_TOWN_RET_CAN_BUILD
#error "native/ai_towns.c needs the game's building addresses (native/addresses.h)"
#endif

void HOMM5_AI_TOWN_ORIG(X86 *c);
void HOMM5_CAN_BUILD_ORIG(X86 *c);

uint32_t homm5_guest_call_regs(X86 *c, uint32_t fn, uint32_t ecx, uint32_t edx,
                               const uint32_t *args, int nargs, uint32_t stack_top);

enum {
    EASY = 1, /* not 0: that is Normal (00abe080) */
    NEEDS_ANOTHER = 4,
};

static uint32_t g_leftovers; /* where the flag is, during such a town's turn */

static uint32_t difficulty(X86 *c, uint32_t world) {
    const uint32_t eax = c->r[R_EAX], expect = c->ret_expect;
    const uint32_t d = homm5_guest_call_regs(c, rd32(rd32(world) + 0x120u), world, 0, 0, 0,
                                             (c->r[R_ESP] - 0x100u) & ~15u);
    c->r[R_EAX] = eax;
    c->ret_expect = expect;
    return d;
}

/* 00d17df0 (fastcall: ECX the orders, EDX the world; the town, leftovers?;
 * RET 8): AL, whether the town had its turn. When one of leftovers had none,
 * 00d16f00 leaves out the towns after it. */
void homm5_ai_town(X86 *c) {
    const uint32_t flag = c->r[R_ESP] + 8u, outer = g_leftovers;
    const int leftovers = rd8(flag) != 0 && difficulty(c, c->r[R_EDX]) != EASY;
    g_leftovers = leftovers ? flag : 0u;
    HOMM5_AI_TOWN_ORIG(c);
    g_leftovers = outer;
    if (leftovers)
        c->r[R_EAX] = (c->r[R_EAX] & ~0xffu) | 1u;
}

/* 00acaf50 (thiscall: ECX the town; the world, what the player has, the
 * building; RET 0xc). */
void homm5_can_build(X86 *c) {
    const uint32_t ret = rd32(c->r[R_ESP]);
    HOMM5_CAN_BUILD_ORIG(c);
    if (g_leftovers && ret == HOMM5_AI_TOWN_RET_CAN_BUILD)
        wr8(g_leftovers, c->r[R_EAX] != NEEDS_ANOTHER);
}
