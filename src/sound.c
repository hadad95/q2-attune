/* Tuning's preview (sound.h). Two threads: the decoder fills a ring of 48 kHz float stereo from
 * the song (FFmpeg 4.2, the Q2's own libraries, resampled by libswresample), and the output
 * thread filters a block at a time and writes it to ALSA as S16. The output's handling is
 * q2-groovebox's audio.c (GPL-3.0), which follows q2-pod's q2video: "usb" is the USB DAC's card
 * in /proc/asound/cards; hciplayer lets go of the PCM, muting the DAC, a moment after the take,
 * so the open is retried, and on the jack the DAC is unmuted after it and muted again at the end;
 * Mono Audio and Swap L/R are Q2 Pod's /tmp/q2mono and /tmp/q2swap. alsa-lib 1.1 deadlocks unless
 * LIBASOUND_THREAD_SAFE=0, and the MIPS FPU traps on denormals, so both threads flush them. */
#include "sound.h"
#include "attune.h"
#include "calib.h"
#include <alsa/asoundlib.h>
#include <errno.h>
#include <fcntl.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define PERIOD 1024                 /* frames an output block: 21 ms */
#define SWR_ROOM 16384              /* samples one swr_convert() call may give */
#define RING (PREVIEW_RATE / 2)     /* frames the ring holds: half a second decoded ahead */
#define DAC "/dev/shanling_dac"
#define DAC_PCM 0xc0044d1bu
#define DAC_MUTE 0xc0044d1fu

/* The device and gain handover.c was given */
extern char device[64];
extern int taken, gain_level;

/* ---- The ring --------------------------------------------------------------------------------- */

static float ring[RING * 2];
static int ring_head, ring_len; /* frames: where the next is read, and how many are there */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t room = PTHREAD_COND_INITIALIZER, filled = PTHREAD_COND_INITIALIZER;
static volatile int decoding; /* the decoder is on its song: a short ring is waited for */
static tones_t *volatile tones; /* Calibrate's signals instead of a song */
static volatile int running, paused;
static char error[96];

/* frames pushed, waiting for room; 0 when the preview stops */
static int ring_push(const float *lr, int frames) {
    pthread_mutex_lock(&lock);
    for (int done = 0; done < frames;) {
        while (running && ring_len == RING) pthread_cond_wait(&room, &lock);
        if (!running) return pthread_mutex_unlock(&lock), 0;
        int at = (ring_head + ring_len) % RING, k = frames - done;
        if (k > RING - ring_len) k = RING - ring_len;
        if (k > RING - at) k = RING - at;
        memcpy(ring + 2 * at, lr + 2 * done, sizeof(float) * 2 * (size_t)k);
        ring_len += k, done += k;
        pthread_cond_signal(&filled);
    }
    pthread_mutex_unlock(&lock);
    return 1;
}

/* frames read; silence for what the decoder hasn't given within PULL_MS (it stopped, or is that
 * far behind: on the Q2 the output then runs late, which ALSA's recovery takes care of) */
#define PULL_MS 200
static void ring_pull(float *lr, int frames) {
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_nsec += PULL_MS * 1000000l;
    until.tv_sec += until.tv_nsec / 1000000000l, until.tv_nsec %= 1000000000l;
    pthread_mutex_lock(&lock);
    while (running && decoding && ring_len < frames &&
           pthread_cond_timedwait(&filled, &lock, &until) == 0) {
    }
    int got = 0;
    while (got < frames && ring_len) {
        int k = frames - got;
        if (k > ring_len) k = ring_len;
        if (k > RING - ring_head) k = RING - ring_head;
        memcpy(lr + 2 * got, ring + 2 * ring_head, sizeof(float) * 2 * (size_t)k);
        ring_head = (ring_head + k) % RING, ring_len -= k, got += k;
    }
    pthread_cond_signal(&room);
    pthread_mutex_unlock(&lock);
    memset(lr + 2 * got, 0, sizeof(float) * 2 * (size_t)(frames - got));
}

