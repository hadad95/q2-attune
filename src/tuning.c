/* Tuning: the full-screen slider editor Q2 Pod runs for the page's Tuning row ($Q2_URI "tuning").
 * The wheel moves between rows; Centre takes a slider, the wheel then steps it 0.5 dB, and Centre
 * or Return lets it go. Return on a row leaves. While it runs it has the sound and plays the
 * preview song chosen on the page, from its start and round again, through the sliders' filters
 * (sound.c); Pod's music is paused first, and stays paused where it was after Tuning. Nothing
 * reaches Pod's EQ until Apply. Play/Pause pauses the preview, the side buttons set the volume. With a calibration, its Strength is the
 * first row and the filters are the calibration's and the sliders' together. */
#include "attune.h"
#include "screen.h"
#include "sound.h"
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define IDLE_MS (10 * 60000) /* untouched this long, Tuning leaves (it has the sound, so Q2 Pod's
                              * own two-minute close doesn't apply) */
#define TOAST_MS 2500
#define VOL_STEP 2
#define VOLUME_MS 1500 /* the volume box stays this long after a change */

/* the rows: [Calibration], the sliders, then these */
enum { A_COMPARE, A_APPLY, A_SAVE, A_RESET, ACTIONS };

static volatile sig_atomic_t quit;
static void on_term(int sig) {
    (void)sig;
    quit = 1;
}

static calib_t cal;

static struct {
    double v[SLIDERS];
    int sel, top, taken, bypass, dirty, changed, cal_changed;
    int base, rows; /* base: 1 when the Calibration row comes first */
    int previewing, paused, volume; /* volume: Q2 Pod's level, -1 unknown */
    int holding, no_song; /* the sound held; no preview song to play (chosen on the page) */
    char song[300], note[128], toast[128];
    long long toast_until, volume_until;
    eq_t apply;
} vs;

static void toast(const char *msg) {
    snprintf(vs.toast, sizeof vs.toast, "%s", msg);
    vs.toast_until = mono_ms() + TOAST_MS + 50 * (strlen(msg) > 40 ? (long long)strlen(msg) - 40 : 0), vs.dirty = 1;
}

/* ---- The filters ------------------------------------------------------------------------------- */

static void chain_update(void) {
    double zero[SLIDERS] = { 0 };
    preset_t p = { 0 };
    chain_t c;
    calib_t off = cal;
    off.strength = 0;
    profile_bands(vs.bypass ? &off : &cal, vs.bypass ? zero : vs.v, &p, 1);
    chain_make(&p, PREVIEW_RATE, &c);
    if (vs.bypass) c.g = 1; /* off is Pod's EQ off: no preamp either */
    preview_chain(&c);
}

/* row r's slider, -1 none; the Calibration row is -2 */
static int slider_of(int r) {
    if (vs.base && r == 0) return -2;
    r -= vs.base;
    return r < SLIDERS ? r : -1;
}
static int action_of(int r) { return r - vs.base - SLIDERS; }

/* ---- Drawing ------------------------------------------------------------------------------------ */

static void draw_row(int r, int y) {
    int sel = r == vs.sel, taken = sel && vs.taken, k = slider_of(r);
    char val[32] = "";
    if (k == -2) {
        bar_t b = { 0, 100, 0, cal.strength };
        snprintf(val, sizeof val, "%d%%", cal.strength);
        list_row(y, sel, taken, "Calibration", val, &b);
    } else if (k >= 0) {
        const slider_t *s = &SLIDER[k];
        bar_t b = { s->min, s->max, 0, vs.v[k] };
        db_text(vs.v[k], val, sizeof val);
        list_row(y, sel, taken, s->name, val, &b);
    } else {
        static const char *const NAME[] = { "EQ preview", "Apply to Pod's EQ", "Save to EQ folder",
                                            "Reset all sliders" };
        int a = action_of(r);
        if (a == A_COMPARE) snprintf(val, sizeof val, "%s", vs.bypass ? "Off" : "On");
        if (a == A_APPLY && vs.apply.state == EQ_WAITING) snprintf(val, sizeof val, "Applying\xe2\x80\xa6");
        list_row(y, sel, 0, NAME[a], val, 0);
    }
}

static void draw(void) {
    char line[300];
    preset_t p = { 0 };
    fill(0, 0, VIEW_W, VIEW_H, BG);
    const char *sub = *preview_error() ? preview_error()
                      : vs.previewing   ? (snprintf(line, sizeof line, "%s%s", vs.paused ? "Paused: " : "",
                                                    vs.song), line)
                                        : vs.note;
    header("Tuning", sub, 0);
    profile_bands(&cal, vs.v, &p, 0);
    curve(&p, vs.bypass, 0, 0, 0);
    for (int i = 0; i < VISIBLE && vs.top + i < vs.rows; ++i) draw_row(vs.top + i, ROW_Y + i * ROW_H);
    footer(vs.taken ? "Wheel: adjust \xc2\xb7 Centre: done"
           : slider_of(vs.sel) != -1 ? "Centre: adjust \xc2\xb7 Return: leave"
                                      : "Centre: choose \xc2\xb7 Return: leave");
    if (vs.volume >= 0 && mono_ms() < vs.volume_until) volume_box(vs.volume);
    if (vs.toast[0]) popup(vs.toast);
    screen_show();
    vs.dirty = 0;
}

