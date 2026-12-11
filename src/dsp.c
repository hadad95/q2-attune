/* The filters (dsp.h). The coefficients are q2-pod's patch/peq.c's (peq_compile), the RBJ
 * cookbook's peaking and shelving forms with alpha = sin(w) / 2Q. */
#include "dsp.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define PI 3.14159265358979323846

/* PLAN.md's table. Tilt: + is brighter (its HSC up, its LSC down). */
const slider_t SLIDER[SLIDERS] = {
    { "tilt", "Tilt (Dark \xe2\x86\x94 Bright)", -3, 3, F_HSC, 1000, 0.5 },
    { "rumble", "Rumble", -6, 6, F_LSC, 60, 0.7 },
    { "body", "Body", -6, 6, F_PK, 120, 1.0 },
    { "warmth", "Clarity \xe2\x86\x94 Warmth", -4, 4, F_PK, 300, 1.0 }, /* + warmer: a boost */
    { "presence", "Presence", -4, 4, F_PK, 2000, 1.0 },
    { "edge", "Edge", -4, 4, F_PK, 4000, 1.4 },
    { "sibilance", "Sibilance", -9, 0, F_PK, 7000, 3.0 },
    { "air", "Air", -4, 4, F_HSC, 10000, 0.7 },
};

coeff_t band_coeff(const band_t *b, double rate) {
    coeff_t k = { 1, 0, 0, 0, 0 };
    if (!b->gain || b->fc >= rate * 0.5) return k;
    double a = pow(10, b->gain / 40), w = 2 * PI * b->fc / rate;
    double c = cos(w), alpha = sin(w) / (2 * b->q), r = 2 * sqrt(a) * alpha;
    double b0, b1, b2, a0, a1, a2;
    if (b->type == F_PK) {
        b0 = 1 + alpha * a, b1 = -2 * c, b2 = 1 - alpha * a;
        a0 = 1 + alpha / a, a1 = -2 * c, a2 = 1 - alpha / a;
    } else if (b->type == F_LSC) {
        b0 = a * ((a + 1) - (a - 1) * c + r);
        b1 = 2 * a * ((a - 1) - (a + 1) * c);
        b2 = a * ((a + 1) - (a - 1) * c - r);
        a0 = (a + 1) + (a - 1) * c + r;
        a1 = -2 * ((a - 1) + (a + 1) * c);
        a2 = (a + 1) + (a - 1) * c - r;
    } else {
        b0 = a * ((a + 1) + (a - 1) * c + r);
        b1 = -2 * a * ((a - 1) + (a + 1) * c);
        b2 = a * ((a + 1) + (a - 1) * c - r);
        a0 = (a + 1) - (a - 1) * c + r;
        a1 = 2 * ((a - 1) - (a + 1) * c);
        a2 = (a + 1) - (a - 1) * c - r;
    }
    k = (coeff_t){ b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0 };
    return k;
}

/* |H|^2 of one biquad at w (radians a sample) */
static double power(const coeff_t *k, double w) {
    double c1 = cos(w), s1 = sin(w), c2 = cos(2 * w), s2 = sin(2 * w);
    double nr = k->b0 + k->b1 * c1 + k->b2 * c2, ni = -(k->b1 * s1 + k->b2 * s2);
    double dr = 1 + k->a1 * c1 + k->a2 * c2, di = -(k->a1 * s1 + k->a2 * s2);
    return (nr * nr + ni * ni) / (dr * dr + di * di);
}

/* the preset's bands' coefficients at rate, worked out once for a sweep, as q2-pod's peq.c does */
static void coeffs(const preset_t *p, double rate, coeff_t *k) {
    for (int i = 0; i < p->n; ++i) k[i] = band_coeff(&p->b[i], rate);
}

static double power_all(const coeff_t *k, int n, double f, double rate) {
    double pw = 1, w = 2 * PI * f / rate;
    for (int i = 0; i < n; ++i) pw *= power(&k[i], w);
    return pw;
}

double preset_db(const preset_t *p, double f, double rate) {
    coeff_t k[BANDS_MAX];
    coeffs(p, rate, k);
    return 10 * log10(power_all(k, p->n, f, rate));
}

void preset_response(const preset_t *p, double rate, const double *f, double *db, int n) {
    coeff_t k[BANDS_MAX];
    coeffs(p, rate, k);
    for (int i = 0; i < n; ++i) db[i] = 10 * log10(power_all(k, p->n, f[i], rate));
}