static void flush_denormals(void) {
#if defined(__mips__)
    unsigned fcsr; /* FS, bit 24 */
    __asm__ volatile("cfc1 %0, $31" : "=r"(fcsr));
    fcsr |= 1u << 24;
    __asm__ volatile("ctc1 %0, $31" : : "r"(fcsr));
#endif
}

/* ---- The decoder ------------------------------------------------------------------------------ */

static char song[PATH_N];
static double song_start, song_end;

static void *decode_thread(void *arg) {
    (void)arg;
    flush_denormals();
    AVFormatContext *ic = 0;
    AVCodecContext *dc = 0;
    SwrContext *swr = 0;
    AVPacket *pkt = av_packet_alloc();
    AVFrame *fr = av_frame_alloc();
    AVDictionary *opts = 0;
    static float out[2 * SWR_ROOM];
    uint8_t *o = (uint8_t *)out;
    char url[PATH_N + 8];
    int si = -1, err = 0, empty = 0; /* empty: reads since a seek that gave no sound */
    snprintf(url, sizeof url, "file:%s", song);
    av_dict_set(&opts, "protocol_whitelist", "file", 0); /* a playlist on the card opens nothing */
    if ((err = avformat_open_input(&ic, url, 0, &opts)) < 0 || avformat_find_stream_info(ic, 0) < 0 ||
        (si = av_find_best_stream(ic, AVMEDIA_TYPE_AUDIO, -1, -1, 0, 0)) < 0) {
        snprintf(error, sizeof error, "Can't read this song");
        goto done;
    }
    AVStream *st = ic->streams[si];
    const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!codec || !(dc = avcodec_alloc_context3(codec)) ||
        avcodec_parameters_to_context(dc, st->codecpar) < 0 || avcodec_open2(dc, codec, 0) < 0) {
        snprintf(error, sizeof error, "Can't decode this song's format");
        goto done;
    }
    LOG("preview: %s, %s, %d Hz, %d ch, from %.1f s to %s", song, codec->name, dc->sample_rate,
        dc->channels, song_start, song_end > 0 ? "the cue's end" : "the end");
    double tb = av_q2d(st->time_base);
    int64_t in_layout = 0; /* what swr was made for: a song can change layout, format or rate */
    int in_fmt = -1, in_rate = 0;
    for (int seek = 1; running;) {
        if (seek) {
            av_seek_frame(ic, -1, (int64_t)(song_start * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD);
            avcodec_flush_buffers(dc);
            seek = 0;
        }
        int r = av_read_frame(ic, pkt);
        if (r < 0) { /* the end: again from the start, unless the start gives nothing either */
            if (++empty > 1) {
                snprintf(error, sizeof error, "Can't play this song from its place");
                break;
            }
            seek = 1;
            continue;
        }
        if (pkt->stream_index != si) {
            av_packet_unref(pkt);
            continue;
        }
        r = avcodec_send_packet(dc, pkt);
        av_packet_unref(pkt);
        while (running && r >= 0 && avcodec_receive_frame(dc, fr) >= 0) {
            int64_t ts = fr->best_effort_timestamp;
            double t = ts == AV_NOPTS_VALUE ? song_start : (double)ts * tb;
            double len = (double)fr->nb_samples / fr->sample_rate;
            if (t + len < song_start) continue; /* before the start, past the seek's key frame */
            if (song_end > 0 && t >= song_end) {
                seek = 1;
                break;
            }
            int64_t layout = (int64_t)fr->channel_layout;
            if (!layout || av_get_channel_layout_nb_channels((uint64_t)layout) != fr->channels)
                layout = av_get_default_channel_layout(fr->channels);
            if (!swr || layout != in_layout || fr->format != in_fmt || fr->sample_rate != in_rate) {
                if (swr) LOG("preview: now %d Hz, %d ch", fr->sample_rate, fr->channels);
                swr_free(&swr);
                swr = swr_alloc_set_opts(0, AV_CH_LAYOUT_STEREO, AV_SAMPLE_FMT_FLT, PREVIEW_RATE,
                                         layout, fr->format, fr->sample_rate, 0, 0);
                if (!swr || swr_init(swr) < 0) {
                    snprintf(error, sizeof error, "Can't resample this song");
                    goto done;
                }
                in_layout = layout, in_fmt = fr->format, in_rate = fr->sample_rate;
            }
            /* the frame the seek landed in: from the start on, not from the frame's own start */
            int skip = t < song_start ? (int)((song_start - t) * PREVIEW_RATE) : 0;
            /* a frame can give more than one room's worth, and swr keeps the rest until it is asked:
             * so ask again, with no new input, before the next frame is read */
            int n = swr_convert(swr, &o, SWR_ROOM, (const uint8_t **)fr->extended_data, fr->nb_samples);
            for (;;) {
                int drop = skip < n ? skip : n;
                skip -= drop;
                if (n > drop) {
                    empty = 0;
                    if (!ring_push(out + 2 * drop, n - drop)) goto done;
                }
                if (n < SWR_ROOM) break;
                n = swr_convert(swr, &o, SWR_ROOM, (const uint8_t **)fr->extended_data, 0);
            }
        }
    }
done:
    decoding = 0;
    if (*error) LOG("preview: %s: %s (%d)", song, error, err);
    av_frame_free(&fr), av_packet_free(&pkt), swr_free(&swr), avcodec_free_context(&dc);
    avformat_close_input(&ic), av_dict_free(&opts);
    return 0;
}

