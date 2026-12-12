/**
 * @file test_audio_level.cpp
 * @brief 音频电平/基线/VAD 的单元测试（纯逻辑）。
 *
 * 这组用例存在的理由：`proactive_engine` 的音频触发判据是
 * `audio_level - audio_baseline >= margin`，而这两个值**此前没有任何来源** ——
 * 宿主用例里是我自己填的常量 ⇒ 那条触发在真机上永远不会成立。
 * 本模块就是那两个值的算法部分。
 *
 * 最要紧的一组是 §4：**基线必须不对称地跟随**。
 * 方向搞反不会崩、不会报错，只会表现成"安静时乱触发"或"嘈杂时一直触发"。
 */
#include <cstdio>
#include <cstring>
#include <vector>
#include <cmath>
#include "audio_level.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static audio_level_config_t C;
static audio_level_state_t  S;
static audio_level_t        O;

/* 生成一帧正弦，幅度给定 */
static std::vector<int16_t> sine(uint32_t n, int32_t amp) {
  std::vector<int16_t> v(n);
  for (uint32_t i = 0; i < n; ++i) {
    const double ph = 2.0 * 3.14159265358979 * 440.0 * (double)i / 16000.0;
    v[i] = (int16_t)((double)amp * std::sin(ph));
  }
  return v;
}
static std::vector<int16_t> dc(uint32_t n, int32_t v) {
  return std::vector<int16_t>(n, (int16_t)v);
}

static int feed(const std::vector<int16_t>& v) {
  return audio_level_feed(&S, &C, v.data(), (uint32_t)v.size(), &O);
}

/** 同一信号喂 N 帧，让 EMA **收敛**后再断言。
 *
 * 🔴 这一条是测试自己的教训：第一版我喂**一帧**就断言电平，
 *    而 EMA 首帧只走 `1/2^shift`（默认 1/4）⇒ 测得 500 而不是 1000。
 *    那不是模块错，是**我在测一个还没收敛的量**。
 *    需要瞬时值时应把 `level_shift` 设 0；需要稳态值时应喂够帧数。 */
static void feed_n(const std::vector<int16_t>& v, int n) {
  for (int i = 0; i < n; ++i) feed(v);
}