double preset_auto_preamp(const preset_t *p, double rate) {
    double nyq = rate / 2, peak = 1;
    coeff_t c[BANDS_MAX];
    coeffs(p, rate, c);
    for (int k = 0; k <= 1025 + p->n; ++k) {
        double f = k < 1024 ? pow(nyq, k / 1023.0) : k == 1024 ? 0 : k == 1025 ? nyq : p->b[k - 1026].fc;
        if (f > nyq) continue;
        double pw = power_all(c, p->n, f, rate);
        if (pw > peak) peak = pw;
    }
    double db = -10 * log10(peak);
    return db < -60 ? -60 : db;
}

size_t preset_text(const preset_t *p, char *out, size_t n) {
    static const char *const TYPE[] = { "PK", "LSC", "HSC" };
    size_t at = 0;
    int k;
    if (!p->n)
        k = snprintf(out, n, "Filter 1: OFF PK Fc 1000 Hz Gain 0 dB Q 1\n"), at = k > 0 ? (size_t)k : n;
    for (int i = 0; i < p->n && at < n; ++i) {
        const band_t *b = &p->b[i];
        k = snprintf(out + at, n - at, "Filter %d: ON %s Fc %.10g Hz Gain %.10g dB Q %.10g\n", i + 1,
                     TYPE[b->type], b->fc, b->gain, b->q);
        at += k > 0 ? (size_t)k : n;
    }
    return at < n ? at : 0;
}

double slider_clamp(int i, double v) {
    v = round(v / SLIDER_STEP) * SLIDER_STEP;
    if (v < SLIDER[i].min) v = SLIDER[i].min;
    if (v > SLIDER[i].max) v = SLIDER[i].max;
    return v + 0.0; /* no -0 */
}

static void add(preset_t *p, int keep, int type, double fc, double gain, double q) {
    if ((gain || keep) && p->n < BANDS_MAX) p->b[p->n++] = (band_t){ type, fc, gain + 0.0, q };
}

void tuning_bands(const double v[SLIDERS], preset_t *p, int keep) {
    for (int i = 0; i < SLIDERS; ++i) {
        const slider_t *s = &SLIDER[i];
        if (i == S_TILT) add(p, keep, F_LSC, s->fc, -v[i], s->q);
        add(p, keep, s->type, s->fc, v[i], s->q);
    }
}

/* ---- The chain ------------------------------------------------------------------------------ */

void chain_make(const preset_t *p, double rate, chain_t *c) {
    c->n = p->n;
    for (int i = 0; i < p->n; ++i) c->c[i] = band_coeff(&p->b[i], rate);
    c->g = (float)pow(10, preset_auto_preamp(p, rate) / 20);
}

/* transposed direct form II, one band over a block */
static void band_run(const coeff_t *k, float z[2][2], float *lr, int frames) {
    float b0 = (float)k->b0, b1 = (float)k->b1, b2 = (float)k->b2, a1 = (float)k->a1,
          a2 = (float)k->a2;
    for (int ch = 0; ch < 2; ++ch) {
        float z1 = z[ch][0], z2 = z[ch][1];
        for (int i = 0; i < frames; ++i) {
            float x = lr[2 * i + ch], y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            lr[2 * i + ch] = y;
        }
        z[ch][0] = z1, z[ch][1] = z2;
    }
}

void chain_run(const chain_t *c, chain_mem_t *m, float *lr, int frames) {
    for (int i = 0; i < c->n; ++i) band_run(&c->c[i], m->z[i], lr, frames);
    for (int i = 0; i < 2 * frames; ++i) lr[i] *= c->g;
}

#define FADE_MAX 4096
void chain_fade(const chain_t *from, const chain_t *to, chain_mem_t *m, float *lr, int frames) {
    static float old[2 * FADE_MAX];
    chain_mem_t mo = *m;
    if (frames > FADE_MAX) frames = FADE_MAX; /* the callers' blocks are smaller */
    memcpy(old, lr, sizeof(float) * 2 * (size_t)frames);
    chain_run(from, &mo, old, frames);
    /* to's memory is from's: the two chains have their bands in the same places */
    chain_run(to, m, lr, frames);
    for (int i = 0; i < frames; ++i) {
        float t = (float)(i + 1) / (float)frames;
        lr[2 * i] = old[2 * i] + (lr[2 * i] - old[2 * i]) * t;
        lr[2 * i + 1] = old[2 * i + 1] + (lr[2 * i + 1] - old[2 * i + 1]) * t;
    }
}
