/**
 * @file audio_player_core.h
 * @brief 音频播放**状态机**（纯逻辑，无 ESP / 无蓝牙 / 无文件系统依赖）。
 *
 * 为什么这样设计（沿用本项目对 media_download_core / boot_select_core 的做法）：
 *   播放 = 解码器 + PCM 下行 + 文件读取 + 状态流转。其中**只有状态流转是策略**，
 *   其余都是平台相关的 I/O。把策略抽成纯逻辑，就能在 PC 上把"播放"这件事
 *   穷举测试（暂停/恢复/停止/换曲/文件损坏/缓冲不足/N 次重复…），
 *   而不必依赖真机、耳机或蓝牙。
 *
 * 链路（真机）：
 *   TF 卡 MP3 → IAudioDecoder(逐帧解码) → PCM → 分块 → audio_stream.write()
 *              → HSPI WRITE_A2DP → PICO 环形缓冲 → SBC → 蓝牙耳机
 *
 * 关键设计约束（来自真机链路）：
 *   1. **PCM 分块必须为 2032 B** —— 精确对齐 `HSPI_MTU(2048) - 16B header = 2032 B`，
 *      1 块恰好对应 1 次零浪费满载 `HSPI_CMD_WRITE_A2DP` 事务（消除 16B 尾包腰斩）。
 *   2. **流控**：PICO 会通过遥测上报 `a2dp_buf_pct`；主脑据此决定"继续喂/先歇"。
 *      本状态机把该决策显式化（`stalled` 状态），避免把蓝牙缓冲灌爆。
 *   3. **失败关闭**：解码出错或文件读完都必须落到确定状态，不能卡在 PLAYING。
 */
#ifndef AUDIO_PLAYER_CORE_H
#define AUDIO_PLAYER_CORE_H

#include <stdint.h>
#include <stddef.h>

namespace audioplay {

/* 与真机链路严格一致的音频参数（不可随意改：PICO 侧按此初始化 A2DP） */
static constexpr int SAMPLE_RATE = 44100;
static constexpr int CHANNELS    = 2;
static constexpr int BITS        = 16;
static constexpr size_t PCM_CHUNK = 2032;   /* 单次下行块（与 HSPI 满载载荷 2032 B 精确对齐） */

/* 缓冲水位阈值（PICO 上报的 a2dp_buf_pct，0-100）
 *   ≥ HIGH  ⇒ 远端快满，主脑暂停喂数据（避免灌爆蓝牙缓冲）
 *   ≤ LOW   ⇒ 远端有空间，恢复喂数据 */
static constexpr uint8_t FILL_HIGH = 85;
static constexpr uint8_t FILL_LOW  = 40;

enum class State : uint8_t {
  IDLE = 0,      /* 未加载任何曲目 */
  READY,         /* 已打开曲目，等 PLAY */
  PLAYING,       /* 正在解码并下行 */
  PAUSED,        /* 用户暂停（保留解码进度） */
  STALLED,       /* 因远端缓冲高水位而暂停喂数据（自动恢复） */
  FINISHED,      /* 正常播完 */
  FAILED         /* 解码/IO 出错，或格式不支持 */
};

enum class Err : uint8_t {
  OK = 0,
  ERR_STATE,        /* 状态不允许该操作 */
  ERR_OPEN,         /* 打开曲目失败 */
  ERR_FORMAT,       /* 解码器不认（非 MP3 / 损坏） */
  ERR_DECODE,       /* 解码中出错 */
  ERR_SINK          /* 下行失败（HSPI/蓝牙不可达） */
};

const char* state_name(State s);
const char* err_name(Err e);

/* ─────────────── 解码器抽象 ───────────────
 * 真机由 minimp3 实现；宿主测试用假解码器（可控帧数/可控错误）。
 * 这样状态机能被 100% 覆盖，而解码正确性由第三方库与其自身测试保证。 */
class IAudioDecoder {
public:
  virtual ~IAudioDecoder() = default;

  /** 打开（给的是文件路径；实现方可自行读取头部）。返回 false = 打不开/不认。 */
  virtual bool open(const char* path) = 0;

  /**
   * @brief 解出下一帧 PCM。
   * @param out      输出缓冲
   * @param cap      缓冲容量（字节）
   * @param out_len  实际写入字节数（0 = 本帧无输出，可再调）
   * @return  1 = 成功；0 = 文件结束；-1 = 解码错误
   */
  virtual int decode_frame(uint8_t* out, size_t cap, size_t* out_len) = 0;

  /** 声道数（用于判断是否需要重采样/单声道转立体声） */
  virtual int channels() const = 0;

