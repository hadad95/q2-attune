/* make check-q2: Tuning's preview engine (sound.c) as built for the Q2, run under qemu-mipsel
 * against Q2 Pod 2.0.0's own FFmpeg and alsa-lib, playing into ALSA's file output. For each
 * song: the level of its 1 kHz tone where the preview starts (a seek into the song) must be the
 * tone's own plus the sliders' response and Auto preamp there, as Q2 Pod's EQ plays it, and
 * its pitch 1 kHz, and its heap stays under 8 MB while it plays (a leaking decoder grows past that).
 *   q2_preview OUT.raw SONG START_S TONE_DB [SLIDER=DB ...]
 * And Calibrate's signals through the same output: the reference at REF_DBFS, the gaps silent,
 * the test band at its level.
 *   q2_preview OUT.raw tones */
#include "attune.h"
#include "sound.h"
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern char device[64];
extern int taken, gain_level;

static double rms_db(const short *pcm, int from, int to) {
    double e = 0;
    for (int i = from; i < to; ++i) e += (double)pcm[2 * i] * pcm[2 * i];
    return e ? 10 * log10(e / (to - from)) - 20 * log10(32767) : -999;
}

static int tones(const char *out) {
    static tones_t t;
    t.ref = tone_burst(CAL_REF_HZ), t.test[3] = tone_burst(CAL_FC[3]);
    if (!tones_start(&t)) return printf("FAIL tones: didn't start: %s\n", preview_error()), 1;
    usleep(50000); /* silence first: nothing asked (the file output runs faster than real time) */
    t.band = 3, t.level = 3, t.kind = T_PAIR, ++t.req;
    usleep(PAIR_LEN * 1000000ll / TONE_RATE + 500000);
    preview_stop();
    FILE *f = fopen(out, "rb");
    static short pcm[2 * TONE_RATE * 60];
    size_t n = f ? fread(pcm, 4, TONE_RATE * 60, f) : 0;
    if (f) fclose(f);
    size_t o = 0;
    while (o < n && !pcm[2 * o]) ++o; /* the pair's first sound */
    o -= o % 1024; /* an ask starts with an output block (sound.c's PERIOD); a ramp's first
                    * samples round to 0 */
    if (n < o + PAIR_LEN + GAP) return printf("FAIL tones: %zu frames out, the pair at %zu\n", n, o), 1;
    double ref = rms_db(pcm, (int)o + RAMP, (int)o + BURST - RAMP), gap = rms_db(pcm, (int)o + BURST, (int)o + BURST + GAP),
           test = rms_db(pcm, (int)o + BURST + GAP + RAMP, (int)o + PAIR_LEN - RAMP),
           after = rms_db(pcm, (int)o + PAIR_LEN, (int)n);
    int ok = o > 0 && fabs(ref - REF_DBFS) < 0.2 && fabs(test - (REF_DBFS + 3)) < 0.2 && gap < -900 && after < -900;
    printf("%s tones: silence first (%zu frames), reference %.2f dB, test %.2f dB (want %.1f, %.1f), gap and after %s\n",
           ok ? "ok  " : "FAIL", o, ref, test, REF_DBFS, REF_DBFS + 3, gap < -900 && after < -900 ? "silent" : "not silent");
    return !ok;
}

int main(int argc, char **argv) {
    double v[SLIDERS] = { 0 };
    if (argc == 3 && !strcmp(argv[2], "tones")) {
        paths_init("build");
        unlink(argv[1]);
        snprintf(device, sizeof device, "file:FILE=%s,FORMAT=raw", argv[1]);
        taken = 1, gain_level = -1;
        return tones(argv[1]);
    }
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
    tuning_bands(v, &kept, 1), tuning_bands(v, &plain, 0);
    chain_make(&kept, PREVIEW_RATE, &c);
    preview_chain(&c);
    if (!preview_start(argv[2], atof(argv[3]), 0)) return printf("FAIL %s: didn't start: %s\n", argv[2], preview_error()), 1;
    sleep(2);
    struct mallinfo mi = mallinfo(); /* the heap while the song plays: a leak grows it per frame */
    double heap_mb = ((double)mi.uordblks + mi.hblkhd) / (1 << 20);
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
    int cycles = 0, up = 0; /* the tone's full swings: off by 70 Hz if 48 kHz plays as 44.1 */
    for (size_t i = 0; i < n; ++i)
        if (up ? pcm[2 * i] < -1000 : pcm[2 * i] > 1000) cycles += up = !up;
    double hz = cycles * (double)PREVIEW_RATE / (double)n;
    int ok = fabs(got - want) < 0.2 && fabs(hz - 1000) < 20 && !silent && heap_mb < 8;
    printf("%s %s from %s s: %zu frames, tone %.0f Hz, %.2f dB, want %.2f, %d silent blocks, heap %.1f MB\n",
           ok ? "ok  " : "FAIL", argv[2], argv[3], n, hz, got, want, silent, heap_mb);
    return !ok;
}
