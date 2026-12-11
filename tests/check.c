/* Host checks (make check): Q2SPOT/1 replies, the caps file, the EQ request and its answers, the
 * log, the server over its socket, the filters, the store, and Calibrate's signals, session and fit. Q2 Pod's side is played by writing its files by hand. */
#include "attune.h"
#include "sound.h"
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static int fails, checks;
#define CHECK(c)                                                                                   \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(c)) ++fails, fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #c);        \
    } while (0)

static char dir[256];
static char reply[REPLY_MAX + 1];

static void put(const char *name, const char *text) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    CHECK(file_put(path, text, strlen(text), 0));
}

static const char *ask(const char *req) {
    size_t n = serve_reply(req, strlen(req), reply);
    reply[n] = 0;
    return reply;
}

static void reset_eq(void) {
    free(serve_eq.text);
    memset(&serve_eq, 0, sizeof serve_eq);
}

static void check_caps(void) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/q2-addon.caps", dir);
    unlink(path);
    CHECK(!has_cap("eq"));
    put("q2-addon.caps", "playlist eqx audio2 screen\n");
    CHECK(!has_cap("eq"));
    CHECK(has_cap("audio2") && has_cap("screen") && !has_cap("audio"));
    put("q2-addon.caps", "eq");
    CHECK(has_cap("eq") && !has_cap(""));
}

static void check_requests(void) {
    CHECK(!strcmp(ask("nonsense"), "Q2SPOT/1\n0\tbad\tBad request\t\n"));
    CHECK(!strcmp(ask("Q2SPOT/1\nx1\tmenu\n"), "Q2SPOT/1\n0\tbad\tBad request\t\n"));
    CHECK(!strcmp(ask("Q2SPOT/1\n7\tdance\n"), "Q2SPOT/1\n7\tunsupported\tNot supported\t\n"));
    CHECK(!strcmp(ask("Q2SPOT/1\n8\tabout\tx\n"), "Q2SPOT/1\n8\tbad\tBad request\t\n"));
    CHECK(!strcmp(ask("Q2SPOT/1\n9\tme%ZZnu\n"), "Q2SPOT/1\n0\tbad\tBad request\t\n"));
    ask("Q2SPOT/1\n3\tabout\n");
    CHECK(!strncmp(reply, "Q2SPOT/1\n3\tok\t\t\ninfo\t\tAttune\tVersion " VERSION "\t\t\n", 40));
    CHECK(strstr(reply, "HiBy's MSEB") && strstr(reply, "SoundEQ Dore") &&
          strstr(reply, "Not a hearing test"));
}

static void check_menu(void) {
    char path[PATH_N], *req;
    reset_eq();
    put("q2-addon.caps", "eq screen volume\n"); /* no audio2 */
    ask("Q2SPOT/1\n1\tmenu\n");
    CHECK(strstr(reply, "info\t\tNeeds a newer Q2 Pod\t") && strstr(reply, "list\tabout\tAbout"));
    CHECK(serve_eq.state == EQ_IDLE); /* nothing asked of a firmware that can't answer */

    put("q2-addon.caps", "playlist eq screen audio2 volume dim\n");
    ask("Q2SPOT/1\n2\tmenu\n");
    CHECK(!strncmp(reply, "Q2SPOT/1\n2\tok\trefresh\t\n", 23));
    CHECK(strstr(reply, "Pod's EQ\tReading\xe2\x80\xa6"));
    CHECK(serve_eq.state == EQ_WAITING);
    snprintf(path, sizeof path, "%s/q2-attune.eq", dir);
    CHECK((req = file_get(path, 0)) && !strncmp(req, serve_eq.seq, strlen(serve_eq.seq)) &&
          !strcmp(req + strlen(serve_eq.seq), "\nget"));
    free(req);

    /* asked again while waiting: no second request, still refresh */
    char seq[24];
    strcpy(seq, serve_eq.seq);
    ask("Q2SPOT/1\n3\tmenu\n");
    CHECK(!strcmp(seq, serve_eq.seq) && strstr(reply, "\trefresh\t"));

    /* Q2 Pod's answer, for an older seq first (left from before), then for ours */
    put("q2-attune.eq.done", "0old ok\nmode off\n");
    ask("Q2SPOT/1\n4\tmenu\n");
    CHECK(serve_eq.state == EQ_WAITING);
    char done[256];
    snprintf(done, sizeof done,
             "%s ok\nmode peq\nFilter 1: ON PK Fc 100 Hz Gain 2 dB Q 1\n"
             "Filter 2: OFF PK Fc 200 Hz Gain 0 dB Q 1\nFilter 3: ON HSC Fc 8000 Hz Gain -3 dB Q 0.7\n",
             seq);
    put("q2-attune.eq.done", done);
    ask("Q2SPOT/1\n5\tmenu\n");
    CHECK(strstr(reply, "Pod's EQ\tAdvanced (PEQ) on, 2 bands\t") && !strstr(reply, "refresh"));
    CHECK(strstr(reply, "screen\tcalibrate\tCalibrate\tNot yet") && strstr(reply, "action\tsave\tSave to EQ folder\t"));
    reset_eq();
}

static void check_answers(void) {
    eq_t q = { .state = EQ_WAITING, .seq = "abc" };
    CHECK(!eq_answer(&q, "abcd ok\nmode off\n") && q.state == EQ_WAITING);
    CHECK(eq_answer(&q, "abc error line 3: bad gain\n") && q.state == EQ_ERROR &&
          !strcmp(q.why, "line 3: bad gain"));
    CHECK(eq_answer(&q, "abc ok\r\nmode 3eq\r\nFilter 1: ON PK Fc 1 Hz Gain 1 dB Q 1\r\n") &&
          q.state == EQ_OK && !strcmp(q.mode, "3eq") && peq_bands_on(q.text) == 1);
    CHECK(eq_answer(&q, "abc ok\n") && q.state == EQ_ERROR);
    CHECK(eq_answer(&q, "abc ok\nmode off") && q.state == EQ_OK && !strcmp(q.mode, "off") &&
          !*q.text);
    free(q.text);

    /* one at a time, and a wait that runs out */
    eq_t w = { 0 };
    CHECK(eq_send(&w, "get") && w.state == EQ_WAITING && !eq_send(&w, "on"));
    w.sent -= EQ_WAIT_MS + 1;
    CHECK(eq_poll(&w) == EQ_TIMEOUT && eq_send(&w, "off"));

    CHECK(peq_bands_on("Preamp: -3 dB\nFilter 1: ON PK Fc 1 Hz Gain 1 dB Q 1\n"
                       "Filter 2: OFF PK Fc 1 Hz Gain 1 dB Q 1\n  Filter 3: ON LSC Fc 1 Hz Gain 1 dB Q 1") == 2);
    CHECK(!peq_auto_preamp("Preamp: -3 dB\n") && peq_auto_preamp("Filter 1: ON PK\n") &&
          peq_auto_preamp(""));
}

