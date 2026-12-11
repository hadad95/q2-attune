/* make check-q2: Voice's preview engine (sound.c) as built for the Q2, run under qemu-mipsel
 * against Q2 Pod 2.0.0's own FFmpeg and alsa-lib, playing into ALSA's file output. For each
 * song: the level of its 1 kHz tone where the preview starts (a seek into the song) must be the
 * tone's own plus the sliders' response and Auto preamp there, as Q2 Pod's EQ plays it.
 *   q2_preview OUT.raw SONG START_S TONE_DB [SLIDER=DB ...] */
#include "attune.h"
#include "sound.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern char device[64];
extern int taken, gain_level;

int main(int argc, char **argv) {
    double v[SLIDERS] = { 0 };
    if (argc < 5) return fprintf(stderr, "usage: q2_preview OUT.raw SONG START_S TONE_DB [key=dB ...]\n"), 2;
    for (int a = 5; a < argc; ++a)
        for (int i = 0; i < SLIDERS; ++i)
            if (!strncmp(argv[a], SLIDER[i].key, strlen(SLIDER[i].key)) && argv[a][strlen(SLIDER[i].key)] == '=')
                v[i] = slider_clamp(i, atof(argv[a] + strlen(SLIDER[i].key) + 1));
    paths_init("build"); /* the log: build/attune.log */
    unlink(argv[1]);
    snprintf(device, sizeof device, "file:FILE=%s,FORMAT=raw", argv[1]); /* as Q2 Pod's answer */
    taken = 1, gain_level = -1;

    preset_t kept = { 0 }, plain = { 0 };
    chain_t c;
    voice_bands(v, &kept, 1), voice_bands(v, &plain, 0);
    chain_make(&kept, PREVIEW_RATE, &c);
    preview_chain(&c);
    if (!preview_start(argv[2], atof(argv[3]), 0)) return printf("FAIL %s: didn't start: %s\n", argv[2], preview_error()), 1;
    sleep(2);
    preview_stop();
    if (*preview_error()) return printf("FAIL %s: %s\n", argv[2], preview_error()), 1;

    FILE *f = fopen(argv[1], "rb");
    static short pcm[2 * PREVIEW_RATE * 60];
    size_t n = f ? fread(pcm, 4, PREVIEW_RATE * 60, f) : 0; /* frames */
    if (f) fclose(f);
    if (n < PREVIEW_RATE / 2) return printf("FAIL %s: %zu frames out\n", argv[2], n), 1;
    /* the tone from the first block on (the seek put it there), its level by RMS past the
     * filters' settling, and no silent block among them (the output never ran ahead) */
    double sum = 0;
    int silent = 0;
    for (size_t b = 0; b + 1024 <= n; b += 1024) {
        double e = 0;
        for (size_t i = b; i < b + 1024; ++i) e += (double)pcm[2 * i] * pcm[2 * i];
        silent += e < 1;
    }
    for (size_t i = n / 4; i < n; ++i) sum += (double)pcm[2 * i] * pcm[2 * i] + (double)pcm[2 * i + 1] * pcm[2 * i + 1];
    double got = 10 * log10(sum / (2 * (double)(n - n / 4)) * 2) - 20 * log10(32767);
    double want = atof(argv[4]) + preset_db(&plain, 1000, PREVIEW_RATE) + preset_auto_preamp(&plain, PREVIEW_RATE);
    int ok = fabs(got - want) < 0.2 && !silent;
    printf("%s %s from %s s: %zu frames, tone %.2f dB, want %.2f, %d silent blocks\n", ok ? "ok  " : "FAIL",
           argv[2], argv[3], n, got, want, silent);
    return !ok;
}
