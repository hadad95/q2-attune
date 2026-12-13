/* Calibrate: the full-screen listening test Q2 Pod runs for the page's Calibrate row ($Q2_URI
 * "calibrate"; PLAN.md, Calibrate). It pauses Pod's music and takes the sound, and plays nothing
 * until asked: on the first screen Play/Pause (or the row) plays the 1 kHz reference, for setting
 * the volume with < and >; in the test each comparison, a reference then a test band, plays once
 * by itself (Play/Pause plays it again), and > says the test was louder, < quieter, Centre the
 * same. Each comparison starts clearly louder or quieter and closes in from both sides, its match
 * the middle of where "louder" and "quieter" stop (calib.c), the comparisons interleaved: each
 * band against its neighbour, and a few against 1 kHz. Return opens a menu to resume, start over
 * or leave. At the end the sound goes back (the music paused where it was), the bands' matches
 * are solved from every comparison, fitted and saved, and the result shows with its Strength,
 * compared with the calibration before, and can be applied to Pod's EQ from there. */
#include "attune.h"
#include "calib.h"
#include "screen.h"
#include "sound.h"
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define IDLE_MS (10 * 60000) /* untouched this long, Calibrate leaves */
#define TOAST_MS 2500
#define VOLUME_MS 1500 /* the volume box stays this long after a change */
#define VOL_STEP 2
#define LATENCY_MS 110 /* from the ask to the ear: ALSA's buffer and a block */
#define AUTO_MS 500    /* after an answer, the next comparison plays by itself this much later */

enum { ST_INTRO, ST_TEST, ST_MENU, ST_RESULT, ST_FAIL };
enum { I_REF, I_START, INTRO };
enum { M_RESUME, M_RESTART, M_LEAVE, MENU };
enum { R_STRENGTH, R_APPLY, R_DONE, R_DISCARD, RESULT };

static volatile sig_atomic_t quit;
static void on_term(int sig) {
    (void)sig;
    quit = 1;
}

static tones_t tones;
static struct {
    int st, dirty, sel, taken, volume, sounding, strength_changed;
    int discarded, warned; /* discarded: Discard took it, never saved again; warned: Done or Return said
                            * it isn't saved, the next press tries again and leaves */
    int volume0; /* the Q2's volume when the sound was taken, -1 unknown: put back at the end */
    session_t s;
    int heard;             /* the pair has played to its end since the band was set */
    int kind;              /* what was asked last (T_), and when */
    long long asked;
    long long volume_until;
    long long auto_at;     /* when the next comparison plays by itself; 0 none */
    calib_t res, prev;
    int have_prev;
    eq_t apply;            /* the result's Apply to Pod's EQ */
    int applied;           /* on Pod's EQ, at the strength shown */
    char note[160], toast[128];
    long long toast_until;
} cs;

static void toast(const char *msg) {
    snprintf(cs.toast, sizeof cs.toast, "%s", msg);
    cs.toast_until = mono_ms() + TOAST_MS + 50 * (strlen(msg) > 40 ? (long long)strlen(msg) - 40 : 0), cs.dirty = 1;
}

/* why the calibration isn't on the card: the card is full, or it couldn't be written */
static const char *unsaved_msg(void) {
    return card_full() ? "Not saved: the card is full" : "Not saved: couldn't write to the card";
}

/* ---- The sound ----------------------------------------------------------------------------- */

static void input(const event_t *e);

/* The Q2's volume as it was when Calibrate took the sound, put back while Attune still has the
 * sound (Q2 Pod takes a volume request only then), so the music doesn't come back at the level
 * set for the tones. Q2 Pod's answer is awaited, half a second at most. */
static void volume_back(void) {
    char t[8];
    if (cs.volume0 < 0 || cs.volume < 0 || cs.volume == cs.volume0) return;
    LOG("calibrate: the volume back from %d to %d", cs.volume, cs.volume0);
    snprintf(t, sizeof t, "%d\n", cs.volume0);
    volume_ask(t);
    for (long long end = mono_ms() + 500; cs.volume != cs.volume0 && mono_ms() < end;) {
        event_t e;
        if (screen_wait((int)(end - mono_ms()), &e) && e.kind == 'v') input(&e);
    }
}

static void sound_end(void) {
    if (!cs.sounding) return;
    volume_back();
    preview_stop(), sound_give();
    cs.sounding = 0;
}

