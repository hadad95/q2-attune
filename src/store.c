/* Attune's state on the card: Tuning's slider values in app_dir/tuning.txt ("key=value" a line, dB),
 * the calibration in app_dir/calib.txt (its answers and strength; the filters are fitted again
 * from the answers when it is read) with the one before it in calib.txt.1, and the preset of
 * both exported to the card's EQ folder, where Q2 Pod's EQ page imports from.
 * ponytail: one profile, named "Default", until phase 4's profiles (PLAN.md). */
#include "attune.h"
#include "calib.h"
#include "dsp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <math.h>
#include <time.h>
#include <unistd.h>

#define TUNING_FILE "tuning.txt"
#define PROFILE "Default"

void tuning_load(double v[SLIDERS]) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/" TUNING_FILE, app_dir);
    char *s = file_get(path, 0);
    memset(v, 0, sizeof(double) * SLIDERS);
    for (char *line = s, *next; line && *line; line = next) {
        next = line + strcspn(line, "\n");
        if (*next) *next++ = 0;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        for (int i = 0; i < SLIDERS; ++i)
            if (!strcmp(line, SLIDER[i].key)) v[i] = slider_clamp(i, strtod(eq + 1, 0));
    }
    free(s);
}

int tuning_save(const double v[SLIDERS]) {
    char path[PATH_N], text[512];
    size_t n = 0;
    for (int i = 0; i < SLIDERS; ++i)
        n += (size_t)snprintf(text + n, sizeof text - n, "%s=%g\n", SLIDER[i].key, v[i]);
    snprintf(path, sizeof path, "%s/" TUNING_FILE, app_dir);
    int ok = file_put(path, text, n, 1);
    if (!ok) LOG("store: can't write %s", path);
    return ok;
}

int tuning_flat(const double v[SLIDERS]) {
    for (int i = 0; i < SLIDERS; ++i)
        if (v[i]) return 0;
    return 1;
}

/* ---- The preview song: app_dir/preview.txt, its path on the card ------------------------- */

#define PREVIEW_FILE "preview.txt"

int preview_song(char *out, size_t n) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/" PREVIEW_FILE, app_dir);
    char *s = file_get(path, 0);
    if (s) s[strcspn(s, "\n")] = 0;
    int ok = s && *s && strlen(s) < n;
    snprintf(out, n, "%s", ok ? s : "");
    free(s);
    return ok;
}

int preview_song_set(const char *song) {
    char path[PATH_N], text[PATH_N + 1];
    snprintf(path, sizeof path, "%s/" PREVIEW_FILE, app_dir);
    int n = snprintf(text, sizeof text, "%s\n", song);
    int ok = n > 0 && n < (int)sizeof text && file_put(path, text, (size_t)n, 1);
    LOG("store: preview song %s%s", ok ? "" : "not saved: ", song);
    return ok;
}

void song_name(const char *path, char *out, size_t n) {
    const char *b = strrchr(path, '/');
    b = b ? b + 1 : path;
    const char *dot = strrchr(b, '.');
    size_t len = dot && dot > b ? (size_t)(dot - b) : strlen(b);
    snprintf(out, n, "%.*s", (int)len, b);
}

int song_file(const char *name) {
    static const char *const EXT[] = { "flac", "mp3", "wav", "m4a", "aac", "ogg", "oga", "opus",
                                       "ape", "wv", "aif", "aiff", "alac", "wma", "mp2" };
    const char *dot = strrchr(name, '.');
    if (!dot || name[0] == '.') return 0;
    for (size_t i = 0; i < sizeof EXT / sizeof *EXT; ++i)
        if (!strcasecmp(dot + 1, EXT[i])) return 1;
    return 0;
}

void card_root(char *out, size_t n) {
    /* the card's root is the app folder's parent: /mnt/mmc/.attune -> /mnt/mmc */
    snprintf(out, n, "%s", app_dir);
    char *slash = strrchr(out, '/');
    if (slash && slash != out) *slash = 0;
}

/* ---- The calibration ----------------------------------------------------------------------- */

#define CALIB_FILE "calib.txt"