/* ---- Input -------------------------------------------------------------------------------------- */

static void select_row(int r) {
    vs.sel = r < 0 ? 0 : r >= vs.rows ? vs.rows - 1 : r;
    if (vs.sel < vs.top) vs.top = vs.sel;
    if (vs.sel >= vs.top + VISIBLE) vs.top = vs.sel - VISIBLE + 1;
    vs.dirty = 1;
}

static void save_changes(void) {
    int failed = 0;
    if (vs.changed) tuning_save(vs.v) ? (void)(vs.changed = 0) : (void)(failed = 1);
    if (vs.cal_changed) calib_save(&cal, 0) ? (void)(vs.cal_changed = 0) : (void)(failed = 1);
    if (failed) toast(card_full() ? "Not saved: the card is full" : "Not saved: couldn't write to the card");
}

static void let_go(void) {
    vs.taken = 0, vs.dirty = 1;
    save_changes();
}

static void press(void) {
    char text[4096];
    if (slider_of(vs.sel) != -1) {
        if (vs.taken) let_go();
        else vs.taken = 1;
        vs.dirty = 1;
        return;
    }
    switch (action_of(vs.sel)) {
    case A_COMPARE:
        vs.bypass = !vs.bypass, chain_update();
        break;
    case A_APPLY:
        if (vs.apply.state == EQ_WAITING) break;
        if (!profile_text(&cal, vs.v, text, sizeof text) || !eq_apply(&vs.apply, text)) toast("Couldn't ask Q2 Pod");
        save_changes();
        break;
    case A_SAVE:
        if (profile_export(&cal, vs.v))
            snprintf(text, sizeof text, "Saved %s", export_name()), toast(text);
        else
            toast(card_full() ? "The card is full: free some space" : "Couldn't write to the card's EQ folder");
        break;
    case A_RESET:
        memset(vs.v, 0, sizeof vs.v), vs.changed = 1, chain_update(), let_go();
        toast("All sliders at 0 dB");
        break;
    }
    vs.dirty = 1;
}

static void volume_step(int d) {
    char t[8];
    if (vs.volume < 0 || !vs.previewing) return;
    int v = vs.volume + d;
    v = v < 0 ? 0 : v > 100 ? 100 : v;
    snprintf(t, sizeof t, "%d\n", v);
    volume_ask(t);
    vs.volume_until = mono_ms() + VOLUME_MS, vs.dirty = 1; /* the box at once; its level as Pod answers */
}

static void input(const event_t *e) {
    if (e->kind == 'w') {
        int n = wheel_steps(e->a);
        if (!n) return;
        int k = slider_of(vs.sel);
        if (vs.taken && k == -2) {
            int v = cal.strength + n * STRENGTH_STEP;
            v = v < 0 ? 0 : v > 100 ? 100 : v;
            if (v != cal.strength) cal.strength = v, vs.cal_changed = 1, chain_update(), vs.dirty = 1;
        } else if (vs.taken && k >= 0) {
            double v = slider_clamp(k, vs.v[k] + n * SLIDER_STEP);
            if (v != vs.v[k]) vs.v[k] = v, vs.changed = 1, chain_update(), vs.dirty = 1;
        } else
            select_row(vs.sel + n);
    } else if (e->kind == 'v') {
        if (vs.volume >= 0 && e->a != vs.volume) vs.volume_until = mono_ms() + VOLUME_MS;
        vs.volume = e->a, vs.dirty = 1;
        preview_gain(e->b);
    } else if (e->kind == 'k' && e->act == 'u') { /* on the release, as Q2 Pod asks */
        switch (e->a) {
        case KEY_CENTRE: press(); break;
        case KEY_RETURN:
            if (vs.taken) let_go();
            else quit = 1;
            break;
        case KEY_PLAY:
            if (vs.previewing) vs.paused = !vs.paused, preview_pause(vs.paused), vs.dirty = 1;
            else if (vs.no_song) toast("No preview song yet\nLeave Tuning, then choose one in Attune's Preview song row");
            break;
        case KEY_PREV: volume_step(-VOL_STEP); break;
        case KEY_NEXT: volume_step(VOL_STEP); break;
        }
    }
}

/* ---- The run ------------------------------------------------------------------------------------ */

