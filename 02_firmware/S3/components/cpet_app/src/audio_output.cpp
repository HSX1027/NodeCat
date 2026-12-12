/**
 * @file audio_output.cpp
 * @brief 播放器 + 解码器 + PCM 下行 的业务接线。
 */
#include "audio_output.h"
#include "esp_attr.h"
#include <string.h>
#include <stdio.h>
#include "audio_stream.h"

#ifdef ESP_PLATFORM
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#define ALOG_I(fmt, ...) ESP_LOGI("AOUT", fmt, ##__VA_ARGS__)
#define ALOG_W(fmt, ...) ESP_LOGW("AOUT", fmt, ##__VA_ARGS__)
static portMUX_TYPE s_snap_mux = portMUX_INITIALIZER_UNLOCKED;
#else
#define ALOG_I(fmt, ...) do { (void)0; } while (0)
#define ALOG_W(fmt, ...) do { (void)0; } while (0)
#endif

namespace audioplay {

/* PCM 下行：把状态机产出的 PCM 交给既有 audio_stream（HSPI → PICO A2DP）。
 * 返回实际写入字节数 —— 不足即视为背压，状态机会下次重试。
 * 注意 audio_stream.write() 是**布尔**接口（内部已按 2048 B 分块并做流控），
 * 真=整块已下发，假=通道不可用（PICO 离线/未连耳机）。 */
struct StreamSink : public IPcmSink {
  uint8_t vol_pct = 75;
  uint8_t scaled[PCM_CHUNK] = {0};