int main() {
  printf("=== audio_level 单元测试 ===\n\n");

  /* ---- 1. isqrt 与默认参数 ---- */
  printf("[1] 整数平方根与默认参数\n");
  {
    check(audio_level_isqrt(0) == 0, "isqrt(0)=0");
    check(audio_level_isqrt(1) == 1, "isqrt(1)=1");
    check(audio_level_isqrt(4) == 2, "isqrt(4)=2");
    check(audio_level_isqrt(15) == 3, "isqrt(15)=3（向下取整）");
    check(audio_level_isqrt(16) == 4, "isqrt(16)=4");
    check(audio_level_isqrt(1000000) == 1000, "isqrt(10^6)=1000");
    check(audio_level_isqrt(0xFFFFFFFFu) == 65535, "isqrt(UINT32_MAX)=65535（不溢出）");
    /* 逐点校验：对若干值检查 x*x <= v < (x+1)^2 */
    int bad = 0;
    for (uint32_t v = 0; v < 20000; v += 7) {
      const uint32_t r = audio_level_isqrt(v);
      if (!((uint64_t)r * r <= v && (uint64_t)(r + 1) * (r + 1) > v)) bad++;
    }
    check(bad == 0, "isqrt 对 2858 个取值都满足 x^2 <= v < (x+1)^2");

    C = audio_level_config_default();
    check(C.sample_rate == 16000 && C.channels == 1, "默认 16k 单声道");
    check(C.vad_margin > 0, "VAD 余量为正");
    /* 🔴 这条是方向的**自文档化**：往安静方向必须比往响方向慢 */
    check(C.rise_shift > C.fall_shift,
          "**往安静方向(rise)比往响方向(fall)慢** —— 方向搞反是本模块最隐蔽的错");
  }

  /* ---- 2. 静音与直流 ---- */
  printf("\n[2] 静音与直流\n");
  {
    C = audio_level_config_default();
    audio_level_init(&S);
    check(feed(dc(160, 0)) == 1, "全零帧可处理");
    check(O.rms == 0 && O.peak == 0, "静音 -> rms=0 peak=0");
    check(O.frames == 1, "帧计数递增");

    audio_level_init(&S);
    /* ⚠️ 峰值是**衰减式保持**（每帧掉 1/8），所以只能在**首帧**断言它。
     *    第一版我在收敛 30 帧之后断言 peak==1000，测到的是衰减后的值 ——
     *    又是"在错误的时刻测一个量"。 */
    feed(dc(160, 1000));
    check(O.peak == 1000, "峰值 = 1000（**首帧**；峰值逐帧衰减）");

    audio_level_init(&S);
    feed_n(dc(160, 1000), 30);          /* 让 EMA 收敛 */
    /* 直流 1000：均方 = 10^6 ⇒ rms = 1000 */
    check(O.rms >= 980 && O.rms <= 1000, "直流 1000（收敛后）-> rms ≈ 1000");

    /* 对照：`level_shift = 0` 时**首帧就是真值**（瞬时测量模式） */
    C.level_shift = 0;
    audio_level_init(&S);
    feed(dc(160, 1000));
    check(O.rms == 1000, "level_shift=0 时首帧即精确值（不经 EMA）");
  }

  /* ---- 3. 正弦的 RMS 应接近 amp/√2 ---- */
  printf("\n[3] 正弦 RMS 量纲正确\n");
  {
    C = audio_level_config_default();
    C.level_shift = 0;                 /* 关掉平滑，直接看单帧 */
    audio_level_init(&S);
    feed(sine(1600, 10000));
    const double expect = 10000.0 / std::sqrt(2.0);   /* ≈7071 */
    printf("       [info] amp=10000 的 RMS = %u，理论 ≈ %.0f\n",
           (unsigned)O.rms, expect);
    check(O.rms > expect * 0.95 && O.rms < expect * 1.05,
          "正弦 RMS ≈ amp/√2（量纲与理论一致）");
  }

  /* ---- 4. 🔴 基线的**不对称**跟随（本组最重要）---- */
  printf("\n[4] 基线不对称跟随（方向搞反 = 隐蔽失效）\n");
  {
    /* ① 变响：必须**快**跟上 */
    C = audio_level_config_default();
    C.level_shift = 0;
    audio_level_init(&S);
    for (int i = 0; i < 8; ++i) feed(dc(160, 200));      /* 安静环境 */
    const uint32_t quiet_base = O.baseline;
    check(quiet_base >= 150 && quiet_base <= 200, "安静环境基线 ≈ 200");
    /* 环境突然变吵（幅度 3000）。只喂 8 帧，看基线跟上多少 */
    for (int i = 0; i < 8; ++i) feed(dc(160, 3000));
    const uint32_t after_loud = O.baseline;
    printf("       [info] 变响 8 帧后基线：%u -> %u（目标 3000）\n",
           (unsigned)quiet_base, (unsigned)after_loud);
    check(after_loud > 2000,
          "**变响时基线快速跟上**（否则嘈杂环境里噪声会被一直判成话音）");

    /* ② 变安静：必须**慢**下来 */
    C = audio_level_config_default();
    C.level_shift = 0;
    audio_level_init(&S);
    for (int i = 0; i < 40; ++i) feed(dc(160, 3000));    /* 先进入嘈杂 */
    const uint32_t loud_base = O.baseline;
    check(loud_base > 2500, "嘈杂环境基线 ≈ 3000");
    for (int i = 0; i < 8; ++i) feed(dc(160, 200));      /* 环境变安静，只 8 帧 */
    const uint32_t after_quiet = O.baseline;
    printf("       [info] 变安静 8 帧后基线：%u -> %u（目标 200）\n",
           (unsigned)loud_base, (unsigned)after_quiet);
    check(after_quiet > 2000,
          "**变安静时基线慢下来**（否则一句话说完，余音又变成新话音 ⇒ 反复误触发）");

    /* ③ 两个方向的不对称性：同样帧数下，"跟上响"必须比"落到静"走得远 */
    {
      /* 从 0 起 → 喂 8 帧响 */
      audio_level_init(&S);
      C.level_shift = 0;
      for (int i = 0; i < 2; ++i) feed(dc(160, 100));
      const uint32_t b0 = O.baseline;
      for (int i = 0; i < 8; ++i) feed(dc(160, 5000));
      const uint32_t up_delta = O.baseline - b0;
      /* 从 5000 起 → 喂 8 帧静 */
      audio_level_init(&S);
      for (int i = 0; i < 10; ++i) feed(dc(160, 5000));
      const uint32_t b1 = O.baseline;
      for (int i = 0; i < 8; ++i) feed(dc(160, 100));
      const uint32_t down_delta = b1 - O.baseline;
      printf("       [info] 8 帧内：向响走了 %u，向静只走 %u\n",
             (unsigned)up_delta, (unsigned)down_delta);
      check(up_delta > down_delta * 2,
            "**同样的帧数，向响的位移远大于向静的位移**（不对称性成立）");
    }
  }

  /* ---- 5. VAD 判据 ----
   * ⚠️ 判据是 `rms >= baseline + margin`，而**两者都是 EMA、且都在爬**：
   *    电平向新稳态爬的同时，基线也在向它爬。所以中间任何**单帧**都不该被
   *    当成"稳态成立"的证据 —— 正确的测法是看它**有没有触发过**。
   *    第一版我只喂一帧就断言 voice==1，测到的是"还没爬上去的那一刻"。 */
  printf("\n[5] VAD（有无话音）\n");
  {
    C = audio_level_config_default();
    C.level_shift = 0;                 /* 电平取瞬时，隔离基线的影响 */
    audio_level_init(&S);
    /* 先建立安静基线 */
    for (int i = 0; i < 10; ++i) feed(dc(160, 300));
    check(O.voice == 0, "安静时不算话音");
    const uint32_t base = O.baseline;

    /* 明显响亮的一段：在**触发的那一刻**记录电平与基线。
     *
     * ⚠️ 为什么不能在段末断言：基线的设计意图就是"持续的声音最终成为新常态"
     *    —— 稳态时 `level ≈ baseline` ⇒ 余量自然不成立，VAD 回归 0。
     *    所以"有没有话音"问的是**变化**，不是**水平**。
     *    第一版我在段末断言，测到的是已经适应之后的状态。
     *    实测：60 帧里触发 4 帧，全部集中在基线追上来的那几步 —— 这正是预期。 */
    int fired = 0;
    uint32_t lvl_at_fire = 0, base_at_fire = 0;
    for (int i = 0; i < 60; ++i) {
      feed(dc(160, 3000));
      if (O.voice) {
        fired++;
        if (fired == 1) { lvl_at_fire = O.rms; base_at_fire = O.baseline; }
      }
    }
    printf("       [info] 响亮段 60 帧中触发 %d 帧；首次触发 level=%u baseline=%u\n",
           fired, (unsigned)lvl_at_fire, (unsigned)base_at_fire);
    check(fired > 0, "**响亮段里触发过**（否则 VAD 等于没用）");
    check(lvl_at_fire > base, "首次触发时 rms 高于当时的基线");
    check((int32_t)(lvl_at_fire - base_at_fire) >= C.vad_margin,
          "触发那一刻两处判据同时成立（模块 VAD 与 proactive 判据一致）");
    /* 并确认"持续声音会被适应成新常态" —— 这是**设计意图**，不是缺陷 */
    check(!O.voice, "段末已适应 -> 不再报话音（持续声不是话音，是新的环境）");

    /* 回落到安静 */
    for (int i = 0; i < 40; ++i) feed(dc(160, 300));
    check(O.voice == 0, "回落之后仍不报话音");
  }

  /* ---- 6. 暖机状态 ---- */
  printf("\n[6] 基线可信度（暖机）\n");
  {
    C = audio_level_config_default();   /* warmup_frames = 4 */
    audio_level_init(&S);
    check(!audio_level_baseline_ready(&S, &C), "未处理任何帧 -> 基线不可信");
    for (int i = 0; i < 3; ++i) feed(dc(160, 300));
    check(!audio_level_baseline_ready(&S, &C), "3 帧 < 暖机 4 帧 -> 仍不可信");
    feed(dc(160, 300));
    check(audio_level_baseline_ready(&S, &C), "满 4 帧 -> 基线可信");

    audio_level_reset(&S);
    check(!audio_level_baseline_ready(&S, &C), "重置后回到不可信");
    check(S.frames == 0 && S.baseline == 0 && S.peak == 0, "重置清空全部状态");
  }

  /* ---- 7. 多通道取对通道 ---- */
  printf("\n[7] 多通道交错\n");
  {
    C = audio_level_config_default();
    C.level_shift = 0;
    C.channels = 2;
    C.channel = 1;
    audio_level_init(&S);
    /* 交错：左=100（静），右=5000（响）。取通道 1 应得到响的那个 */
    std::vector<int16_t> inter;
    for (int i = 0; i < 160; ++i) { inter.push_back(100); inter.push_back(5000); }
    feed(inter);
    check(O.rms >= 4900 && O.rms <= 5000, "取到**右声道**（5000），不是左声道");
    check(O.peak == 5000, "峰值来自右声道");

    /* 换成通道 0 应得到静的那个 */
    C.channel = 0;
    audio_level_init(&S);
    feed(inter);
    check(O.rms <= 110, "换成通道 0 -> 取到静的那个");

    /* 半帧不处理（否则通道错位，电平会算成另一个通道且**看起来正常**） */
    audio_level_init(&S);
    std::vector<int16_t> half = {100};        /* 2 通道下不足一帧 */
    check(audio_level_feed(&S, &C, half.data(), 1, &O) == 0, "不足一帧 -> 返回 0");
    check(S.frames == 0, "**且不改状态**（宁可丢半帧，也不让通道错位）");

    C.channels = 2; C.channel = 2;
    audio_level_init(&S);
    check(audio_level_feed(&S, &C, inter.data(), (uint32_t)inter.size(), &O) == 0,
          "channel 越界 -> 返回 0");
  }

  /* ---- 8. 峰值衰减 ---- */
  printf("\n[8] 峰值是衰减式保持\n");
  {
    C = audio_level_config_default();
    C.level_shift = 0;
    audio_level_init(&S);
    feed(dc(160, 8000));
    check(O.peak == 8000, "峰值冲到 8000");
    const uint32_t p1 = O.peak;
    feed(dc(160, 100));
    check(O.peak < p1, "静下来后峰值开始衰减");
    check(O.peak > 0, "但不是立刻归零");
    for (int i = 0; i < 60; ++i) feed(dc(160, 100));
    check(O.peak < p1 / 10, "多帧之后峰值衰减到很小（**不是历史最大**）");
  }

  /* ---- 9. 与 proactive_engine 的量纲契约 ----
   * 本模块产出的 level/baseline 要直接喂给 `proactive_input_t`。
   * 这条断言把"两个模块认为的量纲"钉在一起 —— 否则改了一边不会有人知道。 */
  printf("\n[9] 与主动性引擎的量纲契约\n");
  {
    C = audio_level_config_default();
    C.level_shift = 0;
    audio_level_init(&S);
    for (int i = 0; i < 10; ++i) feed(dc(160, 400));
    const uint32_t base = O.baseline;
    /* 用**明显**的一步（而不是刚好越过余量）：余量附近的爬升过程里
     * 电平与基线同步上升，判据要过一段时间才成立。 */
    int hit = 0;
    uint32_t lvl = 0, bl = 0;
    for (int i = 0; i < 60; ++i) {
      feed(dc(160, 4000));
      if (O.voice && !hit) { hit = 1; lvl = O.rms; bl = O.baseline; }
    }
    /* proactive_engine 的判据：level - baseline >= margin */
    printf("       [info] 触发时 level=%u baseline=%u margin=%d（安静基线 %u）\n",
           (unsigned)lvl, (unsigned)bl, (int)C.vad_margin, (unsigned)base);
    check(hit == 1, "本模块的 level/baseline **确实会**满足 proactive 的音频触发判据");
    check((int32_t)(lvl - bl) >= C.vad_margin,
          "触发那一刻 (level-baseline) 同时满足两处判据（量纲契约成立）");
    /* 段末不再报话音是**设计意图**：持续声被适应成新常态。
     * 第一版这里断言 `voice==1`，是把"变化检测"误当成了"水平检测"。 */
    check(O.voice == 0, "持续声段末已适应 -> 不报话音（变化检测，不是水平检测）");
  }

  /* ---- 10. 稳健性与边界 ---- */
  printf("\n[10] 稳健性\n");
  {
    C = audio_level_config_default();
    audio_level_init(&S);
    std::vector<int16_t> v = dc(160, 100);
    check(audio_level_feed(nullptr, &C, v.data(), 160, &O) == 0, "st=nullptr -> 0");
    check(audio_level_feed(&S, nullptr, v.data(), 160, &O) == 0, "cfg=nullptr -> 0");
    check(audio_level_feed(&S, &C, nullptr, 160, &O) == 0, "pcm=nullptr -> 0");
    check(audio_level_feed(&S, &C, v.data(), 160, nullptr) == 1, "out=nullptr 可用");
    audio_level_init(nullptr);
    audio_level_reset(nullptr);
    check(audio_level_baseline_ready(nullptr, &C) == 0, "ready(nullptr) -> 0");
    check(audio_level_baseline_ready(&S, nullptr) == 0, "ready(cfg=nullptr) -> 0");

    /* 满幅负值：-32768 取反会溢出 int32 吗？不会，但幅度是 32768 */
    audio_level_init(&S);
    std::vector<int16_t> full(160, (int16_t)-32768);
    feed(full);                        /* 峰值只在首帧看 */
    check(O.peak == 32768, "-32768 的幅度正确算成 32768（不溢出，且**首帧**）");
    feed_n(full, 30);
    check(O.rms > 32000, "满幅 RMS 接近 32768（收敛后）");

    /* 大帧：不能溢出累加（uint64 累加） */
    audio_level_init(&S);
    std::vector<int16_t> big(16000, (int16_t)32767);
    check(feed(big) == 1, "16000 样本的大帧可处理");
    feed_n(big, 30);
    check(O.rms > 32000, "大帧满幅 RMS 仍然正确（累加未溢出、收敛后）");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
