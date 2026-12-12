/**
 * @file audio_player_core.cpp
 * @brief 音频播放状态机实现（纯逻辑，零平台依赖）。
 */
#include "audio_player_core.h"
#include <string.h>

namespace audioplay {

const char* state_name(State s) {
  switch (s) {
    case State::IDLE:     return "IDLE";
    case State::READY:    return "READY";
    case State::PLAYING:  return "PLAYING";
    case State::PAUSED:   return "PAUSED";
    case State::STALLED:  return "STALLED";
    case State::FINISHED: return "FINISHED";
    case State::FAILED:   return "FAILED";
    default:              return "?";
  }
}

const char* err_name(Err e) {
  switch (e) {
    case Err::OK:         return "OK";
    case Err::ERR_STATE:  return "STATE";
    case Err::ERR_OPEN:   return "OPEN";
    case Err::ERR_FORMAT: return "FORMAT";
    case Err::ERR_DECODE: return "DECODE";
    case Err::ERR_SINK:   return "SINK";
    default:              return "?";
  }
}

void Player::bind(IAudioDecoder* dec, IPcmSink* sink) {
  dec_  = dec;
  sink_ = sink;
}

void Player::fail(Err e) {
  err_ = e;
  st_  = State::FAILED;
  pcm_len_ = pcm_off_ = 0;
  if (dec_) dec_->close();
}

Err Player::load(const char* path) {
  if (!dec_ || !sink_) { err_ = Err::ERR_STATE; return err_; }
  if (!path || !path[0]) { err_ = Err::ERR_STATE; return err_; }

  /* 换曲：先关旧 */
  dec_->close();
  pcm_len_ = pcm_off_ = 0;
  frames_ = sent_ = pcm_bytes_ = 0;
  stalls_ = underruns_ = 0;
  fill_high_latched_ = false;

  if (!dec_->open(path)) {
    err_ = Err::ERR_FORMAT;
    st_  = State::FAILED;
    path_[0] = '\0';
    return err_;
  }
  strncpy(path_, path, sizeof(path_) - 1);
  path_[sizeof(path_) - 1] = '\0';
  err_ = Err::OK;
  st_  = State::READY;
  return Err::OK;
}

Err Player::play() {
  if (st_ == State::READY || st_ == State::PAUSED || st_ == State::STALLED) {
    err_ = Err::OK;
    st_  = State::PLAYING;
    return Err::OK;
  }
  err_ = Err::ERR_STATE;      /* 未加载 / 已 FAILED / 已 FINISHED */
  return err_;
}

Err Player::pause() {
  if (st_ == State::PLAYING || st_ == State::STALLED) {
    err_ = Err::OK;
    st_  = State::PAUSED;
    return Err::OK;
  }
  err_ = Err::ERR_STATE;
  return err_;
}

Err Player::stop() {
  if (dec_) dec_->close();
  pcm_len_ = pcm_off_ = 0;
  path_[0] = '\0';
  err_ = Err::OK;
  st_  = State::IDLE;
  return Err::OK;
}

bool Player::refill_() {
  /* 先压缩：把未送出的尾部搬到缓冲头部 */
  if (pcm_off_ > 0 && pcm_off_ < pcm_len_) {
    memmove(pcm_, pcm_ + pcm_off_, pcm_len_ - pcm_off_);
    pcm_len_ -= pcm_off_;
  } else if (pcm_off_ >= pcm_len_) {
    pcm_len_ = 0;
  }
  pcm_off_ = 0;

  /* 反复解码直到缓冲填满或遇到 EOF/错误 */
  while (pcm_len_ < PCM_CHUNK) {
    size_t n = 0;
    int rc = dec_->decode_frame(pcm_ + pcm_len_, PCM_CHUNK - pcm_len_, &n);
    if (rc < 0) { fail(Err::ERR_DECODE); return false; }
    if (rc == 0) {
      if (pcm_len_ == 0) {
        /* 恰好播完 */
        st_  = State::FINISHED;
        err_ = Err::OK;
        dec_->close();
        return false;
      }
      return true;              /* 尾部不足一块：先播完这点再收尾 */
    }
    if (n == 0) continue;       /* 本帧无输出（如 ID3 标签帧），继续解下一帧 */
    pcm_len_   += n;
    pcm_bytes_ += (uint32_t)n;
    ++frames_;
  }
  return true;
}

size_t Player::tick(uint8_t remote_fill_pct) {
  if (st_ != State::PLAYING && st_ != State::STALLED) return 0;

  /* ── 流控：远端缓冲高水位 ⇒ 暂停喂，避免灌爆蓝牙缓冲 ── */
  if (remote_fill_pct <= 100) {
    if (remote_fill_pct >= FILL_HIGH && !fill_high_latched_) {
      fill_high_latched_ = true;
      ++stalls_;
      st_ = State::STALLED;
    } else if (remote_fill_pct <= FILL_LOW && fill_high_latched_) {
      fill_high_latched_ = false;
      st_ = State::PLAYING;
    }
  }
  if (st_ == State::STALLED) return 0;      /* 等远端消费 */

  /* ── 缓冲区空了 ⇒ 补数据 ── */
  if (pcm_off_ >= pcm_len_) {
    if (!refill_()) {
      /* refill_ 内部可能已置 FINISHED / FAILED */
      return 0;
    }
  }

  /* ── 下行（一次 tick 只送一块，把节奏交给调用方/远端）── */
  size_t avail = pcm_len_ - pcm_off_;
  if (avail == 0) return 0;

  size_t want = avail;
  size_t wrote = sink_->write(pcm_ + pcm_off_, want);
  if (wrote == 0) {
    /* 下行不给空间：不算致命，下次再试（可能 PICO 未连接耳机） */
    ++underruns_;
    return 0;
  }
  if (wrote > avail) wrote = avail;         /* 防御：实现方不该多报 */
  pcm_off_ += wrote;
  sent_    += (uint32_t)wrote;
  err_ = Err::OK;
  return wrote;
}

}  /* namespace audioplay */
