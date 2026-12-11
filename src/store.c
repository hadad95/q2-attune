/* Attune's state on the card: Voice's slider values in app_dir/voice.txt ("key=value" a line, dB),
 * and the preset exported to the card's EQ folder, where Q2 Pod's EQ page imports from.
 * ponytail: one voicing, named "Default", until phase 4's profiles (PLAN.md). */
#include "attune.h"
#include "dsp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define VOICE_FILE "voice.txt"
#define PROFILE "Default"

void voice_load(double v[SLIDERS]) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/" VOICE_FILE, app_dir);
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

int voice_save(const double v[SLIDERS]) {
    char path[PATH_N], text[512];
    size_t n = 0;
    for (int i = 0; i < SLIDERS; ++i)
        n += (size_t)snprintf(text + n, sizeof text - n, "%s=%g\n", SLIDER[i].key, v[i]);
    snprintf(path, sizeof path, "%s/" VOICE_FILE, app_dir);
    int ok = file_put(path, text, n, 1);
    if (!ok) LOG("store: can't write %s", path);
    return ok;
}

int voice_flat(const double v[SLIDERS]) {
    for (int i = 0; i < SLIDERS; ++i)
        if (v[i]) return 0;
    return 1;
}

int voice_text(const double v[SLIDERS], char *out, size_t n) {
    preset_t p = { 0 };
    voice_bands(v, &p, 0);
    return preset_text(&p, out, n) > 0;
}

const char *export_name(void) { return "Attune - " PROFILE ".txt"; }

int voice_export(const double v[SLIDERS]) {
    char dir[PATH_N], path[PATH_N + 64], text[4096];
    /* the card's root is the app folder's parent: /mnt/mmc/.attune -> /mnt/mmc/EQ */
    snprintf(dir, sizeof dir - 3, "%s", app_dir);
    char *slash = strrchr(dir, '/');
    strcpy(slash ? slash : dir + strlen(dir), "/EQ");
    mkdir(dir, 0755);
    snprintf(path, sizeof path, "%s/%s", dir, export_name());
    int ok = voice_text(v, text, sizeof text) && file_put(path, text, strlen(text), 1);
    LOG("store: %s %s", ok ? "exported" : "can't export", path);
    return ok;
}
