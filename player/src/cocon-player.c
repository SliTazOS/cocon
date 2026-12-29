/* cocon-player — light media player for the SliTaz Cocon desktop (GTK3).
 *
 * Plays video and audio files with the decode-only FFmpeg libraries of the
 * ffmpeg-lite package (private libdir, found through its .pc rpath) and
 * ALSA, so it fits the core ISO: no SDL, no pulseaudio, no gstreamer.
 * Works under Xorg and Wayland (plain GTK drawing, no X video extension).
 *
 * Usage:
 *   cocon-player [FILE...]     play the files one after the other
 *   cocon-player               the last list behind the playlist button
 *   cocon-player --audio       the music view on the last list
 * A FILE can be a folder (its sound and video files) or an .m3u playlist.
 *
 * Keys: Space play/pause, Left/Right -/+10 s, Up/Down volume, M mute,
 * F or double click fullscreen, Escape leave fullscreen, Ctrl+O open,
 * Home restart, PageUp/PageDown previous/next file, L loop (off, all
 * files, this file), P playlist (sound files: mini player), Delete removes the selected file from
 * it, Ctrl+S save the playlist, F1 keyboard shortcuts, Q or Ctrl+Q quit.
 *
 * How: three threads per file. The demuxer reads packets into one queue
 * per stream (serial number bumped on each seek, stale packets and frames
 * are dropped by comparing serials). The video thread decodes and scales
 * each frame straight to the on-screen size (swscale, BGRA = cairo RGB24)
 * into a 4-slot frame queue; the slot at the read index is the one on
 * screen. The audio thread decodes, resamples to 48 kHz stereo s16 and
 * writes to ALSA; after each write it sets the master clock from the
 * written pts minus the ALSA delay. A 5 ms GTK timer shows the frame due
 * at the clock and drops late ones. Without sound the clock runs free.
 *
 * Build: see src/Makefile. Runtime deps: gtk+3, alsa-lib, ffmpeg-lite.
 * Copyright (C) 2026 SliTaz GNU/Linux - BSD License
 * Author: Christophe Lincoln <pankso@slitaz.org>
 * AI assistant: Claude (Anthropic)
 */
#include <gtk/gtk.h>
#include <glib/gi18n.h>
#include <glib/gstdio.h>
#ifdef GDK_WINDOWING_X11
#include <gdk/gdkx.h>
#include <X11/Xlib.h>
#endif
#include <alsa/asoundlib.h>
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>

/* FFmpeg 5.1 has AVChannelLayout and swr_alloc_set_opts2(); FFmpeg 7
 * removed the old channel_layout and channels fields. */
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(59, 24, 100) && \
    LIBSWRESAMPLE_VERSION_INT >= AV_VERSION_INT(4, 5, 100)
#define CH_LAYOUT
#endif

#include <locale.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef GETTEXT_PACKAGE
#define GETTEXT_PACKAGE "cocon-player"
#endif
#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif

#define APP_ID      "org.slitaz.cocon.player"
#ifndef VERSION
#define VERSION     "1.1"
#endif
#define FQ_SIZE     4           /* decoded frames, the one on screen included */
#define OUT_RATE    48000       /* ALSA output, always stereo s16 */
#define LATENCY_MS  400         /* ALSA buffer: through PulseAudio 150 ms
                                   left gaps on some machines */
#define MAX_QBYTES  (16 * 1024 * 1024)
#define AQ_MUSIC    1024        /* audio only: ~26 s of MP3 read ahead, a slow
                                   disk (USB, spin up) must not starve ALSA */
#define SEEK_STEP   10.0
#define HIDE_MS     2000        /* fullscreen: controls and cursor fade out */

/* ---------- player state (one file at a time) ---------- */

typedef struct PktNode {
    AVPacket *pkt;              /* NULL = end of stream marker */
    int serial;
    struct PktNode *next;
} PktNode;

typedef struct {
    PktNode *first, *last;
    int nb, size;
} PktQueue;

typedef struct {
    uint8_t *buf;
    int w, h, stride, cap;
    double pts;
    int serial;
} Frame;

static struct {
    GMutex lock;                /* guards everything below */
    GCond cond;                 /* broadcast on any change */
    gboolean abort;

    AVFormatContext *fc;
    AVCodecContext *vdec, *adec;
    int vidx, aidx;             /* -1 = none */
    double start, duration;     /* seconds, absolute pts of the start */
    double dar;                 /* display aspect ratio */
    double fdur;                /* nominal frame duration */

    PktQueue vq, aq;
    int serial;
    gboolean seek_req;
    double seek_to, skip_until;
    gboolean eof, video_done, audio_done;
    double audio_end;

    Frame fq[FQ_SIZE];
    int fq_r, fq_n;
    gboolean fq_shown;          /* fq[fq_r] is on screen */
    int dst_w, dst_h;           /* device pixels wanted by the widget */
    gboolean force_show;        /* show the next frame even when paused */

    gboolean paused, started, ended;
    double clk_pts;
    gint64 clk_time;
    double volume;              /* 0..1, linear slider, cubic gain */

    snd_pcm_t *pcm;
    GThread *demux_th, *video_th, *audio_th;

    cairo_surface_t *cover;     /* audio files: attached picture */
    gchar *title, *artist, *album;
} pl = { .vidx = -1, .aidx = -1, .volume = 1.0 };

/* ---------- GUI state ---------- */

static GtkApplication *app;
static GtkWidget *win, *area, *bar, *btn_play, *img_play, *btn_full, *img_full;
static GtkWidget *scale, *lbl_pos, *lbl_dur, *vol, *btn_loop, *img_loop;
enum { LOOP_OFF, LOOP_LIST, LOOP_FILE };
static int loop_mode;           /* saved in player.conf */
static const char *loop_names[] = { "off", "list", "file" };
static GtkWidget *side, *listbox, *btn_list, *hbar;
static gchar *cur_name;         /* title or file name of the file shown */
static gboolean list_on;        /* playlist panel wanted */
static gboolean list_user;      /* the user showed or hid it: no more auto */
static gboolean music;          /* sound file: header and list, no video area */
static GtkWidget *head, *head_art, *lbl_title, *lbl_artist, *lbl_album;
#define SIDE_W 260
#define EMPTY_W 854                 /* empty window, video shaped */
#define EMPTY_H 520
#define MUSIC_W 480                 /* music layout, list shown */
#define MUSIC_H 460
#define ART     96                  /* cover in the header */
static GPtrArray *playlist;     /* gchar* paths */
static int pl_index = -1;
static gchar *list_file;        /* the .m3u the list came from or went to */
static gchar *error_text;       /* shown in the video area */
static guint frame_timer, hide_timer;
static gboolean is_fullscreen, scale_lock, scale_drag;
static guint inhibit_cookie;
static gint64 last_ss_reset;
static int dbg_dmin = -1;       /* debug: lowest ALSA delay (ms) this second */
static int dbg_buf_ms;          /* debug: the ALSA buffer we got */

static gboolean dbg(void) {
    return getenv("COCON_PLAYER_DEBUG") != NULL;
}

static gboolean audio_on(void) {
    return pl.aidx >= 0 && pl.pcm;
}

/* ---------- packet queue (caller holds pl.lock) ---------- */

static void pq_put(PktQueue *q, AVPacket *pkt) {
    PktNode *n = g_new0(PktNode, 1);
    n->pkt = pkt;
    n->serial = pl.serial;
    if (q->last) q->last->next = n; else q->first = n;
    q->last = n;
    q->nb++;
    if (pkt) q->size += pkt->size;
    g_cond_broadcast(&pl.cond);
}

static PktNode *pq_take(PktQueue *q) {
    PktNode *n = q->first;
    if (!n) return NULL;
    q->first = n->next;
    if (!q->first) q->last = NULL;
    q->nb--;
    if (n->pkt) q->size -= n->pkt->size;
    return n;
}

static void pq_flush(PktQueue *q) {
    PktNode *n;
    while ((n = pq_take(q))) {
        av_packet_free(&n->pkt);
        g_free(n);
    }
}

/* ---------- clock (caller holds pl.lock) ---------- */

static double clock_get(void) {
    if (!pl.started || pl.paused) return pl.clk_pts;
    return pl.clk_pts + (g_get_monotonic_time() - pl.clk_time) / 1e6;
}

static void clock_set(double pts) {
    pl.clk_pts = pts;
    pl.clk_time = g_get_monotonic_time();
    pl.started = TRUE;
}

/* ---------- swscale input ---------- */

/* JPEG and MJPEG decode to the deprecated YUVJ formats: give swscale
 * plain YUV and full range instead, as it asks ("deprecated pixel
 * format used, make sure you did set range correctly"). */
static int sws_fmt(int fmt, gboolean *full) {
    *full = TRUE;
    switch (fmt) {
    case AV_PIX_FMT_YUVJ420P: return AV_PIX_FMT_YUV420P;
    case AV_PIX_FMT_YUVJ422P: return AV_PIX_FMT_YUV422P;
    case AV_PIX_FMT_YUVJ444P: return AV_PIX_FMT_YUV444P;
    case AV_PIX_FMT_YUVJ440P: return AV_PIX_FMT_YUV440P;
    case AV_PIX_FMT_YUVJ411P: return AV_PIX_FMT_YUV411P;
    }
    *full = FALSE;
    return fmt;
}

static void sws_full_range(struct SwsContext *sws) {
    int *inv, *tab, src, dst, bri, con, sat;
    if (sws_getColorspaceDetails(sws, &inv, &src, &tab, &dst,
                                 &bri, &con, &sat) >= 0)
        sws_setColorspaceDetails(sws, inv, 1, tab, dst, bri, con, sat);
}

/* ---------- frame queue (caller holds pl.lock) ---------- */

/* Put the next frame on screen, releasing the previous one. */
static void fq_next(void) {
    if (!pl.fq_shown) {
        pl.fq_shown = TRUE;
    } else {
        pl.fq_r = (pl.fq_r + 1) % FQ_SIZE;
        pl.fq_n--;
    }
    g_cond_broadcast(&pl.cond);
}

static int fq_pending(void) {
    return pl.fq_n - (pl.fq_shown ? 1 : 0);
}

/* ---------- demuxer thread ---------- */

static gpointer demux_thread(gpointer data) {
    (void)data;
    for (;;) {
        g_mutex_lock(&pl.lock);
        if (pl.abort) {
            g_mutex_unlock(&pl.lock);
            break;
        }
        if (pl.seek_req) {
            double to = pl.seek_to;
            pl.seek_req = FALSE;
            g_mutex_unlock(&pl.lock);
            int r = av_seek_frame(pl.fc, -1, (int64_t)(to * AV_TIME_BASE),
                                  AVSEEK_FLAG_BACKWARD);
            if (dbg()) g_printerr("cocon-player: seek %.2f -> %d\n", to, r);
            g_mutex_lock(&pl.lock);
            pl.serial++;
            pq_flush(&pl.vq);
            pq_flush(&pl.aq);
            pl.fq_n = pl.fq_shown ? 1 : 0;      /* keep the frame on screen */
            pl.skip_until = to;
            pl.started = FALSE;
            pl.clk_pts = to;
            pl.eof = pl.video_done = pl.audio_done = pl.ended = FALSE;
            pl.audio_end = 0;
            pl.force_show = TRUE;
            g_cond_broadcast(&pl.cond);
            g_mutex_unlock(&pl.lock);
            continue;
        }
        gboolean full = pl.vq.size + pl.aq.size > MAX_QBYTES ||
            ((pl.vidx < 0 || pl.vq.nb > 32) &&
             (!audio_on() || pl.aq.nb > (pl.vidx < 0 ? AQ_MUSIC : 64)));
        if (full || pl.eof) {
            g_cond_wait_until(&pl.cond, &pl.lock,
                              g_get_monotonic_time() + 10 * G_TIME_SPAN_MILLISECOND);
            g_mutex_unlock(&pl.lock);
            continue;
        }
        g_mutex_unlock(&pl.lock);

        AVPacket *pkt = av_packet_alloc();
        gint64 t0 = g_get_monotonic_time();
        int r = av_read_frame(pl.fc, pkt);
        gint64 ms = (g_get_monotonic_time() - t0) / 1000;
        if (dbg() && ms > 100)
            g_printerr("cocon-player: read %" G_GINT64_FORMAT " ms\n", ms);
        g_mutex_lock(&pl.lock);
        if (r < 0) {
            av_packet_free(&pkt);
            if (!pl.seek_req) {     /* a seek made during the read wins */
                pl.eof = TRUE;
                if (pl.vidx >= 0) pq_put(&pl.vq, NULL);
                if (audio_on()) pq_put(&pl.aq, NULL);
            }
        } else if (pkt->stream_index == pl.vidx) {
            pq_put(&pl.vq, pkt);
        } else if (pkt->stream_index == pl.aidx && audio_on()) {
            pq_put(&pl.aq, pkt);
        } else {
            av_packet_free(&pkt);
        }
        g_mutex_unlock(&pl.lock);
    }
    return NULL;
}

