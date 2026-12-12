#ifndef AUDIO_STREAM_H
#define AUDIO_STREAM_H

/**
 * @file audio_stream.h
 * @brief S3 音频流 (解码器 -> PCM -> HSPI WRITE_A2DP, 带流控)。
 *
 * 生产者侧: 依据 PICO 上报的 A2DP 缓冲水位 (遥测 a2dp_buf_pct) 调速, 防欠载/溢出。
 * 名义速率: 44.1kHz × 16bit × 2ch = 1411200 B/s。应在独立音频任务中调用 (阻塞式)。
 */

#include <stdint.h>
#include <stddef.h>

class AudioStream {
public:
  void begin();

  /* 推送一段 PCM 到网关 (分块 + 非阻塞流控)：返回本次实际发出的字节数 (0..len)。
   * 遇 remote_fill_ > 70 背压或 HSPI 失败立即停下返回已发字节，绝不死等。 */
  size_t write_some(const uint8_t* pcm, size_t len);

  /* 推送整段 PCM 到网关 (分块 + 非阻塞流控)：全部发出返回 true，遇背压/失败立即返回 false。 */
  bool write(const uint8_t* pcm, size_t len);

  /* 主动探测一次远端 A2DP 缓冲水位（0 字节 WRITE_A2DP，用于 STALLED/滞回恢复），返回最新水位 */
  uint8_t poll_remote_fill();

  /* 由主循环遥测或 WRITE_A2DP 应答头 rh.param 更新远端 A2DP 缓冲水位 % (0-100) */
  void set_remote_fill(uint8_t pct) { remote_fill_ = pct; }
  uint8_t remote_fill() const { return remote_fill_; }

private:
  volatile uint8_t remote_fill_ = 50;
};

extern AudioStream audio_stream;

#endif /* AUDIO_STREAM_H */
