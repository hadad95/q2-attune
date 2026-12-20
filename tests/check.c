/* Host checks (make check): Q2SPOT/1 replies, the caps file, the EQ request and its answers, the
 * log, the server over its socket, the filters, the store, and Calibrate's signals, session and fit. Q2 Pod's side is played by writing its files by hand. */
#include "attune.h"
#include "screen.h"
#include "sound.h"
#include <dirent.h>
#include <fcntl.h>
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
    char logp[PATH_N + 16], want[64], *lg;
    snprintf(logp, sizeof logp, "%s/attune.log", dir), unlink(logp);
    ask("Q2SPOT/1\n5\tmenu\n");
    CHECK(strstr(reply, "Pod's EQ\tAdvanced (PEQ) on, 2 bands\t") && !strstr(reply, "refresh"));
    /* a page's "get": its answer one line in the log, without the PEQ */
    snprintf(want, sizeof want, "eq: %s get ok, mode peq, 2 bands on", seq);
    CHECK((lg = file_get(logp, 0)) && strstr(lg, want) && !strstr(lg, "Fc 8000"));
    free(lg);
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

/* the server ends itself once idle, but not while a full-screen run holds its lock */
static void check_idle(void) {
    setenv("ATTUNE_IDLE_MS", "600", 1);
    pid_t run = fork(); /* a run holds the lock; the parent must not, or the children inherit it */
    if (!run) run_hold(), pause(), _exit(0);
    for (int i = 0; i < 100 && !run_held(); ++i) usleep(20000);
    CHECK(run_held());
    pid_t pid = fork();
    if (!pid) _exit(serve_main());
    usleep(1800000); /* three idle periods */
    int status = 0, r = waitpid(pid, &status, WNOHANG);
    CHECK(r == 0);
    kill(run, SIGKILL), waitpid(run, &status, 0);
    CHECK(!run_held());
    for (int i = 0; i < 150 && !(r = waitpid(pid, &status, WNOHANG)); ++i) usleep(20000);
    CHECK(r == pid && WIFEXITED(status) && !WEXITSTATUS(status));
    if (!r) kill(pid, SIGKILL), waitpid(pid, &status, 0);
    setenv("ATTUNE_IDLE_MS", "1500", 1);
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
    /* a sweep, its coefficients worked out once, gives each point's response exactly */
    {
        double f[40], db[40];
        int same = 1;
        for (int i = 0; i < 40; ++i) f[i] = 20 * pow(1000, i / 39.0);
        preset_response(&p, 48000, f, db, 40);
        for (int i = 0; i < 40; ++i) same &= db[i] == preset_db(&p, f[i], 48000);
        CHECK(same);
    }

    for (int i = 0; i < SLIDERS; ++i) lo[i] = SLIDER[i].min, hi[i] = SLIDER[i].max;
    p.n = 0, tuning_bands(hi, &p, 0);
    CHECK(p.n <= BANDS_MAX && preset_text(&p, text, sizeof text) && pod_accepts(text));
    p.n = 0, tuning_bands(lo, &p, 0);
    CHECK(preset_text(&p, text, sizeof text) && pod_accepts(text));
    CHECK(strstr(text, "Filter 1: ON LSC Fc 1000 Hz Gain 3 dB Q 0.5\n"));

    /* steps of 0.5 dB, inside each slider's range; Sibilance cuts only */
    CHECK(slider_clamp(1, 1.26) == 1.5 && slider_clamp(1, -1.24) == -1 && slider_clamp(0, 9) == 3);
    CHECK(slider_clamp(6, 2) == 0 && slider_clamp(6, -10) == -9 && slider_clamp(6, -7) == -7 && slider_clamp(2, 7) == 6 && !signbit(slider_clamp(2, -0.1)));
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

/* The app's folder on card, made, and both in use. */
static void use_app(char *app, size_t n, const char *card, const char *folder) {
    char cmd[2 * PATH_N];
    snprintf(app, n, "%s/%s", card, folder);
    snprintf(cmd, sizeof cmd, "mkdir -p '%s'", app);
    CHECK(!system(cmd));
    snprintf(card_dir, sizeof card_dir, "%s", card);
    paths_init(app);
}

static void check_store(void) {
    char app[PATH_N], path[PATH_N + 32], *s;
    double v[SLIDERS] = { 1.5, 0, -2, 0, 0, 0, -6, 4 }, w[SLIDERS];
    snprintf(path, sizeof path, "%s/card", dir);
    use_app(app, sizeof app, path, ".attune");
    tuning_load(w);
    CHECK(tuning_flat(w));
    CHECK(tuning_save(v));
    tuning_load(w);
    CHECK(!memcmp(v, w, sizeof v) && !tuning_flat(w));
    snprintf(path, sizeof path, "%s/profiles/Default/tuning.txt", app); /* the Default profile's */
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
    char app[PATH_N], want_applied[PATH_N + 16];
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

    /* Q2 Pod: each new request answered; it keeps its PEQ, the user's at first, which a preset
     * replaces and a get gives back */
    static const char USER_PEQ[] = "Filter 1: ON PK Fc 500 Hz Gain -3 dB Q 1\n";
    char eqp[PATH_N + 32], bak[PATH_N + 32], *b;
    snprintf(eqp, sizeof eqp, "%s/q2-attune.eq", dir);
    snprintf(bak, sizeof bak, "%s/card/EQ/before_attune.txt", dir), unlink(bak);
    snprintf(want_applied, sizeof want_applied, "%s/applied.txt", app), unlink(want_applied);
    unlink(eqp);
    pid_t pid = fork();
    if (!pid) {
        char done[PATH_N], seen[64] = "", peq[4096];
        snprintf(done, sizeof done, "%s/q2-attune.eq.done", dir);
        snprintf(peq, sizeof peq, "%s", USER_PEQ);
        for (long long end = mono_ms() + 8000; mono_ms() < end; usleep(20000)) {
            char *s = file_get(eqp, 0), ans[8192];
            if (s && strncmp(s, seen, strlen(s) < 63 ? strlen(s) : 63)) {
                size_t sl = strcspn(s, "\n");
                snprintf(seen, sizeof seen, "%.*s", (int)sl, s);
                if (strcmp(s + sl, "\nget")) snprintf(peq, sizeof peq, "%s", s + sl + 1);
                snprintf(ans, sizeof ans, "%s ok\nmode peq\n%s", seen, peq);
                file_put(done, ans, strlen(ans), 0);
            }
            free(s);
        }
        _exit(0);
    }
    char logp[PATH_N + 16], *lg;
    snprintf(logp, sizeof logp, "%s/attune.log", app_dir), unlink(logp);
    ask("Q2SPOT/1\n3\tapply\n");
    /* the first Apply keeps the user's PEQ, and says where */
    CHECK(strstr(reply, "Q2SPOT/1\n3\tok\tApplied. The EQ before is in EQ/before_attune.txt\t\n") == reply);
    CHECK((b = file_get(bak, 0)) && !strcmp(b, USER_PEQ));
    free(b);
    /* an Apply's answer: the whole PEQ in the log */
    CHECK((lg = file_get(logp, 0)) && strstr(lg, " set ok, mode peq, 2 bands on") && strstr(lg, "LSC Fc 60 Hz"));
    free(lg);
    CHECK(serve_eq.state == EQ_OK && peq_bands_on(serve_eq.text) == 2 &&
          strstr(serve_eq.text, "LSC Fc 60 Hz Gain 2 dB"));
    /* again: Pod's PEQ is Attune's own now, so the user's stays kept */
    v[1] = 3, tuning_save(v);
    ask("Q2SPOT/1\n6\tapply\n");
    CHECK(strstr(reply, "Q2SPOT/1\n6\tok\tApplied Default to Pod's EQ\t\n") == reply);
    CHECK((b = file_get(bak, 0)) && !strcmp(b, USER_PEQ) && strstr(serve_eq.text, "Gain 3 dB"));
    free(b);
    /* a PEQ changed since on Pod's EQ page: kept in its place */
    CHECK(file_put(want_applied, "Filter 1: ON PK Fc 9 Hz Gain 1 dB Q 1\n", 38, 0));
    ask("Q2SPOT/1\n7\tapply\n");
    CHECK(strstr(reply, "EQ/before_attune.txt") && (b = file_get(bak, 0)) && strstr(b, "Gain 3 dB"));
    free(b);
    /* one that can't be kept: Pod's EQ left alone */
    CHECK(file_put(want_applied, "x", 1, 0));
    unlink(bak), mkdir(bak, 0755); /* a folder in its place: unwritable */
    v[1] = 4, tuning_save(v);
    ask("Q2SPOT/1\n8\tapply\n");
    CHECK(strstr(reply, "\tok\tPod's EQ: unchanged, as before_attune.txt couldn't be saved\t"));
    CHECK(serve_eq.state == EQ_ERROR);
    CHECK(eq_send(&serve_eq, "get"));
    for (int i = 0; i < 100 && eq_poll(&serve_eq) == EQ_WAITING; ++i) usleep(50000);
    CHECK(serve_eq.state == EQ_OK && strstr(serve_eq.text, "Gain 3 dB")); /* still the one before */
    rmdir(bak);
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
    float *a = tone_burst(4000), *b = tone_burst(4000), *c = tone_burst(16000);
    CHECK(a && b && c && !memcmp(a, b, sizeof(float) * BURST)); /* the same each time */
    double sum = 0, peak = 0;
    for (int i = RAMP; i < BURST - RAMP; ++i) sum += (double)a[i] * a[i], peak = fmax(peak, fabs(a[i]));
    double rms = sqrt(sum / (BURST - 2 * RAMP));
    CHECK(NEAR(rms, 1, 0.01) && peak <= CREST); /* the loudest test (+12 dB) within PEAK_MAX */
    CHECK(pow(10, (REF_DBFS + CAL_MAX) / 20) * CREST <= PEAK_MAX);
    CHECK(fabs(a[0]) < 1e-6 && fabs(a[BURST - 1]) < 1e-3 && fabs(a[RAMP / 4]) < 0.2);
    /* its power at its frequency, a hundred times what a third of an octave off has; none at the
     * octave below */
    double at = 0, off = 0;
    for (double d = -0.02; d <= 0.02; d += 0.005) at += tone_power(a + 4000, 16000, 4000 * (1 + d));
    for (double d = -0.02; d <= 0.02; d += 0.005)
        off += tone_power(a + 4000, 16000, 4000 * pow(2, 1.0 / 3) * (1 + d)) + tone_power(a + 4000, 16000, 4000 * pow(2, -1.0 / 3) * (1 + d));
    CHECK(at > 100 * off);
    CHECK(tone_power(c + 4000, 16000, 16000) > 1000 * tone_power(c + 4000, 16000, 8000));
    /* the warble: its pitch moves, so its own frequency holds less than all of it */
    CHECK(tone_power(a + 4000, 16000, 4000) < 0.8 * at);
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

/* The listener's error: each answer judged off by a random amount, a normal spread of this
 * standard deviation, dB (0: a perfect listener). Its own generator, so a run is repeatable. */
static double listen_sd, listen_same = 0.75;
static unsigned long long listen_seed = 88172645463325252ULL;

static double listen_error(void) {
    double u[2];
    for (int i = 0; i < 2; ++i) {
        listen_seed ^= listen_seed << 13, listen_seed ^= listen_seed >> 7, listen_seed ^= listen_seed << 17;
        u[i] = ((double)(listen_seed >> 11) + 0.5) / 9007199254740992.0;
    }
    return listen_sd * sqrt(-2 * log(u[0])) * cos(2 * M_PI * u[1]);
}

/* a listener whose band k sounds as loud as 1 kHz at m[k] dB: for a comparison, the test sounds
 * as loud as what it is against at m[test] - m[against]; "same" within listen_same of that,
 * else louder above it and quieter below; bias shifts one comparison's truth (a misjudged one), and
 * listen_sd blurs every answer */
static int listener(const session_t *s, const double *m, int odd, double bias) {
    const cmp_t *c = &CAL_CMP[s->cur];
    double truth = m[c->test] - (c->against < 0 ? 0 : m[c->against]) + (s->cur == odd ? bias : 0) +
                   (listen_sd ? listen_error() : 0);
    double l = s->c[s->cur].level;
    return fabs(l - truth) < listen_same ? ANS_SAME : l > truth ? ANS_LOUDER : ANS_QUIETER;
}

static int run_session(session_t *s, unsigned seed, const double *m, int odd, double bias, double *got) {
    double d[CAL_CMPS];
    int n = 0, done = 0;
    session_init(s, seed);
    while (!done && n < 600) done = session_answer(s, listener(s, m, odd, bias)), ++n;
    for (int c = 0; c < CAL_CMPS; ++c) d[c] = session_diff(s, c);
    session_solve(d, 0, got);
    return done ? n : -1;
}

/* Calibrate redraws when an ask's phase changes, and sleeps until then */
static void check_phases(void) {
    static const int PAIR[][2] = { { P_BEFORE, 0 }, { P_REF, 500 }, { P_GAP, 650 }, { P_TEST, 1150 } };
    int next;
    for (int i = 0; i < 4; ++i) { /* up to each phase's end, and over it */
        CHECK(tones_phase(T_PAIR, PAIR[i][1] - 1, &next) == PAIR[i][0] && next == 1);
        CHECK(tones_phase(T_PAIR, PAIR[i][1], &next) == PAIR[i][0] + 1);
    }
    CHECK(tones_phase(T_PAIR, 1150, &next) == P_OVER && next == -1);
    CHECK(tones_phase(T_REF, -110, &next) == P_BEFORE && next == 110);
    CHECK(tones_phase(T_REF, 0, &next) == P_REF && next == 500);
    CHECK(tones_phase(T_REF, 500, &next) == P_OVER && next == -1);
    CHECK(tones_phase(T_NONE, -1, &next) == P_OVER && next == -1);
    int seen = 0; /* sleeping each time until the change: 4 of them, then no more */
    for (long long ms = -110; tones_phase(T_PAIR, ms, &next) != P_OVER; ms += next) ++seen;
    CHECK(seen == 4);
}

static void check_session(void) {
    static const double M[CAL_BANDS] = { 0, -2.5, -6, -3, 0.5, 1, 4, 2, -5.5 };
    session_t s;
    double got[CAL_BANDS];
    session_init(&s, 12345);
    for (int i = 0; i < CAL_CMPS; ++i)
        CHECK_QUIET(fabs(fabs(s.c[i].level) - CAL_START) <= 1 && s.c[i].level * s.c[i].side > 0);
    CHECK(s.cur >= 0 && s.cur < CAL_CMPS && session_progress(&s) == 0);
    /* every band in the chain, every chain link anchored back to 1 kHz */
    int seen[CAL_BANDS] = { 0 }, anchors = 0;
    for (int c = 0; c < CAL_CMPS; ++c) seen[CAL_CMP[c].test]++, anchors += CAL_CMP[c].against < 0;
    for (int i = 0; i < CAL_BANDS; ++i) CHECK_QUIET(seen[i] >= 1);
    CHECK(anchors >= 2);
    /* the solve: exact differences give the matches back */
    double d[CAL_CMPS];
    for (int c = 0; c < CAL_CMPS; ++c) d[c] = M[CAL_CMP[c].test] - (CAL_CMP[c].against < 0 ? 0 : M[CAL_CMP[c].against]);
    session_solve(d, 0, got);
    for (int i = 0; i < CAL_BANDS; ++i) CHECK_QUIET(NEAR(got[i], M[i], 1e-9));
    /* a whole session by a listener who says "same" within 0.75 dB: each comparison as close as
     * that, each band within twice it (the chain's small misses add, the anchors bound them) */
    int n = run_session(&s, 12345, M, -1, 0, got);
    CHECK(n > 0 && n == s.answers && n <= CAL_CMPS * 8 && session_progress(&s) == 1);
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
    /* a real listener: every answer off by a random amount (1.5 dB sd, as the user's two sessions
     * suggest), over many sessions; how many answers, how close a band, how far the worst */
    listen_sd = 1.5;
    double se = 0, worst_sum = 0, answers = 0;
    int runs = 300, unfinished = 0, misheard = 0; /* misheard: a band heard marked unheard */
    for (int r = 0; r < runs; ++r) {
        int k = run_session(&s, 1 + (unsigned)r * 7919, M, -1, 0, got);
        unfinished += k < 0, answers += k, misheard += session_unheard(&s) != 0;
        double w = 0;
        for (int i = 0; i < CAL_BANDS; ++i) se += (got[i] - M[i]) * (got[i] - M[i]), w = fmax(w, fabs(got[i] - M[i]));
        worst_sum += w;
    }
    listen_sd = 0;
    double rms = sqrt(se / runs / CAL_BANDS);
    CHECK(!unfinished && !misheard && answers / runs <= 68 && rms <= 1.4 && worst_sum / runs <= 2.5);
    printf("a listener 1.5 dB off an answer: %.0f answers, %.2f dB a band, worst band %.1f dB (%d sessions)\n",
           answers / runs, rms, worst_sum / runs, runs);
    /* a listener who can't tell 1 to 4 dB apart gets as close: the middle of the two edges doesn't
     * depend on how wide "same" is. One "same" taken as the match missed by up to that much */
    for (listen_same = 1; listen_same <= 4; ++listen_same) {
        double off = 0, total = 0;
        for (unsigned seed = 1; seed <= 100; ++seed) {
            total += run_session(&s, seed * 7919, M, -1, 0, got);
            CHECK_QUIET(!session_unheard(&s));
            for (int i = 0; i < CAL_BANDS; ++i) off += (got[i] - M[i]) * (got[i] - M[i]);
        }
        off = sqrt(off / 100 / CAL_BANDS);
        CHECK(off <= 1.2 && total / 100 <= 70);
        printf("\"same\" within %.0f dB: %.0f answers, %.2f dB a band\n", listen_same, total / 100, off);
    }
    /* "same" to everything: no band judged, all left at 0, whatever the random starts */
    for (unsigned seed = 1; seed <= 100; ++seed) {
        listen_same = 99;
        int k = run_session(&s, seed, M, -1, 0, got);
        unsigned none = session_unheard(&s);
        for (int c = 0; c < CAL_CMPS; ++c) CHECK_QUIET(isnan(d[c] = session_diff(&s, c)));
        session_solve(d, none, got);
        CHECK_QUIET(k > 0 && k <= CAL_CMPS * 6 && none == (1u << CAL_BANDS) - 1);
        for (int i = 0; i < CAL_BANDS; ++i) CHECK_QUIET(got[i] == 0);
    }
    listen_same = 0.75;
    /* one comparison without a difference heard is left out; the band keeps its other one */
    for (int c = 0; c < CAL_CMPS; ++c) d[c] = M[CAL_CMP[c].test] - (CAL_CMP[c].against < 0 ? 0 : M[CAL_CMP[c].against]);
    d[3] = NAN; /* 4 kHz against 3.15; 4 kHz against 1 kHz stays */
    session_solve(d, 0, got);
    for (int i = 0; i < CAL_BANDS; ++i) CHECK_QUIET(NEAR(got[i], M[i], 1e-9));
    /* a band the listener can't hear: its comparisons "quieter" every time, never turned; it's
     * marked, left at 0 and out of the solve, and the rest come out as before */
    for (int gone = 8; gone >= 1; gone -= 7) { /* 12.5 kHz, the chain's end; 2.5 kHz, a link in it */
        int k = 0, done = 0;
        session_init(&s, 77);
        while (!done && k++ < 600)
            done = session_answer(&s, CAL_CMP[s.cur].test == gone ? ANS_QUIETER : listener(&s, M, -1, 0));
        for (int c = 0; c < CAL_CMPS; ++c) d[c] = session_diff(&s, c);
        unsigned u = session_unheard(&s);
        session_solve(d, u, got);
        worst = 0;
        for (int i = 0; i < CAL_BANDS; ++i)
            if (i != gone) worst = fmax(worst, fabs(got[i] - M[i]));
        CHECK(done && u == 1u << gone && got[gone] == 0 && worst <= 1.5);
        /* without: far above its truth, a boost of the room there was */
        session_solve(d, 0, got);
        CHECK(got[gone] > M[gone] + 4);
    }
    /* the fit leaves it at 0 and its neighbours unpulled; saved and read back */
    {
        calib_t a = { .have = 1, .strength = 100, .unheard = 1u << 8 }, b = { .have = 1, .strength = 100 };
        memcpy(a.match, M, sizeof M), a.match[8] = 0;
        memcpy(b.match, M, sizeof M), b.match[8] = M[7]; /* as if 12.5 kHz matched 10 kHz */
        calib_fit(&a), calib_fit(&b);
        CHECK(a.corr[8] == 0 && NEAR(a.corr[7], b.corr[7], 1e-9));
    }
    /* one comparison's answers, from 6 dB out on either side: its levels and its match */
    static const struct { const char *ans; double level[8], match; } WAY[] = {
        /* louder at 6 and 3, the same at 0; then from 6 below: quieter, the same: edges 1.5, -4.5 */
        { "++0-0", { 6, 3, 0, -6, -3 }, -1.5 },
        /* quieter at -6 and -3, next to a level known to be the same: not asked again */
        { "++0--", { 6, 3, 0, -6, -3 }, 0 },
        /* louder to quieter in one move: halfway, once */
        { "++-0", { 6, 3, 0, 1.5 }, 1.5 },
        { "++-+", { 6, 3, 0, 1.5 }, 0.75 },
        { "++--", { 6, 3, 0, 1.5 }, 2.25 },
        /* not louder yet at 6 and 9: further out; then the other edge from inside the known ones */
        { "00+0-", { 6, 9, 12, 0, -3 }, 4.5 },
        /* louder all the way down */
        { "+++++++", { 6, 3, 0, -3, -6, -9, -12 }, -12 },
    };
    for (size_t w = 0; w < sizeof WAY / sizeof *WAY; ++w)
        for (int side = 1; side >= -1; side -= 2) { /* and mirrored, from quieter up */
            if (side < 0 && strspn(WAY[w].ans, "+") == strlen(WAY[w].ans)) continue; /* that is a band not heard */
            unsigned seed = 1;
            do session_init(&s, seed++);
            while (s.c[s.cur].level != side * CAL_START);
            int c = s.cur, k = 0, again = 0;
            for (int i = 0; i < CAL_CMPS; ++i) s.c[i].done = i != c; /* this one alone */
            for (; WAY[w].ans[k]; ++k) {
                CHECK(!s.c[c].done && s.c[c].level == side * WAY[w].level[k]);
                int a = WAY[w].ans[k] == '0' ? 0 : (WAY[w].ans[k] == '+' ? 1 : -1) * side;
                again = session_answer(&s, a > 0 ? ANS_LOUDER : a < 0 ? ANS_QUIETER : ANS_SAME);
            }
            CHECK(again && s.c[c].done && s.c[c].trials == k && NEAR(session_diff(&s, c), side * WAY[w].match, 1e-9));
        }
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
    static const double M[CAL_BANDS] = { 0, -2, -6, -3, 0, 1, 4, 2, -1 };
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
    static const double J[CAL_BANDS] = { 3, -5, 4, -6, 2, -4, 6, -3, 1 };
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
          NEAR(calib_target(&c, 8000), c.corr[6], 1e-9) && calib_target(&c, 20000) == c.corr[8]);
}

static const char *default_calib(const char *app) {
    static char p[PATH_N + 40];
    snprintf(p, sizeof p, "%s/profiles/Default/calib.txt", app);
    return p;
}

static void check_calib_store(void) {
    char app[PATH_N], path[PATH_N + 32];
    snprintf(app, sizeof app, "%s/card/.attune", dir);
    paths_init(app);
    snprintf(path, sizeof path, "%s/profiles/Default/calib.txt", app), unlink(path);
    snprintf(path, sizeof path, "%s/profiles/Default/calib.txt.1", app), unlink(path);
    calib_t c = { 0 }, d, e;
    CHECK(!calib_load(&d) && !d.have);
    static const double M[CAL_BANDS] = { 0, -2, -6, -3, 0, 1, 4, 2, -1.5 };
    memcpy(c.match, M, sizeof M), c.have = 1, c.strength = 60;
    CHECK(calib_save(&c, 1) && strlen(c.date) == 16);
    CHECK(calib_load(&d) && d.have && d.strength == 60 && !memcmp(d.match, M, sizeof M) && d.nf > 0);
    CHECK(!calib_load_prev(&e));
    /* one saved when the test went to 16 kHz still loads, the rest as it was and 16 kHz ignored */
    static const char TO16[] = "date=2026-12-11 21:40\nstrength=60\nmatch2000=0\nmatch2520=-2\nmatch3175=-6\n"
                               "match4000=-3\nmatch5040=0\nmatch6350=1\nmatch8000=4\nmatch10079=2\n"
                               "match12699=-1.5\nmatch16000=11\nunheard=16000\n";
    char *kept = file_get(default_calib(app), 0);
    calib_t o;
    CHECK(kept && file_put(default_calib(app), TO16, sizeof TO16 - 1, 0) && calib_load(&o) && !o.unheard && o.strength == 60);
    CHECK(!memcmp(o.match, M, sizeof M) && !memcmp(o.corr, d.corr, sizeof d.corr) && o.nf == d.nf);
    CHECK(file_put(default_calib(app), kept, strlen(kept), 0));
    free(kept);
    /* a second session: the first moves to .1; a strength change keeps it there */
    c.match[2] = -4;
    CHECK(calib_save(&c, 1) && calib_load_prev(&e) && e.match[2] == -6);
    c.strength = 30;
    CHECK(calib_save(&c, 0) && calib_load(&d) && d.strength == 30 && calib_load_prev(&e) && e.match[2] == -6);
    CHECK(NEAR(calib_diff(&d, &e), fabs(d.corr[1] - e.corr[1]) > fabs(d.corr[2] - e.corr[2]) ? fabs(d.corr[1] - e.corr[1]) : calib_diff(&d, &e), 1e-9));
    /* a fresh one the card won't take: the one in use stays, not moved to .1 (calib.txt.next a
     * folder with something in it, so the write's rename fails as on a full card) */
    char next[PATH_N + 64];
    snprintf(next, sizeof next, "%s/profiles/Default/calib.txt.next", app), mkdir(next, 0755);
    char inside[PATH_N + 72];
    snprintf(inside, sizeof inside, "%s/x", next), file_put(inside, "x", 1, 0);
    calib_t f = c;
    f.match[2] = 5;
    CHECK(!calib_save(&f, 1) && calib_load(&d) && d.strength == 30 && d.match[2] == -4 && calib_load_prev(&e) && e.match[2] == -6);
    unlink(inside), rmdir(next);
    CHECK(!strcmp(write_error(), "Couldn't write to the card")); /* this disk isn't full */
    /* discard: the one before back */
    CHECK(calib_discard(&d) && calib_load(&d) && d.match[2] == -6 && !calib_load_prev(&e));
    /* not whole, or strength out of range */
    snprintf(path, sizeof path, "%s/profiles/Default/calib.txt", app);
    CHECK(file_put(path, "strength=55\nmatch2000=1\n", 24, 0) && !calib_load(&d));
    CHECK(calib_discard(&c) && !calib_load(&d)); /* none before it: none at all */
    /* a new one the card won't take, with one in use and one before it on the card: Discard touches
     * no file; once writing works, a save keeps the one in use as calib.txt.1, and Discard brings it back */
    char cur[PATH_N + 32], prev[PATH_N + 40], blocker[PATH_N + 48], inner[PATH_N + 56];
    snprintf(cur, sizeof cur, "%s/profiles/Default/calib.txt", app);
    snprintf(prev, sizeof prev, "%s/profiles/Default/calib.txt.1", app);
    calib_t first = { 0 }, second = { 0 }, nw = { 0 };
    memcpy(first.match, M, sizeof M), first.have = 1, first.strength = 50;
    memcpy(second.match, M, sizeof M), second.match[2] = -4, second.have = 1, second.strength = 50;
    CHECK(calib_save(&first, 1) && calib_save(&second, 1));
    snprintf(blocker, sizeof blocker, "%s.next", cur), mkdir(blocker, 0755);
    snprintf(inner, sizeof inner, "%s/x", blocker), file_put(inner, "x", 1, 0);
    size_t n1, n2, m1, m2;
    char *in0 = file_get(cur, &n1), *before0 = file_get(prev, &n2);
    memcpy(nw.match, M, sizeof M), nw.match[2] = 5, nw.have = 1, nw.strength = 50;
    CHECK(!calib_save(&nw, 1) && !nw.saved && calib_discard(&nw));
    char *in1 = file_get(cur, &m1), *before1 = file_get(prev, &m2);
    CHECK(in0 && before0 && in1 && before1 && m1 == n1 && m2 == n2 &&
          !memcmp(in1, in0, n1) && !memcmp(before1, before0, n2));
    free(in0), free(before0), free(in1), free(before1);
    /* writing works again: the new one at another strength is saved, the one in use moves to .1 */
    unlink(inner), rmdir(blocker);
    nw.strength = 30;
    CHECK(calib_save(&nw, 0) && nw.saved && calib_load(&d) && d.strength == 30 && d.match[2] == 5);
    CHECK(calib_load_prev(&e) && e.match[2] == -4);
    /* Discard: the one in use back, and calib.txt.1 gone */
    CHECK(calib_discard(&nw) && calib_load(&d) && d.strength == 50 && d.match[2] == -4 && !calib_load_prev(&e));
    unlink(cur), unlink(prev);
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
    snprintf(path, sizeof path, "%s/profiles/Default/calib.txt", app), unlink(path);
    snprintf(path, sizeof path, "%s/profiles/Default/calib.txt.1", app), unlink(path);
    reset_eq();
    paths_init(dir);
}

/* ---- The preview song -------------------------------------------------------------------- */

static void touch(const char *path) {
    FILE *f = fopen(path, "w");
    if (f) fclose(f);
}

static void check_preview_song(const char *folder) {
    char app[PATH_N + 32], card[PATH_N], p[PATH_N + 64], want[PATH_N + 128];
    snprintf(card, sizeof card, "%s/card", dir);
    use_app(app, sizeof app, card, folder);
    snprintf(p, sizeof p, "%s/preview.txt", app), unlink(p);
    reset_eq();
    put("q2-addon.caps", "eq screen audio2 volume player pages\n");
    snprintf(p, sizeof p, "%s/a folder", card), mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/B Folder", card), mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/.hidden", card), mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/System Volume Information", card), mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/$RECYCLE.BIN", card), mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/LOST.DIR", card), mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/FOUND.000", card), mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/Found.Things", card), mkdir(p, 0755); /* a folder of the user's */
    snprintf(p, sizeof p, "%s/z.flac", card), touch(p);
    snprintf(p, sizeof p, "%s/A.MP3", card), touch(p);
    snprintf(p, sizeof p, "%s/cover.jpg", card), touch(p);
    for (int i = 0; i < 60; ++i) snprintf(p, sizeof p, "%s/B Folder/%02d song.flac", card, i), touch(p);
    unlink(strcat(strcpy(p, dir), "/q2-player"));

    ask("Q2SPOT/1\n1\tmenu\n");
    CHECK(strstr(reply, "list\tsong\tPreview song\tNone: Tuning plays the song that's on\t"));
    /* the card's root: folders, then songs, no hidden folder, no other file, nothing playing */
    ask("Q2SPOT/1\n2\tsong\n");
    char *a = strstr(reply, "\ta folder\t"), *b = strstr(reply, "\tB Folder\t"), *c = strstr(reply, "\tA\t"),
         *z = strstr(reply, "\tz\t");
    CHECK(a && b && c && z && a < b && b < c && c < z);
    CHECK(!strstr(reply, "System Volume") && !strstr(reply, "RECYCLE") && !strstr(reply, "LOST.DIR") &&
          !strstr(reply, "FOUND.000") && strstr(reply, "\tFound.Things\t"));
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
    /* Tuning's song when none is chosen: the one playing or paused, from its place in its track */
    {
        char sp[PATH_N], st[64];
        double at = -1, end = -1;
        CHECK(playing_song(sp, sizeof sp, st, sizeof st, &at, &end) && !strcmp(st, "Zed") && at == 0 && end == 0);
        snprintf(want, sizeof want, "status=paused\npath=%s/z.flac\ntitle=Zed\nsec=42\nlen=200\n", card);
        put("q2-player", want);
        CHECK(playing_song(sp, sizeof sp, st, sizeof st, &at, &end) && at == 42 && end == 0);
        /* a CUE track: its place counted from the track's start, which is 60 s into the file */
        snprintf(want, sizeof want, "status=playing\npath=%s/z.flac\ntitle=Zed\ncuestart=60000\ncueend=240000\nsec=30\n", card);
        put("q2-player", want);
        CHECK(playing_song(sp, sizeof sp, st, sizeof st, &at, &end) && at == 90 && end == 240);
        snprintf(want, sizeof want, "status=stopped\npath=%s/z.flac\ntitle=Zed\n", card);
        put("q2-player", want);
        CHECK(!playing_song(sp, sizeof sp, st, sizeof st, &at, &end));
    }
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

