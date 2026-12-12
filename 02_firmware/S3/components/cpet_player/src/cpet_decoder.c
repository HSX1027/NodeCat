/**
 * @file cpet_decoder.c
 * @brief MP3(minimp3) + WAV 解码，统一输出交错立体声 16bit。
 *
 * 关键实现约束（均来自实测踩坑，勿随意改动）：
 *   1. MP3 用「16KB 输入缓冲 + memmove 消费 + int 偏移」。
 *      用 uint8_t 存帧偏移会在 320kbps（单帧 ~1044B）时截断，导致解码出静音。
 *   2. mp3d_sample_t 在本工程为 int16_t（未定义 MINIMP3_FLOAT_OUTPUT）。
 *   3. pcm 数组必须是 MINIMP3_MAX_SAMPLES_PER_FRAME（1152*2）长度。
 */
#include "cpet_decoder.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "minimp3.h"

typedef enum { DEC_MP3 = 0, DEC_WAV } dec_kind_t;

struct cpet_decoder {
    dec_kind_t kind;
    FILE*      fp;

    uint32_t sample_rate;
    uint8_t  channels;
    uint8_t  bitrate_kbps;
    const char* format;

    /* MP3 */
    mp3dec_t      mp3;
    uint8_t       inbuf[16384];
    int           inlen;
    mp3d_sample_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    int           pcm_frames;      /* 本帧解出的采样帧数 */
    int           pcm_pos;         /* 已消费的采样帧数 */

    /* WAV */
    uint32_t wav_left;
    uint8_t  wav_ch;
};