/* Wait for a packet of the queue; FALSE on abort. */
static gboolean next_packet(PktQueue *q, gboolean wait_play,
                            AVPacket **pkt, int *serial) {
    g_mutex_lock(&pl.lock);
    while (!pl.abort && (!q->first || (wait_play && pl.paused)))
        g_cond_wait(&pl.cond, &pl.lock);
    if (pl.abort) {
        g_mutex_unlock(&pl.lock);
        return FALSE;
    }
    PktNode *n = pq_take(q);
    g_cond_broadcast(&pl.cond);
    g_mutex_unlock(&pl.lock);
    *pkt = n->pkt;
    *serial = n->serial;
    g_free(n);
    return TRUE;
}

/* ---------- video thread ---------- */

static gpointer video_thread(gpointer data) {
    (void)data;
    AVRational tb = pl.fc->streams[pl.vidx]->time_base;
    AVFrame *f = av_frame_alloc();
    struct SwsContext *sws = NULL;
    int serial = -1;
    double last_pts = 0;
    AVPacket *pkt;
    int ps;

    while (next_packet(&pl.vq, FALSE, &pkt, &ps)) {
        if (ps != serial) {
            avcodec_flush_buffers(pl.vdec);
            serial = ps;
        }
        gboolean drain = pkt == NULL;
        avcodec_send_packet(pl.vdec, pkt);
        av_packet_free(&pkt);

        while (avcodec_receive_frame(pl.vdec, f) >= 0) {
            double pts = f->best_effort_timestamp == AV_NOPTS_VALUE ?
                last_pts + pl.fdur : f->best_effort_timestamp * av_q2d(tb);
            last_pts = pts;

            g_mutex_lock(&pl.lock);
            while (!pl.abort && serial == pl.serial && pl.fq_n >= FQ_SIZE)
                g_cond_wait(&pl.cond, &pl.lock);
            if (pl.abort || serial != pl.serial || pts + pl.fdur < pl.skip_until) {
                g_mutex_unlock(&pl.lock);
                av_frame_unref(f);
                continue;
            }
            int idx = (pl.fq_r + pl.fq_n) % FQ_SIZE;
            int dw = pl.dst_w > 0 ? pl.dst_w : f->width;
            int dh = pl.dst_h > 0 ? pl.dst_h : f->height;
            g_mutex_unlock(&pl.lock);

            /* The write slot is invisible to the GUI until fq_n grows. */
            Frame *s = &pl.fq[idx];
            int stride = FFALIGN(dw * 4, 64);
            if (s->cap < stride * dh) {
                av_free(s->buf);
                s->cap = stride * dh;
                s->buf = av_malloc(s->cap);
            }
            gboolean full;
            int fmt = sws_fmt(f->format, &full);
            struct SwsContext *old = sws;
            sws = sws_getCachedContext(sws, f->width, f->height, fmt,
                                       dw, dh, AV_PIX_FMT_BGRA, SWS_BILINEAR,
                                       NULL, NULL, NULL);
            if (sws && sws != old && full) sws_full_range(sws);
            if (sws && s->buf) {
                uint8_t *dst[4] = { s->buf };
                int dst_stride[4] = { stride };
                sws_scale(sws, (const uint8_t * const *)f->data, f->linesize,
                          0, f->height, dst, dst_stride);
            }
            av_frame_unref(f);

            g_mutex_lock(&pl.lock);
            if (!pl.abort && sws && s->buf && serial == pl.serial &&
                idx == (pl.fq_r + pl.fq_n) % FQ_SIZE) {
                s->w = dw;
                s->h = dh;
                s->stride = stride;
                s->pts = pts;
                s->serial = serial;
                pl.fq_n++;
                g_cond_broadcast(&pl.cond);
            }
            g_mutex_unlock(&pl.lock);
        }
        if (drain) {
            g_mutex_lock(&pl.lock);
            if (serial == pl.serial) pl.video_done = TRUE;
            g_mutex_unlock(&pl.lock);
        }
    }
    sws_freeContext(sws);
    av_frame_free(&f);
    return NULL;
}

/* ---------- audio thread ---------- */

/* Write frames to ALSA, pausing on demand; FALSE on abort or seek. */
static gboolean audio_write(const int16_t *buf, int frames, int serial) {
    int off = 0;
    while (off < frames) {
        g_mutex_lock(&pl.lock);
        if (pl.paused && !pl.abort && serial == pl.serial) {
            g_mutex_unlock(&pl.lock);
            snd_pcm_drop(pl.pcm);
            g_mutex_lock(&pl.lock);
            while (pl.paused && !pl.abort && serial == pl.serial)
                g_cond_wait(&pl.cond, &pl.lock);
            g_mutex_unlock(&pl.lock);
            snd_pcm_prepare(pl.pcm);
            g_mutex_lock(&pl.lock);
        }
        gboolean stop = pl.abort || serial != pl.serial;
        g_mutex_unlock(&pl.lock);
        if (stop) return FALSE;

        gint64 t0 = dbg() ? g_get_monotonic_time() : 0;
        snd_pcm_sframes_t n = snd_pcm_writei(pl.pcm, buf + off * 2, frames - off);
        if (t0 && dbg_buf_ms) {
            /* a write waits about one period: longer than the buffer
             * lasts, the device stopped playing; long and the buffer
             * nearly empty after it, we were woken up too late */
            int ms = (int)((g_get_monotonic_time() - t0) / 1000);
            snd_pcm_sframes_t d = 0;
            if (ms > dbg_buf_ms / 2 && snd_pcm_delay(pl.pcm, &d) < 0) d = 0;
            int held = (int)(d * 1000 / OUT_RATE);
            if (ms > dbg_buf_ms || (ms > dbg_buf_ms / 2 && held < dbg_buf_ms / 4))
                g_printerr("cocon-player: alsa write took %d ms, holds %d ms "
                           "after it\n", ms, held);
        }
        if (n < 0) {
            if (dbg())
                g_printerr("cocon-player: alsa %s\n", snd_strerror((int)n));
            if (snd_pcm_recover(pl.pcm, n, 1) < 0) return FALSE;
            continue;
        }
        off += n;
    }
    return TRUE;
}

static gpointer audio_thread(gpointer data) {
    (void)data;
    AVRational tb = pl.fc->streams[pl.aidx]->time_base;
    AVFrame *f = av_frame_alloc();
    SwrContext *swr = NULL;
#ifdef CH_LAYOUT
    AVChannelLayout in_layout = { 0 };
#else
    int64_t in_layout = 0;
#endif
    int in_fmt = -1, in_rate = 0;
    uint8_t *out = NULL;
    int out_cap = 0, serial = -1;
    double next_pts = pl.start;
    AVPacket *pkt;
    int ps;
    gint64 t_ask = g_get_monotonic_time(), t_write = t_ask;    /* debug */
    int wait_ms = 0;

    while (next_packet(&pl.aq, TRUE, &pkt, &ps)) {
        wait_ms = (int)((g_get_monotonic_time() - t_ask) / 1000);
        if (ps != serial) {
            avcodec_flush_buffers(pl.adec);
            if (serial != -1) {     /* seek: forget what ALSA still holds */
                snd_pcm_drop(pl.pcm);
                snd_pcm_prepare(pl.pcm);
                swr_free(&swr);
                g_mutex_lock(&pl.lock);
                next_pts = pl.skip_until;
                g_mutex_unlock(&pl.lock);
            }
            serial = ps;
        }
        gboolean drain = pkt == NULL;
        avcodec_send_packet(pl.adec, pkt);
        av_packet_free(&pkt);

        while (avcodec_receive_frame(pl.adec, f) >= 0) {
            double pts = f->best_effort_timestamp == AV_NOPTS_VALUE ?
                next_pts : f->best_effort_timestamp * av_q2d(tb);
            double end = pts + (double)f->nb_samples / f->sample_rate;
            next_pts = end;

            g_mutex_lock(&pl.lock);
            gboolean skip = serial != pl.serial || end < pl.skip_until;
            double gain = pl.volume * pl.volume * pl.volume;
            g_mutex_unlock(&pl.lock);
            if (skip) {
                av_frame_unref(f);
                continue;
            }

#ifdef CH_LAYOUT
            /* A channel count without speaker positions: default layout. */
            AVChannelLayout layout = { 0 };
            if (f->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
                av_channel_layout_default(&layout, f->ch_layout.nb_channels);
            else
                av_channel_layout_copy(&layout, &f->ch_layout);
            gboolean changed = av_channel_layout_compare(&layout, &in_layout) != 0;
#else
            int64_t layout = f->channel_layout ? (int64_t)f->channel_layout :
                av_get_default_channel_layout(f->channels);
            gboolean changed = layout != in_layout;
#endif
            if (!swr || changed || f->format != in_fmt ||
                f->sample_rate != in_rate) {
                swr_free(&swr);
#ifdef CH_LAYOUT
                AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
                if (swr_alloc_set_opts2(&swr, &stereo, AV_SAMPLE_FMT_S16,
                                        OUT_RATE, &layout, f->format,
                                        f->sample_rate, 0, NULL) < 0)
                    swr_free(&swr);
#else
                swr = swr_alloc_set_opts(NULL, AV_CH_LAYOUT_STEREO,
                                         AV_SAMPLE_FMT_S16, OUT_RATE, layout,
                                         f->format, f->sample_rate, 0, NULL);
#endif
                if (!swr || swr_init(swr) < 0) {
                    swr_free(&swr);
#ifdef CH_LAYOUT
                    av_channel_layout_uninit(&layout);
#endif
                    av_frame_unref(f);
                    continue;
                }
#ifdef CH_LAYOUT
                /* in_layout takes over what layout holds */
                av_channel_layout_uninit(&in_layout);
                in_layout = layout;
                layout = (AVChannelLayout){ 0 };
#else
                in_layout = layout;
#endif
                in_fmt = f->format;
                in_rate = f->sample_rate;
            }
#ifdef CH_LAYOUT
            av_channel_layout_uninit(&layout);
#endif
            int max = swr_get_out_samples(swr, f->nb_samples);
            if (max * 4 > out_cap) {
                av_free(out);
                out_cap = max * 4;
                out = av_malloc(out_cap);
            }
            int n = swr_convert(swr, &out, max,
                                (const uint8_t **)f->extended_data, f->nb_samples);
            av_frame_unref(f);
            if (n <= 0) continue;

            int16_t *s = (int16_t *)out;
            if (gain < 0.999)
                for (int i = 0; i < n * 2; i++)
                    s[i] = (int16_t)(s[i] * gain);
            if (dbg()) {            /* what ALSA still holds before we refill */
                snd_pcm_sframes_t d = 0;
                int r = snd_pcm_delay(pl.pcm, &d);  /* -EPIPE: ran empty */
                gboolean xrun = r == -EPIPE ||
                    snd_pcm_state(pl.pcm) == SND_PCM_STATE_XRUN;
                int ms = r >= 0 && !xrun ? (int)(d * 1000 / OUT_RATE) : 0;
                int idle = (int)((g_get_monotonic_time() - t_write) / 1000);
                /* empty, or playing and nearly empty: this write comes late */
                if (idle > 50 && (xrun || (r >= 0 && ms < dbg_buf_ms / 4 &&
                    snd_pcm_state(pl.pcm) == SND_PCM_STATE_RUNNING)))
                    g_printerr("cocon-player: late at %.2f: alsa holds %d ms, "
                               "%d ms since the last write (%d ms waiting for "
                               "a packet)\n", pts, ms, idle, wait_ms);
                if (r >= 0 || xrun) {
                    g_mutex_lock(&pl.lock);
                    if (dbg_dmin < 0 || ms < dbg_dmin) dbg_dmin = ms;
                    g_mutex_unlock(&pl.lock);
                }
            }
            gboolean written = audio_write(s, n, serial);
            t_write = g_get_monotonic_time();
            if (!written) continue;

            snd_pcm_sframes_t delay = 0;
            if (snd_pcm_delay(pl.pcm, &delay) < 0) delay = 0;
            g_mutex_lock(&pl.lock);
            if (serial == pl.serial) {
                if (!pl.paused) clock_set(end - (double)delay / OUT_RATE);
                pl.audio_end = end;
            }
            g_mutex_unlock(&pl.lock);
        }
        if (drain) {
            g_mutex_lock(&pl.lock);
            if (serial == pl.serial) pl.audio_done = TRUE;
            g_mutex_unlock(&pl.lock);
        }
        t_ask = g_get_monotonic_time();
    }
    swr_free(&swr);
#ifdef CH_LAYOUT
    av_channel_layout_uninit(&in_layout);
#endif
    av_free(out);
    av_frame_free(&f);
    return NULL;
}

/* ---------- open / close ---------- */

static AVCodecContext *open_decoder(int idx) {
    AVStream *st = pl.fc->streams[idx];
    const AVCodec *c = avcodec_find_decoder(st->codecpar->codec_id);
    if (!c) return NULL;
    AVCodecContext *ctx = avcodec_alloc_context3(c);
    if (avcodec_parameters_to_context(ctx, st->codecpar) < 0 ||
        (ctx->thread_count = 0, avcodec_open2(ctx, c, NULL) < 0)) {
        avcodec_free_context(&ctx);
        return NULL;
    }
    return ctx;
}

/* Audio files: decode the attached cover (JPEG) once. The SIMD paths
 * of swscale write past the last pixel of a row (8 to 32 bytes for a
 * 300 or 600 px JPEG): a cairo stride (4 bytes aligned) lets the last
 * row overflow the heap, so the pixels go in our own buffer with the
 * 64 bytes aligned stride of the video frames. */
static cairo_user_data_key_t cover_key;

static cairo_surface_t *decode_cover(int idx) {
    AVStream *st = pl.fc->streams[idx];
    AVCodecContext *ctx = open_decoder(idx);
    cairo_surface_t *surf = NULL;
    if (!ctx) return NULL;
    AVFrame *f = av_frame_alloc();
    if (avcodec_send_packet(ctx, &st->attached_pic) >= 0 &&
        avcodec_receive_frame(ctx, f) >= 0 && f->width > 0 && f->height > 0) {
        gboolean full;
        int fmt = sws_fmt(f->format, &full);
        struct SwsContext *sws = sws_getContext(f->width, f->height, fmt,
            f->width, f->height, AV_PIX_FMT_BGRA, SWS_BILINEAR, NULL, NULL, NULL);
        if (sws) {
            if (full) sws_full_range(sws);
            int stride = FFALIGN(f->width * 4, 64);
            uint8_t *buf = g_malloc((gsize)stride * f->height);
            uint8_t *dst[4] = { buf };
            int dst_stride[4] = { stride };
            sws_scale(sws, (const uint8_t * const *)f->data, f->linesize,
                      0, f->height, dst, dst_stride);
            sws_freeContext(sws);
            surf = cairo_image_surface_create_for_data(buf, CAIRO_FORMAT_RGB24,
                                                       f->width, f->height, stride);
            if (cairo_surface_set_user_data(surf, &cover_key, buf, g_free)) {
                cairo_surface_destroy(surf);
                g_free(buf);
                surf = NULL;
            }
        }
    }
    av_frame_free(&f);
    avcodec_free_context(&ctx);
    return surf;
}

static snd_pcm_t *open_pcm(void) {
    snd_pcm_t *pcm = NULL;
    /* NONBLOCK for the open only: a busy device must not freeze the GUI */
    const char *dev = getenv("COCON_PLAYER_DEVICE");
    if (snd_pcm_open(&pcm, dev && *dev ? dev : "default", SND_PCM_STREAM_PLAYBACK,
                     SND_PCM_NONBLOCK) < 0)
        return NULL;
    snd_pcm_nonblock(pcm, 0);
    /* COCON_PLAYER_LATENCY (ms) to test another buffer size */
    const char *lat = getenv("COCON_PLAYER_LATENCY");
    int ms = lat && atoi(lat) > 0 ? atoi(lat) : LATENCY_MS;
    if (snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE,
                           SND_PCM_ACCESS_RW_INTERLEAVED, 2, OUT_RATE,
                           1, (unsigned)ms * 1000) < 0) {
        snd_pcm_close(pcm);
        return NULL;
    }
    if (dbg()) {
        snd_pcm_uframes_t buf = 0, per = 0;
        snd_pcm_get_params(pcm, &buf, &per);
        dbg_buf_ms = (int)(buf * 1000 / OUT_RATE);
        g_printerr("cocon-player: alsa %s buffer %lu ms period %lu ms\n",
                   snd_pcm_name(pcm), buf * 1000 / OUT_RATE, per * 1000 / OUT_RATE);
    }
    return pcm;
}