static int listed(const char *name) { /* a profile's name is in the list */
    prof_t l[PROFILES_MAX];
    int n = profile_list(l, PROFILES_MAX);
    for (int i = 0; i < n; ++i)
        if (!strcmp(l[i].name, name)) return 1;
    return 0;
}

/* Profiles: the old single files taken into "Default", new, rename, use, delete, the page. */
static void check_profiles(void) {
    char app[PATH_N], path[PATH_N + 64], name[64], *s;
    struct stat st;
    snprintf(path, sizeof path, "%s/pcard", dir);
    use_app(app, sizeof app, path, ".attune");
    /* a version before profiles left its files in app_dir: they become Default's, its folder
     * named so */
    snprintf(path, sizeof path, "%s/tuning.txt", app);
    CHECK(file_put(path, "air=2\n", 6, 0));
    double v[SLIDERS], flat[SLIDERS] = { 0 };
    tuning_load(v);
    prof_t p, l[PROFILES_MAX];
    CHECK(v[SLIDERS - 1] == 2 && profile_active(&p) && !strcmp(p.name, "Default"));
    CHECK(access(path, 0) && !strcmp(export_name(), "Attune - Default.txt"));
    snprintf(path, sizeof path, "%s/profiles/Default/tuning.txt", app);
    CHECK(!access(path, 0));
    /* names: FAT's forbidden characters, %, spaces, a leading dot, length, a character never cut */
    CHECK(profile_clean_name("  Blessing 3 / KZ:ZS10?  ", name, sizeof name) && !strcmp(name, "Blessing 3 - KZ-ZS10-"));
    CHECK(profile_clean_name("..hidden 100%", name, sizeof name) && !strcmp(name, "hidden 100-"));
    CHECK(!profile_clean_name("  .. ", name, sizeof name) && !profile_clean_name("", name, sizeof name));
    CHECK(profile_clean_name("\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9"
                             "\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9x", name, sizeof name) &&
          strlen(name) == 40 && (name[39] & 0xc0) == 0x80);
    CHECK(profile_clean_name("a\tb\x80" "c", name, sizeof name) && !strcmp(name, "a b-c"));
    /* new: its folder, in use from now, its own sliders and export; a name made unique, case aside */
    char made[64];
    CHECK(profile_new("Blessing 3", made, sizeof made) == 1 && !strcmp(made, "Blessing 3"));
    snprintf(path, sizeof path, "%s/profiles/Blessing 3", app);
    CHECK(!stat(path, &st) && S_ISDIR(st.st_mode));
    tuning_load(v);
    CHECK(!memcmp(v, flat, sizeof v) && !strcmp(export_name(), "Attune - Blessing 3.txt"));
    v[1] = 3, tuning_save(v);
    CHECK(profile_new("blessing 3", made, sizeof made) == 1 && !strcmp(made, "blessing 3 2"));
    CHECK(profile_new(0, made, sizeof made) == 1 && !strcmp(made, "Profile 4"));
    CHECK(profile_new("  ", made, sizeof made) == -2);
    /* a 40-byte name made unique stays within 40 bytes */
    CHECK(profile_new("0123456789012345678901234567890123456789", made, sizeof made) == 1);
    CHECK(profile_new("0123456789012345678901234567890123456789", made, sizeof made) == 1 && strlen(made) == 40 &&
          !strcmp(made + 38, " 2"));
    /* the list: by name, case aside */
    int n = profile_list(l, PROFILES_MAX);
    CHECK(n == 6 && !strncmp(l[0].name, "01234567890123456789012345678901234567", 38) && !strcmp(l[2].name, "Blessing 3") &&
          !strcmp(l[3].name, "blessing 3 2") && !strcmp(l[4].name, "Default") && !strcmp(l[5].name, "Profile 4"));
    profile_delete(l[0].name), profile_delete(l[1].name);
    /* use: each keeps its own */
    CHECK(profile_use("Blessing 3") && (tuning_load(v), v[1] == 3) && profile_use("Default") &&
          (tuning_load(v), v[SLIDERS - 1] == 2 && v[1] == 0));
    /* a name from outside that isn't a profile's, nor any path: refused */
    CHECK(!profile_use("Nope") && !profile_use("") && !profile_use("../..") && !profile_use(".") && !profile_use("Default/.."));
    CHECK(!profile_delete("../..") && profile_rename("..", "x", 0, 0) == 0 && profile_active(&p) && !strcmp(p.name, "Default"));
    CHECK(strstr(ask("Q2SPOT/1\n1\tuse\t../..\n"), "\terror\tThat profile is gone"));
    /* rename: the folder moves, the one in use follows; unique against the others, not itself */
    CHECK(profile_rename("Profile 4", "Default", made, sizeof made) == 1 && !strcmp(made, "Default 2"));
    CHECK(profile_rename("Default", "default", made, sizeof made) == 1 && !strcmp(made, "default")); /* case alone */
    CHECK(profile_active(&p) && !strcmp(p.name, "default") && (tuning_load(v), v[SLIDERS - 1] == 2));
    CHECK(profile_rename("default", "Default", 0, 0) == 1 && profile_rename("Default", " . ", 0, 0) == -2);
    CHECK(profile_active(&p) && !strcmp(p.name, "Default"));
    snprintf(path, sizeof path, "%s/profiles/.renaming-Default", app);
    CHECK(access(path, 0)); /* nothing left mid-way */
    /* a full card: profile.txt can't be written (a directory sits where its .new goes), so the one in use
     * can't take a new name; its folder goes back and the rename fails. One not in use still renames. */
    double za[SLIDERS] = { 0 };
    CHECK(profile_new("Aria", made, sizeof made) == 1 && !strcmp(made, "Aria"));
    za[2] = -6;
    CHECK(tuning_save(za));
    CHECK(profile_new("Zero", made, sizeof made) == 1 && !strcmp(made, "Zero"));
    za[2] = 3;
    CHECK(tuning_save(za));
    snprintf(path, sizeof path, "%s/profile.txt.new", app);
    CHECK(mkdir(path, 0755) == 0);
    snprintf(path, sizeof path, "%s/profile.txt.new/x", app);
    CHECK(file_put(path, "x", 1, 0));
    CHECK(profile_rename("Zero", "Zero Red", made, sizeof made) == 0);
    CHECK(profile_active(&p) && !strcmp(p.name, "Zero") && (tuning_load(v), v[2] == 3));
    CHECK(listed("Zero") && !listed("Zero Red"));
    CHECK(profile_rename("Zero", "ZERO", made, sizeof made) == 0);
    CHECK(listed("Zero") && !listed("ZERO") && profile_active(&p) && !strcmp(p.name, "Zero"));
    snprintf(path, sizeof path, "%s/profiles/.renaming-ZERO", app);
    CHECK(access(path, 0)); /* the case-only way back left nothing behind */
    CHECK(profile_rename("Aria", "Aria Blue", made, sizeof made) == 1 && !strcmp(made, "Aria Blue"));
    CHECK(listed("Aria Blue") && !listed("Aria") && profile_active(&p) && !strcmp(p.name, "Zero") && (tuning_load(v), v[2] == 3));
    /* the card has room again: both renames of Zero go through, and it stays in use with its sliders */
    snprintf(path, sizeof path, "%s/profile.txt.new/x", app);
    unlink(path);
    snprintf(path, sizeof path, "%s/profile.txt.new", app);
    CHECK(rmdir(path) == 0);
    CHECK(profile_rename("Zero", "ZERO", made, sizeof made) == 1 && !strcmp(made, "ZERO"));
    CHECK(profile_rename("ZERO", "Zero Red", made, sizeof made) == 1 && !strcmp(made, "Zero Red"));
    CHECK(profile_active(&p) && !strcmp(p.name, "Zero Red") && (tuning_load(v), v[2] == 3));
    /* clean up: Default in use again, Aria and Zero gone */
    CHECK(profile_use("Default") && profile_delete("Zero Red") && profile_delete("Aria Blue"));
    CHECK(profile_active(&p) && !strcmp(p.name, "Default") && !listed("Zero Red") && !listed("Aria Blue"));
    /* the page: the Profile row, then its level, each row naming its profile */
    reset_eq();
    put("q2-addon.caps", "eq screen audio2 volume player field fieldtext\n");
    ask("Q2SPOT/1\n1\tmenu\n");
    CHECK(strstr(reply, "list\tprofiles\tProfile\tDefault\t"));
    ask("Q2SPOT/1\n2\tprofiles\n");
    CHECK(strstr(reply, "action\tuse\tDefault\tIn use \xc2\xb7 Not calibrated\tDefault\t") &&
          strstr(reply, "action\tuse\tBlessing 3\tNot calibrated\tBlessing 3\t"));
    CHECK(strstr(reply, "field\tpnew\tNew profile\tName it for your IEMs\t\t\n"));
    CHECK(strstr(reply, "field\tpren\tRename Default\t\tDefault\tDefault\n") && strstr(reply, "action\tpdel\tDelete Default\t"));
    /* a choice: no toast, the mark moves */
    CHECK(!strncmp(ask("Q2SPOT/1\n3\tuse\tBlessing 3\n"), "Q2SPOT/1\n3\tok\t\t\n", 17) && profile_active(&p) &&
          !strcmp(p.name, "Blessing 3"));
    /* New and Rename by field: the reply is the level, with the new name */
    ask("Q2SPOT/1\n4\tpnew\tMoondrop Aria\n");
    CHECK(!strncmp(reply, "Q2SPOT/1\n4\tok\t", 14) && strstr(reply, "\tMoondrop Aria\tIn use") && profile_active(&p) &&
          !strcmp(p.name, "Moondrop Aria"));
    ask("Q2SPOT/1\n5\tpren\tMoondrop Aria\tAria\n");
    CHECK(strstr(reply, "\tuse\tAria\tIn use") && strstr(reply, "Rename Aria\t\tAria\tAria\n"));
    /* a row from before the rename: gone */
    CHECK(strstr(ask("Q2SPOT/1\n6\tuse\tMoondrop Aria\n"), "\terror\tThat profile is gone"));
    CHECK(strstr(ask("Q2SPOT/1\n7\tpren\tAria\t***\n"), "\tok\t") && profile_active(&p) && !strcmp(p.name, "---"));
    CHECK(strstr(ask("Q2SPOT/1\n8\tpren\t---\t  \n"), "\terror\tThat name has no letters"));
    /* calibrated: its date on its row */
    calib_t c = { 0 };
    static const double M[CAL_BANDS] = { 0, -2, -6, -3, 0, 1, 4, 2, -1.5 };
    memcpy(c.match, M, sizeof M), c.have = 1, c.strength = 50;
    CHECK(calib_save(&c, 1));
    ask("Q2SPOT/1\n9\tprofiles\n");
    char want[64];
    snprintf(want, sizeof want, "\tIn use \xc2\xb7 Calibrated %.10s\t---\t", c.date);
    CHECK(strstr(reply, want));
    /* the bands not heard are kept with it */
    c.unheard = 1u << 8 | 1u << 7;
    calib_t uh;
    CHECK(calib_save(&c, 0) && calib_load(&uh) && uh.unheard == c.unheard && uh.corr[8] == 0 && uh.corr[7] == 0);
    c.unheard = 0;
    CHECK(calib_save(&c, 0) && calib_load(&uh) && !uh.unheard);
    /* the list reads a calibration's date and matches without fitting it */
    calib_t lc;
    CHECK(calib_load_of("---", &lc) && lc.have && lc.nf == 0 && !strcmp(lc.date, c.date) && lc.match[6] == 4 &&
          (calib_load(&lc), lc.nf > 0));
    /* delete: two presses; the one in use goes and another takes its place; its folder gone */
    ask("Q2SPOT/1\n10\tpdel\t---\n");
    CHECK(strstr(reply, "\tok\tPress again to delete ---\t") && profile_active(&p) && !strcmp(p.name, "---"));
    ask("Q2SPOT/1\n11\tpdel\t---\n");
    CHECK(strstr(reply, "\tok\tDeleted ---\t") && profile_active(&p) && strcmp(p.name, "---"));
    snprintf(path, sizeof path, "%s/profiles/---", app);
    CHECK(access(path, 0));
    CHECK(strstr(ask("Q2SPOT/1\n12\tpdel\t---\n"), "\terror\tThat profile is gone"));
    /* a folder with the user's own file in it isn't deleted, nor the file */
    snprintf(path, sizeof path, "%s/profiles/Default 2/notes.txt", app);
    CHECK(file_put(path, "mine", 4, 0) && !profile_delete("Default 2") && !access(path, 0));
    unlink(path);
    /* down to one: no Delete row, and the last one stays */
    CHECK(profile_delete("Default 2") && profile_delete("blessing 3 2") && profile_delete("Blessing 3") && !profile_delete("Default"));
    ask("Q2SPOT/1\n13\tprofiles\n");
    CHECK(!strstr(reply, "pdel") && profile_list(l, PROFILES_MAX) == 1);
    /* without the field word: New makes "Profile N" with a toast; no Rename */
    put("q2-addon.caps", "eq screen audio2 volume player\n");
    ask("Q2SPOT/1\n14\tprofiles\n");
    CHECK(strstr(reply, "action\tpnew\tNew profile\t") && !strstr(reply, "pren"));
    CHECK(strstr(ask("Q2SPOT/1\n15\tpnew\n"), "\tok\tMade Profile 2\t"));
    /* the most there can be */
    n = profile_list(l, PROFILES_MAX);
    for (; n < PROFILES_MAX; ++n) CHECK_QUIET(profile_new(0, 0, 0) == 1);
    CHECK(profile_new("One more", 0, 0) == -1 && strstr(ask("Q2SPOT/1\n16\tpnew\n"), "\terror\t20 profiles at most"));
    ask("Q2SPOT/1\n17\tprofiles\n");
    CHECK(!strstr(reply, "pnew"));
    /* Save: the profile's own file */
    CHECK(profile_use("Default") && profile_export(0, flat));
    snprintf(path, sizeof path, "%s/pcard/EQ/Attune - Default.txt", dir);
    CHECK((s = file_get(path, 0)) != 0);
    free(s);
    reset_eq();
    paths_init(dir);
}