static int sound_begin(void) {
    if (!has_cap("audio2")) return snprintf(cs.note, sizeof cs.note, "Needs Q2 Pod 2.0.0 or later"), 0;
    tones.ref = tone_burst(CAL_REF_HZ);
    if (!tones.ref) return snprintf(cs.note, sizeof cs.note, "Out of memory"), 0;
    player_pause(); /* so the music waits, paused, when the sound goes back */
    if (!sound_take()) return snprintf(cs.note, sizeof cs.note, "Q2 Pod kept the sound"), 0;
    if (!tones_start(&tones)) {
        snprintf(cs.note, sizeof cs.note, "%s", *preview_error() ? preview_error() : "The sound couldn't start");
        sound_give();
        return 0;
    }
    cs.sounding = 1;
    if (has_cap("volume") && screen_input_ok()) volume_ask("?\n");
    return 1;
}

/* the test bands' bursts, made once */
static int bands_make(void) {
    for (int i = 0; i < CAL_BANDS; ++i)
        if (!tones.test[i] && !(tones.test[i] = tone_burst(CAL_FC[i]))) return 0;
    return 1;
}

static void play(int kind) {
    if (!cs.sounding) return;
    if (kind == T_PAIR) {
        const cmp_t *c = &CAL_CMP[cs.s.cur];
        tones.band = c->test, tones.against = c->against + 1, tones.level = (float)cs.s.c[cs.s.cur].level;
    }
    tones.kind = kind, tones.quiet = 0;
    ++tones.req; /* last: the output thread takes the ask with what it needs set */
    cs.kind = kind, cs.asked = mono_ms(), cs.dirty = 1;
}

/* where the sound asked last is at the ear (P_), and the ms until that changes */
static int phase(int *next) { return tones_phase(cs.kind, mono_ms() - cs.asked - LATENCY_MS, next); }
static int in_phase(int p) { return phase(&(int){ 0 }) == p; }
static int playing(void) { return !in_phase(P_OVER); }

/* ---- The session --------------------------------------------------------------------------- */

static void session_begin(void) {
    session_init(&cs.s, (unsigned)time(0) ^ (unsigned)getpid() << 16);
    cs.heard = 0, cs.kind = 0, tones.quiet = 0;
    cs.st = ST_TEST, cs.dirty = 1;
    cs.auto_at = mono_ms() + AUTO_MS; /* the first one too */
    LOG("calibrate: session started");
}

static void finish(void) {
    sound_end(); /* the sound back to Pod, its music paused */
    memset(&cs.res, 0, sizeof cs.res);
    cs.have_prev = calib_load(&cs.prev);
    cs.res.have = 1;
    cs.res.strength = cs.have_prev ? cs.prev.strength : 50;
    double d[CAL_CMPS];
    for (int c = 0; c < CAL_CMPS; ++c) {
        const stair_t *b = &cs.s.c[c];
        char match[32] = "no difference heard";
        d[c] = session_diff(&cs.s, c);
        if (!isnan(d[c])) snprintf(match, sizeof match, "%g dB%s", d[c], b->lost ? ", not heard" : "");
        LOG("calibrate: %s against %s: %d answers: %s", CAL_NAME[CAL_CMP[c].test],
            CAL_CMP[c].against < 0 ? "1 kHz" : CAL_NAME[CAL_CMP[c].against], b->trials, match);
    }
    cs.res.unheard = session_unheard(&cs.s);
    session_solve(d, cs.res.unheard, cs.res.match);
    for (int i = 0; i < CAL_BANDS; ++i)
        if (cs.res.unheard >> i & 1) LOG("calibrate: %s couldn't be judged: left as it is", CAL_NAME[i]);
    char line[200];
    size_t n = 0;
    for (int i = 0; i < CAL_BANDS; ++i) {
        cs.res.match[i] = fmax(CAL_MIN, fmin(CAL_MAX, round(cs.res.match[i] * 10) / 10));
        n += (size_t)snprintf(line + n, sizeof line - n, " %g", cs.res.match[i]);
    }
    LOG("calibrate: matches against 1 kHz:%s", line);
    calib_fit(&cs.res);
    n = 0;
    for (int i = 0; i < CAL_BANDS; ++i) n += (size_t)snprintf(line + n, sizeof line - n, " %g", cs.res.corr[i]);
    LOG("calibrate: %d answers; correction%s; %d filters, largest miss %.2f dB", cs.s.answers, line, cs.res.nf,
        cs.res.err);
    if (cs.have_prev) LOG("calibrate: within %.1f dB of the one before", calib_diff(&cs.res, &cs.prev));
    if (!calib_save(&cs.res, 1)) toast(unsaved_msg());
    cs.st = ST_RESULT, cs.sel = R_STRENGTH, cs.taken = 0, cs.dirty = 1;
}

