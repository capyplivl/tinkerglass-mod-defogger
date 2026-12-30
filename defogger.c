/*
 * defogger — turns DJI's defogging on after the goggles start (Goggles 3, fw 01.00.1600).
 *
 * DJI's "Goggle defogging" switch is the property LockToMaxSpeedStatus of the UI's DeviceFanControlgState.
 * We read it and set it through DJI's own getter and setter, as the menu does; the fan and its
 * protection stay DJI's. The UI's thread does only that (sample()): Embedded Wizard objects may only be
 * touched there. A thread of ours decides (turn()), since it writes a file.
 *
 * "auto_off" turns the switch off while the goggles are off the head and on again when they are back
 * (away_step()). The head is DJI's own proximity property.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "tg.h"
#include "tg_status.h"
#include "tg_sym.h"

TG_MOD("defogger");

#define EXPORT __attribute__((visibility("default")))
#define TICK_MS 250
#define START_MS 5000           /* after the UI is up: DJI reports the fan's state first */
#define FOLLOW_MS 3000          /* the switch may take so long to follow */
#define HOLD_MS 2000            /* on for so long: it worked */
#define CHANGE_MS 3000          /* a change must last before it is remembered */
#define TRIES 3
#define AWAY_MS 750             /* off the head for so long: the sensor flickers while they are handled */
#define WORN_MS 250
#define BOOT_ID "/proc/sys/kernel/random/boot_id"

enum { ALWAYS, LAST, STOCK };

static const tg_host *H;
static int g_active;            /* the symbols are there: sample() may run */
static int g_value = -1;        /* defogging: 0, 1, or -1 not known yet (written by the UI's thread) */
static int g_away = -1;         /* off the head: 0, 1, or -1 not known (written by the UI's thread) */
enum { PRESS_NONE, PRESS_ON, PRESS_OFF };
static int g_press;             /* what the UI's thread is to do */
static int g_reload = 1;

static int64_t mono_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* ---- DJI's switch (UI thread) ---------------------------------------------- */

static struct {
    int (*count)(void *);
    void *(*at)(void *, int);
    void *(*auto_obj)(void *, void *);
    void *vmt_osd;
    void *fan, *fan_class;
    int (*get)(void *);
    void (*set)(void *, int);
    void *prox, *prox_class;    /* all three or none: without them only auto_off is missing */
    int (*get_away)(void *);
} U;

static int has_osd(void *root) {
    for (int i = 0, n = U.count(root); i < n; i++) {
        void *v = U.at(root, i);
        if (v && *(void **)v == U.vmt_osd) return 1;
    }
    return 0;
}