/* The colours across Q2 Pod's themes, dark and light: Q2_POPUP as patch/games.c popup_env makes
 * it, Light Mode's greys flipped as theme_engine.c flip_v does (paper + v (ink - paper) / 255, the
 * light half's paper f4f4f4 and ink 171717; colours kept), each pair Attune draws readable. */
static unsigned lflip(unsigned c) { /* a neutral grey flipped onto the light paper; colours kept */
    unsigned r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255;
    if (r != g || g != b) return c;
    unsigned v = 0xf4 + (int)r * (0x17 - 0xf4) / 255;
    return v * 0x010101u;
}

static void check_theme_case(const char *what, const char *env) {
    theme_t was = theme;
    setenv("Q2_POPUP", env, 1);
    theme_init();
    int ok = theme_contrast(TEXT, BG) >= 7 && theme_contrast(TEXT, SEL) >= 7 && theme_contrast(TEXT, BOX) >= 7 &&
             theme_contrast(HINT, BG) >= 7 && theme_contrast(HINT, BOX) >= 7 && theme_contrast(HINT, SEL) >= 4.5 &&
             theme_contrast(DIM, BG) >= 4.5 && theme_contrast(DIM, SEL) >= 4.5 &&
             theme_contrast(ACCENT, BG) >= 3 && theme_contrast(ON_ACCENT, ACCENT) >= 4.5;
    if (!ok)
        fprintf(stderr, "theme %s (%s): text %.1f/%.1f/%.1f hint %.1f/%.1f/%.1f dim %.1f/%.1f accent %.1f on %.1f\n", what, env,
                theme_contrast(TEXT, BG), theme_contrast(TEXT, SEL), theme_contrast(TEXT, BOX), theme_contrast(HINT, BG),
                theme_contrast(HINT, BOX), theme_contrast(HINT, SEL), theme_contrast(DIM, BG), theme_contrast(DIM, SEL),
                theme_contrast(ACCENT, BG), theme_contrast(ON_ACCENT, ACCENT));
    CHECK_QUIET(ok);
    theme = was;
}