/* The sound, held even without a song to play: Play/Pause and < > then come to Tuning rather than
 * to Pod's player, which would start the music unfiltered; Pod's music waits, paused. */
static int hold_sound(void) {
    if (vs.holding) return 1;
    player_pause(); /* so the music waits, paused, when the sound goes back */
    return vs.holding = sound_take();
}

static void preview_begin(void) {
    char path[PATH_N], name[256], title[256];
    double at = 0, end = 0;
    int current = 0; /* the song that was playing, no preview song being chosen */
    if (!has_cap("audio2")) {
        snprintf(vs.note, sizeof vs.note, "No preview: needs Q2 Pod 2.0.0 or later");
        return;
    }
    if (!preview_song(path, sizeof path)) {
        /* none chosen: the song that was playing, from where it was, within its track */
        if (!has_cap("player") || !playing_song(path, sizeof path, title, sizeof title, &at, &end)) {
            snprintf(vs.note, sizeof vs.note, "No preview song: choose one in Preview song");
            vs.no_song = 1, hold_sound();
            return;
        }
        current = 1;
        LOG("tuning: no preview song: the one playing, %s, from %.0f s", path, at);
    }
    if (access(path, R_OK)) {
        snprintf(vs.note, sizeof vs.note, "No preview: the preview song isn't on the card");
        LOG("tuning: no preview: %s is gone", path);
        vs.no_song = 1, hold_sound();
        return;
    }
    song_name(path, name, sizeof name);
    snprintf(vs.song, sizeof vs.song, "%s", current && *title ? title : name);
    snprintf(vs.note, sizeof vs.note, "Starting the preview\xe2\x80\xa6");
    draw();
    if (!hold_sound()) {
        snprintf(vs.note, sizeof vs.note, "No preview: Q2 Pod kept the sound");
        return;
    }
    if (!preview_start(path, at, end)) {
        snprintf(vs.note, sizeof vs.note, "No preview: %s", *preview_error() ? preview_error() : "it couldn't start");
        preview_stop();
        return;
    }
    vs.previewing = 1;
    if (current) toast("Tuning with the song that was playing\nNo preview song is chosen");
    if (has_cap("volume") && screen_input_ok()) volume_ask("?\n");
}

int tuning_main(int argc, char **argv) {
    struct sigaction sa = { .sa_handler = on_term }; /* no SA_RESTART: a TERM ends the wait */
    sigaction(SIGTERM, &sa, 0), sigaction(SIGINT, &sa, 0);
    signal(SIGPIPE, SIG_IGN);
    LOG("tuning: start, %d argument%s%s%s", argc - 1, argc == 2 ? "" : "s", argc > 1 ? ": " : "",
        argc > 1 ? argv[1] : "");
    run_hold(); /* the server keeps going while the page is silent */
    memset(&vs, 0, sizeof vs);
    vs.volume = -1;
    tuning_load(vs.v);
    calib_load(&cal);
    vs.base = cal.have, vs.rows = vs.base + SLIDERS + ACTIONS;
    if (!screen_open()) return 1;
    if (!font_open()) LOG("tuning: no font: the screen has no text");
    theme_init();
    chain_update();
    preview_begin();
    chain_update();
    vs.dirty = 1;
    long long last = mono_ms();
    while (!quit) {
        event_t e;
        int boxed = mono_ms() < vs.volume_until + 100; /* drawn till it goes, then once more */
        if (vs.dirty || boxed) draw();
        if (screen_wait(vs.apply.state == EQ_WAITING || vs.toast[0] || boxed ? 100 : 1000, &e))
            input(&e), last = mono_ms();
        if (vs.apply.state == EQ_WAITING) {
            int st = eq_poll(&vs.apply);
            if (st == EQ_OK) {
                prof_t prof;
                char t[160];
                profile_active(&prof);
                snprintf(t, sizeof t, "Applied %s%s", prof.name,
                         vs.apply.backed_up ? "\nOld EQ saved: EQ/before_attune.txt" : " to Pod's EQ");
                toast(t);
            }
            else if (st == EQ_ERROR) {
                char t[160];
                snprintf(t, sizeof t, "Pod's EQ: %s", vs.apply.why);
                toast(t);
            } else if (st == EQ_TIMEOUT)
                toast("Q2 Pod didn't answer");
        }
        if (vs.toast[0] && mono_ms() > vs.toast_until) vs.toast[0] = 0, vs.dirty = 1;
        if (mono_ms() - last > IDLE_MS) LOG("tuning: idle, leaving"), quit = 1;
    }
    save_changes();
    preview_stop(), eq_finish(&vs.apply), sound_give();
    free(vs.apply.text), free(vs.apply.pending);
    /* the last frame stays on screen until Q2 Pod draws its page again */
    screen_close();
    LOG("tuning: end");
    return 0;
}