static void player_close(void) {
    if (!pl.fc) return;
    g_mutex_lock(&pl.lock);
    pl.abort = TRUE;
    g_cond_broadcast(&pl.cond);
    g_mutex_unlock(&pl.lock);
    if (pl.demux_th) g_thread_join(pl.demux_th);
    if (pl.video_th) g_thread_join(pl.video_th);
    if (pl.audio_th) g_thread_join(pl.audio_th);
    pl.demux_th = pl.video_th = pl.audio_th = NULL;

    pq_flush(&pl.vq);
    pq_flush(&pl.aq);
    for (int i = 0; i < FQ_SIZE; i++) {
        av_free(pl.fq[i].buf);
        memset(&pl.fq[i], 0, sizeof(Frame));
    }
    avcodec_free_context(&pl.vdec);
    avcodec_free_context(&pl.adec);
    avformat_close_input(&pl.fc);
    if (pl.pcm) {
        snd_pcm_drop(pl.pcm);
        snd_pcm_close(pl.pcm);
        pl.pcm = NULL;
    }
    if (pl.cover) cairo_surface_destroy(pl.cover);
    pl.cover = NULL;
    g_clear_pointer(&pl.title, g_free);
    g_clear_pointer(&pl.artist, g_free);
    g_clear_pointer(&pl.album, g_free);
    pl.vidx = pl.aidx = -1;
    pl.fq_r = pl.fq_n = 0;
    pl.fq_shown = pl.abort = pl.seek_req = FALSE;
    pl.eof = pl.video_done = pl.audio_done = pl.ended = FALSE;
    pl.paused = pl.started = pl.force_show = FALSE;
    pl.duration = pl.start = 0;
}

static gchar *meta(const char *key) {
    AVDictionaryEntry *e = av_dict_get(pl.fc->metadata, key, NULL, 0);
    if (!e && pl.aidx >= 0)
        e = av_dict_get(pl.fc->streams[pl.aidx]->metadata, key, NULL, 0);
    return e && *e->value ? g_strdup(e->value) : NULL;
}

