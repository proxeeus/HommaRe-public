/* granny.c - native replacements for granny2.dll's hottest leaf functions.
 * Each one leaves the guest exactly as the translated original does - the
 * registers it changes, the stack slots it writes, the x87 stack as it found
 * it - and computes in the same precision: x87 registers are doubles in this
 * runtime, values stored to float memory are rounded to float.
 *
 * RECOMP_GRANNY_NATIVE=1 (default) runs these, 0 the originals, check runs
 * both on every call and logs the first differences (the original's results
 * stay), ab alternates every 10 s. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "x86.h"
#include "funcs.h"

#ifdef RECOMP_ADDRESS_HEADER
#include RECOMP_ADDRESS_HEADER
#endif
#ifndef GRANNY_SPLINE_QUAT_ORIG
/* The base game: its granny2.dll (Hammers of Fate's too) holds these four
 * functions and their constants at the same addresses as Tribes of the
 * East's own build. */
void fn_50011890(X86 *c);
#define GRANNY_SPLINE_QUAT_ORIG fn_50011890
#define GRANNY_SPLINE_ONE 0x5004c0d0u
#define GRANNY_SPLINE_NORM_A 0x5004c478u
#define GRANNY_SPLINE_NORM_B 0x5004c1d0u
void fn_500127b0(X86 *c);
#define GRANNY_KNOT_SEARCH_ORIG fn_500127b0
void fn_50028950(X86 *c);
#define GRANNY_POSE_ACCUMULATE_ORIG fn_50028950
#define GRANNY_POSE_DOT_MIN 0x5004c0ccu
void fn_50028b90(X86 *c);
#define GRANNY_POSE_FINISH_ORIG fn_50028b90
#define GRANNY_NORM_HI 0x5004c6d8u
#define GRANNY_NORM_LO 0x5004c6d4u
#define GRANNY_NORM_POLY_A 0x5004c6d0u
#define GRANNY_NORM_POLY_B 0x5004c6ccu
#endif

/* Every product and sum is rounded on its own, as the translated x87 code
 * does: no fused multiply-adds (clang contracts a*b+c by default). */
#pragma clang fp contract(off)

static int granny_mode(void) {
    static int mode = -1; /* 0 original, 1 native, 2 alternate, 3 check */
    if (mode < 0) {
        const char *v = getenv("RECOMP_GRANNY_NATIVE");
        mode = !v || !*v ? 1 : v[0] == '0' ? 0 : v[0] == 'a' ? 2 : v[0] == 'c' ? 3 : 1;
        fprintf(stderr, "[granny] native mode %d\n", mode);
    }
    if (mode != 2)
        return mode;
    static int shown = -1;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    const int on = (int)((ts.tv_sec / 10) & 1);
    if (on != shown) {
        shown = on;
        fprintf(stderr, "[granny] %s\n", on ? "native" : "original");
    }
    return on;
}

/* RET as the translation does it: the CALL's expected return address needs no
 * lookup. `ret_exp` is the hint as the function found it on entry. */