/* ---- Drawing ------------------------------------------------------------------------------- */

static void para(int y, const char *const *lines, int n, int px, pix rgb) {
    for (int i = 0; i < n; ++i) centred(y + i * (px + 6), lines[i], px, rgb, 340);
}

static void light(int x, int y, const char *label, int on) {
    int w = 140;
    fill(x, y, w, 40, on ? ACCENT : SEL);
    text_at(x + (w - text_w(label, 18)) / 2, y + 10, label, 18, on ? ON_ACCENT : HINT);
}

static void draw_intro(void) {
    static const char *const L[] = {
        "A listening test for the IEMs you're wearing.",
        "You hear a reference and a test sound: say if",
        "the test was louder, quieter or the same. 5 min.",
    };
    static const char *const M[] = {
        "Sit somewhere quiet, IEMs seated as usual.",
        "Play the reference and set a comfortable",
        "volume with < and >. Not a hearing test.",
    };
    char forwho[PROFILE_NAME + 16];
    prof_t prof;
    profile_active(&prof);
    snprintf(forwho, sizeof forwho, "For %s", prof.name);
    header("Calibrate", cs.sounding ? forwho : cs.note, 0);
    para(48, L, 3, 16, TEXT);
    para(118, M, 3, 16, HINT);
    if (cs.sounding) {
        int on = in_phase(P_REF);
        list_row(196, cs.sel == I_REF, on, "Play the reference", on ? "Playing" : "", 0);
        list_row(196 + ROW_H, cs.sel == I_START, 0, "Start the test", "", 0);
    }
    footer(cs.sounding ? "Play: reference \xc2\xb7 < >: volume \xc2\xb7 Return: leave" : "Return: leave");
}

static void option(int x, int w, const char *key, const char *label) {
    pix c = cs.heard ? TEXT : DIM; /* not yet: grey, still readable */
    text_at(x + (w - text_w(label, 17)) / 2, 206, label, 17, c);
    text_at(x + (w - text_w(key, 15)) / 2, 228, key, 15, cs.heard ? HINT : DIM);
}

static void draw_test(void) {
    char sub[64], vs[64];
    const cmp_t *c = &CAL_CMP[cs.s.cur];
    snprintf(sub, sizeof sub, "%d%% done", (int)(session_progress(&cs.s) * 100));
    header("Calibrate", sub, 0);
    centred(48, CAL_NAME[c->test], 30, TEXT, 300);
    snprintf(vs, sizeof vs, "against %s", c->against < 0 ? "1 kHz" : CAL_NAME[c->against]);
    centred(84, vs, 15, HINT, 300);
    light(VIEW_W / 2 - 148, 108, "Reference", in_phase(P_REF));
    light(VIEW_W / 2 + 8, 108, "Test", in_phase(P_TEST));
    centred(162, "How was the test?", 17, TEXT, 300);
    option(40, 100, "<", "Quieter");
    option(VIEW_W / 2 - 50, 100, "Centre", "Same");
    option(VIEW_W - 140, 100, ">", "Louder");
    int x0 = 60, w = VIEW_W - 120;
    fill(x0, 258, w, 5, SEL);
    fill(x0, 258, (int)(w * session_progress(&cs.s)), 5, ACCENT);
    footer(cs.heard || cs.auto_at || playing() ? "Play: again \xc2\xb7 Return: menu" : "Play: hear them \xc2\xb7 Return: menu");
}

static void draw_menu(void) {
    static const char *const NAME[] = { "Resume", "Start over", "Leave without saving" };
    header("Calibrate", "Paused", 0);
    for (int i = 0; i < MENU; ++i) list_row(ROW_Y - 40 + i * ROW_H, i == cs.sel, 0, NAME[i], 0, 0);
    footer("Centre: choose \xc2\xb7 Return: resume");
}

