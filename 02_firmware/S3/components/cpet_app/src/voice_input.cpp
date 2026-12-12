/**
 * @file voice_input.cpp
 * @brief 按住 KEY2 语音对讲状态机、48k→16k 降采样、WAV 头封装与蓝牙 A2DP TTS 闸门实现
 */

#include "voice_input.h"
#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

void voice_input_init(voice_input_ctx_t* ctx) {
    if (!ctx) return;
    memset(ctx, 0, sizeof(*ctx));
    ctx->state = VOICE_STATE_IDLE;
}

voice_state_t voice_input_poll_key2(voice_input_ctx_t* ctx, bool key2_down, uint32_t now_ms) {
    if (!ctx) return VOICE_STATE_IDLE;

    if (ctx->state == VOICE_STATE_RECORDING) {
        ctx->duration_ms = now_ms - ctx->start_ms;
        if (!key2_down || ctx->duration_ms >= VOICE_MAX_DURATION_MS) {
            if (ctx->duration_ms < VOICE_MIN_DURATION_MS) {
                ctx->state = VOICE_STATE_ERR_TOO_SHORT;
            } else {
                ctx->state = VOICE_STATE_RECOGNIZING;
            }
        }
        return ctx->state;
    }

    if (key2_down && (ctx->state == VOICE_STATE_IDLE ||
                      ctx->state == VOICE_STATE_DONE ||
                      ctx->state == VOICE_STATE_ERR_TOO_SHORT ||
                      ctx->state == VOICE_STATE_ERR_NET)) {
        ctx->state          = VOICE_STATE_RECORDING;
        ctx->start_ms       = now_ms;
        ctx->duration_ms    = 0;
        ctx->pcm_bytes      = 0;
        ctx->last_peak      = 0;
        ctx->transcript[0]  = '\0';
    }
    return ctx->state;
}

size_t voice_input_downsample_48k_to_16k(const int16_t* stereo_48k, size_t stereo_frames,
                                         int16_t* out_mono_16k, size_t max_out_samples,
                                         uint16_t* out_peak) {
    if (out_peak) *out_peak = 0;
    if (!stereo_48k || !out_mono_16k || stereo_frames < 3 || max_out_samples == 0) {
        return 0;
    }
    size_t out_n = 0;
    uint16_t peak = 0;

    /* 每 3 帧 48kHz 立体声（6 个 int16）均值滤波降采样为 1 个 16kHz 单声道样本，抑制混叠 */
    for (size_t i = 0; i + 2 < stereo_frames && out_n < max_out_samples; i += 3) {
        int32_t sum = 0;
        for (size_t k = 0; k < 3; k++) {
            int32_t l = stereo_48k[(i + k) * 2 + 0];
            int32_t r = stereo_48k[(i + k) * 2 + 1];
            sum += (l + r) / 2;
        }
        int32_t mono = sum / 3;
        if (mono > 32767)  mono = 32767;
        if (mono < -32768) mono = -32768;
        out_mono_16k[out_n++] = (int16_t)mono;

        uint16_t abs_v = (uint16_t)(mono < 0 ? -mono : mono);
        if (abs_v > peak) peak = abs_v;
    }
    if (out_peak) *out_peak = peak;
    return out_n;
}

