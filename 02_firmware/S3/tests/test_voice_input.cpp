/**
 * @file test_voice_input.cpp
 * @brief 宿主单测：KEY2 按住说话状态机、48k→16k 降混、WAV 头封装、ASR 解析与蓝牙 A2DP TTS 铁律（T93）
 */

#include <stdio.h>
#include <string.h>
#include "voice_input.h"
#include "wav_parse.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

int main(void) {
    voice_input_ctx_t ctx;
    voice_input_init(&ctx);

    /* 1. 短于 400ms 的误触松开被拦截，不浪费云端 ASR 请求 */
    CHECK(voice_input_poll_key2(&ctx, true, 1000) == VOICE_STATE_RECORDING, "按下 KEY2 开始录音");
    CHECK(voice_input_poll_key2(&ctx, false, 1250) == VOICE_STATE_ERR_TOO_SHORT, "250ms 松开判为 TOO_SHORT");

    /* 2. 正常按住 ≥400ms 松开进入 RECOGNIZING 并解析 SenseVoice JSON */
    CHECK(voice_input_poll_key2(&ctx, true, 2000) == VOICE_STATE_RECORDING, "再次按下 KEY2");
    CHECK(voice_input_poll_key2(&ctx, true, 3200) == VOICE_STATE_RECORDING, "持续按住 1.2s");
    CHECK(voice_input_poll_key2(&ctx, false, 3500) == VOICE_STATE_RECOGNIZING, "1.5s 松开进入 RECOGNIZING");

    const char* asr_resp = "{\"text\":\"  猫，帮我写个番茄钟 \"}";
    CHECK(voice_input_on_asr_json(&ctx, asr_resp, strlen(asr_resp)), "解析 ASR JSON 成功");
    CHECK(ctx.state == VOICE_STATE_DONE, "状态转为 VOICE_STATE_DONE");
    CHECK(strncmp(ctx.transcript, "猫，帮我写个番茄钟", strlen("猫，帮我写个番茄钟")) == 0,
          "提取出识别文本并去除前导空格");

    /* 3. 48kHz 立体声 -> 16kHz 单声道 3:1 降采样与峰值提取 */
    int16_t stereo_48k[12] = {
        1000, 1000,  2000, 2000,  3000, 3000,   /* 第 0 组均值 = 2000 */
        -600, -600,  -600, -600,  -600, -600    /* 第 1 组均值 = -600 */
    };
    int16_t mono_16k[4] = {0};
    uint16_t peak = 0;
    size_t out_n = voice_input_downsample_48k_to_16k(stereo_48k, 6, mono_16k, 4, &peak);
    CHECK(out_n == 2, "6 帧 48k 立体声降采样为 2 个 16k 单声道样本");
    CHECK(mono_16k[0] == 2000 && mono_16k[1] == -600, "降混均值精确");
    CHECK(peak == 2000, "峰值振幅提取精确");

    /* 4. 生成的 44B WAV 头必须能被项目自带的 wav_parse 无缝解析通过 */
    uint8_t wav_buf[44 + 320];
    memset(wav_buf, 0, sizeof(wav_buf));
    CHECK(voice_input_write_wav_header(wav_buf, 320, 16000), "生成 44B WAV 头");
    wav_info_t wi;
    CHECK(wav_parse(wav_buf, sizeof(wav_buf), &wi) == WAV_OK, "wav_parse 校验通过");
    CHECK(wi.sample_rate == 16000 && wi.channels == 1 && wi.bits == 16 && wi.data_bytes == 320,
          "WAV 头参数 16kHz/单声道/16-bit/320B 完全吻合");

    /* 5. 硬件边界铁律：未连接蓝牙 A2DP 耳机时严禁触发 TTS */
    CHECK(!voice_input_can_play_tts(true, false, "人，早上好"), "未连蓝牙 A2DP 时禁止 TTS");
    CHECK(!voice_input_can_play_tts(false, true, "人，早上好"), "TTS 开关关闭时禁止 TTS");
    CHECK(!voice_input_can_play_tts(true, true, "   "), "空文本禁止 TTS");
    CHECK(voice_input_can_play_tts(true, true, "人，早上好"), "已连蓝牙 A2DP 且开启 TTS 时允许合成播报");

    /* 6. 轻量级 RMS 能量 VAD（静噪丢弃 + 80ms 字头预卷 + 400ms 拖尾滞后） */
    static voice_vad_t vad;
    voice_input_vad_init(&vad, VOICE_VAD_DEFAULT_RMS_TH,
                         VOICE_VAD_DEFAULT_PEAK_TH, VOICE_VAD_DEFAULT_HANG_MS);
    struct VadRec { uint32_t emitted_chunks; int16_t first_sample; int16_t last_sample; } rec = {0, 0, 0};
    auto on_emit = [](const int16_t* pcm, size_t n, void* ctx) -> bool {
        VadRec* r = (VadRec*)ctx;
        if (r->emitted_chunks == 0 && n > 0) r->first_sample = pcm[0];
        if (n > 0) r->last_sample = pcm[n - 1];
        r->emitted_chunks++;
        return true;
    };
    static int16_t quiet[VOICE_VAD_FRAME_SAMPLES];
    static int16_t speech[VOICE_VAD_FRAME_SAMPLES];
    for (size_t i = 0; i < VOICE_VAD_FRAME_SAMPLES; ++i) {
        quiet[i] = (i % 2 == 0) ? 24 : -24;   /* 模拟板 1 静音底噪 rms=24 */
        speech[i] = (i % 2 == 0) ? 450 : -450;
    }
    /* 先送 5 帧底噪（前 3 帧被挤出 2 帧预卷缓冲，2 帧留在预卷里） */
    for (int i = 0; i < 5; ++i) {
        quiet[0] = (int16_t)(10 + i);
        CHECK(!voice_input_vad_process(&vad, quiet, VOICE_VAD_FRAME_SAMPLES, on_emit, &rec),
              "静音底噪不触发直接下行");
    }
    CHECK(rec.emitted_chunks == 0 && vad.dropped_chunks == 3, "5 帧静音丢弃前 3 帧、保留 2 帧预卷");
    /* 突然出现人声 -> 必须先补吐 2 帧预卷字头再吐人声帧 */
    CHECK(voice_input_vad_process(&vad, speech, VOICE_VAD_FRAME_SAMPLES, on_emit, &rec),
          "人声帧触发 VAD");
    CHECK(rec.emitted_chunks == 3 && rec.first_sample == 13, "触发时先补吐 2 帧预卷字头");
    /* 停声后 10 帧 (400ms) 在拖尾滞后期内应继续保留 */
    quiet[0] = 24;
    for (int i = 0; i < 10; ++i) {
        CHECK(voice_input_vad_process(&vad, quiet, VOICE_VAD_FRAME_SAMPLES, on_emit, &rec),
              "400ms 拖尾期内保留字尾静音");
    }
    /* 第 11 帧超拖尾期恢复静默，进预卷 */
    CHECK(!voice_input_vad_process(&vad, quiet, VOICE_VAD_FRAME_SAMPLES, on_emit, &rec),
          "超出 400ms 拖尾期后重新静默拦截");
    voice_input_vad_flush_end(&vad);
    CHECK(vad.active_chunks == 13 && vad.dropped_chunks == 4, "VAD active/dropped 统计精确");

    /* 7. 直流偏置 + 板 1 静音室底噪 (pcm peak=186 rms=34) 必须稳态丢弃、不得常开 */
    {
        voice_vad_t qvad;
        voice_input_vad_init(&qvad, VOICE_VAD_DEFAULT_RMS_TH,
                             VOICE_VAD_DEFAULT_PEAK_TH, VOICE_VAD_DEFAULT_HANG_MS);
        struct QRec { uint32_t emitted; } qrec = {0};
        auto q_emit = [](const int16_t* pcm, size_t n, void* ctx) -> bool {
            (void)pcm; (void)n;
            ((QRec*)ctx)->emitted++;
            return true;
        };
        /* 纯直流偏置 +60 应被去直流，AC rms=0, peak=0 */
        int16_t dc_bias[VOICE_VAD_FRAME_SAMPLES];
        for (size_t i = 0; i < VOICE_VAD_FRAME_SAMPLES; ++i) dc_bias[i] = 60;
        uint16_t m_rms = 999, m_peak = 999;
        voice_input_vad_measure(dc_bias, VOICE_VAD_FRAME_SAMPLES, &m_rms, &m_peak);
        CHECK(m_rms == 0 && m_peak == 0, "纯直流偏置帧经去直流后 AC rms=0, peak=0");

        /* 模拟板 1 静音室：DC=+40 叠加 ±34 锯齿底噪与偶发 ±146 毛刺 (raw peak=186, rms~34..52) */
        int16_t room_noise[VOICE_VAD_FRAME_SAMPLES];
        for (int f = 0; f < 30; ++f) {
            for (size_t i = 0; i < VOICE_VAD_FRAME_SAMPLES; ++i) {
                int16_t ac = (int16_t)(((i & 1u) ? 34 : -34));
                if (i == 100 && (f % 5 == 0)) ac = 146; /* 峰值 40+146=186，与实测对齐 */
                room_noise[i] = (int16_t)(40 + ac);
            }
            CHECK(!voice_input_vad_process(&qvad, room_noise, VOICE_VAD_FRAME_SAMPLES, q_emit, &qrec),
                  "板 1 静音室带 DC 偏置底噪不误触发 VAD");
        }
        voice_input_vad_flush_end(&qvad);
        CHECK(qrec.emitted == 0 && qvad.active_chunks == 0 && qvad.dropped_chunks == 30 &&
              qvad.max_rms < VOICE_VAD_DEFAULT_RMS_TH && qvad.max_peak < VOICE_VAD_DEFAULT_PEAK_TH,
              "30 帧静音室底噪 active=0 且 flush_end 后全部 30 帧丢弃");
    }

    printf("    PASS **KEY2 语音对讲、48k->16k 降采样与仅限蓝牙 A2DP 播报闸门全部通过**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