static void check_theme(void) {
    char env[160];
    int cases = 0;
    /* Modern's accents: blue, crimson, green, orange, yellow and pink (pale), graphite (neutral) */
    static const unsigned ACC[] = { 0x2f80ed, 0xd7193f, 0x30d158, 0xff9f0a, 0xffd60a, 0xff8fb1, 0x8e8e93 };
    for (int light = 0; light < 2; ++light) {
        unsigned (*f)(unsigned) = light ? lflip : 0;
#define D(c) (f ? f(c) : (c))
        /* Minimal: a black box, white title, muted rows, a white dot and white chosen text */
        snprintf(env, sizeof env, "minimal %06x %06x %06x %06x %06x %06x", D(0), D(0x4a4a4a), D(0xffffff), D(0x8c8c8c),
                 D(0xffffff), D(0xffffff));
        check_theme_case(light ? "minimal light" : "minimal dark", env), ++cases;
        for (size_t i = 0; i < sizeof ACC / sizeof *ACC; ++i)
            for (int st = 0; st < 2; ++st) { /* the chosen row's text: the scheme's, or white flipped */
                snprintf(env, sizeof env, "modern %06x %06x %06x %06x %06x %06x", D(0x1c1c1c), D(0x3a3a3a), D(0xffffff),
                         D(0xaaaaaa), ACC[i], st ? 0x000000 : light ? 0xf4f4f4 : 0xffffff);
                check_theme_case(light ? "modern light" : "modern dark", env), ++cases;
            }
        /* Classic's own panel: paper and ink, its band's middle, white on it; 64 stops after */
        snprintf(env, sizeof env, "classic %06x %06x %06x %06x %06x %06x 6d8db2 8bacd0", light ? 0xf4f4f4 : 0,
                 light ? 0xb4b9c0 : 0x333333, light ? 0x171717 : 0xffffff, light ? 0x171717 : 0xffffff, 0x3a6fc4, 0xffffff);
        check_theme_case(light ? "classic light" : "classic dark", env), ++cases;
#undef D
    }
    /* odd ones: no variable, a text as faint as its box, a pick lost on the box */
    unsetenv("Q2_POPUP"), check_theme_case("none", ""), ++cases;
    check_theme_case("faint", "modern 202020 303030 383838 343434 2670d2 ffffff"), ++cases;
    check_theme_case("lost pick", "modern f4f4f4 dddddd 171717 555555 f0f0f0 171717"), ++cases;
    unsetenv("Q2_POPUP");
    printf("themes: %d cases, dark and light\n", cases);
}