static void check_log(void) {
    char path[PATH_N], *s;
    snprintf(path, sizeof path, "%s/attune.log", dir);
    unlink(path);
    LOG("hello %d", 42);
    CHECK((s = file_get(path, 0)) && strstr(s, "] hello 42\n"));
    free(s);
    /* past LOG_MAX it moves aside, and a new file starts */
    char big[2000];
    memset(big, 'x', sizeof big - 1), big[sizeof big - 1] = 0;
    for (int i = 0; i < LOG_MAX / 900; ++i) LOG("%s", big);
    LOG("after");
    struct stat st;
    CHECK(!stat(path, &st) && st.st_size < LOG_MAX);
    snprintf(path, sizeof path, "%s/attune.log.1", dir);
    CHECK(!stat(path, &st) && st.st_size > LOG_MAX);
}

/* The server itself: a child serving the socket, asked over it as Q2 Pod asks. */
static void check_socket(void) {
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    CHECK(snprintf(a.sun_path, sizeof a.sun_path, "%s/q2-attune.browse.sock", dir) <
          (int)sizeof a.sun_path);
    unlink(a.sun_path);
    setenv("ATTUNE_IDLE_MS", "1500", 1);
    pid_t pid = fork();
    if (!pid) _exit(serve_main());
    int fd = -1;
    for (int i = 0; i < 100; ++i, usleep(20000)) {
        fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (!connect(fd, (struct sockaddr *)&a, sizeof a)) break;
        close(fd), fd = -1;
    }
    CHECK(fd >= 0);
    if (fd >= 0) {
        const char *req = "Q2SPOT/1\n11\tabout\n";
        CHECK(write(fd, req, strlen(req)) == (ssize_t)strlen(req));
        shutdown(fd, SHUT_WR);
        size_t n = 0;
        ssize_t k;
        while ((k = read(fd, reply + n, sizeof reply - 1 - n)) > 0) n += (size_t)k;
        reply[n] = 0;
        close(fd);
        CHECK(!strncmp(reply, "Q2SPOT/1\n11\tok\t", 15) && strstr(reply, "HiBy's MSEB"));
    }
    int status = 0;
    waitpid(pid, &status, 0); /* ends itself once idle */
    CHECK(WIFEXITED(status) && !WEXITSTATUS(status) && access(a.sun_path, F_OK));
}


/* ---- Phase 2: the filters, the sliders, the preset text, the store, the handover ---------- */

/* inside loops: one count however many times it runs, every failure reported */
#define CHECK_QUIET(c)                                                                             \
    do {                                                                                           \
        if (!(c)) ++fails, fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #c);       \
    } while (0)
#define NEAR(a, b, tol) (fabs((a) - (b)) <= (tol))

static double one_db(band_t b, double f) {
    preset_t p = { 1, { b } };
    return preset_db(&p, f, 48000);
}

static void check_biquads(void) {
    /* the RBJ cookbook's own points: a peak's gain at its centre, a shelf's half-gain at its
     * frequency and its full gain far from it */
    CHECK(NEAR(one_db((band_t){ F_PK, 1000, 6, 1 }, 1000), 6, 1e-9));
    CHECK(NEAR(one_db((band_t){ F_PK, 2000, -4, 3 }, 2000), -4, 1e-9));
    CHECK(NEAR(one_db((band_t){ F_PK, 1000, 6, 1 }, 20), 0, 0.05));
    CHECK(NEAR(one_db((band_t){ F_LSC, 60, 6, 0.7 }, 60), 3, 1e-9));
    CHECK(NEAR(one_db((band_t){ F_LSC, 60, 6, 0.7 }, 1), 6, 0.01));
    CHECK(NEAR(one_db((band_t){ F_LSC, 60, 6, 0.7 }, 20000), 0, 0.01));
    CHECK(NEAR(one_db((band_t){ F_HSC, 10000, -4, 0.7 }, 10000), -2, 1e-9));
    CHECK(NEAR(one_db((band_t){ F_HSC, 10000, -4, 0.7 }, 23999), -4, 0.1));
    /* identity: 0 dB, and a centre past Nyquist (q2-pod skips that band at that rate) */
    coeff_t k = band_coeff(&(band_t){ F_PK, 1000, 0, 1 }, 48000);
    CHECK(k.b0 == 1 && !k.b1 && !k.b2 && !k.a1 && !k.a2);
    k = band_coeff(&(band_t){ F_PK, 30000, 6, 1 }, 48000);
    CHECK(k.b0 == 1 && !k.a1);
    /* a cascade's dB is the sum of its bands' */
    preset_t p = { 3, { { F_PK, 300, 3, 1 }, { F_LSC, 100, -2, 0.7 }, { F_HSC, 8000, 4, 0.7 } } };
    for (double f = 30; f < 20000; f *= 1.7)
        CHECK(NEAR(preset_db(&p, f, 48000),
                   one_db(p.b[0], f) + one_db(p.b[1], f) + one_db(p.b[2], f), 1e-9));
    /* Auto preamp: minus the peak, never a boost */
    preset_t peak = { 1, { { F_PK, 1000, 6, 1 } } }, cut = { 1, { { F_PK, 1000, -6, 1 } } };
    CHECK(NEAR(preset_auto_preamp(&peak, 48000), -6, 1e-9));
    CHECK(preset_auto_preamp(&cut, 48000) == 0);
}

/* what q2-pod's peq_parse accepts, for Attune's own lines: Filter N: ON|OFF PK|LSC|HSC Fc <Hz> Hz
 * Gain <dB> dB Q <q>, 20..20000 Hz, -24..24 dB, Q 0.1..10, at most 30 bands and 16 KB */
