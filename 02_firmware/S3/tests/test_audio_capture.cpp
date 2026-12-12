/**
 * @file test_audio_capture.cpp
 * @brief 采集累积器（T53）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这一套的核心是**一条不变量**
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 **不论输入被切成什么样，交出的样本序列必须完全相同。**
 *
 * 这条把"分块"与"内容"彻底解耦：I2S 每次读回多少字节是**运行期决定的**
 * （DMA 水位、超时），不能让它影响我们算出的音频。
 *
 * 所以下面把**同一份 2 通道交错数据**用七八种切法喂进去：
 * 一次全给 · 每次给 1 个样本 · 每次给奇数个样本 · 每次给 3 个样本 ·
 * 按字节乱切（含不足一个样本的尾巴）· 单次超长（触发溢出）……
 * 然后断言 `flush_partial()` 之后**每个切法得到的序列逐样本相同**。
 *
 * 为什么这条最重要：通道错位**不报错、不静音**，
 * `audio_level` 会继续输出看起来正常的电平（算的是另一个通道）。
 * 只有"换一种切法应当得到同一结果"这类断言能抓住它。
 */
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <vector>

#include "audio_capture.h"
#include "audio_pcm.h"
#include "audio_level.h"
#include "audio_capture_pipeline.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* 把 int32 序列按"每次 feed 给 n 个样本"的切法跑一遍，返回交出的样本。 */
static std::vector<int32_t> run_chunked(const std::vector<int32_t>& src, uint8_t ch,
                                        size_t chunk_samples) {
  audio_capture_t cap;
  audio_capture_init(&cap, ch);
  std::vector<int32_t> got;
  std::vector<uint8_t> bytes;
  /* 把小端 int32 序列化成字节（真机上 I2S 给的就是字节） */
  bytes.resize(src.size() * 4);
  for (size_t i = 0; i < src.size(); ++i) memcpy(&bytes[i * 4], &src[i], 4);

  int32_t out[4096];
  size_t pos = 0;
  while (pos < src.size()) {
    size_t n = chunk_samples;
    if (pos + n > src.size()) n = src.size() - pos;
    const uint32_t frames = audio_capture_feed(&cap, &bytes[pos * 4], n * 4,
                                               out, 4096, nullptr);
    for (uint32_t f = 0; f < frames; ++f) {
      for (uint8_t c = 0; c < ch; ++c) got.push_back(out[f * ch + c]);
    }
    pos += n;
  }
  return got;
}