/* ---- The output ------------------------------------------------------------------------------- */

static snd_pcm_t *pcm;
static int jack;
static pthread_t out_th, dec_th;
static chain_t chain_now, chain_next;
static chain_mem_t mem;
static volatile int chain_new;
static volatile float gain = 1;

static void dac_set(unsigned long req, int v) {
    int fd = open(DAC, O_RDWR | O_CLOEXEC);
    if (fd < 0) return;
    ioctl(fd, req, &v);
    close(fd);
}

static const char *usb_device(char *out) {
    char *cards = file_get("/proc/asound/cards", 0), *u = cards ? strstr(cards, ": USB-Audio - ") : 0;
    if (!u) return free(cards), "plughw:1,0";
    while (u > cards && u[-1] != '\n') --u;
    snprintf(out, 16, "plughw:%d,0", atoi(u));
    free(cards);
    return out;
}

/* Q2 Pod's int switch file, read where it is: 0 until it exists */
static volatile int *flag_map(const char *name) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/%s", tmp_dir, name);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    void *p = mmap(0, sizeof(int), PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    return p == MAP_FAILED ? 0 : p;
}

static void *out_thread(void *arg) {
    (void)arg;
    static float lr[2 * PERIOD];
    static short s16[2 * PERIOD];
    flush_denormals();
    struct sched_param sp = { .sched_priority = 40 }; /* under the kernel's IRQ threads (50) */
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    volatile int *mono = 0, *swap = 0;
    for (unsigned n = 0; running; ++n) {
        if (!(n % 50)) {
            if (!mono) mono = flag_map("q2mono");
            if (!swap) swap = flag_map("q2swap");
        }
        if (paused)
            memset(lr, 0, sizeof lr);
        else if (tones)
            tones_fill(tones, lr, PERIOD);
        else
            ring_pull(lr, PERIOD);
        if (chain_new) {
            pthread_mutex_lock(&lock);
            chain_t to = chain_next;
            chain_new = 0;
            pthread_mutex_unlock(&lock);
            chain_fade(&chain_now, &to, &mem, lr, PERIOD);
            chain_now = to;
        } else
            chain_run(&chain_now, &mem, lr, PERIOD);
        float g = gain * 32767;
        for (int i = 0; i < PERIOD; ++i) {
            float l = lr[2 * i] * g, r = lr[2 * i + 1] * g;
            if (mono && *mono > 0) l = r = (l + r) / 2;
            if (swap && *swap > 0) {
                float t = l;
                l = r, r = t;
            }
            s16[2 * i] = (short)(l > 32767 ? 32767 : l < -32768 ? -32768 : lrintf(l));
            s16[2 * i + 1] = (short)(r > 32767 ? 32767 : r < -32768 ? -32768 : lrintf(r));
        }
        snd_pcm_sframes_t k = snd_pcm_writei(pcm, s16, PERIOD);
        if (k < 0 && snd_pcm_recover(pcm, (int)k, 1) < 0) {
            snprintf(error, sizeof error, "The output stopped");
            LOG("preview: ALSA: %s", snd_strerror((int)k));
            break;
        }
    }
    return 0;
}