static void draw_result(void) {
    char sub[96], val[16];
    preset_t p = { 0 };
    double f[CAL_BANDS], db[CAL_BANDS];
    int left = __builtin_popcount(cs.res.unheard);
    if (left == CAL_BANDS)
        snprintf(sub, sizeof sub, "No differences heard: nothing to correct");
    else if (left > 3)
        snprintf(sub, sizeof sub, "%d bands couldn't be judged: left as they are", left);
    else if (left) { /* "12.5 kHz couldn't be judged: left as it is"; with more, their names */
        size_t n = 0;
        for (int i = 0; i < CAL_BANDS; ++i)
            if (cs.res.unheard >> i & 1)
                n += (size_t)snprintf(sub + n, sizeof sub - n, "%s%.*s", n ? ", " : "",
                                      (int)strcspn(CAL_NAME[i], " "), CAL_NAME[i]);
        snprintf(sub + n, sizeof sub - n, " kHz couldn't be judged: left as %s", left > 1 ? "they are" : "it is");
    } else if (cs.have_prev)
        snprintf(sub, sizeof sub, "Within %.1f dB of the calibration before", calib_diff(&cs.res, &cs.prev));
    else
        snprintf(sub, sizeof sub, "Your first calibration");
    header("Calibrated", sub, 0);
    calib_bands(&cs.res, cs.res.strength, &p, 0);
    for (int i = 0; i < CAL_BANDS; ++i) f[i] = CAL_FC[i], db[i] = cs.res.corr[i] * cs.res.strength / 100;
    curve(&p, 0, f, db, CAL_BANDS);
    bar_t b = { 0, 100, 0, cs.res.strength };
    snprintf(val, sizeof val, "%d%%", cs.res.strength);
    list_row(ROW_Y, cs.sel == R_STRENGTH, cs.taken, "Strength", val, &b);
    list_row(ROW_Y + R_APPLY * ROW_H, cs.sel == R_APPLY, 0, "Apply to Pod's EQ",
             cs.apply.state == EQ_WAITING ? "Applying\xe2\x80\xa6" : 0, 0);
    list_row(ROW_Y + R_DONE * ROW_H, cs.sel == R_DONE, 0, "Done", 0, 0);
    list_row(ROW_Y + R_DISCARD * ROW_H, cs.sel == R_DISCARD, 0, "Discard this calibration", 0, 0);
    static const char *const SAVED[] = { "Saved, but not on Pod's EQ yet.", "Apply puts it there, with your Tuning sliders." };
    static const char *const ON[] = { "On Pod's EQ now,", "with your Tuning sliders." };
    const char *const UNSAVED[] = { unsaved_msg(), "Done tries again." };
    para(ROW_Y + RESULT * ROW_H + 8, cs.applied ? ON : cs.res.saved ? SAVED : UNSAVED, 2, 15, HINT);
    footer(cs.taken ? "Wheel: adjust \xc2\xb7 Centre: done" : "Centre: choose \xc2\xb7 Return: done");
}

static void draw(void) {
    fill(0, 0, VIEW_W, VIEW_H, BG);
    switch (cs.st) {
    case ST_INTRO: draw_intro(); break;
    case ST_TEST: draw_test(); break;
    case ST_MENU: draw_menu(); break;
    case ST_RESULT: draw_result(); break;
    default: header("Calibrate", cs.note, 1); footer("Return: leave");
    }
    if (cs.volume >= 0 && mono_ms() < cs.volume_until) volume_box(cs.volume);
    if (cs.toast[0]) popup(cs.toast);
    screen_show();
    cs.dirty = 0;
}

/* ---- Input --------------------------------------------------------------------------------- */

static void volume_step(int d) {
    char t[8];
    if (cs.volume < 0 || !cs.sounding) return;
    int v = cs.volume + d;
    v = v < 0 ? 0 : v > 100 ? 100 : v;
    snprintf(t, sizeof t, "%d\n", v);
    volume_ask(t);
    cs.volume_until = mono_ms() + VOLUME_MS, cs.dirty = 1; /* the box at once; its level as Pod answers */
}

/* The calibration at its strength when that changed, or when it isn't on the card yet (a fresh save
 * retried); never one Discard took. */
static void strength_save(void) {
    if (cs.discarded || !(cs.strength_changed || !cs.res.saved)) return;
    if (calib_save(&cs.res, 0)) cs.strength_changed = 0, cs.dirty = 1;
}

/* Done or Return on the result: a calibration not on the card is said first; the next press tries
 * again, then leaves whatever the outcome */
static void leave_result(void) {
    strength_save();
    if (cs.res.saved || cs.warned) quit = 1;
    else {
        char t[160];
        snprintf(t, sizeof t, "%s\nPress again to leave without it", unsaved_msg());
        toast(t), cs.warned = 1;
    }
}

/* Apply: the calibration at its strength, then the profile's Tuning sliders, as the page's
 * Apply sends; Q2 Pod's answer comes in the run's loop. */
