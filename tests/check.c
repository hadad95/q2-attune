/* Host checks (make check): Q2SPOT/1 replies, the caps file, the EQ request and its answers, the
 * log, and the server over its socket. Q2 Pod's side is played by writing its files by hand. */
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
    CHECK(strstr(reply, "info\t\tCalibrate\t") && strstr(reply, "action\tsave\tSave to EQ folder\t"));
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
    voice_bands(v, &p, 0);
    CHECK(p.n == 0 && preset_text(&p, text, sizeof text) && pod_accepts(text) &&
          strstr(text, ": OFF "));
    p.n = 0, voice_bands(v, &p, 1);
    CHECK(p.n == SLIDERS + 1); /* Tilt's two bands */

    v[S_TILT] = 2.5;
    p.n = 0, voice_bands(v, &p, 0);
    CHECK(p.n == 2 && p.b[0].type == F_LSC && p.b[0].gain == -2.5 && p.b[1].type == F_HSC &&
          p.b[1].gain == 2.5 && p.b[0].fc == 1000 && p.b[0].q == 0.5);
    /* the tilt pivots: 0 dB at 1 kHz, the ends opposite */
    CHECK(NEAR(preset_db(&p, 1000, 48000), 0, 1e-9) && preset_db(&p, 30, 48000) < -2 &&
          preset_db(&p, 15000, 48000) > 2);

    for (int i = 0; i < SLIDERS; ++i) lo[i] = SLIDER[i].min, hi[i] = SLIDER[i].max;
    p.n = 0, voice_bands(hi, &p, 0);
    CHECK(p.n <= BANDS_MAX && preset_text(&p, text, sizeof text) && pod_accepts(text));
    p.n = 0, voice_bands(lo, &p, 0);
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
    voice_bands(v, &kept, 1), voice_bands(v, &plain, 0);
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
    voice_bands(w, &a, 1), w[2] = 4, voice_bands(w, &b, 1);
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
    voice_load(w);
    CHECK(voice_flat(w));
    CHECK(voice_save(v));
    voice_load(w);
    CHECK(!memcmp(v, w, sizeof v) && !voice_flat(w));
    snprintf(path, sizeof path, "%s/voice.txt", app);
    CHECK(file_put(path, "air=99\nbody=-1.3\njunk\ntilt=\n=4\n", 31, 0));
    voice_load(w);
    CHECK(w[SLIDERS - 1] == 4 && w[2] == -1.5 && w[0] == 0);
    CHECK(voice_export(v));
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

/* The page's Voice row and its actions, with Q2 Pod's EQ answer played by a child. */
static void check_page_voice(void) {
    char app[PATH_N];
    snprintf(app, sizeof app, "%s/card/.attune", dir);
    paths_init(app);
    reset_eq();
    put("q2-addon.caps", "eq screen audio2 volume player\n");
    double v[SLIDERS] = { 0 };
    voice_save(v);
    ask("Q2SPOT/1\n1\tmenu\n");
    CHECK(strstr(reply, "screen\tvoice\tVoice\tFlat\t"));
    CHECK(strstr(reply, "action\tapply\tApply\t") && strstr(reply, "action\tsave\tSave to EQ folder\t"));
    v[1] = 2, v[4] = -1, voice_save(v);
    ask("Q2SPOT/1\n2\tmenu\n");
    CHECK(strstr(reply, "screen\tvoice\tVoice\t2 sliders set\t"));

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
    check_page_voice();
    if (!fails) {
        char cmd[PATH_N];
        snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
        if (system(cmd)) fprintf(stderr, "couldn't remove %s\n", dir);
    }
    printf("%d checks, %d failed\n", checks, fails);
    return !!fails;
}