static int pod_accepts(const char *text) {
    int n = 0;
    if (strlen(text) > 16384) return 0;
    for (const char *l = text; *l; l += strcspn(l, "\n"), l += *l == '\n') {
        char on[4], type[4];
        double fc, gain, q;
        int num, used = 0;
        if (sscanf(l, "Filter %d: %3s %3s Fc %lf Hz Gain %lf dB Q %lf%n", &num, on, type, &fc, &gain, &q,
                   &used) != 6 ||
            (l[used] && l[used] != '\n'))
            return 0;
        if (num != ++n || (strcmp(on, "ON") && strcmp(on, "OFF")) ||
            (strcmp(type, "PK") && strcmp(type, "LSC") && strcmp(type, "HSC")))
            return 0;
        if (fc < 20 || fc > 20000 || gain < -24 || gain > 24 || q < 0.1 || q > 10) return 0;
    }
    return n >= 1 && n <= 30;
}

static void check_sliders(void) {
    double v[SLIDERS] = { 0 }, lo[SLIDERS], hi[SLIDERS];
    preset_t p = { 0 };
    char text[4096];
    tuning_bands(v, &p, 0);
    CHECK(p.n == 0 && preset_text(&p, text, sizeof text) && pod_accepts(text) &&
          strstr(text, ": OFF "));
    p.n = 0, tuning_bands(v, &p, 1);
    CHECK(p.n == SLIDERS + 1); /* Tilt's two bands */

    v[S_TILT] = 2.5;
    p.n = 0, tuning_bands(v, &p, 0);
    CHECK(p.n == 2 && p.b[0].type == F_LSC && p.b[0].gain == -2.5 && p.b[1].type == F_HSC &&
          p.b[1].gain == 2.5 && p.b[0].fc == 1000 && p.b[0].q == 0.5);
    /* the tilt pivots: 0 dB at 1 kHz, the ends opposite */
    CHECK(NEAR(preset_db(&p, 1000, 48000), 0, 1e-9) && preset_db(&p, 30, 48000) < -2 &&
          preset_db(&p, 15000, 48000) > 2);

    for (int i = 0; i < SLIDERS; ++i) lo[i] = SLIDER[i].min, hi[i] = SLIDER[i].max;
    p.n = 0, tuning_bands(hi, &p, 0);
    CHECK(p.n <= BANDS_MAX && preset_text(&p, text, sizeof text) && pod_accepts(text));
    p.n = 0, tuning_bands(lo, &p, 0);
    CHECK(preset_text(&p, text, sizeof text) && pod_accepts(text));
    CHECK(strstr(text, "Filter 1: ON LSC Fc 1000 Hz Gain 3 dB Q 0.5\n"));

    /* steps of 0.5 dB, inside each slider's range; Sibilance cuts only */
    CHECK(slider_clamp(1, 1.26) == 1.5 && slider_clamp(1, -1.24) == -1 && slider_clamp(0, 9) == 3);
    CHECK(slider_clamp(6, 2) == 0 && slider_clamp(6, -7) == -6 && !signbit(slider_clamp(2, -0.1)));
}

/* A sine through the preview's chain: its level after the transient is the preset's response
 * plus the Auto preamp, as Q2 Pod's EQ plays it once applied. */
static double chain_level(const chain_t *c, double f) {
    static float lr[2 * 48000];
    chain_mem_t m = { 0 };
    for (int i = 0; i < 48000; ++i) lr[2 * i] = lr[2 * i + 1] = (float)sin(2 * M_PI * f * i / 48000);
    for (int i = 0; i < 48000; i += 1024) chain_run(c, &m, lr + 2 * i, 48000 - i < 1024 ? 48000 - i : 1024);
    double sum = 0; /* RMS over whole cycles: a sample's peak misses a sine near Nyquist */
    for (int i = 24000; i < 48000; ++i) sum += (double)lr[2 * i] * lr[2 * i];
    return 10 * log10(2 * sum / 24000);
}

static void check_chain(void) {
    double v[SLIDERS] = { 2, -3, 1.5, -2, 3, 1, -4, 2.5 };
    preset_t kept = { 0 }, plain = { 0 };
    chain_t c;
    tuning_bands(v, &kept, 1), tuning_bands(v, &plain, 0);
    chain_make(&kept, 48000, &c);
    double pre = preset_auto_preamp(&plain, 48000);
    CHECK(NEAR(20 * log10(c.g), pre, 1e-4) && pre < 0);
    static const double F[] = { 50, 200, 1000, 3000, 7000, 12000 };
    for (int i = 0; i < 6; ++i) {
        double got = chain_level(&c, F[i]), want = preset_db(&plain, F[i], 48000) + pre;
        if (!NEAR(got, want, 0.05)) fprintf(stderr, "%g Hz: %g dB, want %g\n", F[i], got, want);
        CHECK(NEAR(got, want, 0.05));
    }

    /* a slider's step, faded over one block: no jump bigger than the sine's own steps */
    double w[SLIDERS] = { 0 };
    preset_t a = { 0 }, b = { 0 };
    chain_t ca, cb;
    tuning_bands(w, &a, 1), w[2] = 4, tuning_bands(w, &b, 1);
    chain_make(&a, 48000, &ca), chain_make(&b, 48000, &cb);
    static float lr[2 * 4096];
    chain_mem_t m = { 0 };
    for (int i = 0; i < 4096; ++i) lr[2 * i] = lr[2 * i + 1] = (float)(0.5 * sin(2 * M_PI * 120 * i / 48000));
    chain_run(&ca, &m, lr, 2048);
    chain_fade(&ca, &cb, &m, lr + 2 * 2048, 1024);
    chain_run(&cb, &m, lr + 2 * 3072, 1024);
    double jump = 0;
    for (int i = 1; i < 4096; ++i) jump = fmax(jump, fabs(lr[2 * i] - lr[2 * i - 2]));
    CHECK(jump < 0.5 * 2 * M_PI * 120 / 48000 * 1.6 * 1.5); /* +4 dB is 1.6 times the sine */
}

static void check_store(void) {
    char app[PATH_N], path[PATH_N + 32], *s;
    double v[SLIDERS] = { 1.5, 0, -2, 0, 0, 0, -6, 4 }, w[SLIDERS];
    snprintf(app, sizeof app, "%s/card/.attune", dir);
    snprintf(path, sizeof path, "%s/card", dir), mkdir(path, 0755), mkdir(app, 0755);
    paths_init(app);
    tuning_load(w);
    CHECK(tuning_flat(w));
    CHECK(tuning_save(v));
    tuning_load(w);
    CHECK(!memcmp(v, w, sizeof v) && !tuning_flat(w));
    snprintf(path, sizeof path, "%s/tuning.txt", app);
    CHECK(file_put(path, "air=99\nbody=-1.3\njunk\ntilt=\n=4\n", 31, 0));
    tuning_load(w);
    CHECK(w[SLIDERS - 1] == 4 && w[2] == -1.5 && w[0] == 0);
    CHECK(profile_export(0, v));
    snprintf(path, sizeof path, "%s/card/EQ/Attune - Default.txt", dir);
    CHECK((s = file_get(path, 0)) && pod_accepts(s) && strstr(s, "Gain -6 dB Q 3"));
    free(s);
    paths_init(dir);
}

