/* Voice: the full-screen slider editor Q2 Pod runs for the page's Voice row ($Q2_URI "voice").
 * The wheel moves between rows; Centre takes a slider, the wheel then steps it 0.5 dB, and Centre
 * or Return lets it go. Return on a row leaves. While it runs it has the sound and plays the song
 * Pod was playing, from where it was, through the sliders' filters (sound.c); nothing reaches
 * Pod's EQ until Apply, and leaving gives the sound back, the music on from its place. Play/Pause
 * pauses the preview, the side buttons set the volume. */
#include "attune.h"
#include "screen.h"
#include "sound.h"
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define IDLE_MS (10 * 60000) /* untouched this long, Voice leaves (it has the sound, so Q2 Pod's
                              * own two-minute close doesn't apply) */
#define TOAST_MS 2500
#define VOL_STEP 2

enum { R_COMPARE = SLIDERS, R_APPLY, R_SAVE, R_RESET, ROWS };

/* colours */
#define BG 0x000000
#define TEXT 0xffffff
#define DIM 0x8c8c8c
#define HINT 0xb4b4b4 /* the footer: brighter than DIM, small as it is */
#define GRID 0x262626
#define AXIS 0x4a4a4a
#define SEL 0x2a2a2a
#define ACCENT 0x2f80ed

#define ROW_Y 124 /* the list: VISIBLE rows of ROW_H from here, then the hint line, which the
                   * glass's corners leave room for only in the middle */
#define ROW_H 28
#define VISIBLE 6
#define HINT_Y (ROW_Y + VISIBLE * ROW_H + 4)
#define CURVE_Y 46
#define CURVE_H 72
#define CURVE_DB 12.0 /* the curve's top and bottom */

static volatile sig_atomic_t quit;
static void on_term(int sig) {
    (void)sig;
    quit = 1;
}

static struct {
    double v[SLIDERS];
    int sel, top, taken, bypass, dirty, changed;
    int previewing, paused, volume; /* volume: Q2 Pod's level, -1 unknown */
    char song[300], note[128], toast[128];
    long long toast_until;
    eq_t apply;
} vs;

static void toast(const char *msg) {
    snprintf(vs.toast, sizeof vs.toast, "%s", msg);
    vs.toast_until = mono_ms() + TOAST_MS, vs.dirty = 1;
}

/* ---- Q2 Pod's player state (player=1): the song to preview, and where it was ---------------- */

typedef struct {
    char path[PATH_N], title[256], artist[256], status[16];
    double sec, cuestart, cueend; /* seconds */
} now_t;

static int now_read(now_t *n) {
    char path[PATH_N], *s;
    memset(n, 0, sizeof *n);
    snprintf(path, sizeof path, "%s/q2-player", tmp_dir);
    if (!(s = file_get(path, 0))) return 0;
    for (char *l = s, *next; *l; l = next) {
        next = l + strcspn(l, "\n");
        if (*next) *next++ = 0;
        char *v = strchr(l, '=');
        if (!v) continue;
        *v++ = 0;
        if (!strcmp(l, "path")) snprintf(n->path, sizeof n->path, "%s", v);
        else if (!strcmp(l, "title")) snprintf(n->title, sizeof n->title, "%s", v);
        else if (!strcmp(l, "artist")) snprintf(n->artist, sizeof n->artist, "%s", v);
        else if (!strcmp(l, "status")) snprintf(n->status, sizeof n->status, "%s", v);
        else if (!strcmp(l, "sec")) n->sec = strtod(v, 0);
        else if (!strcmp(l, "cuestart")) n->cuestart = strtod(v, 0) / 1000;
        else if (!strcmp(l, "cueend")) n->cueend = strtod(v, 0) / 1000;
    }
    free(s);
    return 1;
}

/* ---- The filters ------------------------------------------------------------------------------- */