/* Open a file and start its threads; on failure *err says why. */
static gboolean player_open(const char *path, gchar **err) {
    if (avformat_open_input(&pl.fc, path, NULL, NULL) < 0) {
        *err = g_strdup(_("This file cannot be opened."));
        return FALSE;
    }
    avformat_find_stream_info(pl.fc, NULL);

    int v = av_find_best_stream(pl.fc, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    if (v >= 0 && pl.fc->streams[v]->disposition & AV_DISPOSITION_ATTACHED_PIC) {
        pl.cover = decode_cover(v);
        v = -1;
    }
    if (v >= 0 && (pl.vdec = open_decoder(v))) pl.vidx = v;
    int a = av_find_best_stream(pl.fc, AVMEDIA_TYPE_AUDIO, -1, v, NULL, 0);
    if (a >= 0 && (pl.adec = open_decoder(a))) pl.aidx = a;
    if (pl.vidx < 0 && pl.aidx < 0) {
        *err = g_strdup(_("No video or sound this player can decode."));
        player_close();
        avformat_close_input(&pl.fc);
        return FALSE;
    }
    if (pl.aidx >= 0) {
        pl.pcm = open_pcm();
        if (!pl.pcm) {
            g_printerr("cocon-player: no sound device, playing without sound\n");
            if (pl.vidx < 0) {
                *err = g_strdup(_("No sound device available."));
                player_close();
                return FALSE;
            }
        }
    }

    pl.start = pl.fc->start_time != AV_NOPTS_VALUE ?
        pl.fc->start_time / (double)AV_TIME_BASE : 0;
    pl.duration = pl.fc->duration > 0 ? pl.fc->duration / (double)AV_TIME_BASE : 0;
    pl.dar = 16.0 / 9;
    pl.fdur = 0.04;
    if (pl.vidx >= 0) {
        AVStream *st = pl.fc->streams[pl.vidx];
        AVRational sar = av_guess_sample_aspect_ratio(pl.fc, st, NULL);
        double s = sar.num > 0 && sar.den > 0 ? av_q2d(sar) : 1;
        if (pl.vdec->height > 0) pl.dar = pl.vdec->width * s / pl.vdec->height;
        AVRational fr = av_guess_frame_rate(pl.fc, st, NULL);
        if (fr.num > 0 && fr.den > 0) pl.fdur = av_q2d(av_inv_q(fr));
    }
    pl.title = meta("title");
    pl.artist = meta("artist");
    pl.album = meta("album");

    pl.serial = 0;
    pl.skip_until = pl.start;
    pl.clk_pts = pl.start;
    pl.force_show = TRUE;
    pl.demux_th = g_thread_new("demux", demux_thread, NULL);
    if (pl.vidx >= 0) pl.video_th = g_thread_new("video", video_thread, NULL);
    if (audio_on()) pl.audio_th = g_thread_new("audio", audio_thread, NULL);
    if (dbg())
        g_printerr("cocon-player: %s video=%d audio=%d pcm=%s dur=%.1f dar=%.3f\n",
                   path, pl.vidx, pl.aidx, pl.pcm ? "yes" : "no",
                   pl.duration, pl.dar);
    return TRUE;
}

/* ---------- GUI helpers ---------- */

static void fmt_time(char *buf, size_t len, double t) {
    int s = t > 0 ? (int)t : 0;
    if (s >= 3600)
        g_snprintf(buf, len, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else
        g_snprintf(buf, len, "%d:%02d", s / 60, s % 60);
}

/* Video rectangle in widget coordinates, aspect kept. */
static void video_rect(int aw, int ah, double *x, double *y, double *w, double *h) {
    double dar = pl.dar > 0 ? pl.dar : 16.0 / 9;
    *w = aw;
    *h = aw / dar;
    if (*h > ah) {
        *h = ah;
        *w = ah * dar;
    }
    *x = (aw - *w) / 2;
    *y = (ah - *h) / 2;
}

static void update_dst(void) {
    int sf = gtk_widget_get_scale_factor(area);
    int aw = gtk_widget_get_allocated_width(area);
    int ah = gtk_widget_get_allocated_height(area);
    double x, y, w, h;
    if (aw < 2 || ah < 2) return;
    video_rect(aw, ah, &x, &y, &w, &h);
    g_mutex_lock(&pl.lock);
    pl.dst_w = MAX(2, (int)(w * sf));
    pl.dst_h = MAX(2, (int)(h * sf));
    g_mutex_unlock(&pl.lock);
}

static void set_play_icon(void) {
    gboolean playing = pl.fc && !pl.paused;
    gtk_image_set_from_icon_name(GTK_IMAGE(img_play),
        playing ? "media-playback-pause-symbolic" : "media-playback-start-symbolic",
        GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_tooltip_text(btn_play, playing ? _("Pause") : _("Play"));

    /* Keep the screen awake while a video plays */
    gboolean want = playing && pl.vidx >= 0;
    if (want && !inhibit_cookie)
        inhibit_cookie = gtk_application_inhibit(app, GTK_WINDOW(win),
            GTK_APPLICATION_INHIBIT_IDLE, _("Playing a video"));
    else if (!want && inhibit_cookie) {
        gtk_application_uninhibit(app, inhibit_cookie);
        inhibit_cookie = 0;
    }
}

static gboolean on_frame_timer(gpointer data);

static void ensure_timer(void) {
    if (!frame_timer)
        frame_timer = g_timeout_add(5, on_frame_timer, NULL);
}

static void request_seek(double rel) {
    if (!pl.fc) return;
    if (pl.duration > 0) rel = CLAMP(rel, 0, pl.duration);
    else if (rel < 0) rel = 0;
    g_mutex_lock(&pl.lock);
    pl.seek_req = TRUE;
    pl.seek_to = pl.start + rel;
    pl.ended = FALSE;
    pl.eof = FALSE;             /* no second end while the demuxer seeks */
    g_cond_broadcast(&pl.cond);
    g_mutex_unlock(&pl.lock);
    ensure_timer();
}

static double position(void) {
    if (!pl.fc) return 0;
    g_mutex_lock(&pl.lock);
    double t = (pl.seek_req ? pl.seek_to : clock_get()) - pl.start;
    g_mutex_unlock(&pl.lock);
    return t;
}

static void set_paused(gboolean paused) {
    if (!pl.fc) return;
    g_mutex_lock(&pl.lock);
    if (paused != pl.paused) {
        if (paused) {
            pl.clk_pts = clock_get();
            pl.paused = TRUE;
        } else {
            pl.clk_time = g_get_monotonic_time();
            pl.paused = FALSE;
        }
        g_cond_broadcast(&pl.cond);
    }
    gboolean ended = pl.ended;
    g_mutex_unlock(&pl.lock);
    if (!paused && ended) request_seek(0);
    set_play_icon();
    ensure_timer();
}

static gboolean cued(void);
static void play_index(int i);

static void toggle_pause(void) {
    if (cued()) play_index(pl_index);
    else set_paused(!pl.paused);
}

/* Header bar: the video's name; the music view shows the song in its
 * own header, the bar keeps the program name */
static void hbar_title(void) {
    if (hbar)
        gtk_header_bar_set_title(GTK_HEADER_BAR(hbar),
            cur_name && !music ? cur_name : _("Media Player"));
}

static void set_window_title(const char *path) {
    gchar *base = path ? g_path_get_basename(path) : NULL;
    const char *name = pl.title ? pl.title : base;
    gchar *t = name ? g_strdup_printf("%s - %s", name, _("Media Player"))
                    : g_strdup(_("Media Player"));
    gtk_window_set_title(GTK_WINDOW(win), t);
    g_free(cur_name);
    cur_name = g_strdup(name);
    hbar_title();
    g_free(t);
    g_free(base);
}

/* Size the window on the video, within 75 % of the monitor. */
static void fit_window(void) {
    if (is_fullscreen || !gtk_widget_get_realized(win) ||
        gtk_window_is_maximized(GTK_WINDOW(win)))
        return;
    GdkDisplay *d = gtk_widget_get_display(win);
    GdkMonitor *m = gdk_display_get_monitor_at_window(d, gtk_widget_get_window(win));
    GdkRectangle wa = { 0, 0, 1280, 720 };
    if (m) gdk_monitor_get_workarea(m, &wa);
    if (music) {        /* list shown, else the mini player: as low as it goes */
        gtk_window_resize(GTK_WINDOW(win), MUSIC_W, list_on ? MUSIC_H : 1);
        return;
    }
    int w = 480, h = 320;
    if (pl.fc && pl.vidx >= 0) {
        w = pl.vdec->width;
        h = (int)(w / pl.dar);
        double k = MIN(1.0, MIN(wa.width * 0.75 / w, wa.height * 0.75 / h));
        w = MAX(320, (int)(w * k));
        h = MAX(180, (int)(h * k));
        int bh = 0;
        gtk_widget_get_preferred_height(bar, NULL, &bh);
        h += bh;
    }
    if (list_on) w += SIDE_W;
    gtk_window_resize(GTK_WINDOW(win), w, h);
}

static void play_index(int i);
static void open_dialog(void);
static void list_mark(void);
static void list_show(gboolean on);
static void list_rebuild(void);
static void set_music(gboolean on);
static void list_toggle(void);
static void head_update(void);

static void show_error(const char *path, gchar *err) {
    gchar *base = g_path_get_basename(path);
    g_free(error_text);
    error_text = g_strdup_printf("%s\n%s", base, err);
    g_printerr("cocon-player: %s: %s\n", path, err);
    g_free(base);
    g_free(err);
}

/* Nothing open: time and seek bar back to zero */
static void reset_bar(void) {
    scale_lock = TRUE;
    gtk_range_set_range(GTK_RANGE(scale), 0, 1);
    gtk_range_set_value(GTK_RANGE(scale), 0);
    scale_lock = FALSE;
    gtk_widget_set_sensitive(scale, FALSE);
    gtk_label_set_text(GTK_LABEL(lbl_pos), "0:00");
    gtk_label_set_text(GTK_LABEL(lbl_dur), "0:00");
}

static void play_index(int i) {
    player_close();
    g_clear_pointer(&error_text, g_free);
    if (!playlist || i < 0 || i >= (int)playlist->len) {
        reset_bar();
        head_update();              /* music view stays, empty */
        set_window_title(NULL);
        set_play_icon();
        gtk_widget_queue_draw(area);
        return;
    }
    pl_index = i;
    list_mark();
    const char *path = g_ptr_array_index(playlist, i);
    gchar *err = NULL;
    if (!player_open(path, &err)) {
        show_error(path, err);
        head_update();              /* music: the error in the header */
        set_window_title(path);
        set_play_icon();
        gtk_widget_queue_draw(area);
        return;
    }
    scale_lock = TRUE;
    gtk_range_set_range(GTK_RANGE(scale), 0, pl.duration > 0 ? pl.duration : 1);
    gtk_range_set_value(GTK_RANGE(scale), 0);
    scale_lock = FALSE;
    gtk_widget_set_sensitive(scale, pl.duration > 0);
    char buf[32];
    fmt_time(buf, sizeof buf, pl.duration);
    gtk_label_set_text(GTK_LABEL(lbl_dur), buf);
    set_window_title(path);
    set_play_icon();
    gboolean was_music = music, was_list = list_on;
    set_music(pl.vidx < 0);
    if (!list_user) list_show(playlist->len > 1 && music);
    head_update();
    update_dst();
    /* video: sized on each file; music: only when the layout changes, the
     * user's size is kept from one song to the next */
    if (!music || !was_music || was_list != list_on) fit_window();
    ensure_timer();
    gtk_widget_queue_draw(area);
}

static void set_playlist(GPtrArray *paths) {
    if (playlist) g_ptr_array_unref(playlist);
    playlist = paths;
    list_rebuild();
    play_index(0);
}

/* Make a file the current one without opening it (the last list at
 * start): Space, the play button or a click plays it. */
static void list_cue(int i) {
    player_close();
    g_clear_pointer(&error_text, g_free);
    pl_index = i;
    list_mark();
    reset_bar();
    head_update();
    set_window_title(music && i >= 0 ? g_ptr_array_index(playlist, i) : NULL);
    set_play_icon();
    gtk_widget_queue_draw(area);
}

static gboolean cued(void) {
    return !pl.fc && playlist && pl_index >= 0 && pl_index < (int)playlist->len;
}

/* ---------- playlist ---------- */

static int cmp_names(gconstpointer a, gconstpointer b) {
    gchar *ka = g_utf8_collate_key_for_filename(*(char **)a, -1);
    gchar *kb = g_utf8_collate_key_for_filename(*(char **)b, -1);
    int r = strcmp(ka, kb);
    g_free(ka);
    g_free(kb);
    return r;
}

static gboolean is_playlist(const char *path) {
    gchar *l = g_ascii_strdown(path, -1);
    gboolean r = g_str_has_suffix(l, ".m3u") || g_str_has_suffix(l, ".m3u8");
    g_free(l);
    return r;
}

/* Read an .m3u / .m3u8: one file per line, # lines are comments or
 * #EXTINF; relative paths are from the playlist folder, file:// URIs are
 * taken, network URLs and other playlists are skipped. Lines that are not
 * UTF-8 (old Windows lists) are tried as Latin-1. */
static void read_m3u(const char *path, GPtrArray *out) {
    gchar *text;
    if (!g_file_get_contents(path, &text, NULL, NULL)) {
        g_printerr("cocon-player: %s: cannot read\n", path);
        return;
    }
    gchar *dir = g_path_get_dirname(path);
    gchar **lines = g_strsplit(text, "\n", -1);
    for (int i = 0; lines[i]; i++) {
        char *l = lines[i];
        if (i == 0 && g_str_has_prefix(l, "\xef\xbb\xbf")) l += 3;   /* BOM */
        g_strstrip(l);
        if (!*l || *l == '#') continue;
        gchar *conv = NULL, *f = NULL;
        if (!g_utf8_validate(l, -1, NULL))
            l = conv = g_convert(l, -1, "UTF-8", "ISO-8859-1", NULL, NULL, NULL);
        if (!l) continue;
        if (g_str_has_prefix(l, "file://")) {
            f = g_filename_from_uri(l, NULL, NULL);
        } else if (!strstr(l, "://")) {
            if (!g_path_is_absolute(l)) g_strdelimit(l, "\\", '/');
            f = g_path_is_absolute(l) ? g_strdup(l) : g_build_filename(dir, l, NULL);
        }
        if (f && !is_playlist(f)) g_ptr_array_add(out, f);
        else g_free(f);
        g_free(conv);
    }
    g_strfreev(lines);
    g_free(dir);
    g_free(text);
}

/* Folders become their sound and video files, sorted by name (an album),
 * not recursive; playlists become their files. Takes the paths, returns
 * a new array. */
static GPtrArray *expand_paths(GPtrArray *in) {
    GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
    for (guint i = 0; i < in->len; i++) {
        const char *p = g_ptr_array_index(in, i);
        if (is_playlist(p)) {
            read_m3u(p, out);
            if (in->len == 1) {             /* Ctrl+S saves back to it */
                g_free(list_file);
                list_file = g_strdup(p);
            }
            continue;
        }
        GDir *d = g_file_test(p, G_FILE_TEST_IS_DIR) ? g_dir_open(p, 0, NULL) : NULL;
        if (!d) {
            g_ptr_array_add(out, g_strdup(p));
            continue;
        }
        GPtrArray *f = g_ptr_array_new();
        const char *n;
        while ((n = g_dir_read_name(d))) {
            gchar *ct = g_content_type_guess(n, NULL, 0, NULL);
            if ((g_str_has_prefix(ct, "audio/") || g_str_has_prefix(ct, "video/"))
                && !is_playlist(n))
                g_ptr_array_add(f, g_build_filename(p, n, NULL));
            g_free(ct);
        }
        g_dir_close(d);
        g_ptr_array_sort(f, cmp_names);
        for (guint j = 0; j < f->len; j++) g_ptr_array_add(out, f->pdata[j]);
        g_ptr_array_free(f, TRUE);
    }
    g_ptr_array_unref(in);
    return out;
}

/* Add files at a position (-1 = the end) of the list; an empty or ended
 * player starts the first one. Takes the paths. */
static void list_add(GPtrArray *paths, int at) {
    paths = expand_paths(paths);
    if (!paths->len) {
        g_ptr_array_unref(paths);
        return;
    }
    if (!playlist || !playlist->len) {
        set_playlist(paths);
        return;
    }
    gboolean idle = !pl.fc || pl.ended;
    if (at < 0 || at > (int)playlist->len) at = playlist->len;
    int first = at;
    for (guint i = 0; i < paths->len; i++)
        g_ptr_array_insert(playlist, at++, paths->pdata[i]);
    if (pl_index >= first) pl_index += paths->len;
    g_ptr_array_set_free_func(paths, NULL);
    g_ptr_array_unref(paths);
    list_rebuild();
    if (idle) play_index(first);
}

/* Move a file before the one at index to (in the old numbering). */
static void list_move(int from, int to) {
    int n = playlist ? (int)playlist->len : 0;
    if (from < 0 || from >= n) return;
    if (to < 0 || to > n) to = n;
    gpointer *d = playlist->pdata, p = d[from];
    gpointer cur = pl_index >= 0 ? d[pl_index] : NULL;
    if (to > from) {
        to--;
        memmove(&d[from], &d[from + 1], (to - from) * sizeof *d);
    } else {
        memmove(&d[to + 1], &d[to], (from - to) * sizeof *d);
    }
    d[to] = p;
    for (int i = 0; cur && i < n; i++)
        if (d[i] == cur) pl_index = i;
    list_rebuild();
    gtk_list_box_select_row(GTK_LIST_BOX(listbox),
                            gtk_list_box_get_row_at_index(GTK_LIST_BOX(listbox), to));
}

/* Remove a file; removing the one playing goes on with the next one. */
static void list_remove(int i) {
    if (!playlist || i < 0 || i >= (int)playlist->len) return;
    gboolean cur = i == pl_index;
    g_ptr_array_remove_index(playlist, i);
    if (i < pl_index) pl_index--;
    list_rebuild();
    if (cur) {
        if (i < (int)playlist->len) {
            if (pl.fc) play_index(i);
            else list_cue(i);
        } else {
            pl_index = -1;
            play_index(-1);         /* nothing after it: stop */
        }
    }
    GtkListBoxRow *r = gtk_list_box_get_row_at_index(GTK_LIST_BOX(listbox),
                                                     MIN(i, (int)playlist->len - 1));
    if (r) gtk_list_box_select_row(GTK_LIST_BOX(listbox), r);
}

/* The file playing: play icon and bold name */
static void list_mark(void) {
    if (!listbox) return;
    GList *rows = gtk_container_get_children(GTK_CONTAINER(listbox));
    int i = 0;
    for (GList *l = rows; l; l = l->next, i++) {
        GtkWidget *img = g_object_get_data(l->data, "img");
        gtk_widget_set_opacity(img, i == pl_index ? 1 : 0);
        GtkStyleContext *sc = gtk_widget_get_style_context(l->data);
        if (i == pl_index) gtk_style_context_add_class(sc, "current");
        else gtk_style_context_remove_class(sc, "current");
    }
    g_list_free(rows);
}

static const GtkTargetEntry row_target[] = {
    { "COCON_PLAYER_ROW", GTK_TARGET_SAME_APP, 1 },
};

static void on_row_drag_get(GtkWidget *w, GdkDragContext *ctx, GtkSelectionData *sel,
                            guint info, guint time, gpointer data) {
    (void)ctx; (void)info; (void)time; (void)data;
    GtkWidget *row = gtk_widget_get_ancestor(w, GTK_TYPE_LIST_BOX_ROW);
    int i = gtk_list_box_row_get_index(GTK_LIST_BOX_ROW(row));
    gtk_selection_data_set(sel, gdk_atom_intern_static_string("COCON_PLAYER_ROW"),
                           32, (const guchar *)&i, sizeof i);
}

/* A row dropped on the list moves; files dropped on it are added there */
static void on_list_drop(GtkWidget *w, GdkDragContext *ctx, int x, int y,
                         GtkSelectionData *sel, guint info, guint time, gpointer data) {
    (void)x; (void)data;
    GtkListBoxRow *r = gtk_list_box_get_row_at_y(GTK_LIST_BOX(w), y);
    int to = playlist ? (int)playlist->len : 0;
    if (r) {
        GtkAllocation a;
        gtk_widget_get_allocation(GTK_WIDGET(r), &a);
        to = gtk_list_box_row_get_index(r) + (y > a.y + a.height / 2);
    }
    if (info == 1) {
        const guchar *d = gtk_selection_data_get_data(sel);
        gboolean ok = d && gtk_selection_data_get_length(sel) == sizeof(int);
        if (ok) list_move(*(const int *)d, to);
        gtk_drag_finish(ctx, ok, FALSE, time);
        return;
    }
    gchar **uris = gtk_selection_data_get_uris(sel);
    GPtrArray *paths = g_ptr_array_new_with_free_func(g_free);
    for (int i = 0; uris && uris[i]; i++) {
        gchar *p = g_filename_from_uri(uris[i], NULL, NULL);
        if (p) g_ptr_array_add(paths, p);
    }
    g_strfreev(uris);
    gtk_drag_finish(ctx, paths->len > 0, FALSE, time);
    list_add(paths, to);
}

/* Select on press: after a drag the list's own click handling misses the
 * next click (its press went to the drag) */
static gboolean on_row_press(GtkWidget *w, GdkEventButton *e, gpointer data) {
    (void)data;
    if (e->type == GDK_BUTTON_PRESS && e->button == 1)
        gtk_list_box_select_row(GTK_LIST_BOX(listbox),
            GTK_LIST_BOX_ROW(gtk_widget_get_ancestor(w, GTK_TYPE_LIST_BOX_ROW)));
    return FALSE;
}

static void on_row_activated(GtkListBox *b, GtkListBoxRow *r, gpointer data) {
    (void)b; (void)data;
    play_index(gtk_list_box_row_get_index(r));
}

static void list_rebuild(void) {
    if (!listbox) return;
    GList *rows = gtk_container_get_children(GTK_CONTAINER(listbox));
    for (GList *l = rows; l; l = l->next) gtk_widget_destroy(l->data);
    g_list_free(rows);
    for (guint i = 0; playlist && i < playlist->len; i++) {
        const char *path = g_ptr_array_index(playlist, i);
        gchar *name = g_path_get_basename(path);
        char *dot = strrchr(name, '.');
        if (dot && dot != name) *dot = 0;
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *ev = gtk_event_box_new();    /* drag handle: rows have no window */
        GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        GtkWidget *img = gtk_image_new_from_icon_name("media-playback-start-symbolic",
                                                      GTK_ICON_SIZE_MENU);
        GtkWidget *lbl = gtk_label_new(name);
        gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
        gtk_label_set_xalign(GTK_LABEL(lbl), 0);
        gtk_box_pack_start(GTK_BOX(h), img, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(h), lbl, TRUE, TRUE, 0);
        gtk_container_add(GTK_CONTAINER(ev), h);
        gtk_container_add(GTK_CONTAINER(row), ev);
        gtk_widget_set_tooltip_text(row, path);
        g_object_set_data(G_OBJECT(row), "img", img);
        gtk_drag_source_set(ev, GDK_BUTTON1_MASK, row_target, 1, GDK_ACTION_MOVE);
        gtk_drag_source_set_icon_name(ev, "audio-x-generic");
        g_signal_connect(ev, "drag-data-get", G_CALLBACK(on_row_drag_get), NULL);
        g_signal_connect(ev, "button-press-event", G_CALLBACK(on_row_press), NULL);
        gtk_container_add(GTK_CONTAINER(listbox), row);
        g_free(name);
    }
    gtk_widget_show_all(listbox);
    list_mark();
}

/* Write the list as an extended M3U, UTF-8. relative: files under the
 * playlist folder are written relative to it (a list next to the music
 * still works from a USB key or another home). */
static gboolean write_m3u(const char *path, gboolean relative) {
    GString *s = g_string_new("#EXTM3U\n");
    gchar *dir = g_path_get_dirname(path);
    gchar *pre = g_strconcat(dir, "/", NULL);
    for (guint i = 0; playlist && i < playlist->len; i++) {
        const char *f = g_ptr_array_index(playlist, i);
        if (relative && g_str_has_prefix(f, pre)) f += strlen(pre);
        g_string_append_printf(s, "%s\n", f);
    }
    GError *e = NULL;
    gboolean ok = g_file_set_contents(path, s->str, s->len, &e);
    if (!ok) {
        g_printerr("cocon-player: %s: %s\n", path, e->message);
        g_error_free(e);
    }
    g_free(pre);
    g_free(dir);
    g_string_free(s, TRUE);
    return ok;
}

/* Ctrl+S and the save button: ~/Music/Playlists if it exists, else
 * ~/Music; the name of the list's .m3u, else of the first file's folder */
static void save_dialog(void) {
    if (!playlist || !playlist->len) return;
    GtkFileChooserNative *dlg = gtk_file_chooser_native_new(
        _("Save the playlist"), GTK_WINDOW(win), GTK_FILE_CHOOSER_ACTION_SAVE,
        _("_Save"), _("_Cancel"));
    GtkFileChooser *fc = GTK_FILE_CHOOSER(dlg);
    gtk_file_chooser_set_do_overwrite_confirmation(fc, TRUE);
    GtkFileFilter *m3u = gtk_file_filter_new();
    gtk_file_filter_set_name(m3u, _("Playlists"));
    gtk_file_filter_add_pattern(m3u, "*.m3u");
    gtk_file_filter_add_pattern(m3u, "*.m3u8");
    gtk_file_chooser_add_filter(fc, m3u);
    if (list_file) {
        gtk_file_chooser_set_filename(fc, list_file);
    } else {
        const char *music = g_get_user_special_dir(G_USER_DIRECTORY_MUSIC);
        if (!music) music = g_get_home_dir();
        gchar *pls = g_build_filename(music, "Playlists", NULL);
        gtk_file_chooser_set_current_folder(fc,
            g_file_test(pls, G_FILE_TEST_IS_DIR) ? pls : music);
        gchar *dir = g_path_get_dirname(g_ptr_array_index(playlist, 0));
        gchar *base = g_path_get_basename(dir);
        gchar *name = g_strconcat(strcmp(base, "/") && strcmp(base, ".")
                                  ? base : _("Playlist"), ".m3u", NULL);
        gtk_file_chooser_set_current_name(fc, name);
        g_free(name);
        g_free(base);
        g_free(dir);
        g_free(pls);
    }
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        gchar *f = gtk_file_chooser_get_filename(fc);
        if (!is_playlist(f)) {
            gchar *t = g_strconcat(f, ".m3u", NULL);
            g_free(f);
            f = t;
        }
        if (write_m3u(f, TRUE)) {
            g_free(list_file);
            list_file = f;
        } else {
            GtkWidget *m = gtk_message_dialog_new(GTK_WINDOW(win),
                GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
                _("Could not save the playlist"));
            gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(m), "%s", f);
            gtk_dialog_run(GTK_DIALOG(m));
            gtk_widget_destroy(m);
            g_free(f);
        }
    }
    g_object_unref(dlg);
}

/* Clear button: empty list, playback stopped */
static void list_clear(void) {
    if (!playlist) return;
    g_ptr_array_set_size(playlist, 0);
    g_clear_pointer(&list_file, g_free);
    pl_index = -1;
    list_rebuild();
    play_index(-1);
}

/* The last list, kept between runs: ~/.config/cocon/player.m3u with
 * absolute paths, the current file in player.conf (current) */
static gchar *last_path(void) {
    return g_build_filename(g_get_user_config_dir(), "cocon", "player.m3u", NULL);
}

static void save_last_list(void) {
    gchar *p = last_path();
    if (playlist && playlist->len) {
        gchar *dir = g_path_get_dirname(p);
        g_mkdir_with_parents(dir, 0755);
        g_free(dir);
        write_m3u(p, FALSE);
    } else {
        g_unlink(p);
    }
    g_free(p);
}

/* At start without files: the files of the last list still there, the
 * current one ready to play */
static void load_last_list(const char *current) {
    gchar *p = last_path();
    GPtrArray *all = g_ptr_array_new_with_free_func(g_free);
    if (g_file_test(p, G_FILE_TEST_EXISTS)) read_m3u(p, all);
    g_free(p);
    GPtrArray *paths = g_ptr_array_new_with_free_func(g_free);
    int cur = 0;
    for (guint i = 0; i < all->len; i++) {
        const char *f = g_ptr_array_index(all, i);
        if (!g_file_test(f, G_FILE_TEST_EXISTS)) continue;
        if (current && !strcmp(f, current)) cur = paths->len;
        g_ptr_array_add(paths, g_strdup(f));
    }
    g_ptr_array_unref(all);
    if (!paths->len) {
        g_ptr_array_unref(paths);
        return;
    }
    if (playlist) g_ptr_array_unref(playlist);
    playlist = paths;
    list_rebuild();
    list_cue(cur);
}

/* ---------- layout: video or music ---------- */

static void side_update(void) {
    if (side) gtk_widget_set_visible(side, list_on && !is_fullscreen);
}

/* Music: header (cover, title, artist, album) over the list at full
 * width, no video area, no fullscreen; the list hidden is the mini
 * player. Video and empty window: the video area, the list on the right. */
static void set_music(gboolean on) {
    if (!head) return;
    music = on;
    if (on && is_fullscreen) gtk_window_unfullscreen(GTK_WINDOW(win));
    gtk_widget_set_visible(head, on);
    gtk_widget_set_visible(area, !on);
    gtk_widget_set_visible(btn_full, !on);
    hbar_title();
    gtk_box_set_child_packing(GTK_BOX(gtk_widget_get_parent(side)), side,
                              on, on, 0, GTK_PACK_START);
    gtk_widget_set_size_request(side, on ? -1 : SIDE_W, -1);
    side_update();
}

static void set_label(GtkWidget *l, const char *text) {
    gtk_label_set_text(GTK_LABEL(l), text ? text : "");
    gtk_widget_set_visible(l, text && *text);
}

/* Header text: title (else the file name), artist, album; a file ready
 * to play says so, a file that failed shows the error. */
static void head_update(void) {
    if (!head) return;
    gchar *name = NULL;
    if (playlist && pl_index >= 0 && pl_index < (int)playlist->len) {
        name = g_path_get_basename(g_ptr_array_index(playlist, pl_index));
        char *dot = strrchr(name, '.');
        if (dot && dot != name) *dot = 0;
    }
    set_label(lbl_title, pl.title ? pl.title : name ? name : _("Playlist"));
    if (!name) {
        set_label(lbl_artist, _("Open or drop a video or sound file"));
        set_label(lbl_album, NULL);
    } else if (error_text) {
        const char *nl = strchr(error_text, '\n');
        set_label(lbl_artist, nl ? nl + 1 : error_text);
        set_label(lbl_album, NULL);
    } else if (!pl.fc) {
        set_label(lbl_artist, name ? _("Click or press Space to play") : NULL);
        set_label(lbl_album, NULL);
    } else {
        set_label(lbl_artist, pl.artist);
        set_label(lbl_album, pl.album);
    }
    g_free(name);
    gtk_widget_queue_draw(head_art);
}

/* The cover, else the player icon */
static gboolean on_art_draw(GtkWidget *w, cairo_t *cr, gpointer data) {
    (void)data;
    static GdkPixbuf *icon;
    int aw = gtk_widget_get_allocated_width(w);
    int ah = gtk_widget_get_allocated_height(w);
    if (pl.fc && pl.cover) {
        int cw = cairo_image_surface_get_width(pl.cover);
        int ch = cairo_image_surface_get_height(pl.cover);
        double k = MIN((double)aw / cw, (double)ah / ch);
        cairo_translate(cr, (aw - cw * k) / 2, (ah - ch * k) / 2);
        cairo_scale(cr, k, k);
        cairo_set_source_surface(cr, pl.cover, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
        cairo_paint(cr);
        return TRUE;
    }
    if (!icon)
        icon = gtk_icon_theme_load_icon(gtk_icon_theme_get_default(), "cocon-player",
                                        ART, GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
    if (icon) {
        gdk_cairo_set_source_pixbuf(cr, icon, (aw - gdk_pixbuf_get_width(icon)) / 2,
                                    (ah - gdk_pixbuf_get_height(icon)) / 2);
        cairo_paint(cr);
    }
    return TRUE;
}

static gboolean on_head_button(GtkWidget *w, GdkEventButton *e, gpointer data) {
    (void)w; (void)data;
    if (e->button != 1 || e->type != GDK_BUTTON_PRESS) return FALSE;
    if (pl.fc || cued()) toggle_pause();
    else open_dialog();
    return TRUE;
}

static void list_show(gboolean on) {
    list_on = on;
    if (!side) return;
    side_update();
    g_signal_handlers_block_by_func(btn_list, list_toggle, NULL);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(btn_list), on);
    g_signal_handlers_unblock_by_func(btn_list, list_toggle, NULL);
}

/* Button and P key: with a video the window grows or shrinks by the
 * panel; empty or with a sound file it takes the sound size, and an
 * empty window goes back to its start size when the panel closes. */
static void list_toggle(void) {
    list_user = TRUE;
    if (!pl.fc) {               /* nothing playing: video view <-> music view */
        set_music(!music);
        list_show(music);
        if (music) fit_window();
        else if (!is_fullscreen && !gtk_window_is_maximized(GTK_WINDOW(win)))
            gtk_window_resize(GTK_WINDOW(win), EMPTY_W, EMPTY_H);
        head_update();
        set_window_title(music && cued() ? g_ptr_array_index(playlist, pl_index) : NULL);
        gtk_widget_queue_draw(area);
        return;
    }
    list_show(!list_on);
    if (is_fullscreen || gtk_window_is_maximized(GTK_WINDOW(win))) return;
    if (music) {                        /* list or mini player */
        fit_window();
        return;
    }
    int w, h;
    gtk_window_get_size(GTK_WINDOW(win), &w, &h);
    gtk_window_resize(GTK_WINDOW(win), MAX(320, w + (list_on ? SIDE_W : -SIDE_W)), h);
}

/* ---------- GUI callbacks ---------- */

static void on_end(void) {
    int n = playlist ? (int)playlist->len : 0;
    if (loop_mode == LOOP_FILE || (loop_mode == LOOP_LIST && n == 1)) {
        request_seek(0);        /* same file again, window left as it is */
        return;
    }
    if (pl_index + 1 < n) {
        play_index(pl_index + 1);
        return;
    }
    if (loop_mode == LOOP_LIST && n > 1) {
        play_index(0);
        return;
    }
    g_mutex_lock(&pl.lock);
    pl.clk_pts = clock_get();
    pl.paused = TRUE;
    pl.ended = TRUE;
    g_cond_broadcast(&pl.cond);
    g_mutex_unlock(&pl.lock);
    set_play_icon();
}

static gboolean on_frame_timer(gpointer data) {
    (void)data;
    if (!pl.fc) {
        frame_timer = 0;
        return G_SOURCE_REMOVE;
    }
    gboolean redraw = FALSE, end = FALSE, keep;
    int dropped = 0;

    g_mutex_lock(&pl.lock);
    while (pl.vidx >= 0 && fq_pending() > 0) {
        Frame *nf = &pl.fq[(pl.fq_r + (pl.fq_shown ? 1 : 0)) % FQ_SIZE];
        if (nf->serial != pl.serial) {
            fq_next();
            continue;
        }
        if (pl.force_show) {        /* first frame, or after a seek */
            pl.force_show = FALSE;
            if (!audio_on() || pl.paused) clock_set(nf->pts);
            fq_next();
            redraw = TRUE;
            break;
        }
        if (!pl.started) {
            if (audio_on() && !pl.audio_done) break; /* sound starts it */
            clock_set(nf->pts);
        }
        if (pl.paused || nf->pts > clock_get()) break;
        if (redraw) dropped++;      /* the previous one came too late */
        fq_next();
        redraw = TRUE;
    }
    if (pl.vidx < 0 && pl.force_show) {
        pl.force_show = FALSE;
        redraw = TRUE;
    }
    if (pl.eof && !pl.paused && !pl.ended) {
        gboolean vend = pl.vidx < 0 || (pl.video_done && fq_pending() == 0);
        gboolean aend = !audio_on() || (pl.audio_done && clock_get() >= pl.audio_end);
        end = vend && aend;
    }
    keep = !pl.paused || pl.force_show || pl.seek_req;
    g_mutex_unlock(&pl.lock);

    if (dbg()) {                /* once a second: clock, shown, dropped */
        static int n_shown, n_dropped;
        static gint64 last;
        gint64 now = g_get_monotonic_time();
        n_shown += redraw ? 1 : 0;
        n_dropped += dropped;
        if (now - last > G_TIME_SPAN_SECOND) {
            g_mutex_lock(&pl.lock);
            int dmin = dbg_dmin;
            dbg_dmin = -1;
            g_mutex_unlock(&pl.lock);
            g_printerr("cocon-player: clock %.2f shown %d dropped %d "
                       "alsa min %d ms\n",
                       position(), n_shown, n_dropped, dmin);
            n_shown = n_dropped = 0;
            last = now;
        }
    }
    if (redraw) gtk_widget_queue_draw(area);
    if (end) on_end();

#ifdef GDK_WINDOWING_X11
    /* Reset the X screen saver/DPMS timer every 30 s during a video */
    gint64 now = g_get_monotonic_time();
    if (inhibit_cookie == 0 && pl.vidx >= 0 && !pl.paused &&
        now - last_ss_reset > 30 * G_TIME_SPAN_SECOND &&
        GDK_IS_X11_DISPLAY(gtk_widget_get_display(win))) {
        XResetScreenSaver(GDK_DISPLAY_XDISPLAY(gtk_widget_get_display(win)));
        last_ss_reset = now;
    }
#endif
    if (!keep || !pl.fc) {
        frame_timer = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static gboolean on_ui_timer(gpointer data) {
    (void)data;
    if (!win) return G_SOURCE_REMOVE;
    double t = position();
    char buf[32];
    fmt_time(buf, sizeof buf, t);
    gtk_label_set_text(GTK_LABEL(lbl_pos), buf);
    return G_SOURCE_CONTINUE;
}

/* Seek bar: moved on every display frame for a smooth slide, left
 * alone while the user drags it. */
static gboolean on_scale_tick(GtkWidget *w, GdkFrameClock *fc, gpointer data) {
    (void)w; (void)fc; (void)data;
    if (!pl.fc || pl.duration <= 0 || pl.seek_req || scale_drag)
        return G_SOURCE_CONTINUE;
    double t = position();
    if (fabs(t - gtk_range_get_value(GTK_RANGE(scale))) > 0.001) {
        scale_lock = TRUE;
        gtk_range_set_value(GTK_RANGE(scale), t);
        scale_lock = FALSE;
    }
    return G_SOURCE_CONTINUE;
}

static gboolean on_scale_button(GtkWidget *w, GdkEventButton *e, gpointer data) {
    (void)w; (void)data;
    scale_drag = e->type == GDK_BUTTON_PRESS;
    return FALSE;
}

static void draw_text(cairo_t *cr, int aw, double y, const char *text,
                      double size, double alpha) {
    PangoLayout *lay = gtk_widget_create_pango_layout(area, text);
    PangoFontDescription *fd = pango_font_description_from_string("Sans");
    pango_font_description_set_absolute_size(fd, size * PANGO_SCALE);
    pango_layout_set_font_description(lay, fd);
    pango_layout_set_alignment(lay, PANGO_ALIGN_CENTER);
    pango_layout_set_width(lay, (aw - 32) * PANGO_SCALE);
    pango_layout_set_ellipsize(lay, PANGO_ELLIPSIZE_END);
    int tw, th;
    pango_layout_get_pixel_size(lay, &tw, &th);
    cairo_set_source_rgba(cr, 1, 1, 1, alpha);
    cairo_move_to(cr, 16, y);
    pango_cairo_show_layout(cr, lay);
    pango_font_description_free(fd);
    g_object_unref(lay);
}

static gboolean on_draw(GtkWidget *w, cairo_t *cr, gpointer data) {
    (void)data;
    int aw = gtk_widget_get_allocated_width(w);
    int ah = gtk_widget_get_allocated_height(w);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_paint(cr);

    if (error_text) {
        draw_text(cr, aw, ah / 2.0 - 24, error_text, 15, 0.85);
        return TRUE;
    }
    if (!pl.fc) {
        draw_text(cr, aw, ah / 2.0 - 10,
                  _("Open or drop a video or sound file"), 15, 0.6);
        return TRUE;
    }
    if (pl.vidx >= 0) {
        if (!pl.fq_shown) return TRUE;
        Frame *s = &pl.fq[pl.fq_r];     /* only the GUI moves fq_r */
        double x, y, vw, vh;
        video_rect(aw, ah, &x, &y, &vw, &vh);
        cairo_surface_t *surf = cairo_image_surface_create_for_data(
            s->buf, CAIRO_FORMAT_RGB24, s->w, s->h, s->stride);
        cairo_save(cr);
        cairo_translate(cr, x, y);
        cairo_scale(cr, vw / s->w, vh / s->h);
        cairo_set_source_surface(cr, surf, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
        cairo_paint(cr);
        cairo_restore(cr);
        cairo_surface_destroy(surf);
        return TRUE;
    }

    return TRUE;                /* sound: shown in the header (music layout) */
}

static void on_area_size(GtkWidget *w, GdkRectangle *a, gpointer data) {
    (void)w; (void)a; (void)data;
    update_dst();               /* numbers only, no layout change */
}

static void toggle_fullscreen(void) {
    if (music) return;
    if (is_fullscreen) gtk_window_unfullscreen(GTK_WINDOW(win));
    else gtk_window_fullscreen(GTK_WINDOW(win));
}

static void set_cursor_hidden(gboolean hidden) {
    GdkWindow *gw = gtk_widget_get_window(area);
    if (!gw) return;
    GdkCursor *c = hidden ?
        gdk_cursor_new_for_display(gdk_window_get_display(gw), GDK_BLANK_CURSOR) : NULL;
    gdk_window_set_cursor(gw, c);
    if (c) g_object_unref(c);
}

static gboolean on_hide_timer(gpointer data) {
    (void)data;
    hide_timer = 0;
    if (is_fullscreen) {
        gtk_widget_hide(bar);
        set_cursor_hidden(TRUE);
    }
    return G_SOURCE_REMOVE;
}

static void poke_controls(void) {
    if (!is_fullscreen) return;
    gtk_widget_show(bar);
    set_cursor_hidden(FALSE);
    if (hide_timer) g_source_remove(hide_timer);
    hide_timer = g_timeout_add(HIDE_MS, on_hide_timer, NULL);
}

static gboolean on_window_state(GtkWidget *w, GdkEventWindowState *e, gpointer data) {
    (void)w; (void)data;
    if (!(e->changed_mask & GDK_WINDOW_STATE_FULLSCREEN)) return FALSE;
    is_fullscreen = (e->new_window_state & GDK_WINDOW_STATE_FULLSCREEN) != 0;
    gtk_image_set_from_icon_name(GTK_IMAGE(img_full),
        is_fullscreen ? "view-restore-symbolic" : "view-fullscreen-symbolic",
        GTK_ICON_SIZE_BUTTON);
    side_update();
    if (is_fullscreen) {
        poke_controls();
    } else {
        if (hide_timer) g_source_remove(hide_timer);
        hide_timer = 0;
        gtk_widget_show(bar);
        set_cursor_hidden(FALSE);
    }
    return FALSE;
}

static gboolean on_motion(GtkWidget *w, GdkEvent *e, gpointer data) {
    (void)w; (void)e; (void)data;
    poke_controls();
    return FALSE;
}

static gboolean on_area_button(GtkWidget *w, GdkEventButton *e, gpointer data) {
    (void)w; (void)data;
    if (e->button != 1) return FALSE;
    /* Web player habit: click = pause at once, double click = fullscreen.
     * A double click toggles the pause twice (press, press) then goes
     * fullscreen, so the playback state is unchanged. */
    if (e->type == GDK_2BUTTON_PRESS) {
        toggle_fullscreen();
        return TRUE;
    }
    if (e->type == GDK_BUTTON_PRESS) {
        if (pl.fc) toggle_pause();
        else open_dialog();         /* empty window: click to open */
        return TRUE;
    }
    return FALSE;
}

static void volume_step(double d) {
    gtk_scale_button_set_value(GTK_SCALE_BUTTON(vol),
        CLAMP(gtk_scale_button_get_value(GTK_SCALE_BUTTON(vol)) + d, 0, 1));
}

static void toggle_mute(void) {
    static double before = 1.0;
    double v = gtk_scale_button_get_value(GTK_SCALE_BUTTON(vol));
    if (v > 0) before = v;
    gtk_scale_button_set_value(GTK_SCALE_BUTTON(vol), v > 0 ? 0 : before);
}

/* Volume button: wheel = volume without opening the popup, middle
 * click = mute. */
static gboolean on_vol_scroll(GtkWidget *w, GdkEventScroll *e, gpointer data) {
    (void)w; (void)data;
    if (e->direction == GDK_SCROLL_UP) volume_step(0.05);
    else if (e->direction == GDK_SCROLL_DOWN) volume_step(-0.05);
    else if (e->direction == GDK_SCROLL_SMOOTH) volume_step(-e->delta_y * 0.05);
    return TRUE;
}

static gboolean on_vol_button(GtkWidget *w, GdkEventButton *e, gpointer data) {
    (void)w; (void)data;
    if (e->type == GDK_BUTTON_PRESS && e->button == 2) {
        toggle_mute();
        return TRUE;
    }
    return FALSE;
}

static gboolean on_area_scroll(GtkWidget *w, GdkEventScroll *e, gpointer data) {
    return on_vol_scroll(w, e, data);
}

static void on_volume(GtkScaleButton *b, double v, gpointer data) {
    (void)b; (void)data;
    g_mutex_lock(&pl.lock);
    pl.volume = v;
    g_mutex_unlock(&pl.lock);
}

static gboolean on_scale_change(GtkRange *r, GtkScrollType t, double v, gpointer data) {
    (void)r; (void)t; (void)data;
    if (!scale_lock) request_seek(v);
    return FALSE;
}

static void open_dialog(void) {
    GtkFileChooserNative *dlg = gtk_file_chooser_native_new(
        _("Open a media file"), GTK_WINDOW(win), GTK_FILE_CHOOSER_ACTION_OPEN,
        _("_Open"), _("_Cancel"));
    GtkFileChooser *fc = GTK_FILE_CHOOSER(dlg);
    gtk_file_chooser_set_select_multiple(fc, TRUE);
    GtkFileFilter *media = gtk_file_filter_new();
    gtk_file_filter_set_name(media, _("Video and sound files"));
    gtk_file_filter_add_mime_type(media, "video/*");
    gtk_file_filter_add_mime_type(media, "audio/*");
    gtk_file_chooser_add_filter(fc, media);
    GtkFileFilter *all = gtk_file_filter_new();
    gtk_file_filter_set_name(all, _("All files"));
    gtk_file_filter_add_pattern(all, "*");
    gtk_file_chooser_add_filter(fc, all);
    if (playlist && pl_index >= 0) {
        gchar *dir = g_path_get_dirname(g_ptr_array_index(playlist, pl_index));
        gtk_file_chooser_set_current_folder(fc, dir);
        g_free(dir);
    }
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        GSList *files = gtk_file_chooser_get_filenames(fc);
        GPtrArray *paths = g_ptr_array_new_with_free_func(g_free);
        for (GSList *l = files; l; l = l->next) g_ptr_array_add(paths, l->data);
        g_slist_free(files);
        list_add(paths, -1);
    }
    g_object_unref(dlg);
}

static void on_drop(GtkWidget *w, GdkDragContext *ctx, int x, int y,
                    GtkSelectionData *sel, guint info, guint time, gpointer data) {
    (void)w; (void)x; (void)y; (void)info; (void)data;
    gchar **uris = gtk_selection_data_get_uris(sel);
    GPtrArray *paths = g_ptr_array_new_with_free_func(g_free);
    for (int i = 0; uris && uris[i]; i++) {
        gchar *p = g_filename_from_uri(uris[i], NULL, NULL);
        if (p) g_ptr_array_add(paths, p);
    }
    g_strfreev(uris);
    gtk_drag_finish(ctx, paths->len > 0, FALSE, time);
    list_add(paths, -1);
}

/* Loop button: off (dimmed), all files, this file; a click goes to the next */
static void set_loop_icon(void) {
    static const char *tips[] = { N_("Loop: off"), N_("Loop: all files"),
                                  N_("Loop: this file") };
    gtk_image_set_from_icon_name(GTK_IMAGE(img_loop), loop_mode == LOOP_FILE ?
        "media-playlist-repeat-song-symbolic" : "media-playlist-repeat-symbolic",
        GTK_ICON_SIZE_BUTTON);
    GtkStyleContext *sc = gtk_widget_get_style_context(img_loop);
    if (loop_mode == LOOP_OFF) gtk_style_context_add_class(sc, "dim-label");
    else gtk_style_context_remove_class(sc, "dim-label");
    gtk_widget_set_tooltip_text(btn_loop, _(tips[loop_mode]));
    GAction *a = win ? g_action_map_lookup_action(G_ACTION_MAP(win), "loop") : NULL;
    if (a) g_simple_action_set_state(G_SIMPLE_ACTION(a),
                                     g_variant_new_string(loop_names[loop_mode]));
}

static void loop_cycle(void) {
    loop_mode = (loop_mode + 1) % 3;
    set_loop_icon();
}

static gboolean on_key(GtkWidget *w, GdkEventKey *e, gpointer data) {
    (void)w; (void)data;
    gboolean ctrl = (e->state & GDK_CONTROL_MASK) != 0;
    poke_controls();
    switch (e->keyval) {
    case GDK_KEY_space: case GDK_KEY_k: case GDK_KEY_AudioPlay:
        toggle_pause(); return TRUE;
    case GDK_KEY_Left:  request_seek(position() - SEEK_STEP); return TRUE;
    case GDK_KEY_Right: request_seek(position() + SEEK_STEP); return TRUE;
    case GDK_KEY_Home:  request_seek(0); return TRUE;
    case GDK_KEY_Up:    volume_step(0.05); return TRUE;
    case GDK_KEY_Down:  volume_step(-0.05); return TRUE;
    case GDK_KEY_m: case GDK_KEY_M:
        toggle_mute(); return TRUE;
    case GDK_KEY_f: case GDK_KEY_F: case GDK_KEY_F11:
        toggle_fullscreen(); return TRUE;
    case GDK_KEY_Escape:
        if (is_fullscreen) gtk_window_unfullscreen(GTK_WINDOW(win));
        return TRUE;
    case GDK_KEY_Page_Up: case GDK_KEY_AudioPrev:
        if (pl_index > 0) play_index(pl_index - 1);
        else if (loop_mode == LOOP_LIST && playlist) play_index(playlist->len - 1);
        return TRUE;
    case GDK_KEY_Page_Down: case GDK_KEY_AudioNext:
        if (playlist && pl_index + 1 < (int)playlist->len) play_index(pl_index + 1);
        else if (loop_mode == LOOP_LIST && playlist) play_index(0);
        return TRUE;
    case GDK_KEY_l: case GDK_KEY_L:
        loop_cycle(); return TRUE;
    case GDK_KEY_p: case GDK_KEY_P:
        list_toggle(); return TRUE;
    case GDK_KEY_Delete:
        if (list_on && !is_fullscreen) {
            GtkListBoxRow *r = gtk_list_box_get_selected_row(GTK_LIST_BOX(listbox));
            if (r) list_remove(gtk_list_box_row_get_index(r));
            return TRUE;
        }
        break;
    case GDK_KEY_o: case GDK_KEY_O:
        if (ctrl) { open_dialog(); return TRUE; }
        break;
    case GDK_KEY_s: case GDK_KEY_S:
        if (ctrl) { save_dialog(); return TRUE; }
        break;
    case GDK_KEY_q: case GDK_KEY_Q: case GDK_KEY_w: case GDK_KEY_W:
        if (e->keyval == GDK_KEY_q || e->keyval == GDK_KEY_Q || ctrl) {
            gtk_widget_destroy(win);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

/* ---------- settings (volume, loop) ---------- */

static gchar *conf_path(void) {
    return g_build_filename(g_get_user_config_dir(), "cocon", "player.conf", NULL);
}


static gchar *last_current;      /* current file of the last list */

static void load_settings(void) {
    GKeyFile *kf = g_key_file_new();
    gchar *p = conf_path();
    pl.volume = 1.0;
    if (g_key_file_load_from_file(kf, p, G_KEY_FILE_NONE, NULL)) {
        GError *e = NULL;
        double x = g_key_file_get_double(kf, "player", "volume", &e);
        if (!e) pl.volume = CLAMP(x, 0, 1);
        g_clear_error(&e);
        gchar *l = g_key_file_get_string(kf, "player", "loop", NULL);
        for (int i = 0; l && i < 3; i++)
            if (!strcmp(l, loop_names[i])) loop_mode = i;
        g_free(l);
        last_current = g_key_file_get_string(kf, "player", "current", NULL);
    }
    g_free(p);
    g_key_file_free(kf);
}

static void save_settings(void) {
    GKeyFile *kf = g_key_file_new();
    gchar *p = conf_path();
    g_key_file_load_from_file(kf, p, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_set_double(kf, "player", "volume", pl.volume);
    g_key_file_set_string(kf, "player", "loop", loop_names[loop_mode]);
    if (playlist && pl_index >= 0 && pl_index < (int)playlist->len)
        g_key_file_set_string(kf, "player", "current",
                              g_ptr_array_index(playlist, pl_index));
    else
        g_key_file_remove_key(kf, "player", "current", NULL);
    gchar *dir = g_path_get_dirname(p);
    g_mkdir_with_parents(dir, 0755);
    g_key_file_save_to_file(kf, p, NULL);
    g_free(dir);
    g_free(p);
    g_key_file_free(kf);
}

/* ---------- window ---------- */

static GtkWidget *icon_button(const char *icon, const char *tip, GtkWidget **img) {
    GtkWidget *b = gtk_button_new();
    GtkWidget *i = gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON);
    gtk_container_add(GTK_CONTAINER(b), i);
    gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
    gtk_widget_set_can_focus(b, FALSE);
    gtk_widget_set_tooltip_text(b, tip);
    if (img) *img = i;
    return b;
}

static void on_destroy(GtkWidget *w, gpointer data) {
    (void)w; (void)data;
    if (frame_timer) g_source_remove(frame_timer);
    if (hide_timer) g_source_remove(hide_timer);
    frame_timer = hide_timer = 0;
    player_close();
    save_settings();
    save_last_list();
    win = NULL;
}

/* ---------- menu, about, keyboard shortcuts ---------- */

static void a_open(GSimpleAction *a, GVariant *p, gpointer d) {
    (void)a; (void)p; (void)d;
    open_dialog();
}

static void a_save(GSimpleAction *a, GVariant *p, gpointer d) {
    (void)a; (void)p; (void)d;
    save_dialog();
}

static void a_clear(GSimpleAction *a, GVariant *p, gpointer d) {
    (void)a; (void)p; (void)d;
    list_clear();
}

static void a_loop(GSimpleAction *a, GVariant *v, gpointer d) {
    (void)a; (void)d;
    const char *m = g_variant_get_string(v, NULL);
    for (int i = 0; i < 3; i++)
        if (!strcmp(m, loop_names[i])) loop_mode = i;
    set_loop_icon();            /* sets the action state */
}

static void a_about(GSimpleAction *a, GVariant *p, gpointer d) {
    (void)a; (void)p; (void)d;
    const char *authors[] = { "Christophe Lincoln <pankso@slitaz.org>", NULL };
    gtk_show_about_dialog(GTK_WINDOW(win),
        "program-name", _("Media Player"), "version", VERSION,
        "logo-icon-name", "cocon-player",
        "comments", _("Light video and music player for SliTaz"),
        "website", "https://slitaz.org", "license-type", GTK_LICENSE_BSD,
        "authors", authors, NULL);
}

/* GTK's shortcuts window, built here (no .ui file) */
static void a_shortcuts(GSimpleAction *a, GVariant *p, gpointer d) {
    (void)a; (void)p; (void)d;
    static const struct { const char *accel, *title; } keys[] = {
        { NULL, N_("Playback") },
        { "space k", N_("Play or pause") },
        { "Left", N_("Back 10 seconds") },
        { "Right", N_("Forward 10 seconds") },
        { "Home", N_("Back to the start") },
        { "Up", N_("Volume up") },
        { "Down", N_("Volume down") },
        { "m", N_("Mute") },
        { "l", N_("Loop: off, all files, this file") },
        { NULL, N_("Playlist") },
        { "Page_Up", N_("Previous file") },
        { "Page_Down", N_("Next file") },
        { "p", N_("Show or hide the playlist") },
        { "Delete", N_("Remove the selected file") },
        { "<Primary>o", N_("Open files") },
        { "<Primary>s", N_("Save the playlist") },
        { NULL, N_("Window") },
        { "f F11", N_("Fullscreen") },
        { "Escape", N_("Leave fullscreen") },
        { "F1", N_("Keyboard shortcuts") },
        { "q <Primary>q", N_("Quit") },
    };
    GtkWidget *sw = g_object_new(GTK_TYPE_SHORTCUTS_WINDOW, "modal", TRUE,
                                 "transient-for", win, NULL);
    GtkWidget *sec = g_object_new(GTK_TYPE_SHORTCUTS_SECTION,
                                  "section-name", "main", "visible", TRUE, NULL);
    GtkWidget *grp = NULL;
    for (guint i = 0; i < G_N_ELEMENTS(keys); i++) {
        if (!keys[i].accel) {
            grp = g_object_new(GTK_TYPE_SHORTCUTS_GROUP, "title", _(keys[i].title),
                               "visible", TRUE, NULL);
            gtk_container_add(GTK_CONTAINER(sec), grp);
            continue;
        }
        gtk_container_add(GTK_CONTAINER(grp), g_object_new(GTK_TYPE_SHORTCUTS_SHORTCUT,
            "accelerator", keys[i].accel, "title", _(keys[i].title),
            "visible", TRUE, NULL));
    }
    gtk_container_add(GTK_CONTAINER(sw), sec);
    gtk_widget_show(sw);
}

static const GActionEntry win_actions[] = {
    { "open", a_open, NULL, NULL, NULL, { 0 } },
    { "save", a_save, NULL, NULL, NULL, { 0 } },
    { "clear", a_clear, NULL, NULL, NULL, { 0 } },
    { "loop", NULL, "s", "'off'", a_loop, { 0 } },
    { "shortcuts", a_shortcuts, NULL, NULL, NULL, { 0 } },
    { "about", a_about, NULL, NULL, NULL, { 0 } },
};

static GMenuModel *header_menu(void) {
    GMenu *m = g_menu_new(), *s = g_menu_new();
    g_menu_append(s, _("_Open Files…"), "win.open");
    g_menu_append(s, _("_Save the Playlist…"), "win.save");
    g_menu_append(s, _("_Clear the Playlist"), "win.clear");
    g_menu_append_section(m, NULL, G_MENU_MODEL(s));
    g_object_unref(s);
    s = g_menu_new();
    g_menu_append(s, _("Loop _Off"), "win.loop::off");
    g_menu_append(s, _("Loop _All Files"), "win.loop::list");
    g_menu_append(s, _("Loop _This File"), "win.loop::file");
    g_menu_append_section(m, NULL, G_MENU_MODEL(s));
    g_object_unref(s);
    s = g_menu_new();
    g_menu_append(s, _("_Keyboard Shortcuts"), "win.shortcuts");
    g_menu_append(s, _("_About Media Player"), "win.about");
    g_menu_append_section(m, NULL, G_MENU_MODEL(s));
    g_object_unref(s);
    return G_MENU_MODEL(m);
}

static void build_window(void) {
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css,
        "#cocon-player .controls { padding: 2px 6px; }\n"
        "#cocon-player row { padding: 4px 8px; }\n"
        "#cocon-player row.current label { font-weight: bold; }\n"
        "#cocon-player .head { padding: 12px; }\n"
        "#cocon-player .head .title { font-weight: bold; font-size: larger; }\n",
        -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    win = gtk_application_window_new(app);
    gtk_widget_set_name(win, "cocon-player");
    gtk_window_set_icon_name(GTK_WINDOW(win), "cocon-player");
    gtk_window_set_default_size(GTK_WINDOW(win), EMPTY_W, EMPTY_H);
    g_action_map_add_action_entries(G_ACTION_MAP(win), win_actions,
                                    G_N_ELEMENTS(win_actions), NULL);
    static const struct { const char *action, *accels[3]; } accels[] = {
        { "win.open", { "<Primary>o", NULL } },
        { "win.save", { "<Primary>s", NULL } },
        { "win.shortcuts", { "F1", "<Primary>question", NULL } },
    };
    for (guint k = 0; k < G_N_ELEMENTS(accels); k++)
        gtk_application_set_accels_for_action(app, accels[k].action, accels[k].accels);

    /* header bar: open | title | playlist, menu */
    hbar = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(hbar), TRUE);
    gtk_window_set_titlebar(GTK_WINDOW(win), hbar);
    GtkWidget *hb_open = gtk_button_new_from_icon_name("document-open-symbolic",
                                                       GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_tooltip_text(hb_open, _("Open"));
    gtk_widget_set_focus_on_click(hb_open, FALSE);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(hb_open), "win.open");
    gtk_header_bar_pack_start(GTK_HEADER_BAR(hbar), hb_open);
    GtkWidget *menu_btn = gtk_menu_button_new();
    gtk_button_set_image(GTK_BUTTON(menu_btn),
        gtk_image_new_from_icon_name("open-menu-symbolic", GTK_ICON_SIZE_BUTTON));
    GMenuModel *mm = header_menu();
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(menu_btn), mm);
    g_object_unref(mm);
    gtk_widget_set_focus_on_click(menu_btn, FALSE);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(hbar), menu_btn);
    btn_list = gtk_toggle_button_new();
    gtk_button_set_image(GTK_BUTTON(btn_list),
        gtk_image_new_from_icon_name("view-list-symbolic", GTK_ICON_SIZE_BUTTON));
    gtk_widget_set_tooltip_text(btn_list, _("Playlist"));
    gtk_widget_set_focus_on_click(btn_list, FALSE);
    g_signal_connect_swapped(btn_list, "toggled", G_CALLBACK(list_toggle), NULL);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(hbar), btn_list);
    set_window_title(NULL);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(win), box);

    area = gtk_drawing_area_new();
    gtk_widget_set_vexpand(area, TRUE);
    gtk_widget_add_events(area, GDK_BUTTON_PRESS_MASK | GDK_SCROLL_MASK |
                          GDK_SMOOTH_SCROLL_MASK | GDK_POINTER_MOTION_MASK);
    g_signal_connect(area, "draw", G_CALLBACK(on_draw), NULL);
    g_signal_connect(area, "size-allocate", G_CALLBACK(on_area_size), NULL);
    g_signal_connect(area, "button-press-event", G_CALLBACK(on_area_button), NULL);
    g_signal_connect(area, "scroll-event", G_CALLBACK(on_area_scroll), NULL);
    g_signal_connect(area, "motion-notify-event", G_CALLBACK(on_motion), NULL);
    /* Music header: cover, title, artist, album; a click plays/pauses */
    head = gtk_event_box_new();
    gtk_widget_add_events(head, GDK_BUTTON_PRESS_MASK);
    g_signal_connect(head, "button-press-event", G_CALLBACK(on_head_button), NULL);
    GtkWidget *hh = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_style_context_add_class(gtk_widget_get_style_context(hh), "head");
    head_art = gtk_drawing_area_new();
    gtk_widget_set_size_request(head_art, ART, ART);
    g_signal_connect(head_art, "draw", G_CALLBACK(on_art_draw), NULL);
    gtk_box_pack_start(GTK_BOX(hh), head_art, FALSE, FALSE, 0);
    GtkWidget *tv = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_valign(tv, GTK_ALIGN_CENTER);
    GtkWidget **lbls[] = { &lbl_title, &lbl_artist, &lbl_album };
    for (int k = 0; k < 3; k++) {
        GtkWidget *l = *lbls[k] = gtk_label_new(NULL);
        gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
        gtk_label_set_xalign(GTK_LABEL(l), 0);
        gtk_box_pack_start(GTK_BOX(tv), l, FALSE, FALSE, 0);
    }
    gtk_style_context_add_class(gtk_widget_get_style_context(lbl_title), "title");
    gtk_style_context_add_class(gtk_widget_get_style_context(lbl_album), "dim-label");
    gtk_box_pack_start(GTK_BOX(hh), tv, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(head), hh);
    gtk_box_pack_start(GTK_BOX(box), head, FALSE, FALSE, 0);

    GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_pack_start(GTK_BOX(box), hbox, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(hbox), area, TRUE, TRUE, 0);

    /* Playlist panel: double click plays, drag reorders, Delete removes */
    side = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_size_request(side, SIDE_W, -1);
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_box_pack_start(GTK_BOX(side), sw, TRUE, TRUE, 0);
    listbox = gtk_list_box_new();
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(listbox), FALSE);
    g_signal_connect(listbox, "row-activated", G_CALLBACK(on_row_activated), NULL);
    gtk_drag_dest_set(listbox, GTK_DEST_DEFAULT_ALL, row_target, 1,
                      GDK_ACTION_MOVE | GDK_ACTION_COPY);
    gtk_drag_dest_add_uri_targets(listbox);
    g_signal_connect(listbox, "drag-data-received", G_CALLBACK(on_list_drop), NULL);
    gtk_container_add(GTK_CONTAINER(sw), listbox);
    /* the viewport GTK adds draws a frame (theme border) */
    gtk_viewport_set_shadow_type(GTK_VIEWPORT(gtk_bin_get_child(GTK_BIN(sw))),
                                 GTK_SHADOW_NONE);
    gtk_box_pack_start(GTK_BOX(hbox), side, FALSE, FALSE, 0);

    bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_style_context_add_class(gtk_widget_get_style_context(bar), "controls");
    gtk_box_pack_start(GTK_BOX(box), bar, FALSE, FALSE, 0);

    btn_play = icon_button("media-playback-start-symbolic", _("Play"), &img_play);
    g_signal_connect_swapped(btn_play, "clicked", G_CALLBACK(toggle_pause), NULL);
    gtk_box_pack_start(GTK_BOX(bar), btn_play, FALSE, FALSE, 0);

    lbl_pos = gtk_label_new("0:00");
    gtk_box_pack_start(GTK_BOX(bar), lbl_pos, FALSE, FALSE, 4);

    scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 1, 1);
    gtk_scale_set_draw_value(GTK_SCALE(scale), FALSE);
    gtk_scale_set_digits(GTK_SCALE(scale), 2);   /* no whole-second rounding */
    gtk_widget_set_hexpand(scale, TRUE);
    gtk_widget_set_can_focus(scale, FALSE);
    gtk_widget_set_sensitive(scale, FALSE);
    g_signal_connect(scale, "change-value", G_CALLBACK(on_scale_change), NULL);
    g_signal_connect(scale, "button-press-event", G_CALLBACK(on_scale_button), NULL);
    g_signal_connect(scale, "button-release-event", G_CALLBACK(on_scale_button), NULL);
    gtk_widget_add_tick_callback(scale, on_scale_tick, NULL, NULL);
    gtk_box_pack_start(GTK_BOX(bar), scale, TRUE, TRUE, 0);

    lbl_dur = gtk_label_new("0:00");
    gtk_box_pack_start(GTK_BOX(bar), lbl_dur, FALSE, FALSE, 4);

    btn_loop = icon_button("media-playlist-repeat-symbolic", NULL, &img_loop);
    g_signal_connect_swapped(btn_loop, "clicked", G_CALLBACK(loop_cycle), NULL);
    gtk_box_pack_start(GTK_BOX(bar), btn_loop, FALSE, FALSE, 0);
    set_loop_icon();

    vol = gtk_volume_button_new();
    gtk_widget_set_can_focus(vol, FALSE);
    gtk_button_set_relief(GTK_BUTTON(vol), GTK_RELIEF_NONE);
    gtk_scale_button_set_value(GTK_SCALE_BUTTON(vol), pl.volume);
    g_signal_connect(vol, "value-changed", G_CALLBACK(on_volume), NULL);
    gtk_widget_add_events(vol, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK | GDK_BUTTON_PRESS_MASK);
    g_signal_connect(vol, "scroll-event", G_CALLBACK(on_vol_scroll), NULL);
    g_signal_connect(vol, "button-press-event", G_CALLBACK(on_vol_button), NULL);
    gtk_box_pack_start(GTK_BOX(bar), vol, FALSE, FALSE, 0);

    btn_full = icon_button("view-fullscreen-symbolic", _("Fullscreen"), &img_full);
    g_signal_connect_swapped(btn_full, "clicked", G_CALLBACK(toggle_fullscreen), NULL);
    gtk_box_pack_start(GTK_BOX(bar), btn_full, FALSE, FALSE, 0);


    gtk_widget_add_events(win, GDK_POINTER_MOTION_MASK);
    g_signal_connect(win, "key-press-event", G_CALLBACK(on_key), NULL);
    g_signal_connect(win, "window-state-event", G_CALLBACK(on_window_state), NULL);
    g_signal_connect(win, "motion-notify-event", G_CALLBACK(on_motion), NULL);
    g_signal_connect(win, "destroy", G_CALLBACK(on_destroy), NULL);
    gtk_drag_dest_set(win, GTK_DEST_DEFAULT_ALL, NULL, 0, GDK_ACTION_COPY);
    gtk_drag_dest_add_uri_targets(win);
    g_signal_connect(win, "drag-data-received", G_CALLBACK(on_drop), NULL);

    g_timeout_add(250, on_ui_timer, NULL);
    gtk_widget_show_all(win);
    set_music(FALSE);
    list_show(list_on);
}