static int calib_read(calib_t *c, const char *name) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/%s", app_dir, name);
    char *s = file_get(path, 0);
    int bands = 0;
    memset(c, 0, sizeof *c);
    c->strength = 50;
    for (char *line = s, *next; line && *line; line = next) {
        next = line + strcspn(line, "\n");
        if (*next) *next++ = 0;
        char *v = strchr(line, '=');
        if (!v) continue;
        *v++ = 0;
        if (!strcmp(line, "date")) snprintf(c->date, sizeof c->date, "%s", v);
        else if (!strcmp(line, "strength")) c->strength = atoi(v);
        else if (!strncmp(line, "match", 5)) {
            double hz = strtod(line + 5, 0), m = strtod(v, 0);
            for (int i = 0; i < CAL_BANDS; ++i)
                if (fabs(hz - CAL_FC[i]) < CAL_FC[i] * 0.05)
                    c->match[i] = m < CAL_MIN ? CAL_MIN : m > CAL_MAX ? CAL_MAX : m, bands |= 1 << i;
        }
    }
    free(s);
    if (c->strength < 0 || c->strength > 100) c->strength = 50;
    c->strength = c->strength / STRENGTH_STEP * STRENGTH_STEP;
    if (bands != (1 << CAL_BANDS) - 1) return memset(c, 0, sizeof *c), 0; /* none, or not whole */
    c->have = 1;
    calib_fit(c);
    return 1;
}

int calib_load(calib_t *c) { return calib_read(c, CALIB_FILE); }
int calib_load_prev(calib_t *c) { return calib_read(c, CALIB_FILE ".1"); }

int calib_save(calib_t *c, int fresh) {
    char path[PATH_N], old[PATH_N + 4], text[1024];
    snprintf(path, sizeof path, "%s/" CALIB_FILE, app_dir);
    snprintf(old, sizeof old, "%s.1", path);
    if (fresh) {
        time_t now = time(0);
        strftime(c->date, sizeof c->date, "%Y-%m-%d %H:%M", localtime(&now));
        rename(path, old); /* the one before, for comparing and for Discard */
    }
    size_t n = (size_t)snprintf(text, sizeof text, "date=%s\nstrength=%d\n", c->date, c->strength);
    for (int i = 0; i < CAL_BANDS; ++i)
        n += (size_t)snprintf(text + n, sizeof text - n, "match%.0f=%g\n", round(CAL_FC[i]), c->match[i]);
    int ok = file_put(path, text, n, 1);
    if (!ok) LOG("store: can't write %s", path);
    c->have = ok || c->have;
    return ok;
}

int calib_reset(void) {
    char path[PATH_N], old[PATH_N + 4];
    snprintf(path, sizeof path, "%s/" CALIB_FILE, app_dir);
    snprintf(old, sizeof old, "%s.1", path);
    int ok = !rename(path, old); /* kept as the one before, as a session's Discard would find it */
    LOG("store: calibration %s", ok ? "reset, kept as calib.txt.1" : "not reset: none");
    return ok;
}

int calib_discard(void) {
    char path[PATH_N], old[PATH_N + 4];
    snprintf(path, sizeof path, "%s/" CALIB_FILE, app_dir);
    snprintf(old, sizeof old, "%s.1", path);
    int ok = !rename(old, path) || !unlink(path);
    LOG("store: calibration discarded, %s", access(path, 0) ? "none kept" : "the one before back");
    return ok;
}

/* ---- The preset: the calibration at its strength, then Tuning's sliders ------------------------ */

void profile_bands(const calib_t *c, const double v[SLIDERS], preset_t *p, int keep) {
    if (c && c->have) calib_bands(c, c->strength, p, keep);
    tuning_bands(v, p, keep);
}

int profile_text(const calib_t *c, const double v[SLIDERS], char *out, size_t n) {
    preset_t p = { 0 };
    profile_bands(c, v, &p, 0);
    return preset_text(&p, out, n) > 0;
}

const char *export_name(void) { return "Attune - " PROFILE ".txt"; }

int profile_export(const calib_t *c, const double v[SLIDERS]) {
    char dir[PATH_N], path[PATH_N + 64], text[4096];
    /* the card's root is the app folder's parent: /mnt/mmc/.attune -> /mnt/mmc/EQ */
    snprintf(dir, sizeof dir - 3, "%s", app_dir);
    char *slash = strrchr(dir, '/');
    strcpy(slash ? slash : dir + strlen(dir), "/EQ");
    mkdir(dir, 0755);
    snprintf(path, sizeof path, "%s/%s", dir, export_name());
    int ok = profile_text(c, v, text, sizeof text) && file_put(path, text, strlen(text), 1);
    LOG("store: %s %s", ok ? "exported" : "can't export", path);
    return ok;
}