static void chain_update(void) {
    double zero[SLIDERS] = { 0 };
    preset_t p = { 0 };
    chain_t c;
    voice_bands(vs.bypass ? zero : vs.v, &p, 1);
    chain_make(&p, PREVIEW_RATE, &c);
    if (vs.bypass) c.g = 1; /* off is Pod's EQ off: no preamp either */
    preview_chain(&c);
}

static void volume_ask(const char *text) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/q2-attune.volume", tmp_dir);
    file_put(path, text, strlen(text), 0);
}

/* ---- Drawing ------------------------------------------------------------------------------------ */

static void centred(int y, const char *s, int px, pix rgb, int w) {
    char fit[300];
    text_fit(s, px, w, fit, sizeof fit);
    text_at((VIEW_W - text_w(fit, px)) / 2, y, fit, px, rgb);
}

static void draw_header(void) {
    char line[300];
    centred(4, "Voice", 18, TEXT, 200);
    const char *sub = vs.toast[0] ? vs.toast
                      : *preview_error() ? preview_error()
                      : vs.previewing   ? (snprintf(line, sizeof line, "%s%s", vs.paused ? "Paused: " : "",
                                                    vs.song), line)
                                        : vs.note;
    centred(26, sub, 13, vs.toast[0] ? TEXT : DIM, 260);
}

static int db_y(double db) {
    if (db > CURVE_DB) db = CURVE_DB;
    if (db < -CURVE_DB) db = -CURVE_DB;
    return CURVE_Y + (int)lround((CURVE_DB - db) / (2 * CURVE_DB) * (CURVE_H - 1));
}

static void draw_curve(void) {
    const int x0 = 34, x1 = VIEW_W - 34, w = x1 - x0;
    static const double F[] = { 100, 1000, 10000 };
    static const char *const L[] = { "100", "1k", "10k" };
    preset_t p = { 0 };
    voice_bands(vs.v, &p, 0);
    for (int db = -12; db <= 12; db += 6) fill(x0, db_y(db), w, 1, db ? GRID : AXIS);
    for (int i = 0; i < 3; ++i) {
        int x = x0 + (int)lround(log10(F[i] / 20) / 3 * (w - 1));
        fill(x, CURVE_Y, 1, CURVE_H, GRID);
        text_at(x + 3, CURVE_Y + CURVE_H - 13, L[i], 11, AXIS);
    }
    pix line = vs.bypass ? DIM : ACCENT;
    int zero = db_y(0), prev = -1;
    for (int x = x0; x < x1; ++x) {
        double f = 20 * pow(1000, (double)(x - x0) / (w - 1));
        int y = db_y(preset_db(&p, f, PREVIEW_RATE));
        if (!vs.bypass) /* a faint fill from the line to 0 dB */
            for (int k = y < zero ? y : zero; k <= (y < zero ? zero : y); ++k) blend_px(x, k, ACCENT, 48);
        int a = prev < 0 ? y : prev, lo = a < y ? a : y, hi = a < y ? y : a;
        fill(x, lo, 1, hi - lo + 1, line);
        fill(x, y + 1, 1, 1, line); /* two pixels thick */
        prev = y;
    }
}

static void value_text(double v, char *out, size_t n) {
    if (!v)
        snprintf(out, n, "0 dB");
    else
        snprintf(out, n, "%s%.1f dB", v > 0 ? "+" : "\xe2\x88\x92", fabs(v));
}