static int pcm_open(void) {
    char usb[16];
    const char *dev = strcmp(device, "usb") ? device : usb_device(usb);
    int err = 0;
    jack = !strcmp(dev, "plughw:0,0");
    setenv("LIBASOUND_THREAD_SAFE", "0", 1);
    for (int i = 0; i < (jack ? 20 : 50) && (err = snd_pcm_open(&pcm, dev, SND_PCM_STREAM_PLAYBACK, 0)); ++i)
        pcm = 0, usleep(100000);
    if (err) return LOG("preview: can't open %s: %s", dev, snd_strerror(err)), 0;
    for (int i = 0; (err = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
                                              2, PREVIEW_RATE, 1, 4 * PERIOD * 1000000ll / PREVIEW_RATE)) ==
                        -EBUSY &&
                    !jack && i < 50;
         ++i)
        usleep(100000);
    if (err) return LOG("preview: can't set up %s: %s", dev, snd_strerror(err)), snd_pcm_close(pcm), pcm = 0, 0;
    if (jack) dac_set(DAC_PCM, 0), dac_set(DAC_MUTE, 0);
    LOG("preview: output %s", dev);
    return 1;
}

/* the output thread alone, on Calibrate's signals, the chain flat */
int tones_start(tones_t *t) {
    if (running || !taken) return 0;
    *error = 0, paused = 0, decoding = 0;
    memset(&mem, 0, sizeof mem);
    chain_now = (chain_t){ .n = 0, .g = 1 }, chain_new = 0;
    preview_gain(gain_level);
    if (!pcm_open()) return snprintf(error, sizeof error, "Can't open the output"), 0;
    tones = t, running = 1;
    if (pthread_create(&out_th, 0, out_thread, 0)) return running = 0, tones = 0, preview_stop(), 0;
    return 1;
}

int preview_start(const char *path, double start_s, double end_s) {
    if (running || !taken) return 0;
    tones = 0;
    snprintf(song, sizeof song, "%s", path);
    song_start = start_s, song_end = end_s, *error = 0;
    ring_head = ring_len = 0, paused = 0, decoding = 1;
    av_log_set_level(AV_LOG_ERROR); /* its warnings go to a stderr nobody reads */
    memset(&mem, 0, sizeof mem);
    preview_gain(gain_level);
    if (!pcm_open()) return snprintf(error, sizeof error, "Can't open the output"), 0;
    running = 1;
    if (pthread_create(&dec_th, 0, decode_thread, 0)) return running = 0, preview_stop(), 0;
    if (pthread_create(&out_th, 0, out_thread, 0)) {
        running = 0;
        pthread_cond_broadcast(&room);
        pthread_join(dec_th, 0);
        return preview_stop(), 0;
    }
    return 1;
}

void preview_stop(void) {
    if (running) {
        running = 0;
        pthread_mutex_lock(&lock);
        pthread_cond_broadcast(&room), pthread_cond_broadcast(&filled);
        pthread_mutex_unlock(&lock);
        pthread_join(out_th, 0);
        if (!tones) pthread_join(dec_th, 0);
        tones = 0;
    }
    if (pcm) {
        snd_pcm_drop(pcm), snd_pcm_close(pcm), pcm = 0;
        if (jack) dac_set(DAC_MUTE, 1); /* as q2video's end: quiet till Q2 Pod takes it */
    }
}

void preview_chain(const chain_t *c) {
    pthread_mutex_lock(&lock);
    chain_next = *c;
    chain_new = 1;
    pthread_mutex_unlock(&lock);
    if (!running) chain_now = *c, chain_new = 0;
}

void preview_pause(int on) { paused = on; }
void preview_gain(int level) { gain = level < 0 ? 1 : bt_gain(level); }
const char *preview_error(void) { return error; }