/* A run leaving within a second of Apply: eq_finish waits for the preset's answer, so it is sent,
 * applied.txt is written, and Pod's own PEQ is kept once, not replaced by Attune's on the next Apply */
static void check_leave(const char *folder) {
    char card[PATH_N], app[PATH_N + 32], bak[PATH_N + 32], applied[PATH_N + 48], eqp[PATH_N + 32];
    char done[PATH_N + 32], exported[PATH_N + 128], *b;
    static const char USER_PEQ[] = "Filter 1: ON PK Fc 3000 Hz Gain -4 dB Q 2\n";
    static const char P1[] = "Filter 1: ON PK Fc 2000 Hz Gain 5 dB Q 1\n";
    static const char P2[] = "Filter 1: ON PK Fc 700 Hz Gain 2 dB Q 1\n";
    snprintf(card, sizeof card, "%s/card", dir);
    use_app(app, sizeof app, card, folder);
    snprintf(bak, sizeof bak, "%s/EQ/before_attune.txt", card), unlink(bak);
    snprintf(applied, sizeof applied, "%s/applied.txt", app), unlink(applied);
    snprintf(eqp, sizeof eqp, "%s/q2-attune.eq", dir), unlink(eqp);
    snprintf(done, sizeof done, "%s/q2-attune.eq.done", dir), unlink(done);
    /* Save to EQ folder: the card's, wherever the app is */
    snprintf(exported, sizeof exported, "%s/EQ/%s", card, export_name()), unlink(exported);
    CHECK(profile_export(0, (double[SLIDERS]){ 1 }) && !access(exported, F_OK));

    /* Q2 Pod: each new request answered, a get giving back its PEQ and any other body replacing it */
    pid_t pid = fork();
    if (!pid) {
        char seen[64] = "", peq[4096], ans[8192], *s;
        snprintf(peq, sizeof peq, "%s", USER_PEQ);
        for (long long end = mono_ms() + 8000; mono_ms() < end; usleep(100000)) {
            if (!(s = file_get(eqp, 0))) continue;
            size_t sl = strcspn(s, "\n");
            char line[64];
            snprintf(line, sizeof line, "%.*s", (int)(sl < 63 ? sl : 63), s);
            if (strcmp(line, seen)) {
                const char *body = s[sl] ? s + sl + 1 : s + sl;
                snprintf(seen, sizeof seen, "%s", line);
                if (strcmp(body, "get")) snprintf(peq, sizeof peq, "%s", body);
                snprintf(ans, sizeof ans, "%s ok\nmode peq\n%s", seen, peq);
                file_put(done, ans, strlen(ans), 0);
            }
            free(s);
        }
        _exit(0);
    }

    eq_t q = { 0 };
    CHECK(eq_apply(&q, P1));
    eq_finish(&q);
    CHECK(q.state == EQ_OK && q.text && !strcmp(q.text, P1));
    CHECK((b = file_get(applied, 0)) && !strcmp(b, P1)); free(b);
    CHECK((b = file_get(bak, 0)) && !strcmp(b, USER_PEQ)); free(b);
    /* the second Apply finds Attune's own PEQ on Pod, so the user's stays kept */
    free(q.text), q.text = 0;
    CHECK(eq_apply(&q, P2));
    eq_finish(&q);
    CHECK(q.state == EQ_OK && q.text && !strcmp(q.text, P2));
    CHECK((b = file_get(bak, 0)) && !strcmp(b, USER_PEQ)); free(b);
    free(q.text), free(q.pending), q.text = q.pending = 0;
    kill(pid, SIGKILL), waitpid(pid, 0, 0);

    /* no Pod answering: eq_finish gives up after about 2 s, the preset not sent */
    eq_t n = { 0 };
    long long t0 = mono_ms();
    CHECK(eq_apply(&n, P1));
    eq_finish(&n);
    long long took = mono_ms() - t0;
    CHECK(took >= 1900 && took < 3000 && n.state != EQ_OK);
    free(n.text), free(n.pending);
    paths_init(dir);
}

