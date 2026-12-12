/* native/ai_log.c - the game's own AI logs (Tribes of the East).
 *
 * H5_Game.exe still writes Nival's AI logs, but each sits behind a byte that
 * nothing in the shipped game sets. This build sets them for every game, so a
 * playtest always leaves logs; RECOMP_HOMM5_AI_LOG picks others:
 *   unset, 1, on  adventure, combat and actions
 *   0 or off      none
 *   all           all five
 *   a comma list  of these names:
 *   adventure     ai_#N.log, one per computer player (N its slot, 1 to 8):
 *                 its turns' decisions, flushed line by line. The game
 *                 deletes them at every map or save load; here the old ones
 *                 move to ai-logs/<when last written>/ first.
 *   destinations  aai_destinations.log: every destination search's
 *                 candidates and their values. Large.
 *   combat        combat_ai_spell_log.log: each combat AI move's thinking time,
 *                 the commands it tried and its spell choices.
 *   scores        the same file: both armies and each candidate's score, at
 *                 every move. Large and slow; turns combat on too.
 *   actions       combat_actions_log.log: the action the combat AI chose.
 * The game opens them relative to its bin folder, and the kit puts what it
 * writes in the player's profile, never the game's directory: ai_#N.log at
 * the profile's top, the others in its bin folder.
 *
 * The combat logs come only from battles the combat AI plays: a human's
 * battle (its enemy, and the human's own side in quick or auto combat). A
 * computer player's fight on its own turn is settled by the adventure AI's
 * estimate (00d1d2d0), which the adventure log records.
 *
 * The flags are set where the game first needs them: at a map's load
 * (00ba9e00, which names the adventure logs) and at each combat AI move
 * (00d7e990), so a duel's battles log too. Either replacement runs the game's
 * own function afterwards, unchanged. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "native_seam.h"
#include "platform/os.h"
#include "x86.h"

#ifdef RECOMP_OVERRIDE_HEADER
#include RECOMP_OVERRIDE_HEADER
#endif
#ifdef RECOMP_ADDRESS_HEADER
#include RECOMP_ADDRESS_HEADER
#endif
#ifndef HOMM5_AI_LOG_ADVENTURE
#error "native/ai_log.c needs the game's AI log addresses (native/addresses.h)"
#endif

void HOMM5_AI_LOG_OPEN_ORIG(X86 *c);
void HOMM5_AI_THINK_ORIG(X86 *c);

enum {
    LOG_ADVENTURE = 1,
    LOG_DESTINATIONS = 2,
    LOG_COMBAT = 4,
    LOG_SCORES = 8,
    LOG_ACTIONS = 16,
    LOG_ALL = 31,
};

static const struct {
    const char *name;
    int bit;
} k_logs[] = {
    {"adventure", LOG_ADVENTURE}, {"destinations", LOG_DESTINATIONS}, {"combat", LOG_COMBAT},
    {"scores", LOG_SCORES},       {"actions", LOG_ACTIONS},
};

/* The logs to write, read once: RECOMP_HOMM5_AI_LOG, or the default set. */
static int ai_log_wanted(void) {
    static int wanted = -1;
    if (wanted >= 0)
        return wanted;
    const char *v = getenv("RECOMP_HOMM5_AI_LOG");
    int m = 0;
    if (v && (!strcmp(v, "0") || !strcmp(v, "off"))) {
        m = 0;
    } else if (!v || !*v || !strcmp(v, "1") || !strcmp(v, "on")) {
        m = LOG_ADVENTURE | LOG_COMBAT | LOG_ACTIONS;
    } else if (!strcmp(v, "all")) {
        m = LOG_ALL;
    } else {
        const char *p = v;
        while (*p) {
            size_t n = strcspn(p, ",");
            size_t i;
            for (i = 0; i < sizeof k_logs / sizeof k_logs[0]; ++i)
                if (strlen(k_logs[i].name) == n && !strncmp(p, k_logs[i].name, n))
                    break;
            if (i < sizeof k_logs / sizeof k_logs[0])
                m |= k_logs[i].bit;
            else if (n)
                fprintf(stderr, "[ai-log] RECOMP_HOMM5_AI_LOG: unknown log '%.*s'\n", (int)n, p);
            p += n;
            if (*p == ',')
                ++p;
        }
    }
    if (m & LOG_SCORES)
        m |= LOG_COMBAT; /* the score dumps go out only with the combat log */
    if (m) {
        fprintf(stderr, "[ai-log] on:");
        for (size_t i = 0; i < sizeof k_logs / sizeof k_logs[0]; ++i)
            if (m & k_logs[i].bit)
                fprintf(stderr, " %s", k_logs[i].name);
        fprintf(stderr, "\n");
    }
    wanted = m;
    return wanted;
}

/* Sets the game's flags for the wanted logs among `which`. Nothing clears
 * them, so setting them again is harmless. */
static void ai_log_set(int which) {
    const int m = ai_log_wanted() & which;
    if (!m)
        return;
    if (m & LOG_ADVENTURE)
        wr8(HOMM5_AI_LOG_ADVENTURE, 1);
    if (m & LOG_DESTINATIONS)
        wr8(HOMM5_AI_LOG_DESTINATIONS, 1);
    if (m & LOG_COMBAT)
        wr8(HOMM5_AI_LOG_COMBAT, 1);
    if (m & LOG_SCORES)
        wr8(HOMM5_AI_LOG_SCORES, 1);
    if (m & LOG_ACTIONS)
        wr8(HOMM5_AI_LOG_ACTIONS, 1);
}

/* Moves the last game's adventure logs out of the game's way, together, into
 * ai-logs/YYYY-MM-DD_HH-MM-SS/ in the profile: the local time the newest of
 * them was last written. The game may still hold them open; each line is
 * flushed as it is written, so nothing is lost. A file that cannot be moved
 * is deleted by the game, as it always was. */
static void ai_log_keep_old(void) {
    char from[8][1024], name[96], to[1024];
    int64_t newest = 0;
    struct tm t;
    OsStat st;
    for (int i = 0; i < 8; ++i) {
        snprintf(name, sizeof name, "../ai_#%d.log", i + 1);
        if (!recomp_writable_path(name, from[i], sizeof from[i]) || os_stat(from[i], &st) != 0 ||
            !st.is_regular || !st.size)
            from[i][0] = 0;
        else if (st.mtime > newest)
            newest = st.mtime;
    }
    if (!newest || os_localtime(newest, &t) != 0)
        return;
    for (int i = 0; i < 8; ++i) {
        if (!from[i][0])
            continue;
        snprintf(name, sizeof name, "../ai-logs/%04d-%02d-%02d_%02d-%02d-%02d/ai_#%d.log",
                 t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec, i + 1);
        if (!recomp_writable_path(name, to, sizeof to) || os_rename(from[i], to) != 0)
            fprintf(stderr, "[ai-log] could not keep %s\n", from[i]);
    }
}

/* 00ba9e00 (fastcall: ECX the map's name, or 0 to close): names and resets
 * the eight adventure logs when its flag is set. */
void homm5_ai_log_open(X86 *c) {
    ai_log_set(LOG_ALL);
    if (c->r[R_ECX] && (ai_log_wanted() & LOG_ADVENTURE))
        ai_log_keep_old();
    HOMM5_AI_LOG_OPEN_ORIG(c);
}

/* 00d7e990 (fastcall: ECX the combat AI): one combat AI move. */
void homm5_ai_think(X86 *c) {
    ai_log_set(LOG_COMBAT | LOG_SCORES | LOG_ACTIONS);
    HOMM5_AI_THINK_ORIG(c);
}
