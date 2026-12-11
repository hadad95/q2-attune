/* Tuning's preview: the sound taken from Q2 Pod (audio=2), the song that was playing decoded with
 * the Q2's FFmpeg, Attune's filters, and the output Q2 Pod hands over. */
#ifndef SOUND_H
#define SOUND_H
#include "calib.h"
#include "dsp.h"

#define PREVIEW_RATE 48000

/* "game" in tmp_dir/q2-attune.audio, and Q2 Pod's answer: the output device, and on Bluetooth
 * or USB the volume (q2-pod docs/internals.md, A game that switches the sound). 1 when taken;
 * the music is stopped, its place kept. */
int sound_take(void);
/* Q2 Pod's player paused when it plays (player=1's tmp_dir/q2-attune.player), before
 * sound_take, so that sound_give leaves the music paused where it was. 1 when it was paused, or
 * wasn't playing. */
int player_pause(void);
/* "music": the music plays on from its place. Stop the preview first: the PCM must be closed.
 * (handover.c, as are sound_take, sound_answer and bt_gain) */
void sound_give(void);
/* The answer's text, for the log and the checks: the device, and the gain to apply (0-100, -1
 * none: on the jack, or hNN, which the DAC applies). 1 when it is an answer. */
int sound_answer(const char *text, char *dev, int n, int *gain);

/* The song at path played from start_s (seconds into the file), and again from there at end_s
 * (0: its end), through the chain; the output opened on the device sound_take was given. 1 when
 * it plays. */
int preview_start(const char *path, double start_s, double end_s);
/* Calibrate's signals (calib.h's tones_t, filled on the output thread) on the output sound_take
 * was given, no filters. 1 when it plays. preview_stop stops it. */
int tones_start(tones_t *t);
void preview_stop(void);
void preview_chain(const chain_t *c); /* faded in over the next block */
void preview_pause(int on);
void preview_gain(int gain); /* a 'v' datagram's: the level to apply, -1 none */
/* Not empty when the preview stopped on an error (the song couldn't be decoded, the output
 * failed). */
const char *preview_error(void);

/* "LEVEL\n" or "?\n" to tmp_dir/q2-attune.volume: Q2 Pod sets the volume, or answers with a
 * 'v' datagram (handover.c). */
void volume_ask(const char *text);

/* q2-groovebox's software volume for Bluetooth and USB: a level 0-100 as a linear gain. */
float bt_gain(int level);

#endif
