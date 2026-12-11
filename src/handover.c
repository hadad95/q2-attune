/* The sound's handover with Q2 Pod for an audio=2 run (q2-pod docs/internals.md, A game that
 * switches the sound): "game" in tmp_dir/q2-attune.audio takes it, Q2 Pod answering with the
 * output device and, on Bluetooth or USB, the volume; "music", written once the PCM is closed,
 * gives it back, and Q2 Pod removes the file then. */
#include "attune.h"
#include "sound.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define TAKE_MS 3000 /* Q2 Pod answers within 500 ms; the take's stops take 400 more */

char device[64] = "plughw:0,0";
int taken, gain_level = -1;

float bt_gain(int v) { /* q2-groovebox's curve */
    v = v < 0 ? 0 : v > 100 ? 100 : v;
    return (float)(v < 50 ? 2 * v : 18 * v - 800) / 1000;
}

static void audio_path(char *path) { snprintf(path, PATH_N, "%s/q2-attune.audio", tmp_dir); }

int sound_answer(const char *text, char *dev, int n, int *gain) {
    char d[64] = "", v[16] = "";
    if (!text || sscanf(text, "%63s %15s", d, v) < 1 || !strcmp(d, "game") || !strcmp(d, "music"))
        return 0;
    snprintf(dev, (size_t)n, "%s", d);
    *gain = *v && *v != 'h' ? atoi(v) : -1;
    return 1;
}

int sound_take(void) {
    char path[PATH_N];
    audio_path(path);
    if (!file_put(path, "game\n", 5, 0)) return LOG("sound: can't write %s", path), 0;
    for (long long end = mono_ms() + TAKE_MS; mono_ms() < end; usleep(50000)) {
        char *a = file_get(path, 0);
        int ok = sound_answer(a, device, sizeof device, &gain_level);
        free(a);
        if (ok) {
            LOG("sound: taken: device %s, gain %d", device, gain_level);
            return taken = 1;
        }
    }
    LOG("sound: Q2 Pod didn't hand the sound over in %d ms", TAKE_MS);
    file_put(path, "music\n", 6, 0); /* in case it does, late */
    return 0;
}

void sound_give(void) {
    char path[PATH_N];
    if (!taken) return;
    audio_path(path);
    /* Q2 Pod removes the file once the music has it back; a run that ends sooner gets the same
     * from Q2 Pod at its end */
    int ok = file_put(path, "music\n", 6, 0);
    for (long long end = mono_ms() + 1500; ok && !access(path, F_OK) && mono_ms() < end;)
        usleep(50000);
    LOG("sound: given back%s", ok ? "" : " (couldn't write the request: Q2 Pod does it at the end)");
    taken = 0;
}

void volume_ask(const char *text) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/q2-attune.volume", tmp_dir);
    file_put(path, text, strlen(text), 0);
}

#define PLAYER_WAIT_MS 1500 /* Q2 Pod reads the request within about 30 ms */

int player_pause(void) {
    char path[PATH_N], done[PATH_N], body[64], seq[24], *st;
    if (!has_cap("player")) return 0;
    snprintf(path, sizeof path, "%s/q2-player", tmp_dir);
    st = file_get(path, 0);
    int playing = st && (!strncmp(st, "status=playing", 14) || strstr(st, "\nstatus=playing"));
    free(st);
    if (!playing) return 1;
    snprintf(seq, sizeof seq, "%llx", (unsigned long long)mono_ms());
    snprintf(path, sizeof path, "%s/q2-attune.player", tmp_dir);
    snprintf(done, sizeof done, "%s/q2-attune.player.done", tmp_dir);
    int n = snprintf(body, sizeof body, "%s\npause\n", seq);
    if (!file_put(path, body, (size_t)n, 0)) return LOG("player: can't ask for a pause"), 0;
    size_t sl = strlen(seq);
    for (long long end = mono_ms() + PLAYER_WAIT_MS; mono_ms() < end; usleep(20000)) {
        char *a = file_get(done, 0);
        int mine = a && !strncmp(a, seq, sl) && a[sl] == ' ';
        int ok = mine && !strncmp(a + sl, " ok", 3);
        if (mine) LOG("player: pause %s", ok ? "done" : a + sl + 1);
        free(a);
        if (mine) return ok;
    }
    LOG("player: no answer to the pause");
    return 0;
}