int main() {
  printf("=== 采集累积器（T53）===\n\n");

  /* ---- 1. 基本：整帧输入 ---- */
  printf("[1] 基本\n");
  {
    audio_capture_t cap;
    audio_capture_init(&cap, 2);
    /* 4 个帧 = 8 个样本 */
    const int32_t s[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    int32_t out[8] = {0};
    uint32_t n = 0;
    const uint32_t frames = audio_capture_feed(&cap, (const uint8_t*)s, sizeof(s),
                                               out, 8, &n);
    check(frames == 4, "8 个样本 / 2 通道 = **4 帧**");
    check(n == 8, "交出 8 个样本");
    check(memcmp(out, s, sizeof(s)) == 0, "内容原样");
    check(cap.frames_out == 4, "观测量 frames_out = 4");
    check(cap.pending == 0, "没有残留");
  }

  /* ---- 2. 🔴 承重：切法不影响结果 ---- */
  printf("\n[2] 🔴 切法不影响结果（承重）\n");
  {
    /* 造 2 通道 × 40 帧的可辨识数据：通道 0 = i，通道 1 = 1000+i */
    std::vector<int32_t> src;
    for (int i = 0; i < 40; ++i) { src.push_back(i); src.push_back(1000 + i); }

    const std::vector<int32_t> whole = run_chunked(src, 2, src.size());
    check(whole.size() == src.size(), "一次全给：样本数一致");

    struct C { const char* name; size_t n; };
    const C cuts[] = {
      { "每次 1 个样本（必然跨帧）", 1 },
      { "每次 3 个样本（奇数，跨帧）", 3 },
      { "每次 5 个样本", 5 },
      { "每次 7 个样本", 7 },
      { "每次 1 帧", 2 },
      { "每次 4 帧", 8 },
      { "每次 13 个样本", 13 },
    };
    int bad = 0;
    for (size_t k = 0; k < sizeof(cuts)/sizeof(cuts[0]); ++k) {
      const std::vector<int32_t> got = run_chunked(src, 2, cuts[k].n);
      const bool same = (got.size() == src.size()) &&
                        (memcmp(got.data(), src.data(), src.size() * 4) == 0);
      if (!same) {
        ++bad;
        printf("       [diag] %s -> 得到 %u 个样本（期望 %u）\n",
               cuts[k].name, (unsigned)got.size(), (unsigned)src.size());
        for (size_t i = 0; i < src.size() && i < got.size(); ++i) {
          if (got[i] != src[i]) { printf("       [diag]   首个不同在样本 %u：得 %d 期望 %d\n",
                                        (unsigned)i, got[i], src[i]); break; }
        }
      }
    }
    check(bad == 0, "**七种切法都得到逐样本相同的序列**（通道永不错位）");

    /* 而且数据确实有"通道不同"的特征 —— 否则上面那条在恒定数据上也成立 */
    check(src[0] != src[1], "**构造的数据两个通道不同**（否则上一条无区分度）");
  }

  /* ---- 3. 残留必须留到下一次 ---- */
  printf("\n[3] 残留\n");
  {
    audio_capture_t cap;
    audio_capture_init(&cap, 2);
    const int32_t a[3] = { 10, 11, 12 };     /* 1.5 帧 */
    int32_t out[8] = {0};
    uint32_t n = 0;
    uint32_t f = audio_capture_feed(&cap, (const uint8_t*)a, sizeof(a), out, 8, &n);
    check(f == 1, "3 个样本 / 2 通道 -> **只交出 1 帧**（不交出半个帧）");
    check(n == 2, "交出 2 个样本");
    check(audio_capture_pending(&cap) == 1, "**剩 1 个样本等下一次**");
    check(out[0] == 10 && out[1] == 11, "交出的是前 2 个（顺序不反）");

    /* 第二次给 1 个样本：应当凑成第 2 帧，且**顺序**是 {12, 20} */
    const int32_t b[1] = { 20 };
    f = audio_capture_feed(&cap, (const uint8_t*)b, sizeof(b), out, 8, &n);
    check(f == 1, "再给 1 个样本 -> 凑成第 2 帧");
    check(out[0] == 12 && out[1] == 20,
          "**凑出的帧是 {12, 20}**（残留没被丢，也没被当成新帧的开头）");
    check(audio_capture_pending(&cap) == 0, "残留清空");
  }

  /* ---- 4. 不足一个样本的字节 ---- */
  printf("\n[4] 半个样本\n");
  {
    audio_capture_t cap;
    audio_capture_init(&cap, 2);
    /* 6 字节 = 1.5 个样本 -> 只有 1 个完整样本可用 */
    const uint8_t b[6] = { 1,0,0,0,  2,0 };
    int32_t out[4] = {0};
    uint32_t n = 0;
    const uint32_t f = audio_capture_feed(&cap, b, sizeof(b), out, 4, &n);
    check(f == 0, "1 个样本凑不成一帧（2 通道）-> 交出 0 帧");
    check(cap.odd_events == 1, "**半样本被记为 odd_events**（真机上要能看见）");
    /* ⚠️ 结构体成员是 `len`（`pending` 是**访问器**）。我在这里
     *    把两者写混了，于是断言看的是一个**没被赋值的成员**。 */
    check(cap.len == 1 && audio_capture_pending(&cap) == 1, "那 1 个样本留着");

    /* 空输入不该算 odd */
    const uint32_t before = cap.odd_events;
    audio_capture_feed(&cap, b, 0, out, 4, &n);
    check(cap.odd_events == before, "**0 字节不算 odd**（那是正常超时，不是半样本）");
    check(cap.reads == 2, "reads 记到 2");
  }

  /* ---- 5. 溢出：丢最旧的、且丢整帧 ---- */
  printf("\n[5] 溢出\n");
  {
    audio_capture_t cap;
    audio_capture_init(&cap, 2);
    /* 一次喂 4 个样本，但 out_cap 只给 1 帧 -> 只交出 1 帧 */
    const int32_t s[4] = { 1, 2, 3, 4 };
    int32_t out[2] = {0};
    uint32_t n = 0;
    uint32_t f = audio_capture_feed(&cap, (const uint8_t*)s, sizeof(s), out, 2, &n);
    check(f == 1, "out_cap 只够 1 帧 -> 交出 1 帧");
    check(n == 2, "交出 2 个样本");
    /* ⚠️ `pending` 是 `len % channels`（**不足一帧**的残留），不是 len。
     *    这里剩下 2 个样本 = 正好 1 帧 ⇒ pending 应为 **0**。
     *    我原来写 2，是把它当成了 len。 */
    check(audio_capture_pending(&cap) == 0, "剩下正好 1 帧 ⇒ pending=0（不足一帧的残留才是 pending）");

    /* 再取，应当拿到剩下那 1 帧 */
    /* 喂一个空输入**触发一次 drain** —— 缓冲里那 1 帧应当被交出。 */
    f = audio_capture_feed(&cap, (const uint8_t*)s, 0, out, 2, &n);
    check(f == 1 && out[0] == 3 && out[1] == 4, "再取拿到 {3,4}");

    /* 🔴 **路径②（缓冲里有残留时放不下）必须单独覆盖。**
     *
     *    我第一版只有"单次超长"那一条，而它走的是**另一条分支**
     *    （`n_samples > 缓冲上限`）—— 于是路径②里那句
     *    "`drop` 只能是整帧"的约束**没有任何用例守住**：
     *    我把它改成 `drop = c->len`（可能非整帧）时，
     *    全套 44 项**照样全绿**。
     *
     *    触发路径②：先让缓冲里留下**非整帧**的残留（喂 3 个样本 ⇒ 留 1 个），
     *    再一次性喂进接近缓冲上限的量。残留必须与整体一起**整帧地**
     *    被丢弃，否则通道从这里开始反过来。 */
    audio_capture_reset(&cap);
    {
      const int32_t three[3] = { 900, 901, 902 };
      audio_capture_feed(&cap, (const uint8_t*)three, sizeof(three), out, 2, &n);
      check(cap.pending == 1, "先留下 1 个样本的残留（非整帧）");
      const uint32_t before_drop = cap.overflow_drops;
      /* 比缓冲上限**大**：1 + (MAX+4) > MAX ⇒ 一定会走"放不下"那条分支。
       * 我原来用 MAX-20，总和只有 MAX-19 < MAX ⇒ **根本没触发**，
       * 于是那两条断言在测一个没发生的分支（报"丢 0"）。 */
      std::vector<int32_t> near(AUDIO_CAPTURE_MAX_SAMPLES + 4);
      for (size_t i = 0; i < near.size(); ++i) near[i] = 5000 + (int32_t)i;
      std::vector<int32_t> o2(AUDIO_CAPTURE_MAX_SAMPLES);
      const uint32_t f2 = audio_capture_feed(&cap, (const uint8_t*)near.data(),
                                             near.size() * 4, o2.data(),
                                             (uint32_t)o2.size(), &n);
      check(cap.overflow_drops > before_drop,
            "**路径②确实触发了丢弃**（否则下面那条断言没有区分度）");
      check((cap.len % 2) == 0,
            "**丢弃之后 `len` 仍是整帧的整数倍**（否则通道从这里开始反过来）");
      printf("       [info] 路径②：丢 %u，交出 %u 帧，len=%u\n",
             (unsigned)cap.overflow_drops, (unsigned)f2, (unsigned)cap.len);
    }

    /* ⚠️ 上面那次**只走到了"丢残留"那一步**（因为输入比缓冲上限还大，
     *    残留一丢就直接退化成"只留最后一段"）。所以"丢一整个旧帧"
     *    那条分支还没被走到。下面两条专门走它。
     *
     * ⚠️ 而且第一次写这两条时它们**没有区分度**：`o3` 容量给足了，
     *    于是这次 feed 把缓冲**全部**交了出去，`len` 收尾是 0 ——
     *    而 0 也是偶数。我把 `drop` 改成可能非整帧、把丢弃方向反转，
     *    **两条都照样全绿**。
     *
     *    ⇒ 修法：输出容量给得**恰好少一点**，让缓冲里必须留下东西，
     *      这样"留下来的长度是否是整帧整数倍"才是一个真的观测量。 */
    audio_capture_reset(&cap);
    {
      const int32_t six[6] = { 11,12, 13,14, 15,16 };
      audio_capture_feed(&cap, (const uint8_t*)six, sizeof(six), out, 2, &n);
      check(cap.len == 4, "喂 6 个样本、只交出 1 帧 -> 缓冲里留 2 帧（4 个样本）");
      const uint32_t d0 = cap.overflow_drops;
      std::vector<int32_t> many(AUDIO_CAPTURE_MAX_SAMPLES - 2);   /* 510 */
      for (size_t i = 0; i < many.size(); ++i) many[i] = 7000 + (int32_t)i;
      /* 输出容量 = 512 - 3：比能凑出的帧数少，保证缓冲里留下至少 2 个样本。 */
      std::vector<int32_t> o3(AUDIO_CAPTURE_MAX_SAMPLES - 3);
      audio_capture_feed(&cap, (const uint8_t*)many.data(), many.size() * 4,
                         o3.data(), (uint32_t)o3.size(), &n);
      const uint32_t dropped = cap.overflow_drops - d0;
      printf("       [info] 丢一整个旧帧：丢 %u，len=%u\n",
             (unsigned)dropped, (unsigned)cap.len);
      check(dropped == 2, "**恰好丢掉 1 个整帧（2 个样本）**，不是 4 个也不是 0 个");
      check(cap.len > 0, "**缓冲里确实留下了东西**（否则下面那条无区分度）");
      check((cap.len % 2) == 0, "【len】仍是整帧的整数倍");
    }

    /* 🔴 **"丢最旧的"必须真是丢最旧的。**
     *    把 `memmove` 的源改成 `c->buf`（原地不动 ⇒ 丢的是**最新**那段）时，
     *    上面那些"整帧倍数"的断言**照样全绿** —— 因为它们只看长度。
     *    所以这里必须**看数据**。 */
    audio_capture_reset(&cap);
    {
      const int32_t oldpcm[6] = { 1,1001, 2,1002, 3,1003 };
      audio_capture_feed(&cap, (const uint8_t*)oldpcm, sizeof(oldpcm), out, 2, &n);
      check(cap.len == 4, "先留下 2 帧可辨识的旧数据");
      std::vector<int32_t> filler(AUDIO_CAPTURE_MAX_SAMPLES - 2);
      for (size_t i = 0; i < filler.size(); ++i) filler[i] = 8000 + (int32_t)i;
      std::vector<int32_t> o4(AUDIO_CAPTURE_MAX_SAMPLES - 3);
      audio_capture_feed(&cap, (const uint8_t*)filler.data(), filler.size() * 4,
                         o4.data(), (uint32_t)o4.size(), &n);
      int still_has_old = 0;
      for (uint32_t i = 0; i < cap.len; ++i) {
        if (cap.buf[i] >= 1 && cap.buf[i] <= 3) still_has_old = 1;
      }
      check(!still_has_old,
            "**最旧的样本确实被丢掉了**（`len` 对不代表内容对）");
    }

    /* 🔴 **第三支：缓冲里带着"半个帧"的残留时又放不下。**
     *
     *    这是路径②最真实的样子，也是**通道会反过来**的那一种：
     *    先留下 1 个样本（= 半个帧），再喂进放不下的量。
     *    正确行为：**先把那半个帧丢掉**，再丢整帧腾地方；
     *    丢掉之后 `len` 必须重新是整帧的整数倍。
     *
     *    ⚠️ 我前面两次构造都**没走到这一支**（残留是 0），
     *       所以"先丢残留"那三行在那些用例里根本没被执行。 */
    audio_capture_reset(&cap);
    {
      const int32_t three2[3] = { 41, 42, 43 };   /* 1.5 帧 */
      /* out_cap 给足（>= 1 帧）：给 2 也能凑出 1 帧，但那样"留下 1 个样本"就是假的。 */
      audio_capture_feed(&cap, (const uint8_t*)three2, sizeof(three2), out, 4, &n);
      check(cap.len == 1, "先留下 **1 个样本**（半个帧）的残留");
      const uint32_t d1 = cap.overflow_drops;
      /* 🔴 必须**比缓冲上限还大**：残留 1 + 本次 N > 512 ⇒ N >= 512。
       * 我原来写 `MAX - 2`（=510），总和只有 511 ⇒ **根本没触发溢出**，
       * 于是那两条断言在测一个没发生的事（报"丢 0"）。 */
      std::vector<int32_t> lots(AUDIO_CAPTURE_MAX_SAMPLES);   /* 512 */
      for (size_t i = 0; i < lots.size(); ++i) lots[i] = 9000 + (int32_t)i;
      std::vector<int32_t> o5(AUDIO_CAPTURE_MAX_SAMPLES - 5);
      const uint32_t f5 = audio_capture_feed(&cap, (const uint8_t*)lots.data(),
                                             lots.size() * 4, o5.data(),
                                             (uint32_t)o5.size(), &n);
      const uint32_t dropped1 = cap.overflow_drops - d1;
      printf("       [info] 带残留时放不下：丢 %u，交出 %u 帧，len=%u\n",
             (unsigned)dropped1, (unsigned)f5, (unsigned)cap.len);
      check(dropped1 >= 1, "**那半个帧被丢掉了**（丢弃量 >= 1）");
      check((cap.len % 2) == 0,
            "**【len】重新成为整帧的整数倍**（否则通道从此反过来）");
      check(cap.len <= AUDIO_CAPTURE_MAX_SAMPLES, "**没写越界**（len 不超上限）");

      /* ⚠️ 如实记账：路径②里那句 `if (drop > c->len) drop = ...` 的夹取
       *    **现在走不到了** —— 因为"先丢残留"已经保证 `c->len` 是整帧倍数，
       *    而 `drop` 也是整帧倍数且不超过 `need + ch - 1`。
       *    我试过把它删掉，**全套 55 项照样全绿**。
       *    ⇒ 保留它是**防御性**的（万一将来有人改了上面的丢弃顺序），
       *      但必须写明**它没有被测试守住**，而不是假装它是一条有效防线。 */
      check(1, "（已知：drop 的夹取是防御性的，本组用例覆盖不到它）");
    }

    /* 单次超长：喂满整个缓冲再多一些 */
    audio_capture_reset(&cap);
    std::vector<int32_t> big(AUDIO_CAPTURE_MAX_SAMPLES + 10);
    for (size_t i = 0; i < big.size(); ++i) big[i] = (int32_t)i;
    std::vector<int32_t> got(AUDIO_CAPTURE_MAX_SAMPLES);
    f = audio_capture_feed(&cap, (const uint8_t*)big.data(), big.size() * 4,
                           got.data(), (uint32_t)got.size(), &n);
    check(cap.overflow_drops > 0, "**超长读取被记为 overflow_drops**（不是静默丢）");
    check(f * 2 <= AUDIO_CAPTURE_MAX_SAMPLES, "交出的帧数不超过缓冲容量");
    /* 🔴 关键：交出的必须是**最后**一段，且首样本是偶数偏移（= 整帧对齐） */
    if (f > 0) {
      const int32_t expect_first = (int32_t)(big.size() - (size_t)f * 2);
      printf("       [info] 超长读取：丢 %u，交出 %u 帧，首样本 %d（期望 %d）\n",
             (unsigned)cap.overflow_drops, (unsigned)f, got[0], expect_first);
      check(got[0] == expect_first, "**保留的是最后一段**（且起点在帧边界上）");
    }
  }

  /* ---- 6. flush_partial ---- */
  printf("\n[6] flush_partial\n");
  {
    audio_capture_t cap;
    audio_capture_init(&cap, 2);
    const int32_t a[3] = { 1, 2, 3 };
    int32_t out[4] = {0};
    audio_capture_feed(&cap, (const uint8_t*)a, sizeof(a), out, 4, nullptr);
    check(audio_capture_pending(&cap) == 1, "有 1 个残留");
    check(audio_capture_flush_partial(&cap) == 1, "flush 丢掉 1 个样本");
    check(audio_capture_pending(&cap) == 0, "flush 后没有残留");
    /* flush 之后再喂，帧边界应当从**新的**开始 */
    const int32_t b[2] = { 7, 8 };
    const uint32_t f = audio_capture_feed(&cap, (const uint8_t*)b, sizeof(b), out, 4, nullptr);
    check(f == 1 && out[0] == 7 && out[1] == 8,
          "**flush 后第一帧是 {7,8}**（旧残留没污染新数据）");
  }

  /* ---- 7. 配置与边界 ---- */
  printf("\n[7] 配置与边界\n");
  {
    audio_capture_t cap;
    audio_capture_init(&cap, 2);
    int32_t out[4] = {0};
    check(audio_capture_feed(nullptr, (const uint8_t*)out, 8, out, 4, nullptr) == 0,
          "cap=nullptr -> 0");
    check(audio_capture_feed(&cap, nullptr, 8, out, 4, nullptr) == 0,
          "bytes=nullptr -> 0");
    /* out=nullptr：**不消费**缓冲 */
    const int32_t s[4] = { 1, 2, 3, 4 };
    audio_capture_feed(&cap, (const uint8_t*)s, sizeof(s), nullptr, 0, nullptr);
    check(audio_capture_pending(&cap) == 0 && cap.frames_out == 0,
          "**out=nullptr 时不消费缓冲**（数据不会凭空消失）");
    uint32_t n = 0;
    const uint32_t f = audio_capture_feed(&cap, (const uint8_t*)s, 0, out, 4, &n);
    check(f == 2, "随后仍能取出那 2 帧");
    check(cap.frames_out == 2, "frames_out 记到 2");

    /* channels = 0 -> 拒绝 */
    audio_capture_init(&cap, 0);
    check(audio_capture_feed(&cap, (const uint8_t*)s, sizeof(s), out, 4, nullptr) == 0,
          "**channels=0 -> 拒绝**（未配置的采集器不该假装工作）");
    check(cap.reads == 0, "被拒绝的调用不计入 reads");

    /* reset 保留通道数 */
    audio_capture_init(&cap, 2);
    audio_capture_feed(&cap, (const uint8_t*)s, sizeof(s), out, 4, nullptr);
    audio_capture_reset(&cap);
    check(cap.channels == 2, "**reset 保留通道数**（清了会让采集静默停摆）");
    check(cap.len == 0 && cap.frames_out == 0, "reset 清空内容与计数");

    /* set_channels 清空缓冲 */
    audio_capture_init(&cap, 2);
    audio_capture_feed(&cap, (const uint8_t*)s, 3 * 4, out, 4, nullptr);
    audio_capture_set_channels(&cap, 4);
    check(cap.len == 0, "**改通道数会清空缓冲**（旧帧边界不再有意义）");
    check(cap.channels == 4, "通道数已更新");
  }

  /* ---- 7b. 🔴 每次 feed 之后：交出的必须是整帧、缓冲不超过一帧 ---- */
  printf("\n[7b] 对齐后置条件\n");
  {
    /* 两条不变量，逐次断言：
     *   ① 交出的样本数必须是 `channels` 的整数倍（永不交出半个帧）；
     *   ② 缓冲里的残留必须 **< channels**（即不足一帧）——
     *      否则就是"该交的帧没交出去"，而那会让通道从此错位。
     *
     *   ② 用"喂进去的总样本 - 交出的总样本"算出来 —— 这是从外部
     *      唯一能观察到的量。
     *
     * ⚠️ 我第一版把 ② 写成"残留只来自本次输入的尾部"，那是**错的**：
     *    `drain` 会把能凑成的帧都交出去，所以残留永远等于 `本次输入 % ch`，
     *    与"来自哪一次输入"无关。那条断言 8 种长度都红，而实现是对的。 */
    audio_capture_t cap;
    audio_capture_init(&cap, 2);
    int32_t o[64];
    int bad = 0;
    uint64_t fed = 0, got_total = 0;
    for (size_t n = 1; n <= 17; ++n) {
      std::vector<int32_t> in(n);
      for (size_t i = 0; i < n; ++i) in[i] = (int32_t)(n * 100 + i);
      uint32_t got = 0;
      fed += n;
      audio_capture_feed(&cap, (const uint8_t*)in.data(), n * 4, o, 64, &got);
      got_total += got;
      if (got % 2 != 0) {
        ++bad;
        printf("       [diag] n=%u 交出奇数个样本 %u\n", (unsigned)n, (unsigned)got);
      }
      const uint64_t residual = fed - got_total;
      if (residual >= 2) {
        ++bad;
        printf("       [diag] n=%u 残留=%u（>= 一帧 ⇒ 该交的帧没交出去）\n",
               (unsigned)n, (unsigned)residual);
      }
      /* 观察量与推算值必须一致 */
      if (cap.pending != residual) {
        ++bad;
        printf("       [diag] n=%u pending=%u 推算残留=%u\n",
               (unsigned)n, (unsigned)cap.pending, (unsigned)residual);
      }
    }
    check(bad == 0,
          "**每次交出整帧，且缓冲残留恒 < channels**（从外部推算核对）");
  }

  /* ---- 8. 与 audio_pcm / audio_level 一起跑 ---- */
  printf("\n[8] 接上下游\n");
  {
    /* 2 通道交错，通道 0 是方波（响），通道 1 恒 0 */
    audio_capture_t cap;
    audio_capture_init(&cap, 2);
    std::vector<int32_t> inter;
    for (int i = 0; i < 200; ++i) {
      inter.push_back((i / 8) % 2 ? 400000 : -400000);   /* 左对齐 24 位量级 */
      inter.push_back(0);
    }
    std::vector<uint8_t> bytes(inter.size() * 4);
    for (size_t i = 0; i < inter.size(); ++i) memcpy(&bytes[i * 4], &inter[i], 4);

    audio_pcm_config_t cfg = audio_pcm_config_default();
    cfg.channels = 2; cfg.channel = 0; cfg.align = AUDIO_ALIGN_LEFT; cfg.shift = 8;
    audio_level_state_t st; audio_level_init(&st);
    audio_level_config_t lcfg = audio_level_config_default();
    lcfg.channel = 0; lcfg.channels = 1;

    int32_t chunk[64];
    uint32_t total_frames = 0;
    audio_level_t lv;
    memset(&lv, 0, sizeof(lv));
    /* 每次只给 3 个样本 —— 与"每次给整帧"必须得到同样的电平 */
    for (size_t pos = 0; pos + 3 <= inter.size(); pos += 3) {
      uint32_t n = 0;
      const uint32_t f = audio_capture_feed(&cap, &bytes[pos * 4], 3 * 4,
                                            chunk, 64, &n);
      if (f == 0) continue;
      int16_t pcm[64];
      const uint32_t got = audio_pcm_downmix(pcm, 64, chunk, n, &cfg);
      if (got) { audio_level_feed(&st, &lcfg, pcm, got, &lv); total_frames += got; }
    }
    printf("       [info] 采集 %u 帧，最终电平 rms=%u peak=%u baseline=%u voice=%d\n",
           (unsigned)total_frames, (unsigned)lv.rms, (unsigned)lv.peak,
           (unsigned)lv.baseline, lv.voice);
    check(total_frames > 50, "**累积器 -> downmix -> level 整条链路能跑通**");
    check(lv.peak > 0, "而且确实算出了非零峰值（不是整条链路静默为空）");
  }

  /* ---- 9. 🔴 一键流水线：字节 -> 累积 -> 降混 -> 电平 ---- */
  printf("\n[9] 流水线（接上下游）\n");
  {
    /* 这一节要证明的是**三块孤岛真的接上了**：
     * `audio_capture` / `audio_pcm` / `audio_level` 此前都只有测试在调，
     * 没有任何生产调用点。 */
    audio_pipeline_t pipe;
    audio_pipeline_init(&pipe, 2, 48000);
    check(pipe.level.channels == 1 && pipe.level.channel == 0,
          "**downmix 之后按单声道取样**（写成 2 会算错却不报错）");
    check(pipe.level.sample_rate == 48000, "采样率没被截断（48000 而非 128）");
    check(!audio_pipeline_baseline_ready(&pipe), "刚开始基线不可信");

    /* 造 2 通道交错：通道 0 = 方波（响），通道 1 = 0 */
    std::vector<int32_t> inter;
    for (int i = 0; i < 4000; ++i) {
      inter.push_back((i / 16) % 2 ? 2000000 : -2000000);
      inter.push_back(0);
    }
    std::vector<uint8_t> bytes(inter.size() * 4);
    for (size_t i = 0; i < inter.size(); ++i) memcpy(&bytes[i * 4], &inter[i], 4);

    /* 每次只喂 3 个样本（奇数、跨帧）—— 结果必须与"每次喂整帧"一致 */
    audio_level_t lv;
    uint32_t processed = 0;
    for (size_t pos = 0; pos + 3 <= inter.size(); pos += 3) {
      processed += audio_pipeline_step(&pipe, &bytes[pos * 4], 3 * 4, &lv);
    }
    printf("       [info] 流水线处理 %u 个单声道样本，rms=%u peak=%u baseline=%u voice=%d\n",
           (unsigned)processed, (unsigned)lv.rms, (unsigned)lv.peak,
           (unsigned)lv.baseline, lv.voice);
    check(processed > 1000, "**整条链路真的跑起来了**（不是静默为空）");
    check(lv.peak > 0, "算出了非零峰值");
    check(pipe.calls_with_output > 0, "有产出的调用被计数");
    check(pipe.downmix_partial_drops == 0,
          "**没有样本在下游被静默丢掉**（downmix 的尾巴记账为 0）");
    check(audio_pipeline_baseline_ready(&pipe), "跑够帧之后基线可信");

    /* 空输入不该产生任何产出，也不该崩 */
    const uint32_t before_total = pipe.frames_total;
    check(audio_pipeline_step(&pipe, nullptr, 0, nullptr) == 0, "空输入 -> 0");
    check(audio_pipeline_step(&pipe, bytes.data(), 0, nullptr) == 0, "0 字节 -> 0");
    check(pipe.frames_total == before_total, "**空输入不改变已处理帧数**");

    /* reset 保留配置 */
    audio_pipeline_reset(&pipe);
    check(pipe.cap.channels == 2 && pipe.level.sample_rate == 48000,
          "**reset 保留配置**（通道数与采样率）");
    check(pipe.frames_total == 0 && pipe.calls == 0, "reset 清空状态与计数");
    check(!audio_pipeline_baseline_ready(&pipe), "reset 后基线重新不可信");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
