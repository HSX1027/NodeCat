/**
 * @file audio_output.h
 * @brief 把"播放器状态机 + MP3 解码器 + PCM 下行"接成一条可用的业务对象。
 *
 * 分层（每层都可独立验证）：
 *   audio_player_core  ← 纯逻辑状态机（67 项宿主测试）
 *   mp3_decoder        ← minimp3 适配（29 项宿主端到端测试，含真实 MP3）
 *   audio_output（本文件） ← 把上面两者接到 `audio_stream`（HSPI → PICO A2DP）
 *
 * 下行实现固定为 `audio_stream.write_some()`（块大小 2032 B，与 HSPI 满载约定一致）。
 * 本对象支持跨核线程安全访问（Core 1 `cpet_audio` 推流 + Core 0 UI/REPL 控制），
 * 并维护短临界区快照供 Core 0 `music_sync_ui()` 实时读取。
 */
#ifndef AUDIO_OUTPUT_H
#define AUDIO_OUTPUT_H

#include "audio_player_core.h"
#include "mp3_decoder.h"
#include "wav_decoder.h"

namespace audioplay {

class AudioOutput {
public:
  struct Snapshot {
    State    state          = State::IDLE;
    Err      last_err       = Err::OK;
    uint32_t bytes_sent     = 0;
    uint32_t played_ms      = 0;
    uint8_t  remote_fill    = 255;
    uint8_t  vol_pct        = 75;
    bool     file_open      = false;
    uint16_t bitrate_kbps   = 0;
    uint32_t skipped_prefix = 0;
    char     path[280]      = {0};
  };

  /** 初始化（绑定解码器与下行）。幂等。 */
  void begin();

  /** 绑定音频任务唤醒信号量（SemaphoreHandle_t，play/resume 时即时唤醒 Core 1） */
  void attach_wake_sem(void* sem) { wake_sem_ = sem; }

  /** 是否已就绪（begin 成功） */
  bool ready() const { return ready_; }

  /** 播放一首（路径须在 TF 卡媒体目录内，例如 /sdcard/media/music/001_a.mp3） */
  Err play(const char* path);

  /** 暂停 / 恢复 / 停止 */
  Err pause();
  Err resume();
  Err stop();

  /**
   * @brief 周期驱动（Core 1 `cpet_audio` 任务调用）。会：
   *   ① 使用已更新的远端 A2DP 缓冲水位
   *   ② 推进播放状态机（单块解码 + 非阻塞下行）
   */
  void tick();

  /** 由遥测更新远端缓冲水位（0-100；未知传 255） */
  void set_remote_fill(uint8_t pct);

  /** 设置/读取软件音量百分比（0..100，立刻作用于后续下行 PCM，不改 PICO 协议） */
  void set_volume(uint8_t pct);
  uint8_t volume() const;

  /** 将 0..100% 音量映射为感知平方曲线 Q15 增益（0..32768） */
  static uint16_t volume_to_gain_q15(uint8_t pct);

  /** 对 16-bit PCM 做 Q15 定点缩放并饱和钳位 [-32768, 32767] */
  static void scale_pcm_q15(const int16_t* in, int16_t* out,
                            size_t samples, uint16_t gain_q15);

  /** 线程安全读取完整状态快照（不等待解码/HSPI 互斥锁，绝不阻塞 UI） */
  void get_snapshot(Snapshot* out) const;
  bool has_open_file() const;

  State   state() const;
  Err     last_err() const;
  uint32_t bytes_sent() const;
  const char* current() const { return snap_.path; }
  uint8_t remote_fill() const;
  /** 上次解码器给出的可读原因（选解码器后立刻可取；成功时为空串） */
  const char* decoder_reason() const { return dec_reason_; }

  /** 当前曲目已播时长（毫秒，按已下行 PCM 估算；44.1k/16bit/立体声） */
  uint32_t played_ms() const;

private:
  void ensure_locks_();
  void lock_();
  void unlock_();
  void sync_snapshot_locked_();
  void signal_wake_();

  /* ── v0.8.90：按扩展名选解码器 ────────────────────────────────────────
   * 🔴 为什么需要"选择"：`Player::bind()` 只接**一个**解码器，而
   *    `Mp3Decoder` 只认 MP3。`.wav` 在 v0.8.89 有了头解析器、
   *    却**没有任何地方会用它** —— 正是本项目反复修的那类"孤岛模块"。
   *
   * ⚠️ 选择在 `play()` 里做、**每次播放重新 bind**，因为 `bind()` 不会重开
   *    当前曲目（pause/resume 也不经过解码器），所以重绑是安全的。
   *
   * ⚠️ 认不出扩展名时用的是 `NullDecoder`（永远打不开）而不是 MP3：
   *    让 MP3 解码器去啃一个 `.flac` 会给出"解码错误"，
   *    而真正的原因是"这个格式没有解码器"。**错误的诊断比没有诊断更糟。** */
  Mp3Decoder  dec_mp3_;
  WavDecoder  dec_wav_;
  NullDecoder dec_none_;
  IAudioDecoder* bound_ = nullptr;   /* 当前 bind 的是哪个（诊断用） */
  Player      player_;
  bool        ready_ = false;
  uint8_t     vol_pct_ = 75;
  uint8_t     remote_fill_ = 255;   /* 未知，避免误触发流控 */
  char        dec_reason_[192] = {0};
  void*       mux_ = nullptr;       /* SemaphoreHandle_t 保护控制与解码 */
  void*       wake_sem_ = nullptr;  /* SemaphoreHandle_t 唤醒音频任务 */
  Snapshot    snap_;                /* 供 Core 0 短临界区读取的镜像快照 */
};

extern AudioOutput audio_out;

}  /* namespace audioplay */

#endif  /* AUDIO_OUTPUT_H */
