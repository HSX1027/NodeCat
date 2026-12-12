/**
 * @file mp3_decoder.h
 * @brief 设备侧 MP3 解码器（minimp3 适配）—— 实现 `audioplay::IAudioDecoder`。
 *
 * 职责边界：
 *   · 本类只负责"TF 卡上的 MP3 文件 → 交错 PCM(44.1k/16bit/立体声)"；
 *   · **播放策略不在这里** —— 状态机/流控在 `audio_player_core`（纯逻辑、67 项宿主测试）。
 *
 * 设计要点：
 *   1. **流式读取**：4 KB 文件缓冲，不把整曲读进内存（曲目可达 32 MB）；
 *   2. **声道归一**：minimp3 对单声道输出 1 声道，这里**复制成双声道**，
 *      以匹配 PICO 侧 A2DP（固定 44.1k/2ch/16bit，见 a2dp_source.h）；
 *   3. **帧大于请求**：MP3 单帧最大 1152×2 样本；若调用方缓冲不足，
 *      剩余部分留在内部 pending 缓冲，下次调用继续送出（不丢样本）；
 *   4. 解码器本体为第三方 **minimp3**（公共领域，见 third_party/minimp3/README.md）。
 */
#ifndef MP3_DECODER_H
#define MP3_DECODER_H

#include "audio_player_core.h"

namespace audioplay {

class Mp3Decoder : public IAudioDecoder {
public:
  /* 单帧上限：MPEG1 Layer3 = 144×320k/32k = 1440 B；留余量取 2 KB。 */
  static constexpr size_t FRAME_MAX   = 2048;
  static constexpr size_t PCM_PEND    = 1152 * 2 * 2;          /* 单帧最大立体声字节 */
  static constexpr size_t IO_BUF_SIZE = 8192;                  /* 8 KB stdio 读卡缓冲 */

  ~Mp3Decoder() override { close(); }
  bool open(const char* path) override;
  int  decode_frame(uint8_t* out, size_t cap, size_t* out_len) override;
  int  channels() const override { return CHANNELS; }         /* 归一为立体声 */
  int  sample_rate() const override { return hz_ > 0 ? hz_ : SAMPLE_RATE; }
  void close() override;
  bool is_open() const { return fp_ != nullptr; }

  /** 最近一次解码得到的真实声道数（诊断用；1 = 源是单声道，已被复制为立体声） */
  int source_channels() const { return src_ch_; }
  /** 最近一次解码得到的比特率（kbps） */
  int bitrate_kbps() const { return kbps_; }
  /** 是否已遇到文件尾 */
  bool eof() const { return eof_; }
  /** 跳过的前置字节数（ID3 标签 + 脏数据），诊断用 */
  uint32_t skipped_prefix() const { return skipped_; }
  /** 已成功解析的 MP3 帧数 */
  uint32_t frames_read() const { return frames_read_; }

private:
  void*    fp_ = nullptr;               /* FILE*（避免在头文件引入 stdio） */
  void*    dec_ = nullptr;              /* mp3dec_t* */
  void*    scratch_ = nullptr;          /* mp3dec_scratch_t*（~16 KB，优先 PSRAM，防音频任务爆栈） */
  char*    io_buf_ = nullptr;           /* 8 KB stdio 读卡缓冲（PSRAM/堆分配，close 释放） */
  int16_t  frame_[1152 * 2];            /* 单帧解码输出（交错） */
  uint8_t  fbuf_[FRAME_MAX];            /* **单帧**缓冲（按帧边界精准喂入） */
  size_t   frame_bytes_ = 0;            /* frame_ 中有效字节数 */
  size_t   frame_off_   = 0;            /* 已送出偏移 */
  bool     eof_         = false;
  uint32_t skipped_     = 0;
  uint32_t frames_read_ = 0;

  int hz_ = 0, src_ch_ = 0, kbps_ = 0;

  /* 跳到第一个 MP3 同步字（跳过 ID3v2/ID3v1/AP 标签与脏数据）。 */
  bool sync_to_frame_();
  /* 读满 4 字节头到 fbuf_；返回实际读到字节数 */
  size_t read_header_();
  /* 依头字节算整帧字节数；非法返回 0 */
  static size_t frame_size_of_(const uint8_t* h, int* hz, int* ch, int* kbps);
  /* 装满一整帧到 fbuf_（头 4 字节已在缓冲）；返回实际字节数 */
  size_t read_full_frame_(size_t declared);
  /* 解出 fbuf_ 中的一帧到 frame_；返回 1 成功、0 文件尾、-1 错误 */
  int  decode_one_frame_();
  /* 把 frame_ 的剩余部分写进 out */
  size_t drain_frame_(uint8_t* out, size_t cap, size_t* out_len);
};

}  /* namespace audioplay */

#endif  /* MP3_DECODER_H */