static void put_u16_le(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_u32_le(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

bool voice_input_write_wav_header(uint8_t hdr[VOICE_WAV_HEADER_BYTES],
                                  uint32_t pcm_data_bytes,
                                  uint32_t sample_rate_hz) {
    if (!hdr || sample_rate_hz == 0) return false;
    memcpy(hdr + 0, "RIFF", 4);
    put_u32_le(hdr + 4, 36u + pcm_data_bytes);
    memcpy(hdr + 8, "WAVEfmt ", 8);
    put_u32_le(hdr + 16, 16u);                  /* PCM fmt chunk size = 16 */
    put_u16_le(hdr + 20, 1u);                   /* AudioFormat = 1 (PCM) */
    put_u16_le(hdr + 22, 1u);                   /* NumChannels = 1 (Mono) */
    put_u32_le(hdr + 24, sample_rate_hz);       /* SampleRate */
    put_u32_le(hdr + 28, sample_rate_hz * 2u);  /* ByteRate = sr * 1 * 2 */
    put_u16_le(hdr + 32, 2u);                   /* BlockAlign = 2 */
    put_u16_le(hdr + 34, 16u);                  /* BitsPerSample = 16 */
    memcpy(hdr + 36, "data", 4);
    put_u32_le(hdr + 40, pcm_data_bytes);
    return true;
}

bool voice_input_on_asr_json(voice_input_ctx_t* ctx, const char* json, size_t len) {
    if (!ctx) return false;
    if (!json || len == 0) {
        ctx->state = VOICE_STATE_ERR_NET;
        return false;
    }
    JsonDocument doc;
    if (deserializeJson(doc, json, len) || !doc.is<JsonObject>()) {
        ctx->state = VOICE_STATE_ERR_NET;
        return false;
    }
    const char* txt = doc["text"] | "";
    while (*txt && (unsigned char)*txt <= 0x20) txt++;
    if (txt[0] == '\0') {
        ctx->state = VOICE_STATE_ERR_NET;
        return false;
    }
    snprintf(ctx->transcript, sizeof(ctx->transcript), "%s", txt);
    ctx->state = VOICE_STATE_DONE;
    return true;
}

bool voice_input_can_play_tts(bool tts_enabled, bool a2dp_connected, const char* text) {
    if (!tts_enabled || !a2dp_connected || !text) return false;
    while (*text && (unsigned char)*text <= 0x20) text++;
    return (*text != '\0');
}

static uint32_t isqrt_u64(uint64_t x) {
    uint64_t r = x;
    uint64_t y = (r + 1u) >> 1;
    while (y < r) {
        r = y;
        y = (r + x / r) >> 1;
    }
    return (uint32_t)r;
}

void voice_input_vad_init(voice_vad_t* vad, uint16_t rms_thresh,
                          uint16_t peak_thresh, uint32_t hangover_ms) {
    if (!vad) return;
    memset(vad, 0, sizeof(*vad));
    vad->rms_thresh           = rms_thresh;
    vad->peak_thresh          = peak_thresh;
    vad->hangover_samples_max = (hangover_ms * VOICE_SAMPLE_RATE_HZ) / 1000u;
}

void voice_input_vad_measure(const int16_t* pcm, size_t n,
                             uint16_t* out_rms, uint16_t* out_peak) {
    if (out_rms) *out_rms = 0;
    if (out_peak) *out_peak = 0;
    if (!pcm || n == 0) return;

    /* 两遍法先减去当前帧直流偏置（I2S/MEMS 麦常见 DC offset），防止直流推高 RMS/峰值造成静噪常开 */
    int64_t sum = 0;
    for (size_t i = 0; i < n; ++i) {
        sum += (int64_t)pcm[i];
    }
    const int32_t dc = (int32_t)(sum / (int64_t)n);

    uint64_t sum_sq = 0;
    uint32_t peak = 0;
    for (size_t i = 0; i < n; ++i) {
        const int32_t v = (int32_t)pcm[i] - dc;
        const uint32_t av = (uint32_t)(v < 0 ? -v : v);
        if (av > peak) peak = av;
        sum_sq += (uint64_t)((int64_t)v * (int64_t)v);
    }
    if (out_rms) {
        const uint32_t r = isqrt_u64(sum_sq / (uint64_t)n);
        *out_rms = (r > 65535u) ? 65535u : (uint16_t)r;
    }
    if (out_peak) {
        *out_peak = (peak > 65535u) ? 65535u : (uint16_t)peak;
    }
}

bool voice_input_vad_process(voice_vad_t* vad, const int16_t* pcm, size_t n,
                             voice_vad_emit_fn emit, void* user_ctx) {
    if (!vad || !pcm || n == 0) return false;

    uint16_t rms = 0, peak = 0;
    voice_input_vad_measure(pcm, n, &rms, &peak);
    if (rms > vad->max_rms) vad->max_rms = rms;
    if (peak > vad->max_peak) vad->max_peak = peak;
    const bool hit = (rms >= vad->rms_thresh) || (peak >= vad->peak_thresh);

    if (hit || vad->hangover_rem > 0u) {
        if (vad->preroll_count > 0u) {
            const uint8_t start = (uint8_t)((vad->preroll_head + VOICE_VAD_PREROLL_SLOTS -
                                             vad->preroll_count) % VOICE_VAD_PREROLL_SLOTS);
            for (uint8_t i = 0; i < vad->preroll_count; ++i) {
                const uint8_t idx = (uint8_t)((start + i) % VOICE_VAD_PREROLL_SLOTS);
                const uint16_t slen = vad->preroll_len[idx];
                if (slen > 0u) {
                    if (emit) (void)emit(vad->preroll_buf[idx], slen, user_ctx);
                    vad->active_chunks++;
                    vad->active_samples += slen;
                }
            }
            vad->preroll_count = 0;
            vad->preroll_head  = 0;
        }
        if (emit) (void)emit(pcm, n, user_ctx);
        vad->active_chunks++;
        vad->active_samples += (uint32_t)n;

        if (hit) {
            vad->hangover_rem = vad->hangover_samples_max;
        } else {
            vad->hangover_rem = (vad->hangover_rem > (uint32_t)n)
                                    ? (vad->hangover_rem - (uint32_t)n)
                                    : 0u;
        }
        return true;
    }

    if (n <= VOICE_VAD_FRAME_SAMPLES) {
        const uint8_t slot = vad->preroll_head;
        if (vad->preroll_count >= VOICE_VAD_PREROLL_SLOTS) {
            vad->dropped_chunks++;
            vad->dropped_samples += vad->preroll_len[slot];
        } else {
            vad->preroll_count++;
        }
        memcpy(vad->preroll_buf[slot], pcm, n * sizeof(int16_t));
        vad->preroll_len[slot] = (uint16_t)n;
        vad->preroll_head = (uint8_t)((slot + 1u) % VOICE_VAD_PREROLL_SLOTS);
    } else {
        vad->dropped_chunks++;
        vad->dropped_samples += (uint32_t)n;
    }
    return false;
}

void voice_input_vad_flush_end(voice_vad_t* vad) {
    if (!vad) return;
    if (vad->preroll_count > 0u) {
        const uint8_t start = (uint8_t)((vad->preroll_head + VOICE_VAD_PREROLL_SLOTS -
                                         vad->preroll_count) % VOICE_VAD_PREROLL_SLOTS);
        for (uint8_t i = 0; i < vad->preroll_count; ++i) {
            const uint8_t idx = (uint8_t)((start + i) % VOICE_VAD_PREROLL_SLOTS);
            if (vad->preroll_len[idx] > 0u) {
                vad->dropped_chunks++;
                vad->dropped_samples += vad->preroll_len[idx];
            }
        }
        vad->preroll_count = 0;
        vad->preroll_head  = 0;
    }
}