/* Q2 Pod's side of the handover, played by a child: it answers "game" with answer, and removes
 * the file on "music". */
static pid_t fake_pod(const char *answer) {
    pid_t pid = fork();
    if (pid) return pid;
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/q2-attune.audio", dir);
    for (long long end = mono_ms() + 3000; mono_ms() < end; usleep(20000)) {
        char *s = file_get(path, 0);
        if (s && !strcmp(s, "game\n") && answer) file_put(path, answer, strlen(answer), 0);
        if (s && !strcmp(s, "music\n")) unlink(path), free(s), _exit(0);
        free(s);
    }
    _exit(1);
}

static void check_handover(void) {
    char dev[64];
    int g;
    CHECK(sound_answer("plughw:0,0\n", dev, sizeof dev, &g) && !strcmp(dev, "plughw:0,0") && g == -1);
    CHECK(sound_answer("plug:bluealsa 40", dev, sizeof dev, &g) && !strcmp(dev, "plug:bluealsa") && g == 40);
    CHECK(sound_answer("usb h40\n", dev, sizeof dev, &g) && !strcmp(dev, "usb") && g == -1);
    CHECK(!sound_answer("game\n", dev, sizeof dev, &g) && !sound_answer("", dev, sizeof dev, &g) &&
          !sound_answer(0, dev, sizeof dev, &g));
    CHECK(NEAR(bt_gain(100), 1, 1e-6) && NEAR(bt_gain(50), 0.1, 1e-6) && bt_gain(-5) == 0);

    int status;
    pid_t pod = fake_pod("plug:bluealsa 35\n");
    CHECK(sound_take());
    sound_give();
    waitpid(pod, &status, 0);
    CHECK(WIFEXITED(status) && !WEXITSTATUS(status));
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/q2-attune.audio", dir);
    CHECK(access(path, F_OK)); /* Q2 Pod removed it: the music has the sound */
}

/* The page's Tuning row and its actions, with Q2 Pod's EQ answer played by a child. */
static void check_page_tuning(void) {
    char app[PATH_N];
    snprintf(app, sizeof app, "%s/card/.attune", dir);
    paths_init(app);
    reset_eq();
    put("q2-addon.caps", "eq screen audio2 volume player\n");
    double v[SLIDERS] = { 0 };
    tuning_save(v);
    ask("Q2SPOT/1\n1\tmenu\n");
    CHECK(strstr(reply, "screen\ttuning\tTuning\tFlat\t"));
    CHECK(strstr(reply, "action\tapply\tApply\t") && strstr(reply, "action\tsave\tSave to EQ folder\t"));
    v[1] = 2, v[4] = -1, tuning_save(v);
    ask("Q2SPOT/1\n2\tmenu\n");
    CHECK(strstr(reply, "screen\ttuning\tTuning\t2 sliders set\t"));

    pid_t pid = fork();
    if (!pid) { /* Q2 Pod: each new request answered, a preset echoed back */
        char path[PATH_N], done[PATH_N], seen[64] = "";
        snprintf(path, sizeof path, "%s/q2-attune.eq", dir);
        snprintf(done, sizeof done, "%s/q2-attune.eq.done", dir);
        for (long long end = mono_ms() + 4000; mono_ms() < end; usleep(20000)) {
            char *s = file_get(path, 0), ans[8192];
            if (s && strncmp(s, seen, strlen(s) < 63 ? strlen(s) : 63)) {
                size_t sl = strcspn(s, "\n");
                snprintf(seen, sizeof seen, "%.*s", (int)sl, s);
                snprintf(ans, sizeof ans, "%s ok\nmode peq\n%s", seen, strcmp(s + sl, "\nget") ? s + sl + 1 : "");
                file_put(done, ans, strlen(ans), 0);
            }
            free(s);
        }
        _exit(0);
    }
    ask("Q2SPOT/1\n3\tapply\n");
    CHECK(!strncmp(reply, "Q2SPOT/1\n3\tok\tApplied to Pod's EQ\t\n", 36));
    CHECK(serve_eq.state == EQ_OK && peq_bands_on(serve_eq.text) == 2 &&
          strstr(serve_eq.text, "LSC Fc 60 Hz Gain 2 dB"));
    kill(pid, SIGTERM), waitpid(pid, 0, 0);

    ask("Q2SPOT/1\n4\tsave\n");
    CHECK(!strncmp(reply, "Q2SPOT/1\n4\tok\tSaved Attune - Default.txt\t\n", 42));
    put("q2-addon.caps", "eq screen\n");
    ask("Q2SPOT/1\n5\tapply\n");
    CHECK(strstr(reply, "\tbad\t")); /* not on firmware the page says is too old */
    reset_eq();
    paths_init(dir);
}


/* ---- Calibrate ------------------------------------------------------------------------------- */

/* power of x's first n samples at f, by a Hann-windowed DFT bin */
static double tone_power(const float *x, int n, double f) {
    double re = 0, im = 0;
    for (int i = 0; i < n; ++i) {
        double w = 0.5 - 0.5 * cos(2 * M_PI * i / (n - 1)), a = 2 * M_PI * f * i / TONE_RATE;
        re += w * x[i] * cos(a), im -= w * x[i] * sin(a);
    }
    return re * re + im * im;
}