/* A fake Q2 Pod with an EQ per output, answered by hand: pod_answer replies to the request in
 * q2-attune.eq (a get gives back the output's PEQ, any other body replaces it) */
enum { JACK, BLUETOOTH };
static int pod_out;
static char pod_eq[2][4096];

static void pod_answer(void) {
    char path[PATH_N], done[PATH_N + 16], ans[8192], seq[64], *req, *body;
    snprintf(path, sizeof path, "%s/q2-attune.eq", dir);
    snprintf(done, sizeof done, "%s/q2-attune.eq.done", dir);
    if (!(req = file_get(path, 0))) return;
    size_t sl = strcspn(req, "\n");
    snprintf(seq, sizeof seq, "%.*s", (int)sl, req);
    body = req[sl] ? req + sl + 1 : req + sl;
    if (strcmp(body, "get")) snprintf(pod_eq[pod_out], sizeof pod_eq[0], "%s", body);
    snprintf(ans, sizeof ans, "%s ok\nmode peq\n%s", seq, pod_eq[pod_out]);
    file_put(done, ans, strlen(ans), 0);
    free(req);
}

/* an eq_apply of preset on output out, Pod answering each request as it is sent */
static void apply_on(eq_t *q, int out, const char *preset) {
    pod_out = out;
    free(q->text), q->text = 0;
    CHECK(eq_apply(q, preset));
    pod_answer();
    eq_poll(q);
    pod_answer();
    CHECK(eq_poll(q) == EQ_OK && q->text && !strcmp(q->text, preset));
}

/* the i-th of many presets, two lines each, all different */
static size_t preset_n(int i, char *out, size_t n) {
    return (size_t)snprintf(out, n,
                            "Filter 1: ON PK Fc %d Hz Gain 1 dB Q 1\nFilter 2: ON PK Fc %d Hz Gain 2 dB Q 1\n",
                            100 + i, 1000 + i);
}

/* Pod's EQ per output: each Apply keeps the user's own EQ, and only an EQ Attune never applied is
 * saved, whichever output it came from */
static void check_eq_keep(void) {
    char card[PATH_N], app[PATH_N + 16], bak[PATH_N + 32], applied[PATH_N + 32], text[4096], *b;
    static const char USER_PEQ[] = "Filter 1: ON PK Fc 3000 Hz Gain -4 dB Q 2\n";
    static const char P1[] = "Filter 1: ON PK Fc 2000 Hz Gain 5 dB Q 1\n";
    static const char P2[] = "Filter 1: ON PK Fc 700 Hz Gain 2 dB Q 1\n";
    static const char P3[] = "Filter 1: ON PK Fc 900 Hz Gain 3 dB Q 1\n";
    static const char FOREIGN[] = "Filter 1: ON PK Fc 6000 Hz Gain -2 dB Q 3\n";
    static const char OLD[] = "Filter 1: ON PK Fc 800 Hz Gain 3 dB Q 1\n";
    static const char PAIR[] =
        "Filter 1: ON PK Fc 2000 Hz Gain 5 dB Q 1\nFilter 2: ON PK Fc 700 Hz Gain 2 dB Q 1\n";
    snprintf(card, sizeof card, "%s/keep", dir);
    use_app(app, sizeof app, card, ".attune");
    snprintf(bak, sizeof bak, "%s/EQ/before_attune.txt", card), unlink(bak);
    snprintf(applied, sizeof applied, "%s/applied.txt", app), unlink(applied);
    eq_t q = { 0 };

    /* (a) jack, Bluetooth, jack: the jack's EQ from its first Apply is still Attune's */
    snprintf(pod_eq[JACK], sizeof pod_eq[0], "%s", USER_PEQ);
    *pod_eq[BLUETOOTH] = 0; /* no EQ there yet */
    apply_on(&q, JACK, P1);
    CHECK((b = file_get(bak, 0)) && !strcmp(b, USER_PEQ)); free(b);
    apply_on(&q, BLUETOOTH, P2);
    apply_on(&q, JACK, P3);
    CHECK(q.backed_up == 0);
    CHECK((b = file_get(bak, 0)) && !strcmp(b, USER_PEQ)); free(b);
    /* a real foreign EQ on Bluetooth is still saved */
    snprintf(pod_eq[BLUETOOTH], sizeof pod_eq[0], "%s", FOREIGN);
    apply_on(&q, BLUETOOTH, P1);
    CHECK(q.backed_up == 1);
    CHECK((b = file_get(bak, 0)) && !strcmp(b, FOREIGN)); free(b);

    /* (b) twenty Applies on Bluetooth between two on the jack */
    unlink(bak), unlink(applied);
    snprintf(pod_eq[JACK], sizeof pod_eq[0], "%s", USER_PEQ);
    *pod_eq[BLUETOOTH] = 0; /* no EQ there yet */
    apply_on(&q, JACK, P1);
    for (int i = 0; i < 20; ++i) {
        snprintf(text, sizeof text, "Filter 1: ON PK Fc %d Hz Gain 1 dB Q 1\n", 100 + i);
        apply_on(&q, BLUETOOTH, text);
    }
    apply_on(&q, JACK, P2);
    CHECK(q.backed_up == 0);
    CHECK((b = file_get(bak, 0)) && !strcmp(b, USER_PEQ)); free(b);

    /* (c) an old applied.txt, one EQ and no empty line, is recognised */
    unlink(bak);
    file_put(applied, OLD, strlen(OLD), 0);
    snprintf(pod_eq[JACK], sizeof pod_eq[0], "%s", OLD);
    apply_on(&q, JACK, P1);
    CHECK(q.backed_up == 0);
    CHECK(!(b = file_get(bak, 0))); free(b);
    snprintf(text, sizeof text, "%s\n%s", P1, OLD);
    CHECK((b = file_get(applied, 0)) && !strcmp(b, text)); free(b);

    /* (d) only the first or only the last lines of an entry are not that entry */
    file_put(applied, PAIR, strlen(PAIR), 0);
    snprintf(pod_eq[JACK], sizeof pod_eq[0], "%s", PAIR);
    apply_on(&q, JACK, P2);
    CHECK(q.backed_up == 0);
    file_put(applied, PAIR, strlen(PAIR), 0);
    snprintf(pod_eq[JACK], sizeof pod_eq[0], "Filter 1: ON PK Fc 2000 Hz Gain 5 dB Q 1\n");
    apply_on(&q, JACK, P2);
    CHECK(q.backed_up == 1);
    CHECK((b = file_get(bak, 0)) && !strcmp(b, "Filter 1: ON PK Fc 2000 Hz Gain 5 dB Q 1\n")); free(b);
    unlink(bak);
    file_put(applied, PAIR, strlen(PAIR), 0);
    snprintf(pod_eq[JACK], sizeof pod_eq[0], "Filter 2: ON PK Fc 700 Hz Gain 2 dB Q 1\n");
    apply_on(&q, JACK, P2);
    CHECK(q.backed_up == 1);
    CHECK((b = file_get(bak, 0)) && !strcmp(b, "Filter 2: ON PK Fc 700 Hz Gain 2 dB Q 1\n")); free(b);

    /* (e) the same EQ twice is one entry; an EQ without its last '\n' matches its entry too */
    unlink(bak), unlink(applied);
    snprintf(pod_eq[JACK], sizeof pod_eq[0], "%s", USER_PEQ);
    apply_on(&q, JACK, P1);
    apply_on(&q, JACK, P1);
    CHECK(q.backed_up == 0);
    CHECK((b = file_get(applied, 0)) && !strcmp(b, P1)); free(b);
    peq_applied("Filter 1: ON PK Fc 2500 Hz Gain 1 dB Q 1");
    int saved = -1;
    CHECK(peq_backup("Filter 1: ON PK Fc 2500 Hz Gain 1 dB Q 1", &saved) && saved == 0);
    CHECK(peq_backup("Filter 1: ON PK Fc 2500 Hz Gain 1 dB Q 1\n", &saved) && saved == 0);

    /* very many Applies on Bluetooth: applied.txt stays within 64 KB, holds only whole entries, the
     * newest first, and still recognises the newest */
    enum { MANY = 800 };
    unlink(applied);
    *pod_eq[BLUETOOTH] = 0;
    for (int i = 0; i < MANY; ++i) {
        preset_n(i, text, sizeof text);
        apply_on(&q, BLUETOOTH, text);
    }
    size_t len = 0;
    b = file_get(applied, &len);
    CHECK(b && len <= 64 * 1024 && len > 0 && b[len - 1] == '\n');
    int want = MANY - 1, kept = 0, ok = b != 0;
    const char *p = b;
    while (ok && *p) {
        char w[256];
        size_t wl = preset_n(want, w, sizeof w);
        ok = want >= 0 && !strncmp(p, w, wl);
        p += wl, ++kept, --want;
        if (*p == '\n') ++p;
    }
    CHECK(ok && kept > 1 && kept < MANY);
    free(b);
    preset_n(MANY - 1, text, sizeof text);
    saved = -1;
    CHECK(peq_backup(text, &saved) && saved == 0);
    preset_n(0, text, sizeof text);
    CHECK(peq_backup(text, &saved) && saved == 1);

    free(q.text), free(q.pending);
    unlink(bak);
    paths_init(dir);
}