static inline void granny_ret(X86 *c, uint32_t esp, uint32_t pop, uint32_t ret_exp) {
    c->eip = rd32(esp);
    c->r[4] = esp + 4u + pop;
    if (c->eip != ret_exp)
        recomp_return(c);
}
static inline uint32_t f_bits(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

/* The ToE granny2's 50011890 (cdecl: knots, controls, t, out): a quaternion
 * on a quadratic B-spline from three knots and three control quaternions, then
 * one Newton step towards unit length. Called for every animated bone's
 * rotation track each sample: 6.3% of the zoomed-out ToE map's main thread in
 * translated x87 (2026-10-20). Order of operations from its listing:
 *   M0  = f(t - k[-1])            [ESP]     (the pushed ECX slot)
 *   M8  = f(M0 / (k[0] - k[-1]))  [ESP+8]   (the knots argument's slot)
 *   r   = (t - k[-2]) / (k[0] - k[-2])
 *   M10 = f((M8 + r) - r * M8)    [ESP+10]  (t's slot)
 *   w2  = (M0 / (k[1] - k[-1])) * M8;  w1 = M10 - w2;  w0 = C1 - M10
 *   out[i] = f((w0 * c[i-8] + w1 * c[i-4]) + w2 * c[i]),  i = 0..2
 *   y3 = (w0 * c[-5] + w1 * c[-1]) + w2 * c[3];  out[3] = f(y3)
 *   k = (C2 - (((o0*o0 + o1*o1) + o2*o2) + y3*y3)) * C3   (y3 unrounded)
 *   out[i] = f(k * out[i])
 * ECX ends as M0's bits (POP ECX takes the slot FSTP overwrote), EAX as out. */
struct SplineQuat {
    uint32_t m0, m8, m10, out[4];
};
static struct SplineQuat spline_quat_compute(X86 *c, uint32_t esp) {
    /* X: one x87 result (rounded to the precision control's width, NaN to
     * the indefinite with IE); DIV also notes a zero divide; ST: a float store
     * in the rounding control's direction - the translation's own helpers. */
#define X(e) fx87(c, (e))
#define DIV(a, b) fx87(c, fdivz(c, (a), (b)))
#define FST(v) fto_float(c, (v))
    const uint32_t kp = rd32(esp + 4u), cp = rd32(esp + 8u);
    const double t = (double)rdf32(esp + 12u);
    const double k0 = rdf32(kp), km1 = rdf32(kp - 4u), km2 = rdf32(kp - 8u), k1 = rdf32(kp + 4u);
    const double c1 = rdf32(GRANNY_SPLINE_ONE), c2 = rdf32(GRANNY_SPLINE_NORM_A),
                 c3 = rdf32(GRANNY_SPLINE_NORM_B);
    struct SplineQuat q;
    const float m0 = FST(X(t - km1));
    const float m8 = FST(DIV((double)m0, X(k0 - km1)));
    const double r = DIV(X(t - km2), X(k0 - km2));
    const double sum = X((double)m8 + r);
    const double prod = X(r * (double)m8);
    const float m10 = FST(X(sum - prod));
    const double w2 = X(DIV((double)m0, X(k1 - km1)) * (double)m8);
    const double w1 = X((double)m10 - w2);
    const double w0 = X(c1 - (double)m10);
    float o[4];
    for (int i = 0; i < 3; ++i) {
        const double a = X(w0 * (double)rdf32(cp + (uint32_t)(i * 4 - 32)));
        const double b = X(w1 * (double)rdf32(cp + (uint32_t)(i * 4 - 16)));
        const double ab = X(a + b);
        o[i] = FST(X(ab + X(w2 * (double)rdf32(cp + (uint32_t)(i * 4)))));
    }
    const double a3 = X(w0 * (double)rdf32(cp - 20u));
    const double b3 = X(w1 * (double)rdf32(cp - 4u));
    const double y3 = X(X(a3 + b3) + X(w2 * (double)rdf32(cp + 12u)));
    o[3] = FST(y3);
    const double o0 = o[0], o1 = o[1], o2 = o[2];
    double s = X(X(o0 * o0) + X(o1 * o1));
    s = X(s + X(o2 * o2));
    s = X(s + X(y3 * y3));
    const double k = X(X(c2 - s) * c3);
    for (int i = 0; i < 4; ++i)
        q.out[i] = f_bits(FST(X(k * (double)o[i])));
    q.m0 = f_bits(m0);
    q.m8 = f_bits(m8);
    q.m10 = f_bits(m10);
    return q;
#undef X
#undef DIV
#undef FST
}

void granny_spline_quat(X86 *c) {
    const int mode = granny_mode();
    if (mode == 0) {
        GRANNY_SPLINE_QUAT_ORIG(c);
        return;
    }
    const uint32_t esp = c->r[4], op = rd32(esp + 16u), ret_exp = c->ret_expect;
    const struct SplineQuat q = spline_quat_compute(c, esp);
    if (mode == 3) {
        const uint32_t cp = rd32(esp + 8u);
        GRANNY_SPLINE_QUAT_ORIG(c); /* returns: ESP is past the return address */
        static unsigned diffs, calls;
        ++calls;
        const uint32_t got[7] = {rd32(esp - 4u), rd32(esp + 4u), rd32(esp + 12u), rd32(op), rd32(op + 4u),
                                 rd32(op + 8u), rd32(op + 12u)};
        const uint32_t want[7] = {q.m0, q.m8, q.m10, q.out[0], q.out[1], q.out[2], q.out[3]};
        int bad = memcmp(got, want, sizeof got) != 0 || c->r[1] != q.m0 || c->r[0] != op;
        if (bad && diffs++ < 20)
            fprintf(stderr,
                    "[granny] spline_quat differs (call %u): slots %08x %08x %08x out %08x %08x %08x %08x, "
                    "native %08x %08x %08x out %08x %08x %08x %08x; ECX %08x EAX %08x (controls %08x)\n",
                    calls, got[0], got[1], got[2], got[3], got[4], got[5], got[6], want[0], want[1], want[2],
                    want[3], want[4], want[5], want[6], c->r[1], c->r[0], cp);
        if (calls % 1000000u == 0)
            fprintf(stderr, "[granny] spline_quat check: %u calls, %u differ\n", calls, diffs);
        return;
    }
    wr32(esp - 4u, q.m0);
    wr32(esp + 4u, q.m8);
    wr32(esp + 12u, q.m10);
    for (int i = 0; i < 4; ++i)
        wr32(op + (uint32_t)(i * 4), q.out[i]);
    c->r[0] = op;
    c->r[1] = q.m0;
    granny_ret(c, esp, 0, ret_exp);
}

/* The ToE granny2's 500127b0 (cdecl: count, knots, t; returns an int): the
 * knot interval holding t, by bisection with x87 compares - called before
 * every curve sample (2.1% of the zoomed-out ToE map's main thread). Leaves
 * EAX the index + 1, ECX and EDX as its last steps did, ESI and EDI restored
 * (their pushed copies below the stack), the status word's condition codes
 * from the last compare and the flags of the last CMP or ADD. */
static void cmp_flags(X86 *c, uint32_t a, uint32_t b) {
    const uint64_t rf = (uint64_t)a - b;
    const uint32_t r = (uint32_t)rf;
    c->eflags_cf = (uint32_t)((rf >> 32) & 1u);
    c->eflags_of = (((a ^ b) & (a ^ r)) >> 31) & 1u;
    c->eflags_af = ((a ^ b ^ r) >> 4) & 1u;
    c->eflags_zf = (r == 0);
    c->eflags_sf = (r >> 31) & 1u;
    c->eflags_pf = parity8(r);
}
static uint32_t add_flags(X86 *c, uint32_t a, uint32_t b) {
    const uint64_t rf = (uint64_t)a + b;
    const uint32_t r = (uint32_t)rf;
    c->eflags_cf = (uint32_t)((rf >> 32) & 1u);
    c->eflags_of = ((~(a ^ b) & (a ^ r)) >> 31) & 1u;
    c->eflags_af = ((a ^ b ^ r) >> 4) & 1u;
    c->eflags_zf = (r == 0);
    c->eflags_sf = (r >> 31) & 1u;
    c->eflags_pf = parity8(r);
    return r;
}
static void knot_search_compute(X86 *c) {
    const uint32_t esp = c->r[4];
    uint32_t ecx = rd32(esp + 4u), edx = c->r[2], edi = 0;
    wr32(esp - 4u, c->r[6]);
    wr32(esp - 8u, c->r[7]);
    cmp_flags(c, ecx, 1u);
    if ((int32_t)ecx > 1) {
        uint32_t esi = rd32(esp + 8u);
        const double t = (double)rdf32(esp + 12u);
        for (;;) {
            uint32_t eax = ecx;
            edx = (uint32_t)((int32_t)eax >> 31);
            eax = (uint32_t)((int32_t)(eax - edx) >> 1);
            const int even = (ecx & 1u) == 0;
            ecx = eax;
            fcom(c, t, (double)rdf32(esi + ecx * 4u));
            const uint32_t ah = (fstsw(c) >> 8) & 0x41u;
            if (!even) {
                if (!ah) {
                    edi += ecx;
                    esi += ecx * 4u;
                }
                ++ecx;
            } else if (!ah) {
                fcom(c, t, (double)rdf32(esi + ecx * 4u + 4u));
                const uint32_t ah2 = (fstsw(c) >> 8) & 0x41u;
                if (!parity8(ah2)) { /* JNP: t below the next knot */
                    edi = add_flags(c, edi, ecx);
                    break;
                }
                edi = edi + ecx + 1u;
                esi = esi + ecx * 4u + 4u;
                --ecx;
            }
            cmp_flags(c, ecx, 1u);
            if ((int32_t)ecx <= 1)
                break;
        }
    }
    c->r[0] = edi + 1u;
    c->r[1] = ecx;
    c->r[2] = edx;
}
void granny_knot_search(X86 *c) {
    const int mode = granny_mode();
    if (mode == 0) {
        GRANNY_KNOT_SEARCH_ORIG(c);
        return;
    }
    if (mode != 3) {
        const uint32_t esp = c->r[4], ret_exp = c->ret_expect;
        knot_search_compute(c);
        granny_ret(c, esp, 0, ret_exp);
        return;
    }
    /* check: the native result into a copy of the context, then the original */
    X86 n = *c;
    const uint32_t esp = c->r[4];
    const uint32_t s4 = rd32(esp - 4u), s8 = rd32(esp - 8u);
    knot_search_compute(&n);
    n.eip = rd32(esp);
    n.r[4] = esp + 4u;
    wr32(esp - 4u, s4);
    wr32(esp - 8u, s8);
    GRANNY_KNOT_SEARCH_ORIG(c);
    static unsigned calls, diffs;
    ++calls;
    const int bad = n.r[0] != c->r[0] || n.r[1] != c->r[1] || n.r[2] != c->r[2] || n.r[4] != c->r[4] ||
                    n.r[6] != c->r[6] || n.r[7] != c->r[7] || n.eip != c->eip ||
                    (n.fpu_sw & 0x4700u) != (c->fpu_sw & 0x4700u) || n.eflags_cf != c->eflags_cf ||
                    n.eflags_zf != c->eflags_zf || n.eflags_sf != c->eflags_sf || n.eflags_of != c->eflags_of ||
                    n.eflags_pf != c->eflags_pf || n.eflags_af != c->eflags_af;
    if (bad && diffs++ < 20)
        fprintf(stderr,
                "[granny] knot_search differs (call %u): EAX %08x/%08x ECX %08x/%08x EDX %08x/%08x sw %04x/%04x "
                "flags c%u z%u s%u o%u p%u a%u / c%u z%u s%u o%u p%u a%u\n",
                calls, n.r[0], c->r[0], n.r[1], c->r[1], n.r[2], c->r[2], n.fpu_sw & 0x4700u,
                c->fpu_sw & 0x4700u, n.eflags_cf, n.eflags_zf, n.eflags_sf, n.eflags_of, n.eflags_pf,
                n.eflags_af, c->eflags_cf, c->eflags_zf, c->eflags_sf, c->eflags_of, c->eflags_pf,
                c->eflags_af);
    if (calls % 1000000u == 0)
        fprintf(stderr, "[granny] knot_search check: %u calls, %u differ\n", calls, diffs);
}

/* The ToE granny2's 50028950 (cdecl: accumulator, bone, weight, skeleton,
 * mode, transform): adds one animation's weighted local transform for a bone
 * into the blend accumulator's slot (0x50 bytes: weight sum, count, flags,
 * position 3, orientation 4, scale/shear 9, frame id). A slot from an earlier
 * frame is started over: copied when the weight is exactly 1, scaled
 * otherwise. Mode 1 negates the orientation's weight, mode 2 negates it when
 * the orientation's dot product with the bone's rest one is below the
 * threshold (the shorter way round). 4.0% of the zoomed-out ToE map's main
 * thread translated. Leaves EAX (the count + 1, or the frame id), ECX (the
 * transform's flags or the weight's bits), EDX (the slot), the callee-saved
 * registers restored with their stack copies, and the condition codes of its
 * compares; the flags it leaves are dead after RET. */
static void pose_accumulate_compute(X86 *c) {
#define X(e) fx87(c, (e))
#define FST(v) fto_float(c, (v))
    const uint32_t E = c->r[4];
    const uint32_t p1 = rd32(E + 4u), p2 = rd32(E + 8u), p4 = rd32(E + 16u), p5 = rd32(E + 20u),
                   p6 = rd32(E + 24u);
    const double w = (double)rdf32(E + 12u);
    wr32(E - 4u, c->r[3]);
    wr32(E - 8u, c->r[5]);
    wr32(E - 12u, c->r[6]);
    uint32_t eax = p5 - 1u - 1u;
    double f1 = w;
    if (p5 == 1u) {
        f1 = -w;
    } else if (p5 == 2u) {
        const uint32_t base = rd32(p4 + 8u) + p2 * 0x9cu;
        double s = X(X((double)rdf32(base + 0x24u) * (double)rdf32(p6 + 0x1cu)) +
                     X((double)rdf32(base + 0x20u) * (double)rdf32(p6 + 0x18u)));
        s = X(s + X((double)rdf32(base + 0x1cu) * (double)rdf32(p6 + 0x14u)));
        s = X(s + X((double)rdf32(base + 0x18u) * (double)rdf32(p6 + 0x10u)));
        fcom(c, s, (double)rdf32(GRANNY_POSE_DOT_MIN));
        const uint32_t sw = fstsw(c);
        eax = ((base + 0x18u) & 0xffff0000u) | sw;
        if (sw & 0x0100u) /* C0: below (or unordered) */
            f1 = -w;
    }
    const uint32_t slots = rd32(p1 + 4u), S = slots + p2 * 0x50u;
    uint32_t ecx;
    if (rd32(S + 0x4cu) == rd32(p1 + 12u)) {
        ecx = rd32(p6);
        wr32(S + 8u, rd32(S + 8u) | ecx);
        for (int i = 1; i <= 3; ++i)
            wrf32(S + 8u + (uint32_t)i * 4u,
                  FST(X(X(w * (double)rdf32(p6 + (uint32_t)i * 4u)) + (double)rdf32(S + 8u + (uint32_t)i * 4u))));
        for (int i = 4; i <= 7; ++i)
            wrf32(S + 8u + (uint32_t)i * 4u,
                  FST(X(X(f1 * (double)rdf32(p6 + (uint32_t)i * 4u)) + (double)rdf32(S + 8u + (uint32_t)i * 4u))));
        for (int i = 8; i <= 16; ++i)
            wrf32(S + 8u + (uint32_t)i * 4u,
                  FST(X(X(w * (double)rdf32(p6 + (uint32_t)i * 4u)) + (double)rdf32(S + 8u + (uint32_t)i * 4u))));
        eax = rd32(S + 4u) + 1u;
        const float sum = FST(X(w + (double)rdf32(S)));
        wr32(S + 4u, eax);
        wrf32(S, sum);
    } else {
        fcom(c, w, (double)rdf32(GRANNY_SPLINE_ONE));
        const uint32_t ah = (fstsw(c) >> 8) & 0x44u;
        if (!parity8(ah)) { /* exactly 1: copied */
            wr32(E - 16u, c->r[7]);
            for (int i = 0; i < 17; ++i)
                wr32(S + 8u + (uint32_t)i * 4u, rd32(p6 + (uint32_t)i * 4u));
        } else {
            wr32(S + 8u, rd32(p6));
            for (int i = 1; i <= 3; ++i)
                wrf32(S + 8u + (uint32_t)i * 4u, FST(X(w * (double)rdf32(p6 + (uint32_t)i * 4u))));
            for (int i = 8; i <= 16; ++i)
                wrf32(S + 8u + (uint32_t)i * 4u, FST(X(w * (double)rdf32(p6 + (uint32_t)i * 4u))));
        }
        for (int i = 4; i <= 7; ++i)
            wrf32(S + 8u + (uint32_t)i * 4u, FST(X(f1 * (double)rdf32(p6 + (uint32_t)i * 4u))));
        ecx = rd32(E + 12u);
        wr32(S, ecx);
        wr32(S + 4u, 1u);
        eax = rd32(p1 + 12u);
        wr32(S + 0x4cu, eax);
    }
    c->r[0] = eax;
    c->r[1] = ecx;
    c->r[2] = S;
#undef X
#undef FST
}
void granny_pose_accumulate(X86 *c) {
    const int mode = granny_mode();
    if (mode == 0) {
        GRANNY_POSE_ACCUMULATE_ORIG(c);
        return;
    }
    const uint32_t E = c->r[4], ret_exp = c->ret_expect;
    if (mode != 3) {
        pose_accumulate_compute(c);
        granny_ret(c, E, 0, ret_exp);
        return;
    }
    /* check: the original first, its results kept; memory rolled back for the
     * native run, then compared and restored. */
    const uint32_t S = rd32(rd32(E + 4u) + 4u) + rd32(E + 8u) * 0x50u;
    uint32_t mem0[20], stk0[4], memo[20], stko[4], memn[20], stkn[4];
    for (int i = 0; i < 20; ++i)
        mem0[i] = rd32(S + (uint32_t)i * 4u);
    for (int i = 0; i < 4; ++i)
        stk0[i] = rd32(E - 16u + (uint32_t)i * 4u);
    X86 n = *c;
    GRANNY_POSE_ACCUMULATE_ORIG(c);
    for (int i = 0; i < 20; ++i)
        memo[i] = rd32(S + (uint32_t)i * 4u), wr32(S + (uint32_t)i * 4u, mem0[i]);
    for (int i = 0; i < 4; ++i)
        stko[i] = rd32(E - 16u + (uint32_t)i * 4u), wr32(E - 16u + (uint32_t)i * 4u, stk0[i]);
    pose_accumulate_compute(&n);
    for (int i = 0; i < 20; ++i)
        memn[i] = rd32(S + (uint32_t)i * 4u), wr32(S + (uint32_t)i * 4u, memo[i]);
    for (int i = 0; i < 4; ++i)
        stkn[i] = rd32(E - 16u + (uint32_t)i * 4u), wr32(E - 16u + (uint32_t)i * 4u, stko[i]);
    static unsigned calls, diffs;
    ++calls;
    const int bad = memcmp(memo, memn, sizeof memo) != 0 || memcmp(stko, stkn, sizeof stko) != 0 ||
                    n.r[0] != c->r[0] || n.r[1] != c->r[1] || n.r[2] != c->r[2] ||
                    (n.fpu_sw & 0x4700u) != (c->fpu_sw & 0x4700u);
    if (bad && diffs++ < 20) {
        fprintf(stderr, "[granny] pose_accumulate differs (call %u): EAX %08x/%08x ECX %08x/%08x EDX %08x/%08x sw %04x/%04x\n",
                calls, n.r[0], c->r[0], n.r[1], c->r[1], n.r[2], c->r[2], n.fpu_sw & 0x4700u, c->fpu_sw & 0x4700u);
        for (int i = 0; i < 20; ++i)
            if (memo[i] != memn[i])
                fprintf(stderr, "[granny]   slot +%02x: %08x native %08x\n", i * 4, memo[i], memn[i]);
        for (int i = 0; i < 4; ++i)
            if (stko[i] != stkn[i])
                fprintf(stderr, "[granny]   stack -%02x: %08x native %08x\n", 16 - i * 4, stko[i], stkn[i]);
    }
    if (calls % 1000000u == 0)
        fprintf(stderr, "[granny] pose_accumulate check: %u calls, %u differ\n", calls, diffs);
}

/* The ToE granny2's 50028b90 (cdecl: accumulator, first bone, bone count,
 * skeleton): finishes the blended local pose of a run of bones. A bone this
 * frame's blend reached is topped up with its rest transform (through the
 * accumulator add above) when its weights fall short of the total, divided by
 * its weight sum (unless one animation at weight exactly 1 set it), and its
 * orientation brought to unit length (1/sqrt outside [lo, hi], a polynomial
 * step inside); a bone it did not reach gets its rest transform copied. 3.5%
 * of the zoomed-out ToE map's main thread translated. Out-of-range bone runs
 * (the error log) and empty runs go to the original. Leaves EAX and ECX the
 * end bone, EDX the last rest-transform offset, the callee-saved registers
 * restored, the stack slots it reuses as the original leaves them (the
 * argument slots hold the loop's index and offset, the pushed ECX the end) and
 * the condition codes of its last compare. */
static void pose_finish_compute(X86 *c) {
#define X(e) fx87(c, (e))
#define FST(v) fto_float(c, (v))
    const uint32_t E = c->r[4];
    const uint32_t p1 = rd32(E + 4u), p2 = rd32(E + 8u), p3 = rd32(E + 12u), p4 = rd32(E + 16u);
    const uint32_t end = p2 + p3;
    const uint32_t ebx0 = c->r[3], ebp0 = c->r[5], esi0 = c->r[6], edi0 = c->r[7];
    wr32(E - 4u, end); /* the pushed ECX's slot, overwritten with the end */
    wr32(E - 8u, ebp0);
    wr32(E - 12u, esi0);
    wr32(E - 16u, edi0);
    wr32(E - 20u, ebx0);
    const uint32_t slots = rd32(p1 + 4u), frame = rd32(p1 + 12u);
    const double one = rdf32(GRANNY_SPLINE_ONE), hi = rdf32(GRANNY_NORM_HI), lo = rdf32(GRANNY_NORM_LO),
                 a3 = rdf32(GRANNY_SPLINE_NORM_A), b6 = rdf32(GRANNY_NORM_POLY_A), c6 = rdf32(GRANNY_NORM_POLY_B);
    uint32_t edx = p2 * 0x9cu;
    for (uint32_t bone = p2; (int32_t)bone < (int32_t)end; ++bone, edx += 0x9cu) {
        const uint32_t S = slots + bone * 0x50u, B = S + 0x14u;
        wr32(E + 12u, bone);
        wr32(E + 8u, edx);
        if (rd32(S + 0x4cu) != frame) {
            const uint32_t src = rd32(p4 + 8u) + edx + 8u;
            for (int i = 0; i < 17; ++i)
                wr32(S + 8u + (uint32_t)i * 4u, rd32(src + (uint32_t)i * 4u));
            continue;
        }
        fcom(c, (double)rdf32(S), (double)rdf32(p1 + 8u));
        if (!parity8((fstsw(c) >> 8) & 0x05u)) { /* below the total: top up with the rest pose */
            const uint32_t sk = rd32(p4 + 8u);
            const float wgt = FST(X((double)rdf32(p1 + 8u) - (double)rdf32(S)));
            const uint32_t F = E - 44u; /* the callee's arguments, as the original pushes them */
            wr32(E - 24u, sk + edx + 8u);
            wr32(E - 28u, 2u);
            wr32(E - 32u, p4);
            wrf32(E - 36u, wgt);
            wr32(E - 40u, bone);
            wr32(E - 44u, p1);
            wr32(E - 48u, 0x50028c2du);
            X86 *cc = c;
            const uint32_t esp_save = cc->r[4];
            cc->r[4] = F - 4u;
            cc->r[3] = B;
            cc->r[5] = S;
            cc->r[6] = p1;
            cc->r[7] = end;
            pose_accumulate_compute(cc);
            cc->r[4] = esp_save;
            (void)F;
        }
        if (rd32(S + 4u) != 1u || rd32(S) != 0x3f800000u) {
            const double q = X(fdivz(c, one, (double)rdf32(S)));
            static const uint8_t offs[] = {0x0c, 0x10, 0x14, 0x28, 0x2c, 0x30, 0x34, 0x38, 0x3c, 0x40, 0x44, 0x48};
            for (unsigned i = 0; i < sizeof offs; ++i)
                wrf32(S + offs[i], FST(X(q * (double)rdf32(S + offs[i]))));
        }
        const double o0 = rdf32(B + 4u), o1 = rdf32(B + 8u), o2 = rdf32(B + 12u), o3 = rdf32(B + 16u);
        double s = X(X(o2 * o2) + X(o1 * o1));
        s = X(s + X(o0 * o0));
        s = X(s + X(o3 * o3));
        const float sf = FST(s);
        wrf32(E + 8u, sf);
        double k;
        fcom(c, (double)sf, hi);
        if (!((fstsw(c) >> 8) & 0x41u)) { /* above hi */
            k = X(fdivz(c, one, X(sqrt(s))));
        } else {
            fcom(c, (double)sf, lo);
            if (!parity8((fstsw(c) >> 8) & 0x05u)) { /* below lo */
                k = X(fdivz(c, one, X(sqrt(s))));
            } else {
                const double a = X(a3 - (double)sf);
                const double b = X(X(a * a) * (double)sf);
                const double d = X(b6 - b);
                k = X(X(a * d) * c6);
            }
        }
        for (int i = 0; i < 4; ++i)
            wrf32(B + 4u + (uint32_t)i * 4u, FST(X(k * (double)rdf32(B + 4u + (uint32_t)i * 4u))));
    }
    wr32(E + 12u, end);
    wr32(E + 8u, edx);
    c->r[0] = end;
    c->r[1] = end;
    c->r[2] = edx;
    c->r[3] = ebx0;
    c->r[5] = ebp0;
    c->r[6] = esi0;
    c->r[7] = edi0;
#undef X
#undef FST
}
static int pose_finish_in_range(X86 *c) {
    const uint32_t E = c->r[4];
    const int32_t first = (int32_t)rd32(E + 8u), count = (int32_t)rd32(rd32(E + 4u)),
                  end = first + (int32_t)rd32(E + 12u);
    return first >= 0 && first < count && end >= 0 && end <= count && first < end;
}
void granny_pose_finish(X86 *c) {
    const int mode = granny_mode();
    if (mode == 0 || !pose_finish_in_range(c)) {
        GRANNY_POSE_FINISH_ORIG(c);
        return;
    }
    const uint32_t E = c->r[4], ret_exp = c->ret_expect;
    if (mode != 3) {
        pose_finish_compute(c);
        granny_ret(c, E, 0, ret_exp);
        return;
    }
    /* check: the original, then the native run over the same starting memory */
    const uint32_t p1 = rd32(E + 4u), first = rd32(E + 8u), n = rd32(E + 12u);
    const uint32_t S0 = rd32(p1 + 4u) + first * 0x50u, bytes = n * 0x50u;
    uint8_t *before = malloc(bytes), *orig = malloc(bytes);
    uint32_t stk0[6], stko[6], stkn[6];
    for (uint32_t i = 0; i < bytes; ++i)
        before[i] = rd8(S0 + i);
    for (int i = 0; i < 6; ++i)
        stk0[i] = rd32(E - 20u + (uint32_t)i * 4u); /* E-20 .. E+0 skipped below */
    const uint32_t a8 = rd32(E + 8u), ac = rd32(E + 12u);
    X86 nn = *c;
    GRANNY_POSE_FINISH_ORIG(c);
    for (uint32_t i = 0; i < bytes; ++i)
        orig[i] = rd8(S0 + i), wr8(S0 + i, before[i]);
    for (int i = 0; i < 6; ++i)
        stko[i] = rd32(E - 20u + (uint32_t)i * 4u), wr32(E - 20u + (uint32_t)i * 4u, stk0[i]);
    const uint32_t o8 = rd32(E + 8u), oc = rd32(E + 12u);
    wr32(E + 8u, a8);
    wr32(E + 12u, ac);
    pose_finish_compute(&nn);
    int bad = 0;
    for (uint32_t i = 0; i < bytes; ++i)
        if (rd8(S0 + i) != orig[i]) {
            if (!bad && 0)
                ;
            bad = 1;
            wr8(S0 + i, orig[i]);
        }
    for (int i = 0; i < 6; ++i)
        stkn[i] = rd32(E - 20u + (uint32_t)i * 4u), wr32(E - 20u + (uint32_t)i * 4u, stko[i]);
    const uint32_t n8 = rd32(E + 8u), nc = rd32(E + 12u);
    wr32(E + 8u, o8);
    wr32(E + 12u, oc);
    static unsigned calls, diffs;
    ++calls;
    const int slots_bad = bad;
    bad |= memcmp(stko + 1, stkn + 1, 4 * 4) != 0 || o8 != n8 || oc != nc || nn.r[0] != c->r[0] ||
           nn.r[1] != c->r[1] || nn.r[2] != c->r[2] || nn.r[3] != c->r[3] || nn.r[5] != c->r[5] ||
           nn.r[6] != c->r[6] || nn.r[7] != c->r[7] || (nn.fpu_sw & 0x4700u) != (c->fpu_sw & 0x4700u);
    if (bad && diffs++ < 20)
        fprintf(stderr,
                "[granny] pose_finish differs (call %u, bones %u+%u): slots %s, args %08x %08x / %08x %08x, "
                "EAX %08x/%08x ECX %08x/%08x EDX %08x/%08x sw %04x/%04x\n",
                calls, first, n, slots_bad ? "DIFFER" : "same", o8, oc, n8, nc, nn.r[0], c->r[0], nn.r[1], c->r[1],
                nn.r[2], c->r[2], nn.fpu_sw & 0x4700u, c->fpu_sw & 0x4700u);
    if (calls % 100000u == 0)
        fprintf(stderr, "[granny] pose_finish check: %u calls, %u differ\n", calls, diffs);
    free(before);
    free(orig);
}

#ifdef GRANNY_QUAT_MATRIX_ORIG
/* The ToE granny2's 50010900 (cdecl: translation 3, rotation quaternion 4,
 * parent 4x4, local 3 rows (stride 16), out 4x4, scratch 4x4): the SSE
 * member of the four routines granny2 picks by CPUID at 500108a0 - a rotation
 * matrix from the quaternion, scaled by the local rows and put under the
 * parent, the translation through the parent too. Straight-line packed
 * single arithmetic. Translated, each MULPS/ADDPS became four scalar float
 * operations (585 ARM instructions, 105 scalar multiplies): 1.6% of the game
 * thread on Rise to Power's forest. Here each SSE instruction is one 4-lane
 * operation in the same order, generated from the listing: IEEE single
 * operations under the same FPCR as the translation's, so bit for bit its
 * results. The guest is left as the original leaves it: the XMM registers,
 * the scratch and out matrices, the three pushed slots (the first holds a
 * float the code parked there, which POP ECX then takes), ESI and EDI. */
typedef float v4f __attribute__((ext_vector_type(4)));
static inline v4f ld4(uint32_t a) {
    return (v4f){rdf32(a), rdf32(a + 4u), rdf32(a + 8u), rdf32(a + 12u)};
}
static inline void st4(uint32_t a, v4f v) {
    wrf32(a, v.x);
    wrf32(a + 4u, v.y);
    wrf32(a + 8u, v.z);
    wrf32(a + 12u, v.w);
}
static void quat_matrix_compute(X86 *c) {
    uint32_t eax = c->r[0], ecx = c->r[1], edx = c->r[2], esi = c->r[6], edi = c->r[7], esp = c->r[4];
    v4f x0, x1, x2, x3, x4, x5, x6, x7;
    memcpy(&x0, c->xmm[0], 16);
    memcpy(&x1, c->xmm[1], 16);
    memcpy(&x2, c->xmm[2], 16);
    memcpy(&x3, c->xmm[3], 16);
    memcpy(&x4, c->xmm[4], 16);
    memcpy(&x5, c->xmm[5], 16);
    memcpy(&x6, c->xmm[6], 16);
    memcpy(&x7, c->xmm[7], 16);
    esp -= 4u; wr32(esp, ecx); /* 50010900 PUSH ECX */
    esp -= 4u; wr32(esp, esi); /* 50010901 PUSH ESI */
    esp -= 4u; wr32(esp, edi); /* 50010902 PUSH EDI */
    eax = rd32(esp + 0x14u); /* 50010903 MOV EAX,dword ptr [ESP + 0x14] */
    ecx = rd32(esp + 0x18u); /* 50010907 MOV ECX,dword ptr [ESP + 0x18] */
    edx = rd32(esp + 0x20u); /* 5001090b MOV EDX,dword ptr [ESP + 0x20] */
    edi = rd32(esp + 0x24u); /* 5001090f MOV EDI,dword ptr [ESP + 0x24] */
    x0 = ld4(eax); /* 50010913 MOVUPS XMM0,xmmword ptr [EAX] */
    eax = rd32(esp + 0x1cu); /* 50010916 MOV EAX,dword ptr [ESP + 0x1c] */
    x6 = x0; /* 50010926 MOVAPS XMM6,XMM0 */
    x2 = x0; /* 50010929 MOVAPS XMM2,XMM0 */
    x3 = x0; /* 5001092c MOVAPS XMM3,XMM0 */
    x4 = x0; /* 5001092f MOVAPS XMM4,XMM0 */
    x0 = __builtin_shufflevector(x0, x0, 0, 0, 5, 6); /* 50010932 SHUFPS XMM0,XMM0,0x90 */
    x6 = __builtin_shufflevector(x6, x6, 0, 2, 4, 5); /* 50010936 SHUFPS XMM6,XMM6,0x48 */
    x0 = x0 * x6; /* 5001093a MULPS XMM0,XMM6 */
    x2 = __builtin_shufflevector(x2, x2, 0, 3, 7, 4); /* 5001093d SHUFPS XMM2,XMM2,0x3c */
    x2 = x2 * x3; /* 50010941 MULPS XMM2,XMM3 */
    x4 = x4 * x4; /* 50010944 MULPS XMM4,XMM4 */
    x0 = x0 + x0; /* 50010947 ADDPS XMM0,XMM0 */
    x2 = x2 + x2; /* 5001094a ADDPS XMM2,XMM2 */
    x4 = x4 + x4; /* 5001094d ADDPS XMM4,XMM4 */
    x1 = x0; /* 50010950 MOVAPS XMM1,XMM0 */
    x0 = x0 + x2; /* 50010953 ADDPS XMM0,XMM2 */
    x1 = x1 - x2; /* 50010956 SUBPS XMM1,XMM2 */
    x3 = x4; /* 50010959 MOVAPS XMM3,XMM4 */
    x2.x = x4.x; /* 5001095c MOVSS XMM2,XMM4 */
    x6.x = x4.x; /* 50010960 MOVSS XMM6,XMM4 */
    x7 = (v4f){rdf32(0x50056634u), 0.0f, 0.0f, 0.0f}; /* 50010964 MOVSS XMM7,dword ptr [0x50056634] */
    x4 = __builtin_shufflevector(x4, x4, 2, 0, 4, 4); /* 5001096c SHUFPS XMM4,XMM4,0x2 */
    x3 = __builtin_shufflevector(x3, x4, 1, 0, 4, 4); /* 50010970 SHUFPS XMM3,XMM4,0x1 */
    x1.x = x7.x; /* 50010974 MOVSS XMM1,XMM7 */
    x0.x = x7.x; /* 50010978 MOVSS XMM0,XMM7 */
    x6.x = x6.x + x4.x; /* 5001097c ADDSS XMM6,XMM4 */
    x4.x = x4.x + x3.x; /* 50010980 ADDSS XMM4,XMM3 */
    x2.x = x2.x + x3.x; /* 50010984 ADDSS XMM2,XMM3 */
    x0.x = x0.x - x6.x; /* 50010988 SUBSS XMM0,XMM6 */
    x1.x = x1.x - x4.x; /* 5001098c SUBSS XMM1,XMM4 */
    x7.x = x7.x - x2.x; /* 50010990 SUBSS XMM7,XMM2 */
    wrf32(esp + 0x8u, x7.x); /* 50010994 MOVSS dword ptr [ESP + 0x8],XMM7 */
    esi = rd32(esp + 0x10u); /* 5001099a MOV ESI,dword ptr [ESP + 0x10] */
    x2.x = x1.x; /* 5001099e MOVSS XMM2,XMM1 */
    x3 = x0; /* 500109a2 MOVAPS XMM3,XMM0 */
    x4 = x1; /* 500109a5 MOVAPS XMM4,XMM1 */
    x2 = __builtin_shufflevector(x2, x2, 0, 0, 4, 4); /* 500109a8 SHUFPS XMM2,XMM2,0x0 */
    x3 = __builtin_shufflevector(x3, x3, 2, 2, 6, 6); /* 500109ac SHUFPS XMM3,XMM3,0xaa */
    x4 = __builtin_shufflevector(x4, x4, 1, 1, 5, 5); /* 500109b0 SHUFPS XMM4,XMM4,0x55 */
    x2 = x2 * ld4(ecx); /* 500109b4 MULPS XMM2,xmmword ptr [ECX] */
    x3 = x3 * ld4(ecx + 0x10u); /* 500109b7 MULPS XMM3,xmmword ptr [ECX + 0x10] */
    x2 = x2 + x3; /* 500109bb ADDPS XMM2,XMM3 */
    x4 = x4 * ld4(ecx + 0x20u); /* 500109be MULPS XMM4,xmmword ptr [ECX + 0x20] */
    x2 = x2 + x4; /* 500109c2 ADDPS XMM2,XMM4 */
    st4(edi, x2); /* 500109c5 MOVAPS xmmword ptr [EDI],XMM2 */
    x2 = x1; /* 500109c8 MOVAPS XMM2,XMM1 */
    x3.x = x0.x; /* 500109cb MOVSS XMM3,XMM0 */
    x4 = x0; /* 500109cf MOVAPS XMM4,XMM0 */
    x2 = __builtin_shufflevector(x2, x2, 2, 2, 6, 6); /* 500109d2 SHUFPS XMM2,XMM2,0xaa */
    x3 = __builtin_shufflevector(x3, x3, 0, 0, 4, 4); /* 500109d6 SHUFPS XMM3,XMM3,0x0 */
    x4 = __builtin_shufflevector(x4, x4, 3, 3, 7, 7); /* 500109da SHUFPS XMM4,XMM4,0xff */
    x2 = x2 * ld4(ecx); /* 500109de MULPS XMM2,xmmword ptr [ECX] */
    x3 = x3 * ld4(ecx + 0x10u); /* 500109e1 MULPS XMM3,xmmword ptr [ECX + 0x10] */
    x2 = x2 + x3; /* 500109e5 ADDPS XMM2,XMM3 */
    x4 = x4 * ld4(ecx + 0x20u); /* 500109e8 MULPS XMM4,xmmword ptr [ECX + 0x20] */
    x2 = x2 + x4; /* 500109ec ADDPS XMM2,XMM4 */
    st4(edi + 0x10u, x2); /* 500109ef MOVAPS xmmword ptr [EDI + 0x10],XMM2 */
    x4 = (v4f){rdf32(esp + 0x8u), 0.0f, 0.0f, 0.0f}; /* 500109f3 MOVSS XMM4,dword ptr [ESP + 0x8] */
    x0 = __builtin_shufflevector(x0, x0, 1, 1, 5, 5); /* 500109f9 SHUFPS XMM0,XMM0,0x55 */
    x1 = __builtin_shufflevector(x1, x1, 3, 3, 7, 7); /* 500109fd SHUFPS XMM1,XMM1,0xff */
    x4 = __builtin_shufflevector(x4, x4, 0, 0, 4, 4); /* 50010a01 SHUFPS XMM4,XMM4,0x0 */
    x0 = x0 * ld4(ecx); /* 50010a05 MULPS XMM0,xmmword ptr [ECX] */
    x1 = x1 * ld4(ecx + 0x10u); /* 50010a08 MULPS XMM1,xmmword ptr [ECX + 0x10] */
    x0 = x0 + x1; /* 50010a0c ADDPS XMM0,XMM1 */
    x4 = x4 * ld4(ecx + 0x20u); /* 50010a0f MULPS XMM4,xmmword ptr [ECX + 0x20] */
    x0 = x0 + x4; /* 50010a13 ADDPS XMM0,XMM4 */
    st4(edi + 0x20u, x0); /* 50010a16 MOVAPS xmmword ptr [EDI + 0x20],XMM0 */
    x2 = (v4f){rdf32(esi), 0.0f, 0.0f, 0.0f}; /* 50010a1a MOVSS XMM2,dword ptr [ESI] */
    x3 = (v4f){rdf32(esi + 0x4u), 0.0f, 0.0f, 0.0f}; /* 50010a1e MOVSS XMM3,dword ptr [ESI + 0x4] */
    x4 = (v4f){rdf32(esi + 0x8u), 0.0f, 0.0f, 0.0f}; /* 50010a23 MOVSS XMM4,dword ptr [ESI + 0x8] */
    x2 = __builtin_shufflevector(x2, x2, 0, 0, 4, 4); /* 50010a28 SHUFPS XMM2,XMM2,0x0 */
    x3 = __builtin_shufflevector(x3, x3, 0, 0, 4, 4); /* 50010a2c SHUFPS XMM3,XMM3,0x0 */
    x4 = __builtin_shufflevector(x4, x4, 0, 0, 4, 4); /* 50010a30 SHUFPS XMM4,XMM4,0x0 */
    x2 = x2 * ld4(ecx); /* 50010a34 MULPS XMM2,xmmword ptr [ECX] */
    x3 = x3 * ld4(ecx + 0x10u); /* 50010a37 MULPS XMM3,xmmword ptr [ECX + 0x10] */
    x2 = x2 + x3; /* 50010a3b ADDPS XMM2,XMM3 */
    x4 = x4 * ld4(ecx + 0x20u); /* 50010a3e MULPS XMM4,xmmword ptr [ECX + 0x20] */
    x2 = x2 + ld4(ecx + 0x30u); /* 50010a42 ADDPS XMM2,xmmword ptr [ECX + 0x30] */
    x2 = x2 + x4; /* 50010a46 ADDPS XMM2,XMM4 */
    st4(edi + 0x30u, x2); /* 50010a49 MOVAPS xmmword ptr [EDI + 0x30],XMM2 */
    x5 = (v4f){rdf32(eax), 0.0f, 0.0f, 0.0f}; /* 50010a4d MOVSS XMM5,dword ptr [EAX] */
    x2 = (v4f){rdf32(eax + 0x4u), 0.0f, 0.0f, 0.0f}; /* 50010a51 MOVSS XMM2,dword ptr [EAX + 0x4] */
    x3 = (v4f){rdf32(eax + 0x8u), 0.0f, 0.0f, 0.0f}; /* 50010a56 MOVSS XMM3,dword ptr [EAX + 0x8] */
    x5 = __builtin_shufflevector(x5, x5, 0, 0, 4, 4); /* 50010a5b SHUFPS XMM5,XMM5,0x0 */
    x2 = __builtin_shufflevector(x2, x2, 0, 0, 4, 4); /* 50010a5f SHUFPS XMM2,XMM2,0x0 */
    x3 = __builtin_shufflevector(x3, x3, 0, 0, 4, 4); /* 50010a63 SHUFPS XMM3,XMM3,0x0 */
    x5 = x5 * ld4(edi); /* 50010a67 MULPS XMM5,xmmword ptr [EDI] */
    x2 = x2 * ld4(edi + 0x10u); /* 50010a6a MULPS XMM2,xmmword ptr [EDI + 0x10] */
    x5 = x5 + x2; /* 50010a6e ADDPS XMM5,XMM2 */
    x3 = x3 * ld4(edi + 0x20u); /* 50010a71 MULPS XMM3,xmmword ptr [EDI + 0x20] */
    x5 = x5 + x3; /* 50010a75 ADDPS XMM5,XMM3 */
    x6 = (v4f){rdf32(eax + 0x10u), 0.0f, 0.0f, 0.0f}; /* 50010a78 MOVSS XMM6,dword ptr [EAX + 0x10] */
    x2 = (v4f){rdf32(eax + 0x14u), 0.0f, 0.0f, 0.0f}; /* 50010a7d MOVSS XMM2,dword ptr [EAX + 0x14] */
    x3 = (v4f){rdf32(eax + 0x18u), 0.0f, 0.0f, 0.0f}; /* 50010a82 MOVSS XMM3,dword ptr [EAX + 0x18] */
    x6 = __builtin_shufflevector(x6, x6, 0, 0, 4, 4); /* 50010a87 SHUFPS XMM6,XMM6,0x0 */
    x2 = __builtin_shufflevector(x2, x2, 0, 0, 4, 4); /* 50010a8b SHUFPS XMM2,XMM2,0x0 */
    x3 = __builtin_shufflevector(x3, x3, 0, 0, 4, 4); /* 50010a8f SHUFPS XMM3,XMM3,0x0 */
    x6 = x6 * ld4(edi); /* 50010a93 MULPS XMM6,xmmword ptr [EDI] */
    x2 = x2 * ld4(edi + 0x10u); /* 50010a96 MULPS XMM2,xmmword ptr [EDI + 0x10] */
    x6 = x6 + x2; /* 50010a9a ADDPS XMM6,XMM2 */
    x3 = x3 * ld4(edi + 0x20u); /* 50010a9d MULPS XMM3,xmmword ptr [EDI + 0x20] */
    x6 = x6 + x3; /* 50010aa1 ADDPS XMM6,XMM3 */
    x7 = (v4f){rdf32(eax + 0x20u), 0.0f, 0.0f, 0.0f}; /* 50010aa4 MOVSS XMM7,dword ptr [EAX + 0x20] */
    x2 = (v4f){rdf32(eax + 0x24u), 0.0f, 0.0f, 0.0f}; /* 50010aa9 MOVSS XMM2,dword ptr [EAX + 0x24] */
    x3 = (v4f){rdf32(eax + 0x28u), 0.0f, 0.0f, 0.0f}; /* 50010aae MOVSS XMM3,dword ptr [EAX + 0x28] */
    x7 = __builtin_shufflevector(x7, x7, 0, 0, 4, 4); /* 50010ab3 SHUFPS XMM7,XMM7,0x0 */
    x2 = __builtin_shufflevector(x2, x2, 0, 0, 4, 4); /* 50010ab7 SHUFPS XMM2,XMM2,0x0 */
    x3 = __builtin_shufflevector(x3, x3, 0, 0, 4, 4); /* 50010abb SHUFPS XMM3,XMM3,0x0 */
    x7 = x7 * ld4(edi); /* 50010abf MULPS XMM7,xmmword ptr [EDI] */
    x2 = x2 * ld4(edi + 0x10u); /* 50010ac2 MULPS XMM2,xmmword ptr [EDI + 0x10] */
    x7 = x7 + x2; /* 50010ac6 ADDPS XMM7,XMM2 */
    x3 = x3 * ld4(edi + 0x20u); /* 50010ac9 MULPS XMM3,xmmword ptr [EDI + 0x20] */
    x7 = x7 + x3; /* 50010acd ADDPS XMM7,XMM3 */
    x4 = (v4f){rdf32(eax + 0x30u), 0.0f, 0.0f, 0.0f}; /* 50010ad0 MOVSS XMM4,dword ptr [EAX + 0x30] */
    x2 = (v4f){rdf32(eax + 0x34u), 0.0f, 0.0f, 0.0f}; /* 50010ad5 MOVSS XMM2,dword ptr [EAX + 0x34] */
    x3 = (v4f){rdf32(eax + 0x38u), 0.0f, 0.0f, 0.0f}; /* 50010ada MOVSS XMM3,dword ptr [EAX + 0x38] */
    x4 = __builtin_shufflevector(x4, x4, 0, 0, 4, 4); /* 50010adf SHUFPS XMM4,XMM4,0x0 */
    x2 = __builtin_shufflevector(x2, x2, 0, 0, 4, 4); /* 50010ae3 SHUFPS XMM2,XMM2,0x0 */
    x3 = __builtin_shufflevector(x3, x3, 0, 0, 4, 4); /* 50010ae7 SHUFPS XMM3,XMM3,0x0 */
    x4 = x4 * ld4(edi); /* 50010aeb MULPS XMM4,xmmword ptr [EDI] */
    x2 = x2 * ld4(edi + 0x10u); /* 50010aee MULPS XMM2,xmmword ptr [EDI + 0x10] */
    x4 = x4 + x2; /* 50010af2 ADDPS XMM4,XMM2 */
    x3 = x3 * ld4(edi + 0x20u); /* 50010af5 MULPS XMM3,xmmword ptr [EDI + 0x20] */
    x4 = x4 + ld4(edi + 0x30u); /* 50010af9 ADDPS XMM4,xmmword ptr [EDI + 0x30] */
    x4 = x4 + x3; /* 50010afd ADDPS XMM4,XMM3 */
    st4(edx, x5); /* 50010b00 MOVAPS xmmword ptr [EDX],XMM5 */
    st4(edx + 0x10u, x6); /* 50010b03 MOVAPS xmmword ptr [EDX + 0x10],XMM6 */
    st4(edx + 0x20u, x7); /* 50010b07 MOVAPS xmmword ptr [EDX + 0x20],XMM7 */
    st4(edx + 0x30u, x4); /* 50010b0b MOVAPS xmmword ptr [EDX + 0x30],XMM4 */
    edi = rd32(esp); esp += 4u; /* 50010b0f POP EDI */
    esi = rd32(esp); esp += 4u; /* 50010b10 POP ESI */
    ecx = rd32(esp); esp += 4u; /* 50010b11 POP ECX */
    memcpy(c->xmm[0], &x0, 16);
    memcpy(c->xmm[1], &x1, 16);
    memcpy(c->xmm[2], &x2, 16);
    memcpy(c->xmm[3], &x3, 16);
    memcpy(c->xmm[4], &x4, 16);
    memcpy(c->xmm[5], &x5, 16);
    memcpy(c->xmm[6], &x6, 16);
    memcpy(c->xmm[7], &x7, 16);
    c->r[0] = eax;
    c->r[1] = ecx;
    c->r[2] = edx;
    c->r[6] = esi;
    c->r[7] = edi;
    c->r[4] = esp;
}
void granny_quat_matrix(X86 *c) {
    const int mode = granny_mode();
    if (mode == 0) {
        GRANNY_QUAT_MATRIX_ORIG(c);
        return;
    }
    const uint32_t esp = c->r[4], ret_exp = c->ret_expect;
    if (mode != 3) {
        quat_matrix_compute(c);
        granny_ret(c, esp, 0, ret_exp);
        return;
    }
    /* check: what the native version writes (out, scratch, the pushed slots)
     * and its registers, then the memory put back and the original run. */
    const uint32_t out = rd32(esp + 0x14u), scratch = rd32(esp + 0x18u);
    uint8_t m_out[64], m_scr[64], m_stk[12], n_out[64], n_scr[64], n_stk[12];
    memcpy(m_out, g_mem + out, 64);
    memcpy(m_scr, g_mem + scratch, 64);
    memcpy(m_stk, g_mem + esp - 12u, 12);
    X86 n = *c;
    quat_matrix_compute(&n);
    n.eip = rd32(esp);
    n.r[4] = esp + 4u;
    memcpy(n_out, g_mem + out, 64);
    memcpy(n_scr, g_mem + scratch, 64);
    memcpy(n_stk, g_mem + esp - 12u, 12);
    memcpy(g_mem + out, m_out, 64);
    memcpy(g_mem + scratch, m_scr, 64);
    memcpy(g_mem + esp - 12u, m_stk, 12);
    GRANNY_QUAT_MATRIX_ORIG(c);
    static unsigned calls, diffs;
    ++calls;
    const int bad = memcmp(n_out, g_mem + out, 64) || memcmp(n_scr, g_mem + scratch, 64) ||
                    memcmp(n_stk, g_mem + esp - 12u, 12) || memcmp(n.xmm, c->xmm, sizeof c->xmm) ||
                    n.r[0] != c->r[0] || n.r[1] != c->r[1] || n.r[2] != c->r[2] || n.r[4] != c->r[4] ||
                    n.r[6] != c->r[6] || n.r[7] != c->r[7] || n.eip != c->eip;
    if (bad && diffs++ < 20)
        fprintf(stderr, "[granny] quat_matrix differs (call %u): out %d scratch %d stack %d xmm %d regs %d\n", calls,
                memcmp(n_out, g_mem + out, 64) != 0, memcmp(n_scr, g_mem + scratch, 64) != 0,
                memcmp(n_stk, g_mem + esp - 12u, 12) != 0, memcmp(n.xmm, c->xmm, sizeof c->xmm) != 0,
                n.r[0] != c->r[0] || n.r[1] != c->r[1] || n.r[2] != c->r[2] || n.r[6] != c->r[6] ||
                    n.r[7] != c->r[7]);
    if (calls % 1000000u == 0)
        fprintf(stderr, "[granny] quat_matrix check: %u calls, %u differ\n", calls, diffs);
}
#endif