static void check_signals(void) {
    float *a = warble(4000), *b = warble(4000), *c = warble(16000);
    CHECK(a && b && c && !memcmp(a, b, sizeof(float) * BURST)); /* the same each time */
    double sum = 0, peak = 0;
    for (int i = RAMP; i < BURST - RAMP; ++i) sum += (double)a[i] * a[i], peak = fmax(peak, fabs(a[i]));
    double rms = sqrt(sum / (BURST - 2 * RAMP));
    CHECK(NEAR(rms, 1, 0.01) && peak <= M_SQRT2 * 1.001); /* a sine: its peak 3 dB over its RMS */
    CHECK(fabs(a[0]) < 1e-6 && fabs(a[BURST - 1]) < 1e-3 && fabs(a[RAMP / 4]) < 0.2);
    /* its power within +-WARBLE_DEPTH and a little past it, none outside its third octave */
    double in = 0, out = 0, mid = 0;
    for (double f = 1000; f < 20000; f *= pow(2, 1.0 / 48)) {
        double pw = tone_power(a + 4000, 16000, f);
        if (fabs(f / 4000 - 1) <= WARBLE_DEPTH * 1.3) in += pw;
        else if (f < 4000 * pow(2, -1.0 / 6) || f > 4000 * pow(2, 1.0 / 6)) out += pw;
        if (fabs(f / 4000 - 1) < 0.01) mid = pw;
    }
    CHECK(in > 1000 * out && mid > 0);
    CHECK(tone_power(c + 4000, 16000, 16000) > 1000 * tone_power(c + 4000, 16000, 8000));
    /* the sweep: the pitch moves, so no single frequency holds most of its power (a pure tone's
     * would) */
    CHECK(mid < 0.5 * in);
    /* nothing until asked; the reference alone; the pair; silence after each */
    tones_t t = { 0 };
    static float lr[2 * (PAIR_LEN + 2000)];
    t.ref = a, t.test[3] = b;
    tones_fill(&t, lr, 1000);
    double e = 0;
    for (int i = 0; i < 1000; ++i) e += fabs(lr[2 * i]);
    CHECK(e == 0 && t.playing == T_NONE);
    t.kind = T_REF, ++t.req;
    tones_fill(&t, lr, BURST + 2000);
    double ref_e = 0, after = 0;
    int nb = BURST - 2 * RAMP;
    for (int i = RAMP; i < BURST - RAMP; ++i) ref_e += (double)lr[2 * i] * lr[2 * i];
    for (int i = BURST; i < BURST + 2000; ++i) after += fabs(lr[2 * i]);
    CHECK(NEAR(10 * log10(ref_e / nb), REF_DBFS, 0.3) && after == 0 && t.playing == T_NONE);
    t.kind = T_PAIR, t.band = 3, t.against = 0, t.level = 6, ++t.req;
    tones_fill(&t, lr, PAIR_LEN + 2000);
    double gap_e = 0, test_e = 0, big = 0;
    ref_e = after = 0;
    for (int i = 0; i < PAIR_LEN + 2000; ++i) {
        double v = lr[2 * i];
        big = fmax(big, fabs(v));
        CHECK_QUIET(lr[2 * i] == lr[2 * i + 1]);
        if (i >= RAMP && i < BURST - RAMP) ref_e += v * v;
        else if (i >= BURST && i < BURST + GAP) gap_e += v * v;
        else if (i >= BURST + GAP + RAMP && i < PAIR_LEN - RAMP) test_e += v * v;
        else if (i >= PAIR_LEN) after += fabs(v);
    }
    CHECK(NEAR(10 * log10(ref_e / nb), REF_DBFS, 0.3) && gap_e == 0 && after == 0);
    CHECK(NEAR(10 * log10(test_e / nb), REF_DBFS + 6, 0.3) && big <= PEAK_MAX);
    /* a level set after the ask waits for the next */
    t.level = -12, ++t.req;
    tones_fill(&t, lr, BURST + GAP);
    t.level = 0;
    tones_fill(&t, lr, BURST);
    test_e = 0;
    for (int i = RAMP; i < BURST - RAMP; ++i) test_e += (double)lr[2 * i] * lr[2 * i];
    CHECK(NEAR(10 * log10(test_e / nb), REF_DBFS - 12, 0.3));
    /* against a band: that band first, at the reference's level */
    t.test[2] = c, t.against = 3, t.level = 0, ++t.req;
    tones_fill(&t, lr, BURST);
    CHECK(NEAR(lr[2 * 5000], c[5000] * pow(10, REF_DBFS / 20), 1e-6));
    t.test[2] = 0, t.against = 0;
    /* quiet drops the ask at once */
    ++t.req;
    tones_fill(&t, lr, 1000);
    t.quiet = 1;
    tones_fill(&t, lr, 100);
    CHECK(lr[0] == 0 && lr[198] == 0 && t.playing == T_NONE);
    t.quiet = 0;
    tones_fill(&t, lr, 100);
    CHECK(lr[0] == 0 && t.playing == T_NONE); /* nothing asked since */
    free(a), free(b), free(c);
}

/* a listener whose band k sounds as loud as 1 kHz at m[k] dB: for a comparison, the test sounds
 * as loud as what it is against at m[test] - m[against]; "same" within 0.75 dB of that, else
 * louder above it and quieter below; bias shifts one comparison's truth (a misjudged one) */
static int listener(const session_t *s, const double *m, int odd, double bias) {
    const cmp_t *c = &CAL_CMP[s->cur];
    double truth = m[c->test] - (c->against < 0 ? 0 : m[c->against]) + (s->cur == odd ? bias : 0);
    double l = s->c[s->cur].level;
    return fabs(l - truth) < 0.75 ? ANS_SAME : l > truth ? ANS_LOUDER : ANS_QUIETER;
}

static int run_session(session_t *s, unsigned seed, const double *m, int odd, double bias, double *got) {
    double d[CAL_CMPS];
    int n = 0, done = 0;
    session_init(s, seed);
    while (!done && n < 600) done = session_answer(s, listener(s, m, odd, bias)), ++n;
    for (int c = 0; c < CAL_CMPS; ++c) d[c] = session_diff(s, c);
    session_solve(d, got);
    return done ? n : -1;
}