/* ---- Power cuts: rename() ends the process just before its cut_at'th call, when set; the checks
 * fork a child for each cut. Otherwise it is the real rename. This one takes over libc's for
 * store.c and common.c too, so their renames are the ones cut. */
#define CUT_EXIT 77
static int cut_at, calls;
int rename(const char *a, const char *b) {
    if (cut_at && ++calls == cut_at) _exit(CUT_EXIT);
    return renameat(AT_FDCWD, a, AT_FDCWD, b);
}

typedef int (*op_t)(void *);

/* op in a forked child, cut before its cut'th rename (0: not cut). Its exit status: 0 when op ran
 * to its end and returned 1, 3 when it returned 0, CUT_EXIT when cut, -1 when the child died
 * otherwise. */
static int in_child(int cut, op_t op, void *arg) {
    fflush(stdout), fflush(stderr);
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (!pid) {
        cut_at = cut, calls = 0;
        _exit(op(arg) ? 0 : 3);
    }
    int st = 0;
    if (waitpid(pid, &st, 0) != pid || !WIFEXITED(st)) return -1;
    return WEXITSTATUS(st);
}

static const double OLD_M[CAL_BANDS] = { 0, -2, -6, -3, 0, 1, 4, 2, -1.5 };
static const double NEW_M[CAL_BANDS] = { 0, -1, -4, -5, 0, 2, 3, 1, -2.5 };
#define OLD_STRENGTH 60
#define NEW_STRENGTH 30

static void make_cal(calib_t *c, const double m[CAL_BANDS], int strength) {
    memset(c, 0, sizeof *c);
    memcpy(c->match, m, sizeof(double) * CAL_BANDS);
    c->have = 1, c->strength = strength;
}

/* the active profile's calibration is m at strength */
static int cal_is(const double m[CAL_BANDS], int strength) {
    calib_t d;
    return calib_load(&d) && d.have && d.strength == strength && !memcmp(d.match, m, sizeof(double) * CAL_BANDS);
}

/* 1 when profiles/ holds an entry named .renaming or .renaming-<rest> */
static int renaming_left(const char *app) {
    char p[PATH_N];
    snprintf(p, sizeof p, "%s/profiles", app);
    DIR *d = opendir(p);
    int left = 0;
    for (struct dirent *de; d && (de = readdir(d));) left |= !strncmp(de->d_name, ".renaming", 9);
    if (d) closedir(d);
    return left;
}

/* a fresh app folder, dir/recover/.attune, in use; nothing in it yet */
static void fresh_app(char *app, size_t n) {
    char cmd[PATH_N + 32], path[PATH_N];
    snprintf(cmd, sizeof cmd, "rm -rf '%s/recover'", dir);
    CHECK(!system(cmd));
    snprintf(path, sizeof path, "%s/recover", dir);
    CHECK(!mkdir(path, 0755));
    snprintf(app, n, "%s/.attune", path);
    CHECK(!mkdir(app, 0755));
    paths_init(app);
}

static int op_save(void *arg) { return calib_save(arg, 1); }
static int op_case(void *arg) { return profile_rename("zero", "Zero", arg, 64) == 1; }

/* A fresh calibration saved over the one in use (old: there is one), cut before each rename in
 * turn. After store_recover the old one or the new one is there, never none, and no calib.txt.next
 * is left. After a Reset, a further store_recover brings nothing back. */
static void cut_save(int old) {
    char app[PATH_N], path[2 * PATH_N], next[2 * PATH_N], made[64];
    calib_t oldc, newc, d;
    make_cal(&oldc, OLD_M, OLD_STRENGTH), make_cal(&newc, NEW_M, NEW_STRENGTH);
    int done = 0, cuts = 0;
    for (int cut = 1; cut <= 4 && !done; ++cut) {
        fresh_app(app, sizeof app);
        CHECK(profile_new("Default", made, sizeof made) == 1);
        snprintf(path, sizeof path, "%s/profiles/Default/calib.txt", app);
        snprintf(next, sizeof next, "%s/profiles/Default/calib.txt.next", app);
        if (old) CHECK(calib_save(&oldc, 1));
        int code = in_child(cut, op_save, &newc);
        if (code == 0) {
            done = 1;
            CHECK(cal_is(NEW_M, NEW_STRENGTH) && access(next, F_OK) != 0);
        } else if (code == CUT_EXIT) {
            ++cuts;
            store_recover();
            /* 1: calib.txt.next not whole yet; 2: whole, the old one not moved; 3: moved */
            if (cut == 3 || (cut == 2 && !old)) CHECK(cal_is(NEW_M, NEW_STRENGTH));
            else if (old) CHECK(cal_is(OLD_M, OLD_STRENGTH));
            else CHECK(!calib_load(&d));
            CHECK(access(next, F_OK) != 0);
            if (cal_is(OLD_M, OLD_STRENGTH) || cal_is(NEW_M, NEW_STRENGTH)) {
                CHECK(calib_reset());
                store_recover();
                CHECK(!calib_load(&d) && access(path, F_OK) != 0);
            }
        } else
            CHECK(code == CUT_EXIT);
    }
    CHECK(done && cuts == 3);
}

/* profile "zero" in use with a calibration, renamed to "Zero", cut before each rename in turn.
 * After store_recover one profile is named zero or Zero, it is the one in use, its calibration
 * loads, nothing .renaming is left, and a change of case works again. */
static void cut_case(void) {
    char app[PATH_N], made[64];
    calib_t c;
    prof_t p, l[PROFILES_MAX];
    make_cal(&c, OLD_M, OLD_STRENGTH);
    int done = 0, cuts = 0;
    for (int cut = 1; cut <= 4 && !done; ++cut) {
        fresh_app(app, sizeof app);
        CHECK(profile_new("zero", made, sizeof made) == 1 && !strcmp(made, "zero"));
        CHECK(calib_save(&c, 1));
        int code = in_child(cut, op_case, made);
        if (code == 0) {
            done = 1;
            CHECK(profile_active(&p) && !strcmp(p.name, "Zero") && cal_is(OLD_M, OLD_STRENGTH));
        } else if (code == CUT_EXIT) {
            ++cuts;
            store_recover();
            int count = profile_list(l, PROFILES_MAX), named = 0;
            for (int i = 0; i < count; ++i) named += !strcasecmp(l[i].name, "zero");
            CHECK(count == 1 && named == 1);
            CHECK(profile_active(&p) && !strcasecmp(p.name, "zero") && cal_is(OLD_M, OLD_STRENGTH));
            CHECK(!renaming_left(app));
            CHECK(profile_rename(p.name, !strcmp(p.name, "zero") ? "Zero" : "zero", made, sizeof made) == 1);
            CHECK(profile_active(&p) && !strcasecmp(p.name, "zero") && cal_is(OLD_M, OLD_STRENGTH));
        } else
            CHECK(code == CUT_EXIT);
    }
    CHECK(done && cuts == 3);
}

/* the store_recover cases that need no cut: an old-style .renaming, a .renaming-<name> for a name
 * taken, a calib.txt.next that isn't whole, nothing to recover, and no profiles folder */