static void draw_row(int r, int y) {
    /* one margin for every row, the corners' at the last row's foot */
    int mid = y + ROW_H / 2, left = 10 + inset(ROW_Y + VISIBLE * ROW_H - 4), right = VIEW_W - left;
    int sel = r == vs.sel, taken = sel && vs.taken;
    char fit[128], val[32] = "";
    if (sel) fill(left - 6, y + 1, right - left + 12, ROW_H - 2, taken ? ACCENT : SEL);
    const char *name = r < SLIDERS      ? SLIDER[r].name
                       : r == R_COMPARE ? "EQ preview"
                       : r == R_APPLY   ? "Apply to Pod's EQ"
                       : r == R_SAVE    ? "Save to EQ folder"
                                        : "Reset all sliders";
    if (r < SLIDERS) {
        const slider_t *s = &SLIDER[r];
        int bx = 180, bw = right - 72 - bx; /* the bar, then the value */
        int zx = bx + (int)lround((0 - s->min) / (s->max - s->min) * bw);
        int vx = bx + (int)lround((vs.v[r] - s->min) / (s->max - s->min) * bw);
        fill(bx, mid, bw, 1, taken ? TEXT : AXIS);
        fill(zx, mid - 4, 1, 9, taken ? TEXT : DIM);
        fill(vx < zx ? vx : zx, mid - 2, abs(vx - zx) + 1, 4, taken ? TEXT : ACCENT);
        fill(vx - 1, mid - 6, 3, 13, TEXT);
        value_text(vs.v[r], val, sizeof val);
        text_at(left, y + 6, text_fit(name, 15, bx - 10 - left, fit, sizeof fit), 15, TEXT);
    } else {
        if (r == R_COMPARE) snprintf(val, sizeof val, "%s", vs.bypass ? "Off" : "On");
        if (r == R_APPLY && vs.apply.state == EQ_WAITING) snprintf(val, sizeof val, "Applying\xe2\x80\xa6");
        text_at(left, y + 6, name, 15, TEXT);
    }
    text_at(right - text_w(val, 14), y + 7, val, 14, taken ? TEXT : DIM);
}

static void draw(void) {
    fill(0, 0, VIEW_W, VIEW_H, BG);
    draw_header();
    draw_curve();
    for (int i = 0; i < VISIBLE && vs.top + i < ROWS; ++i) draw_row(vs.top + i, ROW_Y + i * ROW_H);
    centred(HINT_Y, vs.taken ? "Wheel: adjust \xc2\xb7 Centre: done"
                    : vs.sel < SLIDERS ? "Centre: adjust \xc2\xb7 Return: leave"
                                       : "Centre: choose \xc2\xb7 Return: leave", 12, HINT, 240);
    screen_show();
    vs.dirty = 0;
}

/* ---- Input -------------------------------------------------------------------------------------- */

static void select_row(int r) {
    vs.sel = r < 0 ? 0 : r >= ROWS ? ROWS - 1 : r;
    if (vs.sel < vs.top) vs.top = vs.sel;
    if (vs.sel >= vs.top + VISIBLE) vs.top = vs.sel - VISIBLE + 1;
    vs.dirty = 1;
}

static void let_go(void) {
    vs.taken = 0, vs.dirty = 1;
    if (vs.changed && voice_save(vs.v)) vs.changed = 0;
}

static void press(void) {
    char text[4096];
    switch (vs.sel) {
    case R_COMPARE:
        vs.bypass = !vs.bypass, chain_update();
        break;
    case R_APPLY:
        if (vs.apply.state == EQ_WAITING) break;
        if (!voice_text(vs.v, text, sizeof text) || !eq_send(&vs.apply, text)) toast("Couldn't ask Q2 Pod");
        if (vs.changed && voice_save(vs.v)) vs.changed = 0;
        break;
    case R_SAVE:
        if (voice_export(vs.v))
            snprintf(text, sizeof text, "Saved %s", export_name()), toast(text);
        else
            toast("Couldn't write to the card's EQ folder");
        break;
    case R_RESET:
        memset(vs.v, 0, sizeof vs.v), vs.changed = 1, chain_update(), let_go();
        toast("All sliders at 0 dB");
        break;
    default:
        if (vs.taken) let_go();
        else vs.taken = 1;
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
}

static void input(const event_t *e) {
    if (e->kind == 'w') {
        int n = wheel_steps(e->a);
        if (!n) return;
        if (vs.taken) {
            double v = slider_clamp(vs.sel, vs.v[vs.sel] + n * SLIDER_STEP);
            if (v != vs.v[vs.sel]) vs.v[vs.sel] = v, vs.changed = 1, chain_update(), vs.dirty = 1;
        } else
            select_row(vs.sel + n);
    } else if (e->kind == 'v') {
        if (vs.volume >= 0 && e->a != vs.volume) {
            char t[32];
            snprintf(t, sizeof t, "Volume %d", e->a);
            toast(t);
        }
        vs.volume = e->a;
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
            break;
        case KEY_PREV: volume_step(-VOL_STEP); break;
        case KEY_NEXT: volume_step(VOL_STEP); break;
        }
    }
}