static void check_session(void) {
    static const double M[CAL_BANDS] = { 0, -2.5, -6, -3, 0.5, 1, 4, 2, -5.5, -1 };
    session_t s;
    double got[CAL_BANDS];
    session_init(&s, 12345);
    for (int i = 0; i < CAL_CMPS; ++i)
        CHECK_QUIET(fabs(s.c[i].level) <= CAL_START && s.c[i].level == floor(s.c[i].level) && s.c[i].step == CAL_STEP0);
    CHECK(s.cur >= 0 && s.cur < CAL_CMPS && session_progress(&s) == 0);
    /* every band in the chain, every chain link anchored back to 1 kHz */
    int seen[CAL_BANDS] = { 0 }, anchors = 0;
    for (int c = 0; c < CAL_CMPS; ++c) seen[CAL_CMP[c].test]++, anchors += CAL_CMP[c].against < 0;
    for (int i = 0; i < CAL_BANDS; ++i) CHECK_QUIET(seen[i] >= 1);
    CHECK(anchors >= 2);
    /* the solve: exact differences give the matches back */
    double d[CAL_CMPS];
    for (int c = 0; c < CAL_CMPS; ++c) d[c] = M[CAL_CMP[c].test] - (CAL_CMP[c].against < 0 ? 0 : M[CAL_CMP[c].against]);
    session_solve(d, got);
    for (int i = 0; i < CAL_BANDS; ++i) CHECK_QUIET(NEAR(got[i], M[i], 1e-9));
    /* a whole session by a listener who says "same" within 0.75 dB: each comparison as close as
     * that, each band within twice it (the chain's small misses add, the anchors bound them) */
    int n = run_session(&s, 12345, M, -1, 0, got);
    CHECK(n > 0 && n == s.answers && n <= CAL_CMPS * CAL_TRIALS && session_progress(&s) == 1);
    for (int i = 0; i < CAL_BANDS; ++i) CHECK_QUIET(NEAR(got[i], M[i], 1.5));
    printf("staircases: %d answers for %d comparisons\n", n, CAL_CMPS);
    double worst = 0;
    for (unsigned seed = 1; seed < 40; ++seed) { /* any order and start */
        run_session(&s, seed, M, -1, 0, got);
        for (int i = 0; i < CAL_BANDS; ++i) worst = fmax(worst, fabs(got[i] - M[i]));
    }
    CHECK(worst <= 1.5);
    /* one link misjudged by 4 dB: spread, not carried whole up the chain */
    run_session(&s, 3, M, 4, 4, got);
    worst = 0;
    for (int i = 0; i < CAL_BANDS; ++i) worst = fmax(worst, fabs(got[i] - M[i]));
    CHECK(worst < 3.5); /* less than the 4 dB, which the chain alone would carry whole */
    printf("one link 4 dB off: worst band %.1f dB off\n", worst);
    /* "same" turns and tries the other side, finer */
    session_init(&s, 5);
    int c = s.cur;
    double l0 = s.c[c].level;
    double down = fmax(CAL_MIN, l0 - CAL_STEP0), half = fmax(CAL_STEP_MIN, CAL_STEP0 / 2);
    session_answer(&s, ANS_LOUDER); /* down a first step */
    while (s.cur != c) session_answer(&s, ANS_QUIETER);
    session_answer(&s, ANS_SAME); /* a turn there, then up half a step */
    CHECK(s.c[c].nrev == 1 && s.c[c].rev[0] == down && s.c[c].level == down + half);
    double up = s.c[c].level;
    while (s.cur != c) session_answer(&s, ANS_QUIETER);
    session_answer(&s, ANS_LOUDER); /* a turn after the up: its middle recorded, the finest step */
    CHECK(s.c[c].nrev == 2 && s.c[c].step == CAL_STEP_MIN && s.c[c].rev[1] == (up + down) / 2);
    session_t u;
    session_init(&u, 999), session_init(&s, 12345);
    int differ = 0;
    for (int i = 0; i < CAL_CMPS; ++i) differ += u.c[i].level != s.c[i].level;
    CHECK(differ); /* another seed, other starts */
}

static double max_miss(const calib_t *c) {
    preset_t p = { 0 };
    double m = 0;
    calib_bands(c, 100, &p, 0);
    for (int i = 0; i < CAL_BANDS; ++i) m = fmax(m, fabs(preset_db(&p, CAL_FC[i], 48000) - c->corr[i]));
    return m;
}

static void check_fit(void) {
    char text[4096];
    calib_t c = { .have = 1, .strength = 100 };
    /* no differences: no filters */
    calib_fit(&c);
    CHECK(c.nf == 0 && c.err < 0.01);
    /* a peak too loud at 3.15 kHz and a dip at 8 kHz */
    static const double M[CAL_BANDS] = { 0, -2, -6, -3, 0, 1, 4, 2, 0, -1 };
    memcpy(c.match, M, sizeof M);
    calib_fit(&c);
    CHECK(c.corr[2] < -3 && c.corr[2] >= -CAL_CAP); /* cut, smoothed */
    CHECK(c.corr[6] > 0 && c.corr[6] <= 1.5);        /* a boost, halved */
    CHECK(c.nf >= 1 && c.nf <= CAL_FILTERS && c.err <= 1.0 && max_miss(&c) <= 1.0);
    for (int j = 0; j < c.nf; ++j)
        CHECK_QUIET(c.f[j].type == F_PK && c.f[j].fc >= 1000 && c.f[j].fc <= 20000 && c.f[j].q >= 0.7 &&
                    c.f[j].q <= 4 && fabs(c.f[j].gain) <= 2 * CAL_CAP);
    /* the cap: everything far too loud */
    for (int i = 0; i < CAL_BANDS; ++i) c.match[i] = -12;
    calib_fit(&c);
    for (int i = 0; i < CAL_BANDS; ++i) CHECK_QUIET(c.corr[i] == -CAL_CAP);
    CHECK(c.nf <= CAL_FILTERS && c.err <= 1.0);
    /* a jagged one: still within 8 filters, close at the centres */
    static const double J[CAL_BANDS] = { 3, -5, 4, -6, 2, -4, 6, -3, 1, -8 };
    memcpy(c.match, J, sizeof J);
    calib_fit(&c);
    CHECK(c.nf <= CAL_FILTERS && max_miss(&c) <= 1.5);
    /* strength scales it: at 50% about half at each centre */
    memcpy(c.match, M, sizeof M);
    calib_fit(&c);
    preset_t half = { 0 };
    calib_bands(&c, 50, &half, 0);
    for (int i = 0; i < CAL_BANDS; ++i) CHECK_QUIET(NEAR(preset_db(&half, CAL_FC[i], 48000), c.corr[i] / 2, 0.6));
    preset_t none = { 0 }, kept = { 0 };
    calib_bands(&c, 0, &none, 0), calib_bands(&c, 0, &kept, 1);
    CHECK(none.n == 0 && kept.n == c.nf && preset_db(&kept, 3175, 48000) == 0);
    /* with every slider at an end, the preset stays within 20 bands and Pod takes it */
    double v[SLIDERS];
    for (int i = 0; i < SLIDERS; ++i) v[i] = SLIDER[i].min;
    c.strength = 70;
    preset_t all = { 0 };
    profile_bands(&c, v, &all, 0);
    CHECK(all.n <= BANDS_MAX && all.n == c.nf + SLIDERS + 1);
    CHECK(profile_text(&c, v, text, sizeof text) && pod_accepts(text));
    /* the preview's chain (keep) and Apply's text give the same response */
    preset_t k2 = { 0 };
    profile_bands(&c, v, &k2, 1);
    for (double f = 30; f < 20000; f *= 1.5) CHECK_QUIET(NEAR(preset_db(&k2, f, 48000), preset_db(&all, f, 48000), 1e-9));
    /* the target: 0 to 1 kHz, the centres, held past the last */
    CHECK(calib_target(&c, 500) == 0 && calib_target(&c, 1000) == 0 && NEAR(calib_target(&c, 2000), c.corr[0], 1e-9) &&
          NEAR(calib_target(&c, 8000), c.corr[6], 1e-9) && calib_target(&c, 20000) == c.corr[9]);
}