static void apply(void) {
    char text[4096];
    double v[SLIDERS];
    if (cs.apply.state == EQ_WAITING) return;
    strength_save();
    tuning_load(v);
    if (!profile_text(&cs.res, v, text, sizeof text) || !eq_apply(&cs.apply, text)) toast("Couldn't ask Q2 Pod");
    else LOG("calibrate: applying at %d%%", cs.res.strength);
}

static void answer(int ans) {
    static const char *const SAID[] = { "quieter", "same", "louder" };
    if (!cs.heard) return toast(playing() ? "Wait for the test sound" : "Press Play/Pause to hear them first");
    int c = cs.s.cur;
    double level = cs.s.c[c].level;
    int done = session_answer(&cs.s, ans);
    LOG("calibrate: %s against %s at %g dB: %s", CAL_NAME[CAL_CMP[c].test],
        CAL_CMP[c].against < 0 ? "1 kHz" : CAL_NAME[CAL_CMP[c].against], level, SAID[ans]);
    cs.heard = 0, cs.kind = 0;
    if (done) finish();
    else cs.auto_at = mono_ms() + AUTO_MS;
    cs.dirty = 1;
}

static void centre(void) {
    switch (cs.st) {
    case ST_INTRO:
        if (!cs.sounding) break;
        if (cs.sel == I_REF) {
            play(T_REF);
            break;
        }
        if (card_full()) { /* five minutes of answers that couldn't be saved: not started */
            toast("The card is full: free some space first");
            LOG("calibrate: not started: the card is full");
            break;
        }
        fill(0, 0, VIEW_W, VIEW_H, BG), header("Calibrate", "Preparing\xe2\x80\xa6", 0), screen_show();
        if (!bands_make()) {
            snprintf(cs.note, sizeof cs.note, "Out of memory"), cs.st = ST_FAIL, sound_end();
            break;
        }
        session_begin();
        break;
    case ST_TEST:
        answer(ANS_SAME);
        break;
    case ST_MENU:
        if (cs.sel == M_RESUME) cs.st = ST_TEST;
        else if (cs.sel == M_RESTART) LOG("calibrate: started over"), session_begin();
        else LOG("calibrate: left after %d answers", cs.s.answers), quit = 1;
        break;
    case ST_RESULT:
        if (cs.sel == R_STRENGTH) {
            if (cs.taken) strength_save();
            cs.taken = !cs.taken;
        } else if (cs.sel == R_APPLY)
            apply();
        else if (cs.sel == R_DONE)
            leave_result();
        else
            calib_discard(&cs.res), cs.discarded = 1, quit = 1;
        break;
    }
    cs.dirty = 1;
}

static void back(void) {
    switch (cs.st) {
    case ST_TEST: cs.st = ST_MENU, cs.sel = M_RESUME, tones.quiet = 1, cs.kind = 0, cs.heard = 0, cs.auto_at = 0; break;
    case ST_MENU: cs.st = ST_TEST; break;
    case ST_RESULT:
        if (cs.taken) cs.taken = 0, strength_save();
        else leave_result();
        break;
    default: quit = 1;
    }
    cs.dirty = 1;
}

static void wheel(int n) {
    int rows = cs.st == ST_INTRO ? INTRO : cs.st == ST_MENU ? MENU : cs.st == ST_RESULT ? RESULT : 0;
    if (cs.st == ST_RESULT && cs.taken) {
        int v = cs.res.strength + n * STRENGTH_STEP;
        v = v < 0 ? 0 : v > 100 ? 100 : v;
        if (v != cs.res.strength) cs.res.strength = v, cs.strength_changed = 1, cs.applied = 0;
    } else if (rows)
        cs.sel = cs.sel + n < 0 ? 0 : cs.sel + n >= rows ? rows - 1 : cs.sel + n;
    cs.dirty = 1;
}

static void input(const event_t *e) {
    if (e->kind == 'w') {
        int n = wheel_steps(e->a);
        if (n) wheel(n);
    } else if (e->kind == 'v') {
        if (cs.volume >= 0 && e->a != cs.volume) cs.volume_until = mono_ms() + VOLUME_MS;
        if (cs.volume0 < 0) cs.volume0 = e->a; /* the answer to the first ask: the level before */
        cs.volume = e->a, cs.dirty = 1;
        preview_gain(e->b);
    } else if (e->kind == 'k' && e->act == 'u') { /* on the release, as Q2 Pod asks */
        switch (e->a) {
        case KEY_CENTRE: centre(); break;
        case KEY_RETURN: back(); break;
        case KEY_PLAY:
            if (cs.st == ST_TEST && !playing()) cs.auto_at = 0, play(T_PAIR);
            else if (cs.st == ST_INTRO && cs.sounding && !playing()) play(T_REF);
            break;
        case KEY_PREV:
        case KEY_NEXT:
            if (cs.st == ST_INTRO) volume_step(e->a == KEY_NEXT ? VOL_STEP : -VOL_STEP);
            else if (cs.st == ST_TEST) answer(e->a == KEY_NEXT ? ANS_LOUDER : ANS_QUIETER);
            break;
        }
    }
}

