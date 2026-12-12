#ifndef CPET_VOICE_INPUT_H
#define CPET_VOICE_INPUT_H

/**
 * @file voice_input.h
 * @brief 按住 KEY2 语音对讲 (Push-to-Talk) 状态机、48k→16k 降采样、WAV 封装与蓝牙 A2DP TTS 闸门
 *
 * 硬件边界铁律：
 *   - 整板无任何本地功放或扬声器（`beep` 实为震动马达），音频输入来自 S3 侧 ES7210 双麦阵列，
 *     音频输出**唯一通路**是 S3 → HSPI → PICO → 蓝牙 A2DP 耳机。
 *   - 因此：
 *       1. 语音输入（ASR）：用户按住 `KEY2` 说话，S3 采集 48kHz 双声道并实时 3:1 降采样为
 *          16kHz 16-bit 单声道 PCM 存入 PSRAM，松开 `KEY2`（且时长 ≥400ms）后封装 44B WAV 头，
 *          经 PICO 网关调用云端 SenseVoice ASR 转成文字进入对话流。
 *       2. 语音输出（TTS）：仅当 `tts_enabled == true` **且** `a2dp_connected == true` 时才发起
 *          CosyVoice TTS 合成并推送到蓝牙耳机；未连蓝牙耳机时仅在屏幕气泡显示文字 + 表情震动，
 *          绝不空跑合成或假装有喇叭外放。
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VOICE_SAMPLE_RATE_HZ     16000u
#define VOICE_MIN_DURATION_MS    400u
#define VOICE_MAX_DURATION_MS    15000u
#define VOICE_WAV_HEADER_BYTES   44u
#define VOICE_TEXT_MAX           160u

typedef enum {
    VOICE_STATE_IDLE = 0,
    VOICE_STATE_RECORDING,
    VOICE_STATE_RECOGNIZING,
    VOICE_STATE_DONE,
    VOICE_STATE_ERR_TOO_SHORT,
    VOICE_STATE_ERR_NET
} voice_state_t;

typedef struct {
    voice_state_t state;
    uint32_t      start_ms;
    uint32_t      duration_ms;
    uint32_t      pcm_bytes;
    uint16_t      last_peak;
    char          transcript[VOICE_TEXT_MAX];
} voice_input_ctx_t;

/** 初始化语音对讲上下文 */
void voice_input_init(voice_input_ctx_t* ctx);

/**
 * @brief 处理 KEY2 按下/松开边沿与超时保护。
 * @param key2_down 当前 KEY2 是否处于按下状态
 * @param now_ms    当前毫秒时间戳
 * @return 状态机当前状态
 */
voice_state_t voice_input_poll_key2(voice_input_ctx_t* ctx, bool key2_down, uint32_t now_ms);

/**
 * @brief 将 ES7210 采集到的 48kHz 双声道 16-bit PCM 实时 3:1 降混为 16kHz 单声道 16-bit PCM。
 * @return 实际产出的 16kHz 单声道样本数
 */
size_t voice_input_downsample_48k_to_16k(const int16_t* stereo_48k, size_t stereo_frames,
                                         int16_t* out_mono_16k, size_t max_out_samples,
                                         uint16_t* out_peak);

/** 生成标准 44 字节 16kHz 16-bit 单声道 RIFF/WAVE 头 */
bool voice_input_write_wav_header(uint8_t hdr[VOICE_WAV_HEADER_BYTES],
                                  uint32_t pcm_data_bytes,
                                  uint32_t sample_rate_hz);

/** 解析云端 SenseVoice / OpenAI 兼容 ASR 返回的 JSON (`{"text":"..."}`) 并更新状态机 */
bool voice_input_on_asr_json(voice_input_ctx_t* ctx, const char* json, size_t len);

/**
 * @brief 蓝牙 A2DP 语音合成（TTS）唯一准入闸门：
 *        仅当 `tts_enabled && a2dp_connected && text 非空` 时返回 true（严禁本地喇叭假想）。
 */
bool voice_input_can_play_tts(bool tts_enabled, bool a2dp_connected, const char* text);

/* ── 轻量级 RMS 能量 VAD 门控（含前滚预卷与拖尾滞后，防吞字头字尾） ── */
#define VOICE_VAD_FRAME_SAMPLES   640u  /* 40ms @ 16kHz */
#define VOICE_VAD_PREROLL_SLOTS   2u    /* 80ms 前滚预卷，保字头 */
/* 板 1 静音室实测 pcm peak=186 rms=34（含 DC 偏置）：去直流后设 rms_th=70 (~+6dB 余量)、peak_th=450 稳态拒止底噪 */
#define VOICE_VAD_DEFAULT_RMS_TH  70u
#define VOICE_VAD_DEFAULT_PEAK_TH 450u
#define VOICE_VAD_DEFAULT_HANG_MS 400u  /* 400ms 拖尾滞后，保轻声与字尾 */

typedef bool (*voice_vad_emit_fn)(const int16_t* pcm, size_t n, void* user_ctx);

typedef struct {
    uint16_t rms_thresh;
    uint16_t peak_thresh;
    uint32_t hangover_samples_max;
    uint32_t hangover_rem;
    uint32_t active_chunks;
    uint32_t dropped_chunks;
    uint32_t active_samples;
    uint32_t dropped_samples;
    uint16_t max_rms;
    uint16_t max_peak;
    uint8_t  preroll_count;
    uint8_t  preroll_head;
    uint16_t preroll_len[VOICE_VAD_PREROLL_SLOTS];
    int16_t  preroll_buf[VOICE_VAD_PREROLL_SLOTS][VOICE_VAD_FRAME_SAMPLES];
} voice_vad_t;

void voice_input_vad_init(voice_vad_t* vad, uint16_t rms_thresh,
                          uint16_t peak_thresh, uint32_t hangover_ms);
void voice_input_vad_measure(const int16_t* pcm, size_t n,
                             uint16_t* out_rms, uint16_t* out_peak);
bool voice_input_vad_process(voice_vad_t* vad, const int16_t* pcm, size_t n,
                             voice_vad_emit_fn emit, void* user_ctx);
void voice_input_vad_flush_end(voice_vad_t* vad);

#ifdef __cplusplus
}
#endif

#endif /* CPET_VOICE_INPUT_H */