  /** 采样率 */
  virtual int sample_rate() const = 0;

  virtual void close() = 0;

  /**
   * v0.8.90: human-readable reason for the last failure (default "" = nothing to say).
   *
   * WHY THIS BELONGS IN THE INTERFACE. A .wav can fail to open for many
   * different reasons -- wrong sample rate, wrong bit depth, not linear PCM, a
   * broken header -- and all of them surface as the same Err::ERR_DECODE. The
   * user then reads "decode failed" and has no idea what to change. The most
   * typical real shape is an 8 kHz mono file sent at 44.1 kHz, which plays 5.5x
   * too slow and sounds like a corrupt file, while the actual cause is the
   * sample rate.
   *
   * The default returns an empty string, so existing decoders need no change
   * (minimp3 does not report a reason today).
   */
  virtual const char* last_reason() const { return ""; }
};

/**
 * v0.8.90: a decoder that refuses everything, used when the file extension
 * matches no decoder this firmware has.
 *
 * WHY NOT FALL BACK TO MP3. Handing a .flac to the MP3 decoder produces a
 * decode error, which points the user at a corrupt file. The real situation is
 * that this format has no decoder at all. A wrong diagnosis is worse than no
 * diagnosis, so the null decoder says exactly that.
 */
class NullDecoder : public IAudioDecoder {
public:
  bool open(const char*) override { return false; }
  int  decode_frame(uint8_t*, size_t, size_t* out_len) override {
    if (out_len) *out_len = 0;
    return 0;
  }
  int  channels() const override { return 0; }
  int  sample_rate() const override { return 0; }
  void close() override {}
  const char* last_reason() const override {
    return "this file extension has no decoder in this firmware";
  }
};

/* ─────────────── 下行（PCM 送出）─────────────────
 * 真机实现 = audio_stream.write()；
 * 宿主测试实现 = 记录写入量并可模拟"下行失败"。 */
class IPcmSink {
public:
  virtual ~IPcmSink() = default;
  /** @return 实际写入字节数（< len 视为失败/背压） */
  virtual size_t write(const uint8_t* pcm, size_t len) = 0;
};

/* ─────────────── 播放器 ─────────────── */
class Player {
public:
  /** 绑定解码器与下行；二者生命周期由调用方持有（本类不 delete）。 */
  void bind(IAudioDecoder* dec, IPcmSink* sink);

  /** 用户动作：加载曲目（会关闭上一首） */
  Err load(const char* path);

  /** 用户动作：开始/恢复播放 */
  Err play();

  /** 用户动作：暂停 */
  Err pause();

  /** 用户动作：停止（停止播放并卸载曲目） */
  Err stop();

  /**
   * @brief 推进播放（**必须被周期性调用**，例如主循环 10ms 一次）。
   * @param remote_fill_pct PICO 上报的 A2DP 缓冲水位（0-100）；未知传 255
   * @return 本次实际下行到 sink 的字节数（0 = 没喂）
   */
  size_t tick(uint8_t remote_fill_pct);

  State state() const { return st_; }
  Err   last_err() const { return err_; }

  /* 统计（供 UI/遥测/测试断言） */
  uint32_t frames_decoded() const { return frames_; }
  uint32_t bytes_sent() const { return sent_; }
  uint32_t bytes_pcm() const { return pcm_bytes_; }   /* 解出的总 PCM 字节 */

  /** 当前曲目路径（未加载时为空串） */
  const char* path() const { return path_; }

  /* ── 供测试观察的内部计数 ── */
  uint32_t stall_events() const { return stalls_; }
  uint32_t underrun_events() const { return underruns_; }

private:
  IAudioDecoder* dec_  = nullptr;
  IPcmSink*      sink_ = nullptr;
  State st_  = State::IDLE;
  Err   err_ = Err::OK;

  char     path_[280] = {0};
  uint8_t  pcm_[PCM_CHUNK];
  size_t   pcm_len_ = 0;      /* pcm_ 中待送出的字节数 */
  size_t   pcm_off_ = 0;      /* 已送出的偏移 */

  uint32_t frames_    = 0;
  uint32_t sent_      = 0;
  uint32_t pcm_bytes_ = 0;
  uint32_t stalls_    = 0;
  uint32_t underruns_ = 0;

  bool fill_high_latched_ = false;

  /* 取下一帧填满 pcm_；返回 false 表示本轮无数据（EOF 或错误已置状态） */
  bool refill_();
  void fail(Err e);
};

}  /* namespace audioplay */

#endif  /* AUDIO_PLAYER_CORE_H */