/* ---- The run ------------------------------------------------------------------------------- */

int calibrate_main(int argc, char **argv) {
    struct sigaction sa = { .sa_handler = on_term }; /* no SA_RESTART: a TERM ends the wait */
    sigaction(SIGTERM, &sa, 0), sigaction(SIGINT, &sa, 0);
    signal(SIGPIPE, SIG_IGN);
    (void)argc, (void)argv;
    LOG("calibrate: start");
    run_hold(); /* the server keeps going while the page is silent */
    memset(&cs, 0, sizeof cs);
    cs.volume = cs.volume0 = -1, tones.band = -1;
    if (!screen_open()) return 1;
    if (!font_open()) LOG("calibrate: no font: the screen has no text");
    theme_init();
    cs.st = ST_INTRO; /* without the sound yet: no rows */
    snprintf(cs.note, sizeof cs.note, "Starting\xe2\x80\xa6");
    draw();
    cs.st = sound_begin() ? ST_INTRO : ST_FAIL;
    if (cs.st == ST_FAIL) LOG("calibrate: %s", cs.note);
    cs.dirty = 1;
    long long last = mono_ms();
    int drawn = P_OVER, boxed = 0; /* the phase and the volume box as last drawn */
    while (!quit) {
        event_t e;
        if (cs.auto_at && mono_ms() >= cs.auto_at) {
            cs.auto_at = 0;
            if (cs.st == ST_TEST && !playing()) play(T_PAIR);
        }
        if (cs.st == ST_TEST && cs.kind == T_PAIR && !cs.heard && !playing()) cs.heard = 1, cs.dirty = 1;
        int next, at = phase(&next), box = mono_ms() < cs.volume_until;
        if (cs.dirty || at != drawn || box != boxed) draw(), drawn = at, boxed = box;
        at = phase(&next); /* again: drawing takes a while */
        int wait = cs.toast[0] || cs.apply.state == EQ_WAITING ? 100 : 1000;
        if (at != drawn) wait = 1;
        else if (next > 0) wait = (int)fmin(wait, next);
        if (box) wait = (int)fmax(1, fmin(wait, cs.volume_until - mono_ms()));
        if (cs.auto_at) wait = (int)fmax(1, fmin(wait, cs.auto_at - mono_ms()));
        if (screen_wait(wait, &e)) input(&e), last = mono_ms();
        if (cs.apply.state == EQ_WAITING) {
            int st = eq_poll(&cs.apply);
            if (st == EQ_OK) {
                prof_t prof;
                char t[160];
                profile_active(&prof);
                snprintf(t, sizeof t, "Applied %s%s", prof.name,
                         cs.apply.backed_up ? "\nOld EQ saved: EQ/before_attune.txt" : " to Pod's EQ");
                cs.applied = 1, toast(t);
            } else if (st == EQ_ERROR) {
                char t[160];
                snprintf(t, sizeof t, "Pod's EQ: %s", cs.apply.why);
                toast(t);
            } else if (st == EQ_TIMEOUT)
                toast("Q2 Pod didn't answer");
            if (st != EQ_WAITING) cs.dirty = 1;
        }
        if (cs.toast[0] && mono_ms() > cs.toast_until) cs.toast[0] = 0, cs.dirty = 1;
        if (cs.sounding && *preview_error()) {
            snprintf(cs.note, sizeof cs.note, "%s", preview_error());
            sound_end(), cs.st = ST_FAIL, cs.dirty = 1;
        }
        if (mono_ms() - last > IDLE_MS) LOG("calibrate: idle, leaving"), quit = 1;
    }
    if (cs.st == ST_RESULT) strength_save();
    sound_end();
    eq_finish(&cs.apply);
    free(cs.apply.text), free(cs.apply.pending);
    free(tones.ref);
    for (int i = 0; i < CAL_BANDS; ++i) free(tones.test[i]);
    screen_close();
    LOG("calibrate: end");
    return 0;
}