static void check_recover_cases(void) {
    char app[PATH_N], path[2 * PATH_N], path2[2 * PATH_N], made[64], prof_txt[2 * PATH_N];
    char *before, *after, *again, *again2;
    calib_t c, d;
    make_cal(&c, NEW_M, NEW_STRENGTH);

    /* a folder left as the old .renaming: Recovered, its calibration with it */
    fresh_app(app, sizeof app);
    CHECK(profile_new("Zero", made, sizeof made) == 1 && calib_save(&c, 1));
    snprintf(path, sizeof path, "%s/profiles/Zero", app), snprintf(path2, sizeof path2, "%s/profiles/.renaming", app);
    CHECK(!rename(path, path2));
    store_recover();
    CHECK(listed("Recovered") && !listed("Zero") && !renaming_left(app));
    CHECK(calib_load_of("Recovered", &d) && d.have && d.strength == NEW_STRENGTH);

    /* .renaming-Zero while a Zero exists: "Zero 2" */
    fresh_app(app, sizeof app);
    CHECK(profile_new("Zero", made, sizeof made) == 1);
    CHECK(profile_new("Other", made, sizeof made) == 1 && calib_save(&c, 1));
    snprintf(path, sizeof path, "%s/profiles/Other", app), snprintf(path2, sizeof path2, "%s/profiles/.renaming-Zero", app);
    CHECK(!rename(path, path2));
    store_recover();
    CHECK(listed("Zero") && listed("Zero 2") && !listed("Other") && !renaming_left(app));
    CHECK(calib_load_of("Zero 2", &d) && d.have && d.strength == NEW_STRENGTH);

    /* a calib.txt.next that isn't whole, with no calib.txt: removed, nothing put in its place */
    fresh_app(app, sizeof app);
    CHECK(profile_new("Zero", made, sizeof made) == 1);
    snprintf(path, sizeof path, "%s/profiles/Zero/calib.txt", app), snprintf(path2, sizeof path2, "%s/profiles/Zero/calib.txt.next", app);
    CHECK(file_put(path2, "junk\n", 5, 0));
    store_recover();
    CHECK(access(path2, F_OK) != 0 && access(path, F_OK) != 0);

    /* nothing to recover: the calibration, its one before and profile.txt are unchanged */
    fresh_app(app, sizeof app);
    CHECK(profile_new("Zero", made, sizeof made) == 1 && calib_save(&c, 1) && calib_save(&c, 0));
    snprintf(prof_txt, sizeof prof_txt, "%s/profile.txt", app);
    snprintf(path, sizeof path, "%s/profiles/Zero/calib.txt", app);
    before = file_get(path, 0), after = file_get(prof_txt, 0);
    CHECK(before && after);
    store_recover();
    again = file_get(path, 0), again2 = file_get(prof_txt, 0);
    CHECK(again && !strcmp(before, again) && again2 && !strcmp(after, again2));
    free(before), free(after), free(again), free(again2);

    /* no profiles folder: nothing made, not even a log line */
    fresh_app(app, sizeof app);
    store_recover();
    snprintf(path, sizeof path, "%s/profiles", app);
    CHECK(access(path, F_OK) != 0);
    snprintf(path, sizeof path, "%s/profile.txt", app);
    CHECK(access(path, F_OK) != 0);
    snprintf(path, sizeof path, "%s/attune.log", app);
    CHECK(access(path, F_OK) != 0);
}

/* the entries in a folder, "." and ".." aside */
static int entries(const char *d) {
    DIR *x = opendir(d);
    int n = 0;
    for (struct dirent *de; x && (de = readdir(x));) n += strcmp(de->d_name, ".") && strcmp(de->d_name, "..");
    if (x) closedir(x);
    return n;
}

/* A name cut in unique() that ends at a space or dot is trimmed before " 2": a clean name, which
 * can be used, renamed and deleted. A folder on the card under such a name (the double space the
 * cut used to leave) is a profile too, and the names that aren't profiles' stay refused. */
static void check_unclean(void) {
    static const char BASE[] = "Moondrop Blessing 3 Dusk Spinfit tips L", OLD[] = "Moondrop Blessing 3 Dusk Spinfit tips  2";
    static const char *const KIND[] = { " ", ".", "\xc3\xa9" };
    static const char *const BAD[] = { "", ".", "..", "../profiles", "Default/", "Default/../Default", "Nope", ".renaming-Zero" };
    char app[PATH_N], path[3 * PATH_N], profs[2 * PATH_N], made[64], a[64], b[64], c[64], clean[PROFILE_NAME + 8];
    prof_t p;
    double v[SLIDERS], w[SLIDERS] = { 0 };

    /* (a) the name made twice: the second is "... tips 2", used, renamed, and another made the same way deleted */
    fresh_app(app, sizeof app);
    CHECK(profile_new("Default", made, sizeof made) == 1);
    CHECK(profile_new(BASE, a, sizeof a) == 1 && !strcmp(a, BASE));
    CHECK(profile_new(BASE, b, sizeof b) == 1 && !strcmp(b, "Moondrop Blessing 3 Dusk Spinfit tips 2"));
    CHECK(profile_use("Default") && profile_use(b) && profile_active(&p) && !strcmp(p.name, b));
    CHECK(profile_rename(b, "Dusk", made, sizeof made) == 1 && !strcmp(made, "Dusk") && profile_active(&p) && !strcmp(p.name, "Dusk"));
    CHECK(profile_new(BASE, c, sizeof c) == 1 && !strcmp(c, "Moondrop Blessing 3 Dusk Spinfit tips 2"));
    CHECK(profile_use("Default") && profile_delete(c) == 1);
    snprintf(path, sizeof path, "%s/profiles/%s", app, c);
    CHECK(access(path, F_OK) != 0);

    /* (b) names of 36 to 40 bytes with a space, a dot or a two-byte character near the cut, each made
     * 12 times in a fresh folder: each is clean, at most 40 bytes, unlike the others, and can be used */
    for (size_t len = 36; len <= 40; ++len)
        for (size_t at = 33; at <= 38; ++at)
            for (size_t k = 0; k < sizeof KIND / sizeof *KIND; ++k) {
                char base[64], names[12][64];
                size_t kl = strlen(KIND[k]);
                if (at + kl >= len) continue; /* a letter after it, so the name ends clean */
                memset(base, 'a', len), base[len] = 0;
                memcpy(base + at, KIND[k], kl);
                fresh_app(app, sizeof app);
                for (int i = 0; i < 12; ++i) {
                    CHECK(profile_new(base, names[i], sizeof names[i]) == 1);
                    CHECK(strlen(names[i]) <= PROFILE_NAME && profile_clean_name(names[i], clean, sizeof clean) && !strcmp(clean, names[i]));
                    CHECK(profile_use(names[i]) && profile_active(&p) && !strcmp(p.name, names[i]));
                    for (int j = 0; j < i; ++j) CHECK(strcasecmp(names[i], names[j]));
                }
            }

    /* (c) a folder on the card under the double-spaced name: its values load, it renames with them, and
     * another such folder deletes */
    fresh_app(app, sizeof app);
    CHECK(profile_new("Default", made, sizeof made) == 1);
    snprintf(path, sizeof path, "%s/profiles/%s", app, OLD);
    CHECK(!mkdir(path, 0755));
    CHECK(profile_use(OLD) && profile_active(&p) && !strcmp(p.name, OLD));
    w[1] = 3, w[SLIDERS - 1] = 2;
    CHECK(tuning_save(w));
    CHECK(profile_use("Default"));
    tuning_load(v);
    CHECK(v[1] == 0);
    CHECK(profile_use(OLD) && (tuning_load(v), v[1] == 3 && v[SLIDERS - 1] == 2));
    CHECK(profile_rename(OLD, "Dusk", made, sizeof made) == 1 && !strcmp(made, "Dusk") && profile_active(&p) && !strcmp(p.name, "Dusk"));
    CHECK((tuning_load(v), v[1] == 3 && v[SLIDERS - 1] == 2));
    snprintf(path, sizeof path, "%s/profiles/Moondrop Blessing 3 Dusk Spinfit tips  3", app);
    CHECK(!mkdir(path, 0755));
    CHECK(profile_delete("Moondrop Blessing 3 Dusk Spinfit tips  3") == 1 && access(path, F_OK) != 0);
    CHECK(profile_active(&p) && !strcmp(p.name, "Dusk"));

    /* (d) names that aren't a profile's are refused and the card is left as it was */
    fresh_app(app, sizeof app);
    CHECK(profile_new("Default", made, sizeof made) == 1 && profile_new("Zero", made, sizeof made) == 1);
    snprintf(profs, sizeof profs, "%s/profiles", app);
    snprintf(path, sizeof path, "%s/.renaming-Zero", profs);
    CHECK(!mkdir(path, 0755));
    CHECK(profile_use("Default"));
    int before_app = entries(app), before_profs = entries(profs);
    for (size_t i = 0; i < sizeof BAD / sizeof *BAD; ++i) {
        CHECK(!profile_use(BAD[i]));
        CHECK(!profile_rename(BAD[i], "Zz", made, sizeof made));
        CHECK(!profile_delete(BAD[i]));
    }
    CHECK(profile_active(&p) && !strcmp(p.name, "Default"));
    CHECK(entries(app) == before_app && entries(profs) == before_profs && access(path, F_OK) == 0);
    snprintf(path, sizeof path, "%s/Default", profs);
    CHECK(access(path, F_OK) == 0);
    paths_init(dir);
}

static void check_recover(void) {
    cut_save(1);
    cut_save(0);
    cut_case();
    check_recover_cases();
    paths_init(dir);
}

int main(void) {
    snprintf(dir, sizeof dir, "/tmp/attune-check.XXXXXX");
    if (!mkdtemp(dir)) return perror("mkdtemp"), 1;
    setenv("ATTUNE_TMP", dir, 1);
    strcat(strcpy(card_dir, dir), "/card");
    paths_init(dir);
    check_caps();
    check_requests();
    check_menu();
    check_answers();
    check_log();
    check_socket();
    check_idle();
    check_biquads();
    check_sliders();
    check_chain();
    check_store();
    check_handover();
    check_page_tuning();
    check_leave(".attune");
    check_leave(".q2/apps/attune"); /* where Q2 Pod 2.0.6 moves it */
    check_eq_keep();
    check_signals();
    check_phases();
    check_session();
    check_fit();
    check_calib_store();
    check_profiles();
    check_theme();
    check_preview_song(".attune");
    check_preview_song(".q2/apps/attune");
    check_player_pause();
    check_recover();
    check_unclean();
    if (!fails) {
        char cmd[PATH_N];
        snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
        if (system(cmd)) fprintf(stderr, "couldn't remove %s\n", dir);
    }
    printf("%d checks, %d failed\n", checks, fails);
    return !!fails;
}
