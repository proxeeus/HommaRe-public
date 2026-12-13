/* native/ai_prices.c - computer players plan buildings at the price they pay
 * (Tribes of the East).
 *
 * The game charges a computer player a share of every price: half on Hard, a
 * third on Heroic (00ca8010). Only the spending itself (00c05720) knows it.
 * Whatever asks first whether a building can be paid for compares with the
 * full price, so a computer player waited, with 40,000 gold, for 20 mercury
 * where it would be charged 10, or bought the difference at the market for
 * thousands of gold (Hard, "No Man's Land", 2026-12-13).
 *
 * Here these three checks get the price the player will be charged:
 *   00acaf50  whether a town can build it (its last test, 00a46120)
 *   00d17df0  the AI's choice of a building, trading for what is missing
 *             (00dcbb90)
 *   00b28b30  the build command, before it builds and pays (00a462c0)
 * The comparing functions serve the whole game; only the calls from these
 * places, told by their return addresses, are changed. Humans, and computer
 * players on Easy and Normal, are charged the full price: nothing changes for
 * them. Nor for troops and heroes, whose checks are elsewhere. */
#include <stdint.h>

#include "x86.h"

#ifdef RECOMP_OVERRIDE_HEADER
#include RECOMP_OVERRIDE_HEADER
#endif
#ifdef RECOMP_ADDRESS_HEADER
#include RECOMP_ADDRESS_HEADER
#endif
#ifndef HOMM5_AI_PRICE_RET_CAN_BUILD
#error "native/ai_prices.c needs the game's price addresses (native/addresses.h)"
#endif

void HOMM5_AI_PRICE_RATIO_ORIG(X86 *c);
void HOMM5_AI_PRICE_COVERS_ORIG(X86 *c);
void HOMM5_AI_PRICE_TRADE_ORIG(X86 *c);

uint32_t homm5_guest_call_regs(X86 *c, uint32_t fn, uint32_t ecx, uint32_t edx,
                               const uint32_t *args, int nargs, uint32_t stack_top);

enum { RESOURCES = 7 }; /* wood, ore, mercury, crystal, sulfur, gems, gold */

/* The share of a price `player` (an IPlayer) is charged, as 00c05720 asks for
 * it; 1 for anyone who pays in full. */
static float charged_share(X86 *c, uint32_t player) {
    if (player < 0x10000u || player >= (uint32_t)GUEST_SIZE - 0x1000u ||
        rd32(player) != HOMM5_VT_PLAYER)
        return 1.0f;
    const uint32_t eax = c->r[R_EAX], expect = c->ret_expect;
    const uint32_t top = (c->r[R_ESP] - 0x100u) & ~15u;
    float share = 1.0f;
    if (homm5_guest_call_regs(c, rd32(HOMM5_VT_PLAYER + 0x18cu), player, 0, 0, 0, top) & 0xffu) {
        const uint32_t world = rd32(player + HOMM5_PLAYER_WORLD);
        switch (homm5_guest_call_regs(c, rd32(rd32(world) + 0x120u), world, 0, 0, 0, top)) {
        case 2: share = rdf32(HOMM5_AI_SHARE_HARD); break;
        case 3: share = rdf32(HOMM5_AI_SHARE_HEROIC); break;
        case 4: share = rdf32(HOMM5_AI_SHARE_IMPOSSIBLE); break;
        }
    }
    c->r[R_EAX] = eax;
    c->ret_expect = expect;
    return share;
}

/* Puts in `price` what `player` must hold to pay it, and the price itself in
 * `full`; 0 with nothing changed when the two are the same. 00c05720 charges
 * in thousandths, and keeps what is left of a unit for the next payment. */
static int charge_price(X86 *c, uint32_t player, uint32_t price, uint32_t full[RESOURCES]) {
    const float share = charged_share(c, player);
    if (share == 1.0f)
        return 0;
    const float thousandths = (float)((double)share * 1000.0);
    for (uint32_t i = 0; i < RESOURCES; ++i) {
        full[i] = rd32(price + 4u * i);
        const int32_t due = (int32_t)((float)(int32_t)full[i] * thousandths) -
                            (int32_t)rd32(player + HOMM5_PLAYER_CHANGE + 4u * i);
        wr32(price + 4u * i, due > 0 ? (uint32_t)((due + 999) / 1000) : 0u);
    }
    return 1;
}

static void full_price(uint32_t price, const uint32_t full[RESOURCES]) {
    for (uint32_t i = 0; i < RESOURCES; ++i)
        wr32(price + 4u * i, full[i]);
}

/* 00a46120 (thiscall: ECX what there is; the price; RET 4): how much of the
 * price is covered, 1 for all of it. */
void homm5_ai_price_ratio(X86 *c) {
    const uint32_t esp = c->r[R_ESP], price = rd32(esp + 4u);
    uint32_t full[RESOURCES];
    /* 00acaf50 passes the player's own resources, not a copy. */
    const int charged = rd32(esp) == HOMM5_AI_PRICE_RET_CAN_BUILD &&
                        charge_price(c, c->r[R_ECX] - HOMM5_PLAYER_RESOURCES, price, full);
    HOMM5_AI_PRICE_RATIO_ORIG(c);
    if (charged)
        full_price(price, full);
}

/* 00a462c0 (thiscall: ECX what there is; the price; RET 4): whether it covers
 * the price. In the build command EBX is the command, its player at +0x10. */
void homm5_ai_price_covers(X86 *c) {
    const uint32_t esp = c->r[R_ESP], price = rd32(esp + 4u);
    uint32_t full[RESOURCES];
    const int charged = rd32(esp) == HOMM5_AI_PRICE_RET_COMMAND &&
                        charge_price(c, rd32(c->r[R_EBX] + 0x10u), price, full);
    HOMM5_AI_PRICE_COVERS_ORIG(c);
    if (charged)
        full_price(price, full);
}

/* 00dcbb90 (fastcall: ECX commands, EDX the world; the player, the price, the
 * player's markets, a flag; RET 0x10): trades until the price is covered. */
void homm5_ai_price_trade(X86 *c) {
    const uint32_t esp = c->r[R_ESP], price = rd32(esp + 8u);
    uint32_t full[RESOURCES];
    const int charged = rd32(esp) == HOMM5_AI_PRICE_RET_TRADE &&
                        charge_price(c, rd32(esp + 4u), price, full);
    HOMM5_AI_PRICE_TRADE_ORIG(c);
    if (charged)
        full_price(price, full);
}