/* ---------- application ---------- */

static void on_activate(GApplication *a, gpointer data) {
    (void)a; (void)data;
    if (!win) build_window();
    gtk_window_present(GTK_WINDOW(win));
}

/* Started without files: the last list */
static gboolean opt_audio;      /* --audio */

/* Started without files: the video view, the last list loaded behind the
 * playlist button; --audio opens the music view on it. */
static void on_start_empty(GApplication *a, gpointer data) {
    gboolean fresh = !win;
    on_activate(a, data);
    if (!fresh) return;
    if (!playlist) load_last_list(last_current);
    if (opt_audio) list_toggle();
}

static int on_local_options(GApplication *a, GVariantDict *opts, gpointer data) {
    (void)a; (void)data;
    opt_audio = g_variant_dict_contains(opts, "audio");
    return -1;
}

static void on_open(GApplication *a, GFile **files, int n, const char *hint,
                    gpointer data) {
    (void)hint; (void)data;
    on_activate(a, NULL);
    GPtrArray *paths = g_ptr_array_new_with_free_func(g_free);
    for (int i = 0; i < n; i++) {
        gchar *p = g_file_get_path(files[i]);
        if (p) g_ptr_array_add(paths, p);
        else g_printerr("cocon-player: not a local file, skipped\n");
    }
    g_clear_pointer(&list_file, g_free);
    paths = expand_paths(paths);
    if (paths->len) set_playlist(paths);
    else g_ptr_array_unref(paths);
}

int main(int argc, char **argv) {
    setlocale(LC_ALL, "");
    bindtextdomain(GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);
    g_setenv("NO_AT_BRIDGE", "1", TRUE);
    g_set_prgname("cocon-player");
    g_set_application_name(_("Media Player"));
    av_log_set_level(dbg() ? AV_LOG_WARNING : AV_LOG_QUIET);
    g_mutex_init(&pl.lock);
    g_cond_init(&pl.cond);
    load_settings();

    app = gtk_application_new(APP_ID,
        G_APPLICATION_HANDLES_OPEN | G_APPLICATION_NON_UNIQUE);
    g_application_add_main_option(G_APPLICATION(app), "audio", 'a', 0,
        G_OPTION_ARG_NONE, _("Start in the music view, with the last playlist"), NULL);
    g_signal_connect(app, "handle-local-options", G_CALLBACK(on_local_options), NULL);
    g_signal_connect(app, "activate", G_CALLBACK(on_start_empty), NULL);
    g_signal_connect(app, "open", G_CALLBACK(on_open), NULL);
    int r = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return r;
}
