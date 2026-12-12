/**
 * @file wav_decoder.h
 * @brief 设备侧 WAV 解码器 —— 实现 `audioplay::IAudioDecoder`。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 职责边界：它是**直通器**，不是"解码器"
 * ══════════════════════════════════════════════════════════════════════════
 * WAV 里的 PCM **本来就是 PCM** —— 这个类做的只有三件事：
 *   ① 用 `wav_parse` 解析 RIFF 头，定位 `data` 块；
 *   ② **用 `wav_check_playable` 核对 A2DP 契约**（44.1k/16bit/1 或 2 声道）；
 *   ③ 把 `data` 里的字节**原样**分块送出去。
 *
 * ⚠️ **不做重采样、不做位深转换、不做声道下混。** 见 `wav_check_playable` 的说明：
 *    不检查的后果**不是报错，而是"听起来不对"**（8kHz 按 44.1kHz 送 = 慢 5.5 倍），
 *    而做一半的转换会把"明显不对"变成"稍有瑕疵"，反而更难发现。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * ⚠️ 本类**没有宿主用例**，这条如实记账
 * ══════════════════════════════════════════════════════════════════════════
 * 它依赖 `FILE*`（与 `Mp3Decoder` 一样）。本项目对这类适配器的既定做法是：
 * **把策略抽成纯函数、由宿主测试覆盖策略**（`wav_parse` / `wav_check_playable`
 * 已有 58 项），而适配器本身**只做搬运**，真机验证。
 *
 * ⚠️ 但我**不**因为"策略测过了"就声称这个类是对的 ——
 *    搬运本身也可能错（偏移、分块边界、EOF）。
 *    下面每个搬运点都注释了**期望行为**，以便真机时逐条核对。
 */
#ifndef WAV_DECODER_H
#define WAV_DECODER_H

#include "audio_player_core.h"
#include "wav_parse.h"

namespace audioplay {

class WavDecoder : public IAudioDecoder {
public:
  /** 单次搬运的字节上限（与 `PCM_CHUNK` 对齐，避免二次分块）。 */
  static constexpr size_t CHUNK_MAX = 4096;

  bool open(const char* path) override;
  int  decode_frame(uint8_t* out, size_t cap, size_t* out_len) override;
  int  channels() const override { return ch_; }
  int  sample_rate() const override { return hz_; }
  void close() override;
  bool is_open() const { return fp_ != nullptr; }

  /** 头解析结果（诊断用；`open` 成功后有效） */
  const wav_info_t& info() const { return info_; }
  /** 上次 `open`/`decode_frame` 的失败原因（可读；成功时为空串） */
  const char* last_reason() const override { return reason_; }
  /** 已送出的 PCM 字节数 */
  uint32_t bytes_out() const { return sent_; }

private:
  void*   fp_ = nullptr;                /* FILE*（避免在头文件引入 stdio）*/
  wav_info_t info_;
  char    reason_[192] = {0};

  size_t  data_left_ = 0;               /* data 块还剩多少字节 */
  uint32_t sent_ = 0;
  int     ch_ = 0, hz_ = 0;
  bool    src_mono_ = false;            /* 源是单声道 ⇒ 送出时要复制 */

  /* 单声道 -> 立体声的复制缓冲。
   * ⚠️ 上限按"一次搬运"算，不是按整曲：CHUNK_MAX 字节的立体声 =
   *    CHUNK_MAX/4 帧 => 单声道源需要读 CHUNK_MAX/4 * 2 字节。 */
  uint8_t mono_buf_[CHUNK_MAX / 4 * 2];
};

}  /* namespace audioplay */

#endif /* WAV_DECODER_H */