  size_t write(const uint8_t* pcm, size_t len) override {
    if (!pcm || len == 0) return 0;
    const uint16_t gain_q15 = AudioOutput::volume_to_gain_q15(vol_pct);
    if (gain_q15 >= 32768u) {
      return audio_stream.write_some(pcm, len);
    }
    size_t off = 0;
    while (off < len) {
      size_t chunk = len - off;
      if (chunk > sizeof(scaled)) chunk = sizeof(scaled);
      const size_t samples = chunk / sizeof(int16_t);
      AudioOutput::scale_pcm_q15(reinterpret_cast<const int16_t*>(pcm + off),
                                 reinterpret_cast<int16_t*>(scaled),
                                 samples, gain_q15);
      if (chunk & 1u) {
        scaled[chunk - 1u] = 0;
      }
      const size_t sent = audio_stream.write_some(scaled, chunk);
      off += sent;
      if (sent < chunk) {
        break;
      }
    }
    return off;
  }
};

static StreamSink s_sink;

EXT_RAM_BSS_ATTR AudioOutput audio_out;   /* v0.9.1: see io_engine.cpp for the rationale */

uint16_t AudioOutput::volume_to_gain_q15(uint8_t pct) {
  if (pct == 0u) return 0u;
  if (pct >= 100u) return 32768u;
  /* 感知二次方曲线（gamma≈2）：(pct/100)^2 * 32768，1% 时保底 1 避免完全失声 */
  const uint32_t g = ((uint32_t)pct * (uint32_t)pct * 32768u) / 10000u;
  return (g == 0u) ? 1u : (uint16_t)g;
}

void AudioOutput::scale_pcm_q15(const int16_t* in, int16_t* out,
                                size_t samples, uint16_t gain_q15) {
  if (!in || !out || samples == 0) return;
  if (gain_q15 == 0u) {
    memset(out, 0, samples * sizeof(int16_t));
    return;
  }
  if (gain_q15 >= 32768u) {
    if (out != in) memcpy(out, in, samples * sizeof(int16_t));
    return;
  }
  for (size_t i = 0; i < samples; ++i) {
    int32_t v = ((int32_t)in[i] * (int32_t)gain_q15) >> 15;
    if (v > 32767) v = 32767;
    if (v < -32768) v = -32768;
    out[i] = (int16_t)v;
  }
}

void AudioOutput::ensure_locks_() {
#ifdef ESP_PLATFORM
  if (!mux_) {
    mux_ = (void*)xSemaphoreCreateMutex();
  }
#endif
}

void AudioOutput::lock_() {
#ifdef ESP_PLATFORM
  ensure_locks_();
  if (mux_) (void)xSemaphoreTake((SemaphoreHandle_t)mux_, portMAX_DELAY);
#endif
}

void AudioOutput::unlock_() {
#ifdef ESP_PLATFORM
  if (mux_) (void)xSemaphoreGive((SemaphoreHandle_t)mux_);
#endif
}

void AudioOutput::signal_wake_() {
#ifdef ESP_PLATFORM
  if (wake_sem_) (void)xSemaphoreGive((SemaphoreHandle_t)wake_sem_);
#endif
}

void AudioOutput::sync_snapshot_locked_() {
  Snapshot next;
  next.state       = player_.state();
  next.last_err    = player_.last_err();
  next.bytes_sent  = player_.bytes_sent();
  next.played_ms   = (uint32_t)(((uint64_t)next.bytes_sent * 1000ull) / (44100ull * 4ull));
  next.remote_fill = remote_fill_;
  next.vol_pct     = vol_pct_;
  next.file_open   = dec_mp3_.is_open() || dec_wav_.is_open();
  next.bitrate_kbps   = (bound_ == &dec_mp3_ && dec_mp3_.bitrate_kbps() > 0)
                            ? (uint16_t)dec_mp3_.bitrate_kbps()
                            : 0u;
  next.skipped_prefix = (bound_ == &dec_mp3_) ? dec_mp3_.skipped_prefix() : 0u;
  const char* p = player_.path();
  if (p && p[0]) {
    const size_t n = strnlen(p, sizeof(next.path) - 1);
    memcpy(next.path, p, n);
    next.path[n] = '\0';
  } else {
    next.path[0] = '\0';
  }
#ifdef ESP_PLATFORM
  taskENTER_CRITICAL(&s_snap_mux);
  snap_ = next;
  taskEXIT_CRITICAL(&s_snap_mux);
#else
  snap_ = next;
#endif
}

void AudioOutput::get_snapshot(Snapshot* out) const {
  if (!out) return;
#ifdef ESP_PLATFORM
  taskENTER_CRITICAL(&s_snap_mux);
  *out = snap_;
  taskEXIT_CRITICAL(&s_snap_mux);
#else
  *out = snap_;
#endif
}

bool AudioOutput::has_open_file() const {
  Snapshot s;
  get_snapshot(&s);
  return s.file_open;
}

State AudioOutput::state() const {
  Snapshot s;
  get_snapshot(&s);
  return s.state;
}

Err AudioOutput::last_err() const {
  Snapshot s;
  get_snapshot(&s);
  return s.last_err;
}

uint32_t AudioOutput::bytes_sent() const {
  Snapshot s;
  get_snapshot(&s);
  return s.bytes_sent;
}

uint8_t AudioOutput::remote_fill() const {
  Snapshot s;
  get_snapshot(&s);
  return s.remote_fill;
}

uint32_t AudioOutput::played_ms() const {
  Snapshot s;
  get_snapshot(&s);
  return s.played_ms;
}

uint8_t AudioOutput::volume() const {
  Snapshot s;
  get_snapshot(&s);
  return s.vol_pct;
}

void AudioOutput::set_volume(uint8_t pct) {
  if (pct > 100u) pct = 100u;
  lock_();
  vol_pct_ = pct;
  s_sink.vol_pct = pct;
  sync_snapshot_locked_();
  unlock_();
}

void AudioOutput::set_remote_fill(uint8_t pct) {
  lock_();
  remote_fill_ = pct;
  sync_snapshot_locked_();
  unlock_();
}

/** 取小写扩展名（含点）；没有扩展名返回空串。
 *
 * ⚠️ 大小写不敏感：`A.WAV` 与 `a.wav` 必须同判。文件系统里两种都存在，
 *    而"大写就打不开"会让人以为文件坏了。
 * ⚠️ 只认**最后一个点**：`my.song.v2.wav` 应当认成 `.wav`。 */
static void ext_of(const char* path, char* out, size_t cap) {
  out[0] = 0;
  if (!path || !cap) return;
  const char* dot = nullptr;
  for (const char* p = path; *p; ++p) {
    if (*p == '.') dot = p;
    /* 路径分隔符之后的点才算（`dir.v2/song` 不应把 `.v2/song` 当扩展名）*/
    if (*p == '/' || *p == '\\') dot = nullptr;
  }
  if (!dot) return;
  size_t i = 0;
  for (const char* p = dot; *p && i + 1 < cap; ++p) {
    char c = *p;
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    out[i++] = c;
  }
  out[i] = 0;
}

/** 按扩展名选解码器。返回 nullptr 表示没有匹配的（调用方用 NullDecoder）。
 *
 * ⚠️ 这是**纯函数**，但它是 `static`，宿主测不到 ——
 *    如实记账：选择逻辑本身**没有**宿主用例，只有真机与代码审阅。
 *    放行/拒绝**格式内容**的判据在 `wav_check_playable`（T59 有 58 项），
 *    那一层才是承重的；这一层只做"看到 .wav 就交给 WAV 解码器"。 */
static IAudioDecoder* pick_decoder(const char* path, Mp3Decoder& mp3, WavDecoder& wav) {
  char ext[16];
  ext_of(path, ext, sizeof(ext));
  if (strcmp(ext, ".mp3") == 0) return &mp3;
  if (strcmp(ext, ".wav") == 0) return &wav;
  return nullptr;
}

void AudioOutput::begin() {
  ensure_locks_();
  lock_();
  if (ready_) {
    sync_snapshot_locked_();
    unlock_();
    return;
  }
  /* ⚠️ 初始绑定只是一个占位；`play()` 每次都会按扩展名重绑。 */
  s_sink.vol_pct = vol_pct_;
  player_.bind(&dec_none_, &s_sink);
  bound_ = &dec_none_;
  ready_ = true;
  sync_snapshot_locked_();
  unlock_();
  ALOG_I("音频播放就绪（44.1kHz/立体声/16bit → A2DP, vol=%u%%）", (unsigned)vol_pct_);
}

Err AudioOutput::play(const char* path) {
  if (!ready_) begin();
  lock_();

  /* 🔴 v0.8.90：**先按扩展名选解码器，再 load**。
   *
   * ⚠️ 为什么必须在 `load()` **之前**：`load()` 会调用解码器的 `open()`，
   *    而在那之后换解码器就晚了 —— 曲目已经交给错的那个了。
   *
   * ⚠️ 认不出来时用 `NullDecoder`：它给出"这个扩展名在本固件里没有解码器"，
   *    而不是让 MP3 解码器去啃一个 `.flac` 然后报"解码错误"
   *    （**错误的诊断比没有诊断更糟**）。 */
  dec_mp3_.close();
  dec_wav_.close();
  IAudioDecoder* dec = pick_decoder(path, dec_mp3_, dec_wav_);
  if (!dec) dec = &dec_none_;
  player_.bind(dec, &s_sink);
  bound_ = dec;

  Err e = player_.load(path);
  if (e != Err::OK) {
    /* ⚠️ 把解码器给的原因带出来 —— 否则 `.wav` 的六种打不开原因
     *    全都表现为同一句"加载失败"，用户不知道该改什么。 */
    const char* why = dec->last_reason();
    snprintf(dec_reason_, sizeof(dec_reason_), "%s",
             (why && why[0]) ? why : "");
    sync_snapshot_locked_();
    unlock_();
    ALOG_W("加载失败：%s（%s）%s%s", path ? path : "(null)", err_name(e),
           dec_reason_[0] ? " -- " : "", dec_reason_);
    return e;
  }
  dec_reason_[0] = 0;
  e = player_.play();
  sync_snapshot_locked_();
  unlock_();
  if (e == Err::OK) {
    signal_wake_();
    ALOG_I("开始播放：%s", path);
  }
  return e;
}

Err AudioOutput::pause() {
  lock_();
  Err e = player_.pause();
  sync_snapshot_locked_();
  unlock_();
  return e;
}

Err AudioOutput::resume() {
  lock_();
  Err e = Err::ERR_STATE;
  if (player_.state() == State::PAUSED || player_.state() == State::READY) {
    e = player_.play();
  } else if (player_.state() != State::FAILED && player_.state() != State::IDLE) {
    e = Err::OK;   /* 已在播放 */
  }
  sync_snapshot_locked_();
  unlock_();
  if (e == Err::OK) signal_wake_();
  return e;
}

Err AudioOutput::stop() {
  lock_();
  Err e = player_.stop();
  dec_mp3_.close();
  dec_wav_.close();
  sync_snapshot_locked_();
  unlock_();
  signal_wake_();
  return e;
}

void AudioOutput::tick() {
  if (!ready_) return;
  lock_();
  player_.tick(remote_fill_);
  sync_snapshot_locked_();
  unlock_();
}

}  /* namespace audioplay */