static void sample(void *root) {
    /* before the UI has built its OSD its objects are not to be asked for */
    if (!root || !has_osd(root)) return;
    void *fan = U.auto_obj(U.fan, U.fan_class);
    if (!fan) return;
    int on = (U.get(fan) & 0xff) != 0;
    const int press = __atomic_exchange_n(&g_press, PRESS_NONE, __ATOMIC_ACQ_REL);
    if (press && on != (press == PRESS_ON)) {
        U.set(fan, press == PRESS_ON);
        on = (U.get(fan) & 0xff) != 0;
    }
    if (U.get_away) {
        void *prox = U.auto_obj(U.prox, U.prox_class);
        __atomic_store_n(&g_away, prox ? (U.get_away(prox) & 0xff) != 0 : -1, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&g_value, on, __ATOMIC_RELEASE);
}

/* every round of the UI's loop, as core.display and other mods chain it */
EXPORT int CoreRoot__DoesNeedUpdate(void *root) {
    static int (*real)(void *);
    static int64_t next;
    if (!real) real = (int (*)(void *))tg_sym_next("CoreRoot__DoesNeedUpdate", NULL);
    if (__atomic_load_n(&g_active, __ATOMIC_ACQUIRE)) {
        int64_t now = mono_ms();
        if (now >= next) { next = now + TICK_MS; sample(root); }
    }
    return real ? real(root) : 0;
}

/* All or nothing: a UI that lacks one of them is not touched. */
static int resolve(void) {
    *(void **)&U.count = tg_sym("CoreGroup_CountViews");
    *(void **)&U.at = tg_sym("CoreGroup_GetViewAtIndex");
    *(void **)&U.auto_obj = tg_sym("EwGetAutoObject");
    U.vmt_osd = tg_sym("__vmt_DuOSDView");
    U.fan = tg_sym("DeviceFanControlgState");
    U.fan_class = tg_sym("__vmt_DeviceFanControlState");
    *(void **)&U.get = tg_sym("DeviceFanControlState_OnGetLockToMaxSpeedStatus");
    *(void **)&U.set = tg_sym("DeviceFanControlState_OnSetLockToMaxSpeedStatus");
    if (!U.count || !U.at || !U.auto_obj || !U.vmt_osd || !U.fan || !U.fan_class || !U.get || !U.set) {
        TG_LOG(H, TG_WARN, "DJI's defogging switch was not found: doing nothing");
        return -1;
    }
    U.prox = tg_sym("DeviceSYSModegProximity");
    U.prox_class = tg_sym("__vmt_DeviceSYSModeProximity");
    if (U.prox && U.prox_class) *(void **)&U.get_away = tg_sym("DeviceSYSModeProximity_OnGetAway");
    if (!U.get_away) TG_LOG(H, TG_WARN, "DJI's head sensor was not found: defogging stays on off the head");
    __atomic_store_n(&g_active, 1, __ATOMIC_RELEASE);
    return 0;
}

/* ---- what is remembered: "<boot id> <on> <unfinished>" --------------------- */

/* unfinished: presses in a row after which we never got to see the result, because the UI (or the power)
 * went. It is written before each press, so that a press that crashes the UI is not repeated for ever. */
static struct { char boot[40]; int on, unfinished; } S;
static char g_boot[40];

static int file(int kind, const char *name, char *p, size_t n) {
    if (H->path(kind, NULL, p, (int)(n - 16)) < 0) return -1;
    strcat(p, name);
    return 0;
}

static void boot_id(char *out, size_t n) {
    FILE *f = fopen(BOOT_ID, "re");
    if (!f || !fgets(out, (int)n, f)) snprintf(out, n, "unknown");
    if (f) fclose(f);
    out[strcspn(out, " \n")] = 0;
}

static int state_load(void) {
    char p[512];
    FILE *f = file(TG_PATH_KIND_DATA, "/state", p, sizeof p) == 0 ? fopen(p, "re") : NULL;
    int ok = f && fscanf(f, "%39s %d %d", S.boot, &S.on, &S.unfinished) == 3;
    if (f) fclose(f);
    if (!ok) memset(&S, 0, sizeof S);
    return ok;
}

static void state_store(int on, int unfinished) {
    char p[512], t[96];
    if (!strcmp(S.boot, g_boot) && S.on == on && S.unfinished == unfinished) return;
    snprintf(S.boot, sizeof S.boot, "%s", g_boot);
    S.on = on;
    S.unfinished = unfinished;
    snprintf(t, sizeof t, "%s %d %d\n", S.boot, on, unfinished);
    if (file(TG_PATH_KIND_DATA, "/state", p, sizeof p) < 0 || tg_status_store(p, t) < 0)
        TG_LOG(H, TG_WARN, "cannot remember the setting: %s", strerror(errno));
}

/* ---- deciding (our thread) -------------------------------------------------- */

static int g_mode = -1;
static int g_pending;           /* defogging is still to be turned on */
static int g_tries;
static int g_failed;            /* 1: it does not follow, 2: the UI went while we pressed */
static int g_base;              /* the state that is remembered */
static int64_t g_seen_at, g_pressed_at, g_on_at, g_changed_at;

static int g_auto = 1;          /* the setting auto_off */
enum { A_IDLE, A_OFF, A_RESTORE };
static int g_held;              /* A_OFF: we turned it off, A_RESTORE: we are turning it on again */
static int g_held_off;          /* the switch was seen off since we pressed it */
static int g_held_tries, g_trusted;
static int g_skip;              /* leave it alone until they are worn again */
static int g_off_head;          /* g_away, once it has lasted */
static int64_t g_held_at, g_away_at;

static int mode_read(void) {
    char v[32];
    if (H->cfg_get(NULL, "mode", v, sizeof v) <= 0) return ALWAYS;
    return !strcmp(v, "Stock") ? STOCK : !strcmp(v, "Last setting") ? LAST : ALWAYS;
}

static void turn_on(void) { g_pending = 1; g_tries = 0; g_failed = 0; g_pressed_at = g_on_at = 0; }

static int auto_read(void) {
    char v[16];
    if (H->cfg_get(NULL, "auto_off", v, sizeof v) <= 0) return 1;
    return strcmp(v, "0") && strcmp(v, "false");
}

static void load(int64_t now) {
    int mode = mode_read(), first = g_mode < 0;
    g_auto = auto_read();
    if (mode == g_mode) return;
    g_mode = mode;
    if (first) {
        const int known = state_load(), same = known && !strcmp(S.boot, g_boot);
        /* the UI alone started again: as it was, so what was turned off by hand stays off */
        const int want = mode == STOCK ? 0 : S.unfinished ? 1 : same || mode == LAST ? S.on : 1;
        g_base = S.on;
        if (want && (S.unfinished > 1 || (S.unfinished && same))) {
            g_failed = 2;
            TG_LOG(H, TG_WARN, "the UI stopped the last time defogging was turned on: leaving it alone");
        } else if (want) turn_on();
        return;
    }
    if (g_held) return;         /* it comes back as it was when they are worn */
    if (mode == ALWAYS) { state_store(g_base, 0); turn_on(); g_seen_at = g_seen_at ? now - START_MS : 0; }
    else { g_pending = 0; g_failed = 0; }
}

static void finish(int on, int failed) {
    g_pending = 0;
    g_failed = failed;
    g_changed_at = 0;
    g_base = on;
    /* one that did not follow is no wish of the user's: "last setting" stays on for the next start */
    state_store(failed ? S.on : on, 0);
}

static void step(int v, int64_t now) {
    if (v < 0) return;
    if (!g_seen_at) { g_seen_at = now; if (!g_pending) g_base = v; }
    if (now - g_seen_at < START_MS) { if (!g_pending) g_base = v; return; }
    if (g_pending) {
        if (v) {
            if (!g_on_at) g_on_at = now;
            if (now - g_on_at < HOLD_MS) return;
            TG_LOG(H, TG_INFO, "defogging is on%s", g_tries ? "" : " already");
            finish(1, 0);
            return;
        }
        g_on_at = 0;
        if (g_pressed_at && now - g_pressed_at < FOLLOW_MS) return;
        if (g_tries == TRIES) {
            TG_LOG(H, TG_WARN, "defogging does not turn on");
            finish(0, 1);
            return;
        }
        if (!g_tries++) state_store(g_mode == LAST ? 1 : S.on, S.unfinished + 1);
        g_pressed_at = now;
        __atomic_store_n(&g_press, 1, __ATOMIC_RELEASE);
        return;
    }
    if (v == g_base) {
        g_changed_at = 0;
        if (!g_failed) state_store(v, 0);
        return;
    }
    if (!g_changed_at) g_changed_at = now;
    if (now - g_changed_at < CHANGE_MS) return;
    TG_LOG(H, TG_INFO, "defogging was turned %s", v ? "on" : "off");
    finish(v, 0);
}

/* ---- off the head ------------------------------------------------------------ */

static void press(int what, int64_t now) {
    /* As for turn_on(): if a press takes the UI down, the next UI finds this and leaves the switch alone.
     * Once it has worked, both ways, it is not written each time. */
    if (!g_trusted && !g_held_tries) state_store(1, S.unfinished + 1);
    g_held_tries++;
    g_held_at = now;
    __atomic_store_n(&g_press, what, __ATOMIC_RELEASE);
}

static void let_go(int v) {
    g_held = A_IDLE;
    g_held_tries = 0;
    g_changed_at = 0;
    g_base = v;
    if (S.unfinished) state_store(1, 0);        /* it was on when we took it: that is what is remembered */
}

/* 1: the switch is ours for now, so step() must not take what we do for the user's wish */
static int away_step(int v, int64_t now) {
    const int raw = __atomic_load_n(&g_away, __ATOMIC_ACQUIRE);
    if (raw < 0 || raw == g_off_head) g_away_at = 0;
    else if (!g_away_at) g_away_at = now;
    else if (now - g_away_at >= (raw ? AWAY_MS : WORN_MS)) {
        g_off_head = raw;
        g_away_at = 0;
        g_skip = 0;
    }
    if (v < 0) return 0;
    const int off_head = g_auto && g_off_head;

    if (g_held == A_IDLE) {
        if (!off_head || g_skip || g_failed == 2) return 0;
        if (!g_seen_at) g_seen_at = now;
        if (now - g_seen_at < START_MS) return 0;
        if (!v) return g_pending && !g_tries;   /* started off the head: turned on once they are worn */
        if (g_pending) return 0;                /* it is just being turned on: when that is done */
        TG_LOG(H, TG_INFO, "off the head: defogging off");
        state_store(1, S.unfinished);
        g_held = A_OFF;
        g_held_off = 0;
        g_held_tries = 0;
        press(PRESS_OFF, now);
        return 1;
    }
    if (g_held == A_OFF) {
        if (!v) {
            g_held_off = 1;
            if (S.unfinished && now - g_held_at >= HOLD_MS) state_store(1, 0);  /* the UI is still there: it worked */
        }
        if (!off_head) {
            g_held = A_RESTORE;
            g_held_tries = 0;
        } else if (v && g_held_off) {           /* turned on by hand meanwhile */
            g_skip = 1;
            let_go(1);
            return 0;
        } else {
            if (v && now - g_held_at >= FOLLOW_MS) {
                if (g_held_tries < TRIES) press(PRESS_OFF, now);
                else {
                    TG_LOG(H, TG_WARN, "defogging does not turn off");
                    g_skip = 1;
                    let_go(1);
                }
            }
            return 1;
        }
    }
    if (v) {
        if (g_held_off) g_trusted = 1;
        TG_LOG(H, TG_INFO, "worn again: defogging on");
        let_go(1);
    } else if (!g_held_tries || now - g_held_at >= FOLLOW_MS) {
        if (g_held_tries < TRIES) press(PRESS_ON, now);
        else {
            TG_LOG(H, TG_WARN, "defogging does not turn on again");
            let_go(0);
            g_failed = 1;
        }
    }
    return 1;
}

static void status(int v) {
    static char last[400], path[512], self[64];
    char t[400];
    if (!*path) {
        if (file(TG_PATH_KIND_RUN, "/" TG_HOME_STATUS, path, sizeof path) < 0) { *path = 0; return; }
        tg_status_self(self, sizeof self);
    }
    const char *detail = g_failed == 2 ? "Not turned on: the UI stopped the last time" : g_failed ? "DJI's switch does not follow" :
        g_held ? "Off while the goggles are off your head" : g_pending ? (g_off_head && g_auto ? "Turns on when you put them on" : "Turning on") : g_mode == ALWAYS ? "Turns on at every start" : g_mode == LAST ? "Remembers the last setting" : "As DJI does it";
    snprintf(t, sizeof t, "%stone=%s\nvalue=%s\ndetail=%s\n", self, g_failed ? "amber" : v > 0 ? "green" : "grey",
             v < 0 ? "Waiting" : v ? "On" : "Off", v < 0 ? "For DJI's UI" : detail);
    if (strcmp(t, last) && tg_status_store(path, t) == 0) snprintf(last, sizeof last, "%s", t);
}

static void turn(int64_t now) {
    if (__atomic_exchange_n(&g_reload, 0, __ATOMIC_ACQ_REL)) load(now);
    const int v = __atomic_load_n(&g_value, __ATOMIC_ACQUIRE);
    if (!away_step(v, now)) step(v, now);
    status(v);
}

static void nap(int ms) {
    struct timespec t = { ms / 1000, ms % 1000 * 1000000L };
    nanosleep(&t, NULL);
}

static void *worker(void *arg) {
    (void)arg;
    /* DJI's libraries are loaded after us */
    for (int i = 0; i < 100 && !tg_sym("DeviceFanControlState_OnSetLockToMaxSpeedStatus"); i++) nap(100);
    if (resolve() < 0) return NULL;
    boot_id(g_boot, sizeof g_boot);
    for (;;) { turn(mono_ms()); nap(TICK_MS); }
    return NULL;
}

EXPORT void tg_mod_changed(int what) {
    (void)what;
    __atomic_store_n(&g_reload, 1, __ATOMIC_RELEASE);
}

EXPORT int tg_mod_init(const tg_host *host) {
    H = host;
#ifndef TG_HOST
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&t, &a, worker, NULL);
    pthread_attr_destroy(&a);
    if (rc) { TG_LOG(H, TG_ERROR, "no thread: %s", strerror(rc)); return -1; }
#else
    (void)worker;
#endif
    return 0;
}
