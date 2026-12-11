/* The filters: Tuning's sliders as bands, the bands as Equalizer APO text for Q2 Pod's EQ, and
 * the same bands as biquads for the preview, computed as Q2 Pod computes them (q2-pod
 * patch/peq.c, the RBJ cookbook), so what Tuning plays is what Apply plays. */
#ifndef DSP_H
#define DSP_H
#include <stddef.h>

enum { F_PK, F_LSC, F_HSC };
typedef struct {
    int type;              /* F_ */
    double fc, gain, q;    /* Hz, dB, Q */
} band_t;

#define BANDS_MAX 20 /* PLAN.md: the combined preset stays within 20 bands (Q2 Pod takes 30) */
typedef struct {
    int n;
    band_t b[BANDS_MAX];
} preset_t;

typedef struct {
    double b0, b1, b2, a1, a2; /* normalized by a0 */
} coeff_t;

/* A band's coefficients at rate, as q2-pod's peq_compile: identity for 0 dB or a centre at or
 * above Nyquist. LSC and HSC take the frequency as given (APO's centre form: q2-pod's parser
 * shifts only LS and HS). */
coeff_t band_coeff(const band_t *b, double rate);
/* The preset's response at f, dB, as the biquads at rate give it. */
double preset_db(const preset_t *p, double f, double rate);
/* preset_db at each of n frequencies into db, the coefficients worked out once: for a sweep. */
void preset_response(const preset_t *p, double rate, const double *f, double *db, int n);
/* Q2 Pod's Auto preamp for the preset at rate, dB (<= 0): minus the largest response peak over
 * its sweep (q2-pod peq_auto: 1024 log-spaced points from 1 Hz to Nyquist, and the centres),
 * never a boost, at most -60. */
double preset_auto_preamp(const preset_t *p, double rate);
/* The preset as Equalizer APO text, one "Filter N: ON PK Fc <Hz> Hz Gain <dB> dB Q <q>" a band,
 * no Preamp line (Auto). An empty preset gets one OFF band, so the text is never without a
 * filter. Its length, or 0 when it doesn't fit in n. */
size_t preset_text(const preset_t *p, char *out, size_t n);

/* ---- Tuning's sliders: PLAN.md's starting values, to be tuned by ear, in this one table ------ */

#define SLIDERS 8
typedef struct {
    const char *key;   /* in the card's tuning file */
    const char *name;  /* on screen */
    double min, max;   /* dB, the slider's ends */
    int type;          /* the band it moves (Tilt: the HSC; its LSC takes the opposite gain) */
    double fc, q;
} slider_t;
extern const slider_t SLIDER[SLIDERS];
enum { S_TILT }; /* the one slider that moves two bands */
#define SLIDER_STEP 0.5

/* Tuning's bands appended to p. A slider at 0 dB adds none, unless keep: the preview's
 * chain keeps every band in its place, so a slider crossing 0 dB keeps its band's memory. */
void tuning_bands(const double v[SLIDERS], preset_t *p, int keep);
/* v clamped to slider i's range and its 0.5 dB steps. */
double slider_clamp(int i, double v);

/* ---- The preview's chain: float, stereo, a block at a time ------------------------------- */

typedef struct {
    int n;
    float g;              /* the preamp, linear */
    coeff_t c[BANDS_MAX];
} chain_t;
typedef struct {
    float z[BANDS_MAX][2][2]; /* each band's two delays, per channel */
} chain_mem_t;

void chain_make(const preset_t *p, double rate, chain_t *c);
/* lr, frames of interleaved left and right, filtered in place. */
void chain_run(const chain_t *c, chain_mem_t *m, float *lr, int frames);
/* As chain_run, from the chain from to the chain to over the block: both run on the same input
 * (to's memory starting as a copy of from's, so both have their bands in the same places, as
 * tuning_bands' keep gives) and the output fades from one to the other, so a slider's step
 * doesn't click. m is to's memory after it. */
void chain_fade(const chain_t *from, const chain_t *to, chain_mem_t *m, float *lr, int frames);

#endif
