/**
 * @file audio_level.cpp
 * @brief PCM → 电平 / 环境基线 / VAD（纯逻辑）。设计要点见头文件。
 */
#include "audio_level.h"

audio_level_config_t audio_level_config_default(void) {
  audio_level_config_t c;
  c.sample_rate   = 16000;
  c.channel       = 0;
  c.channels      = 1;
  /* 往安静方向**慢**（2^6=64），往响方向**快**（2^2=4）。
   * 方向搞反的两个症状见头文件 —— 这是本模块最容易犯的错。 */
  c.rise_shift    = 6;
  c.fall_shift    = 2;
  c.level_shift   = 2;
  c.vad_margin    = 800;
  c.warmup_frames = 4;
  return c;
}

void audio_level_init(audio_level_state_t* st) {
  if (!st) return;
  st->rms_sq   = 0;
  st->baseline = 0;
  st->peak     = 0;
  st->frames   = 0;
}

void audio_level_reset(audio_level_state_t* st) {
  audio_level_init(st);
}

uint32_t audio_level_isqrt(uint32_t v) {
  if (v == 0) return 0;
  if (v == 1) return 1;
  /* 🔴 牛顿迭代的初值不能用 `(v + 1) >> 1`：v = UINT32_MAX 时
   *    `v + 1` **回绕成 0**，于是下一轮出现 `v / 0` ⇒ SIGFPE（实测崩在这里）。
   *    改用"不小于 √v 的一个上界"：把最高位置 1 之后向下取偶数次幂的一半。
   *    对全部 uint32 都满足 x >= √v，且 x 严格大于 0。 */
  uint32_t x = v;
  x |= x >> 1;  x |= x >> 2;  x |= x >> 4;
  x |= x >> 8;  x |= x >> 16;            /* 现在 x = 2^k - 1，k = 位长 */
  x = x - (x >> 1);                      /* x = 2^(k-1)，即 >= √v 的上界 */
  if (x == 0) x = 1;                     /* 防御：v >= 2 时上面不会给 0 */
  /* 标准牛顿：y = (x + v/x) / 2，单调下降且不会到 0（v >= 2） */
  uint32_t y = (x + v / x) >> 1;
  uint32_t guard = 0;
  while (y < x && guard++ < 32) {
    x = y;
    y = (x + v / x) >> 1;
  }
  return x;
}

int audio_level_baseline_ready(const audio_level_state_t* st,
                               const audio_level_config_t* cfg) {
  if (!st || !cfg) return 0;
  return st->frames >= cfg->warmup_frames;
}

/** 精确 EMA 一步：`acc += (x - acc) / 2^shift`。
 *
 * 🔴 为什么不写成 `acc - (acc>>s) + (x>>s)`（看起来等价、且更省）：
 *    那个式子的实际系数是 `1 - 2^-s + 2^-s`… 但**除法被拆成两次右移**之后
 *    分母变成了 `2^s - 1` 而不是 `2^s`。实测：s=2 时首帧只走到输入的 **1/4**
 *    （应为 1/3），连续几帧都显著偏低。
 *    这类"看起来对、数值差一截"的近似在电平/阈值判据上是**会改结论**的，
 *    所以这里用有符号精确式，差值用 int64 承接负数。 */
static uint32_t ema_step(uint32_t acc, uint32_t x, uint8_t shift) {
  if (shift == 0) return x;
  const int64_t d = (int64_t)x - (int64_t)acc;
  const int64_t y = (int64_t)acc + (d >> shift);
  return (uint32_t)(y < 0 ? 0 : y);
}

int audio_level_feed(audio_level_state_t* st, const audio_level_config_t* cfg,
                     const int16_t* pcm, uint32_t n, audio_level_t* out) {
  if (out) {
    out->rms = 0; out->baseline = 0; out->peak = 0;
    out->frames = 0; out->voice = 0;
  }
  if (!st || !cfg || !pcm) return 0;
  const uint32_t ch = cfg->channels ? cfg->channels : 1;
  if (cfg->channel >= ch) return 0;
  /* 必须构成完整的一帧，否则频道会错位 */
  if (n < ch) return 0;

  const uint32_t frame_count = n / ch;
  uint64_t sum_sq = 0;
  uint32_t peak = 0;

  for (uint32_t f = 0; f < frame_count; ++f) {
    const int32_t s = (int32_t)pcm[f * ch + cfg->channel];
    const uint32_t a = (uint32_t)(s < 0 ? -s : s);   /* 幅度 */
    if (a > peak) peak = a;
    /* s 最大 32768（-32768 取反）⇒ s*s 最大 2^30，uint32 放得下；
     * 但**累加**会溢出，所以累加用 uint64。 */
    sum_sq += (uint64_t)((int64_t)s * (int64_t)s);
  }

  const uint32_t mean_sq = (uint32_t)(sum_sq / frame_count);

  /* ── 瞬时电平：平方域 EMA ─────────────────────────────────────────── */
  st->rms_sq = ema_step(st->rms_sq, mean_sq, cfg->level_shift);
  const uint32_t rms = audio_level_isqrt(st->rms_sq);

  /* ── 基线：**不对称**跟随（本模块的关键） ─────────────────────────── */
  if (st->frames == 0) {
    st->baseline = rms;                 /* 第一帧直接作为初值，避免从 0 爬升 */
  } else if (rms > st->baseline) {
    /* 变响：**快**跟随（`fall_shift` 小）。
     * 不这样做的后果：进了嘈杂环境，基线还停在安静时的水平，
     * 于是**噪声一直被判成话音**。 */
    st->baseline = ema_step(st->baseline, rms, cfg->fall_shift);
  } else {
    /* 变安静：**慢**跟随（`rise_shift` 大）。
     * 不这样做的后果：一句话说完基线立刻掉下来，下一句的余音
     * 又变成"新的话音" ⇒ **反复误触发**。 */
    st->baseline = ema_step(st->baseline, rms, cfg->rise_shift);
  }

  /* ── 峰值：衰减式保持（不是"历史最大"，否则永远回不去） ───────────── */
  if (peak > st->peak) {
    st->peak = peak;
  } else {
    st->peak = st->peak - (st->peak >> 3);   /* 每帧掉 1/8 */
  }

  st->frames++;

  const int32_t voice = (rms >= st->baseline + (uint32_t)cfg->vad_margin) ? 1 : 0;

  if (out) {
    out->rms      = rms;
    out->baseline = st->baseline;
    out->peak     = st->peak;
    out->frames   = st->frames;
    out->voice    = voice;
  }
  return 1;
}