static void check_calib_store(void) {
    char app[PATH_N], path[PATH_N + 32];
    snprintf(app, sizeof app, "%s/card/.attune", dir);
    paths_init(app);
    snprintf(path, sizeof path, "%s/calib.txt", app), unlink(path);
    snprintf(path, sizeof path, "%s/calib.txt.1", app), unlink(path);
    calib_t c = { 0 }, d, e;
    CHECK(!calib_load(&d) && !d.have);
    static const double M[CAL_BANDS] = { 0, -2, -6, -3, 0, 1, 4, 2, 0, -1.5 };
    memcpy(c.match, M, sizeof M), c.have = 1, c.strength = 60;
    CHECK(calib_save(&c, 1) && strlen(c.date) == 16);
    CHECK(calib_load(&d) && d.have && d.strength == 60 && !memcmp(d.match, M, sizeof M) && d.nf > 0);
    CHECK(!calib_load_prev(&e));
    /* a second session: the first moves to .1; a strength change keeps it there */
    c.match[2] = -4;
    CHECK(calib_save(&c, 1) && calib_load_prev(&e) && e.match[2] == -6);
    c.strength = 30;
    CHECK(calib_save(&c, 0) && calib_load(&d) && d.strength == 30 && calib_load_prev(&e) && e.match[2] == -6);
    CHECK(NEAR(calib_diff(&d, &e), fabs(d.corr[1] - e.corr[1]) > fabs(d.corr[2] - e.corr[2]) ? fabs(d.corr[1] - e.corr[1]) : calib_diff(&d, &e), 1e-9));
    /* discard: the one before back */
    CHECK(calib_discard() && calib_load(&d) && d.match[2] == -6 && !calib_load_prev(&e));
    /* not whole, or strength out of range */
    snprintf(path, sizeof path, "%s/calib.txt", app);
    CHECK(file_put(path, "strength=55\nmatch2000=1\n", 24, 0) && !calib_load(&d));
    CHECK(calib_discard() && !calib_load(&d)); /* none before it: none at all */
    /* the page: the Calibrate row says the date and strength; Apply sends both */
    memcpy(c.match, M, sizeof M), c.strength = 50;
    calib_save(&c, 1);
    reset_eq();
    put("q2-addon.caps", "eq screen audio2 volume player\n");
    ask("Q2SPOT/1\n1\tmenu\n");
    char want[96];
    snprintf(want, sizeof want, "screen\tcalibrate\tCalibrate\t%.10s, strength 50%%25\t", c.date); /* %25: %, escaped */
    CHECK(strstr(reply, want) && strstr(reply, "Send calibration and Tuning to Pod's EQ"));
    double v[SLIDERS] = { 0 };
    char text[4096];
    calib_fit(&c);
    CHECK(profile_text(&c, v, text, sizeof text) && pod_accepts(text) && strstr(text, "ON PK Fc"));
    /* Reset: the row only with a calibration; after it none, the one reset kept as the one before */
    CHECK(strstr(reply, "action\tuncal\tReset calibration\t"));
    CHECK(strstr(ask("Q2SPOT/1\n2\tuncal\n"), "\n2\tok\tCalibration reset. Apply to update Pod's EQ\t"));
    calib_t gone;
    CHECK(!calib_load(&gone) && calib_load_prev(&gone) && !memcmp(gone.match, M, sizeof M));
    ask("Q2SPOT/1\n3\tmenu\n");
    CHECK(!strstr(reply, "uncal") && strstr(reply, "Calibrate\tNot yet") && strstr(reply, "Send Tuning to Pod's EQ"));
    CHECK(strstr(ask("Q2SPOT/1\n4\tuncal\n"), "\terror\tThere's no calibration"));
    snprintf(path, sizeof path, "%s/calib.txt", app), unlink(path);
    snprintf(path, sizeof path, "%s/calib.txt.1", app), unlink(path);
    reset_eq();
    paths_init(dir);
}

/* ---- The preview song -------------------------------------------------------------------- */

static void touch(const char *path) {
    FILE *f = fopen(path, "w");
    if (f) fclose(f);
}