static uint16_t rd16(const uint8_t* p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool has_ext(const char* path, const char* ext4)
{
    size_t n = strlen(path);
    return n >= 4 && strcasecmp(path + n - 4, ext4) == 0;
}

/* ── WAV ───────────────────────────────────────────────── */

static int wav_open(cpet_decoder_t* d)
{
    uint8_t hdr[12];
    if (fread(hdr, 1, sizeof(hdr), d->fp) != sizeof(hdr)) return -1;
    if (memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0) return -1;

    uint16_t bits = 0, ch = 0;
    uint32_t rate = 0;

    for (int guard = 0; guard < 32; guard++) {
        uint8_t chunk[8];
        if (fread(chunk, 1, sizeof(chunk), d->fp) != sizeof(chunk)) return -1;
        uint32_t sz = rd32(chunk + 4);

        if (memcmp(chunk, "fmt ", 4) == 0) {
            uint8_t fmt[16];
            if (sz < 16 || fread(fmt, 1, 16, d->fp) != 16) return -1;
            ch   = rd16(fmt + 2);
            rate = rd32(fmt + 4);
            bits = rd16(fmt + 14);
            if (sz > 16) fseek(d->fp, (long)(sz - 16), SEEK_CUR);
        } else if (memcmp(chunk, "data", 4) == 0) {
            d->wav_left = sz;
            break;
        } else {
            fseek(d->fp, (long)sz, SEEK_CUR);
        }
    }

    if (bits != 16 || ch < 1 || ch > 2 || rate == 0 || d->wav_left == 0) return -1;

    d->sample_rate = rate;
    d->channels    = (uint8_t)ch;
    d->wav_ch      = (uint8_t)ch;
    d->format      = "wav";
    return 0;
}

static int wav_read(cpet_decoder_t* d, int16_t* out, int max_frames)
{
    int frames = 0;
    const int src_ch = d->wav_ch;
    int16_t tmp[2];

    while (frames < max_frames && d->wav_left >= (uint32_t)(src_ch * 2)) {
        if (fread(tmp, sizeof(int16_t), (size_t)src_ch, d->fp) != (size_t)src_ch) break;
        d->wav_left -= (uint32_t)(src_ch * 2);
        out[frames * 2]     = tmp[0];
        out[frames * 2 + 1] = (src_ch > 1) ? tmp[1] : tmp[0];
        frames++;
    }
    return frames;
}

/* ── MP3 ───────────────────────────────────────────────── */

static int mp3_fill(cpet_decoder_t* d)
{
    for (;;) {
        if (d->inlen < (int)sizeof(d->inbuf) - 1) {
            int n = (int)fread(d->inbuf + d->inlen, 1,
                               sizeof(d->inbuf) - (size_t)d->inlen, d->fp);
            if (n <= 0 && d->inlen <= 0) return 0;
            d->inlen += n;
        }

        mp3dec_frame_info_t info;
        int samples = mp3dec_decode_frame(&d->mp3, d->inbuf, d->inlen, d->pcm, &info);
        if (info.frame_bytes <= 0) return 0;

        memmove(d->inbuf, d->inbuf + info.frame_bytes,
                (size_t)(d->inlen - info.frame_bytes));
        d->inlen -= info.frame_bytes;

        if (samples <= 0) continue;      /* 跳过 ID3 / 空帧 */

        d->sample_rate  = (uint32_t)(info.hz ? info.hz : 44100);
        d->channels     = (uint8_t)(info.channels ? info.channels : 2);
        d->bitrate_kbps = (uint8_t)(info.bitrate_kbps > 255 ? 255 : info.bitrate_kbps);
        d->format       = "mp3";

        d->pcm_frames = samples;
        d->pcm_pos    = 0;
        return 1;
    }
}

static int mp3_read(cpet_decoder_t* d, int16_t* out, int max_frames)
{
    int written = 0;

    while (written < max_frames) {
        if (d->pcm_pos >= d->pcm_frames) {
            if (!mp3_fill(d)) break;
            continue;
        }

        int avail = d->pcm_frames - d->pcm_pos;
        int want  = max_frames - written;
        int n     = (avail < want) ? avail : want;
        const int src_ch = d->channels ? d->channels : 2;

        for (int i = 0; i < n; i++) {
            const mp3d_sample_t* s = d->pcm + (size_t)(d->pcm_pos + i) * (size_t)src_ch;
            out[(written + i) * 2]     = (int16_t)s[0];
            out[(written + i) * 2 + 1] = (int16_t)((src_ch > 1) ? s[1] : s[0]);
        }
        d->pcm_pos += n;
        written    += n;
    }
    return written;
}

/* ── 公共接口 ──────────────────────────────────────────── */

int cpet_decoder_open(cpet_decoder_t** out, const char* path)
{
    if (!out || !path) return -1;
    *out = NULL;

    bool is_wav = has_ext(path, ".wav");
    if (!is_wav && !has_ext(path, ".mp3")) return -2;

    cpet_decoder_t* d = (cpet_decoder_t*)calloc(1, sizeof(*d));
    if (!d) return -3;

    d->fp = fopen(path, "rb");
    if (!d->fp) { free(d); return -4; }

    if (is_wav) {
        d->kind = DEC_WAV;
        if (wav_open(d) != 0) { fclose(d->fp); free(d); return -5; }
    } else {
        d->kind   = DEC_MP3;
        d->format = "mp3";
        mp3dec_init(&d->mp3);
        if (!mp3_fill(d)) { fclose(d->fp); free(d); return -6; }
    }

    *out = d;
    return 0;
}

int cpet_decoder_read(cpet_decoder_t* d, int16_t* pcm, int max_frames)
{
    if (!d || !pcm || max_frames <= 0) return -1;
    return (d->kind == DEC_WAV) ? wav_read(d, pcm, max_frames)
                                : mp3_read(d, pcm, max_frames);
}

void cpet_decoder_info(const cpet_decoder_t* d, uint32_t* sample_rate,
                       uint8_t* channels, uint8_t* bitrate_kbps, const char** format)
{
    if (!d) return;
    if (sample_rate)  *sample_rate  = d->sample_rate;
    if (channels)     *channels     = d->channels;
    if (bitrate_kbps) *bitrate_kbps = d->bitrate_kbps;
    if (format)       *format       = d->format;
}

void cpet_decoder_close(cpet_decoder_t* d)
{
    if (!d) return;
    if (d->fp) fclose(d->fp);
    free(d);
}