/* ---- The run ------------------------------------------------------------------------------------ */

static void preview_begin(void) {
    now_t n;
    if (!has_cap("player") || !has_cap("audio2") || !now_read(&n)) {
        snprintf(vs.note, sizeof vs.note, "No preview: needs Q2 Pod 2.0.0 or later");
        return;
    }
    int on = !strcmp(n.status, "playing") || !strcmp(n.status, "paused");
    if (!on || strncmp(n.path, "/mnt/mmc/", 9)) {
        snprintf(vs.note, sizeof vs.note, "No preview: play a song from the card first");
        LOG("voice: no preview: status %s, path %s", n.status, *n.path ? "elsewhere" : "none");
        return;
    }
    snprintf(vs.song, sizeof vs.song, "%s%s%s", *n.title ? n.title : n.path, *n.artist ? " \xc2\xb7 " : "",
             n.artist);
    snprintf(vs.note, sizeof vs.note, "Starting the preview\xe2\x80\xa6");
    draw();
    if (!sound_take()) {
        snprintf(vs.note, sizeof vs.note, "No preview: Q2 Pod kept the sound");
        return;
    }
    double from = n.cuestart + (n.sec > 0 ? n.sec : 0);
    if (!preview_start(n.path, from, n.cueend > n.cuestart ? n.cueend : 0)) {
        snprintf(vs.note, sizeof vs.note, "No preview: %s", *preview_error() ? preview_error() : "it couldn't start");
        preview_stop(), sound_give();
        return;
    }
    vs.previewing = 1;
    if (has_cap("volume") && screen_input_ok()) volume_ask("?\n");
}

int voice_main(int argc, char **argv) {
    struct sigaction sa = { .sa_handler = on_term }; /* no SA_RESTART: a TERM ends the wait */
    sigaction(SIGTERM, &sa, 0), sigaction(SIGINT, &sa, 0);
    signal(SIGPIPE, SIG_IGN);
    LOG("voice: start, %d argument%s%s%s", argc - 1, argc == 2 ? "" : "s", argc > 1 ? ": " : "",
        argc > 1 ? argv[1] : "");
    memset(&vs, 0, sizeof vs);
    vs.volume = -1;
    voice_load(vs.v);
    if (!screen_open()) return 1;
    if (!font_open()) LOG("voice: no font: the screen has no text");
    chain_update();
    preview_begin();
    chain_update();
    vs.dirty = 1;
    long long last = mono_ms();
    while (!quit) {
        event_t e;
        if (vs.dirty) draw();
        if (screen_wait(vs.apply.state == EQ_WAITING || vs.toast[0] ? 100 : 1000, &e))
            input(&e), last = mono_ms();
        if (vs.apply.state == EQ_WAITING) {
            int st = eq_poll(&vs.apply);
            if (st == EQ_OK) toast("Applied to Pod's EQ");
            else if (st == EQ_ERROR) {
                char t[160];
                snprintf(t, sizeof t, "Pod's EQ: %s", vs.apply.why);
                toast(t);
            } else if (st == EQ_TIMEOUT)
                toast("Q2 Pod didn't answer");
        }
        if (vs.toast[0] && mono_ms() > vs.toast_until) vs.toast[0] = 0, vs.dirty = 1;
        if (mono_ms() - last > IDLE_MS) LOG("voice: idle, leaving"), quit = 1;
    }
    if (vs.changed) voice_save(vs.v);
    preview_stop(), sound_give();
    free(vs.apply.text);
    /* the last frame stays on screen until Q2 Pod draws its page again */
    screen_close();
    LOG("voice: end");
    return 0;
}