static void check_preview_song(void) {
    char app[PATH_N + 16], card[PATH_N], p[PATH_N + 64], want[PATH_N + 128];
    snprintf(card, sizeof card, "%s/card", dir);
    snprintf(app, sizeof app, "%s/.attune", card);
    paths_init(app);
    snprintf(p, sizeof p, "%s/preview.txt", app), unlink(p);
    reset_eq();
    put("q2-addon.caps", "eq screen audio2 volume player pages\n");
    snprintf(p, sizeof p, "%s/a folder", card), mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/B Folder", card), mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/.hidden", card), mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/z.flac", card), touch(p);
    snprintf(p, sizeof p, "%s/A.MP3", card), touch(p);
    snprintf(p, sizeof p, "%s/cover.jpg", card), touch(p);
    for (int i = 0; i < 60; ++i) snprintf(p, sizeof p, "%s/B Folder/%02d song.flac", card, i), touch(p);
    unlink(strcat(strcpy(p, dir), "/q2-player"));

    ask("Q2SPOT/1\n1\tmenu\n");
    CHECK(strstr(reply, "list\tsong\tPreview song\tNone yet: choose one for Tuning\t"));
    /* the card's root: folders, then songs, no hidden folder, no other file, nothing playing */
    ask("Q2SPOT/1\n2\tsong\n");
    char *a = strstr(reply, "\ta folder\t"), *b = strstr(reply, "\tB Folder\t"), *c = strstr(reply, "\tA\t"),
         *z = strstr(reply, "\tz\t");
    CHECK(a && b && c && z && a < b && b < c && c < z);
    CHECK(!strstr(reply, "hidden") && !strstr(reply, ".attune") && !strstr(reply, "cover") &&
          !strstr(reply, "playing now") && !strstr(reply, "\tpages\t"));
    snprintf(want, sizeof want, "list\tsong\tB Folder\t\t%s/B Folder\t", card);
    CHECK(strstr(reply, want));
    /* the song playing first, when it is on the card */
    snprintf(want, sizeof want, "status=playing\npath=%s/z.flac\ntitle=Zed\n", card);
    put("q2-player", want);
    ask("Q2SPOT/1\n3\tsong\n");
    snprintf(want, sizeof want, "action\tpick\tUse the song playing now\tZed\t%s/z.flac\t", card);
    CHECK(strstr(reply, "\n3\tok\t\t\n") && strstr(reply, want) && strstr(reply, want) < strstr(reply, "\ta folder\t"));
    put("q2-player", "status=playing\npath=/elsewhere/x.flac\ntitle=X\n");
    ask("Q2SPOT/1\n4\tsong\n");
    CHECK(!strstr(reply, "playing now"));
    /* a folder of 60: 50, then the rest from the cursor */
    snprintf(want, sizeof want, "Q2SPOT/1\n5\tsong\t%s/B Folder\n", card);
    ask(want);
    int rows = 0;
    for (char *l = strchr(reply, '\n'); l && (l = strchr(l + 1, '\n')) && l[1];) ++rows;
    CHECK(strstr(reply, "\n5\tok\tpages\t50\n") && rows == 50 && strstr(reply, "\t00 song\t") && !strstr(reply, "\t50 song\t"));
    snprintf(want, sizeof want, "Q2SPOT/1\n6\tsong\t%s/B Folder\t50\n", card);
    ask(want);
    CHECK(strstr(reply, "\n6\tok\t\t\n") && strstr(reply, "\t50 song\t") && strstr(reply, "\t59 song\t") && !strstr(reply, "\t49 song\t"));
    /* the pick: only a song on the card */
    ask("Q2SPOT/1\n7\tpick\t/etc/passwd\n");
    CHECK(strstr(reply, "\terror\t"));
    snprintf(want, sizeof want, "Q2SPOT/1\n8\tpick\t%s/cover.jpg\n", card);
    CHECK(strstr(ask(want), "\terror\t"));
    snprintf(want, sizeof want, "Q2SPOT/1\n9\tpick\t%s/../card/../z.flac\n", card);
    CHECK(strstr(ask(want), "\terror\t"));
    snprintf(want, sizeof want, "Q2SPOT/1\n10\tsong\t%s/..\n", card);
    CHECK(strstr(ask(want), "\terror\t"));
    snprintf(want, sizeof want, "Q2SPOT/1\n11\tpick\t%s/B Folder/07 song.flac\n", card);
    CHECK(!strncmp(ask(want), "Q2SPOT/1\n11\tok\tPreview song: 07 song\t", 37));
    char song[PATH_N];
    snprintf(want, sizeof want, "%s/B Folder/07 song.flac", card);
    CHECK(preview_song(song, sizeof song) && !strcmp(song, want));
    ask("Q2SPOT/1\n12\tmenu\n");
    CHECK(strstr(reply, "list\tsong\tPreview song\t07 song\t"));
    snprintf(want, sizeof want, "Q2SPOT/1\n13\tsong\t%s/B Folder\n", card);
    CHECK(strstr(ask(want), "action\tpick\t07 song\tPreview song\t"));
    put("q2-addon.caps", "eq screen audio2 volume player\n"); /* no pages: More… instead */
    snprintf(want, sizeof want, "Q2SPOT/1\n14\tsong\t%s/B Folder\n", card);
    CHECK(strstr(ask(want), "\n14\tok\t\t50\n"));
    unlink(strcat(strcpy(p, dir), "/q2-player"));
    reset_eq();
    paths_init(dir);
}

/* Q2 Pod's player, played by a child: it answers a pause request ok. */
static void check_player_pause(void) {
    char path[PATH_N], *s = 0;
    put("q2-addon.caps", "player audio2\n");
    snprintf(path, sizeof path, "%s/q2-attune.player", dir), unlink(path);
    put("q2-player", "status=paused\npath=/mnt/mmc/x.flac\n");
    CHECK(player_pause() && access(path, F_OK)); /* not playing: nothing asked */
    put("q2-player", "title=x\nstatus=playing\n");
    pid_t pid = fork();
    if (!pid) {
        char done[PATH_N];
        snprintf(done, sizeof done, "%s/q2-attune.player.done", dir);
        for (long long end = mono_ms() + 3000; mono_ms() < end; usleep(10000)) {
            char *q = file_get(path, 0), ans[64];
            if (q && strstr(q, "\npause\n")) {
                snprintf(ans, sizeof ans, "%.*s ok\n", (int)strcspn(q, "\n"), q);
                file_put(done, ans, strlen(ans), 0), free(q), _exit(0);
            }
            free(q);
        }
        _exit(1);
    }
    CHECK(player_pause());
    int st;
    waitpid(pid, &st, 0);
    CHECK(WIFEXITED(st) && !WEXITSTATUS(st) && (s = file_get(path, 0)) && strstr(s, "\npause\n"));
    free(s);
    put("q2-addon.caps", "audio2\n");
    CHECK(!player_pause()); /* firmware without player control */
    unlink(path);
    snprintf(path, sizeof path, "%s/q2-player", dir), unlink(path);
}

int main(void) {
    snprintf(dir, sizeof dir, "/tmp/attune-check.XXXXXX");
    if (!mkdtemp(dir)) return perror("mkdtemp"), 1;
    setenv("ATTUNE_TMP", dir, 1);
    paths_init(dir);
    check_caps();
    check_requests();
    check_menu();
    check_answers();
    check_log();
    check_socket();
    check_biquads();
    check_sliders();
    check_chain();
    check_store();
    check_handover();
    check_page_tuning();
    check_signals();
    check_session();
    check_fit();
    check_calib_store();
    check_preview_song();
    check_player_pause();
    if (!fails) {
        char cmd[PATH_N];
        snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
        if (system(cmd)) fprintf(stderr, "couldn't remove %s\n", dir);
    }
    printf("%d checks, %d failed\n", checks, fails);
    return !!fails;
}
