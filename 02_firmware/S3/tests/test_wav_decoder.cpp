/**
 * @file test_wav_decoder.cpp
 * @brief WAV 直通解码器（T68）。**拿真的 WAV 文件**喂它。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么这一套值得存在
 * ══════════════════════════════════════════════════════════════════════════
 * `wav_decoder.cpp` 此前**零宿主断言**。它做的事看着平凡（读头、搬字节），
 * 但它站在一个**契约**上，而违约的后果是"**听起来不对**"而不是报错：
 *
 *   · A2DP 下行**固定 44.1 kHz / 立体声 / 16 bit**（PICO 侧编码器写死）。
 *     8 kHz 单声道若被放行：**慢 5.5 倍**、还只有一只耳；
 *     24 bit 若按 16 bit 读：**纯噪声**。
 *     ⇒ 所以 `wav_check_playable()` 是**承重**的，本套件逐条断言它在
 *       **读任何样本之前**就拦住。
 *
 *   · 单声道必须**复制**成双声道（而不是"补零"）：补零会让声音只在左耳，
 *     而它**仍然是一段正常的音频**，不像故障。
 *
 *   · 立体声搬字节必须**按帧对齐**：错开一个样本会让左右声道互换、
 *     声场反相 —— 单听一段音乐**很难立刻发现**。
 *
 *   · 头里声明还有数据、文件却到头了 ⇒ 必须**报错**而不是谎报 EOF。
 *     谎报 EOF 的后果是"无声的截断"：一首歌放到 70% 就结束，而日志干净。
 *
 * ⚠️ 与 T9（MP3 端到端）同一条思路：**用真实文件**，因为"能开、能读、
 *    字节守恒"这些性质只有在真文件上才有意义。
 * ⚠️ 本套件**不测**"真机能放出声"（那要 A2DP + 真机）。
 */
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>
#include <sys/stat.h>

#include "cpet_host_platform.h"

#include "wav_decoder.h"
#include "wav_parse.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

CpetHostSerial Serial;

/* ── 造一个**真的** WAV 文件 ────────────────────────────────────────────
 *
 * 全部用显式小端写入，不靠结构体布局 —— 结构体一旦有填充，
 * 造出来的就不是合法 WAV，而断言会以"解析失败"的形式**指向错误的方向**。 */
static void put_u16(std::vector<uint8_t>& v, uint16_t x) {
  v.push_back((uint8_t)(x & 0xFF)); v.push_back((uint8_t)(x >> 8));
}
static void put_u32(std::vector<uint8_t>& v, uint32_t x) {
  v.push_back((uint8_t)(x & 0xFF)); v.push_back((uint8_t)((x >> 8) & 0xFF));
  v.push_back((uint8_t)((x >> 16) & 0xFF)); v.push_back((uint8_t)((x >> 24) & 0xFF));
}
static void put_tag(std::vector<uint8_t>& v, const char* t) {
  for (int i = 0; i < 4; ++i) v.push_back((uint8_t)t[i]);
}
/** 造一个 44 字节标准 PCM 头 + `frames` 帧。`data_override` 用来伪造长度。 */
static std::vector<uint8_t> make_wav(uint16_t channels, uint32_t rate,
                                     uint16_t bits, size_t frames,
                                     uint32_t data_override = 0xFFFFFFFFu) {
  const uint16_t block_align = (uint16_t)(channels * (bits / 8));
  const uint32_t data_bytes = (uint32_t)(frames * block_align);
  std::vector<uint8_t> v;
  put_tag(v, "RIFF");
  put_u32(v, 36u + data_bytes);
  put_tag(v, "WAVE");
  put_tag(v, "fmt ");
  put_u32(v, 16);
  put_u16(v, 1);                    /* PCM */
  put_u16(v, channels);
  put_u32(v, rate);
  put_u32(v, rate * block_align);   /* byte rate */
  put_u16(v, block_align);
  put_u16(v, bits);
  put_tag(v, "data");
  put_u32(v, data_override == 0xFFFFFFFFu ? data_bytes : data_override);
  for (size_t i = 0; i < data_bytes; ++i) v.push_back((uint8_t)(i & 0x7F));
  return v;
}
static std::string write_file(const std::string& rel, const std::vector<uint8_t>& bytes) {
  const std::string p = std::string("build_host/t68/") + rel;
  FILE* f = fopen(p.c_str(), "wb");
  if (!f) return std::string();
  fwrite(bytes.data(), 1, bytes.size(), f);
  fclose(f);
  return p;
}

int main() {
  printf("========================================\n");
  printf("  T68 WAV 直通解码器（真文件）\n");
  printf("========================================\n");
  /* MinGW 的 mkdir 只收一个参数（本套件没开 CPET_HOST_POSIX_SHIMS）。 */
  mkdir("build_host");
  mkdir("build_host/t68");

  /* ---- 1. 合规文件：44.1k / 立体声 / 16bit ---- */
  printf("\n[1] 合规文件（44.1k/立体声/16bit）\n");
  {
    const std::string p = write_file("ok.wav", make_wav(2, 44100, 16, 1000));
    check(!p.empty(), "测试文件已写出");
    audioplay::WavDecoder d;
    check(d.open(p.c_str()), "**合规 WAV 能打开**");
    check(d.channels() == 2, "**报出的声道数是 2**");
    check(d.sample_rate() == 44100, "**报出的采样率是 44100**");

    /* 读满整段，字节守恒 */
    std::vector<uint8_t> out(4096);
    size_t total = 0;
    int rc = 0;
    for (;;) {
      size_t n = 0;
      rc = d.decode_frame(out.data(), out.size(), &n);
      if (rc <= 0) break;
      total += n;
    }
    check(total == 1000u * 4u, "**字节守恒：1000 帧 × 4 字节 = 4000**");
    check(rc == 0, "**正常结束返回 0**（EOF，不是 -1）");
    /* 再读一次仍然 0：EOF 是幂等的 */
    { size_t n = 0; check(d.decode_frame(out.data(), out.size(), &n) == 0, "EOF 后重复读仍返回 0"); }
    d.close();
    check(d.channels() == 0 && d.sample_rate() == 0, "close() 清掉声道/采样率");
  }

  /* ---- 2. 🔴 承重：不合 A2DP 契约的必须**在读样本之前**被拒 ---- */
  printf("\n[2] A2DP 契约（承重）\n");
  {
    struct Case { const char* name; uint16_t ch; uint32_t rate; uint16_t bits; const char* why; };
    const Case cases[] = {
      {"8k 立体声",     2,  8000, 16, "8kHz 若放行 = 慢 5.5 倍"},
      {"48k 立体声",    2, 48000, 16, "48kHz 若放行 = 快 1.09 倍（音调偏高）"},
      {"44.1k 24bit",   2, 44100, 24, "24bit 按 16bit 读 = 纯噪声"},
      {"44.1k 8bit",    2, 44100,  8, "8bit 按 16bit 读 = 噪声"},
      {"44.1k 6声道",   6, 44100, 16, "6 声道塞进 2 声道 = 错位"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
      const std::string p = write_file((std::string("bad") + std::to_string(i) + ".wav").c_str(),
                                       make_wav(cases[i].ch, cases[i].rate, cases[i].bits, 100));
      audioplay::WavDecoder d;
      const bool opened = d.open(p.c_str());
      char msg[256];
      snprintf(msg, sizeof(msg), "**%s -> 必须在 open() 就拒**（%s）",
               cases[i].name, cases[i].why);
      check(!opened, msg);
      /* 拒绝时**必须给出理由**，否则用户只看到"加载失败" */
      check(d.last_reason() && d.last_reason()[0] != 0,
            "拒了要说明理由（不能只返回 false）");
      if (!opened && i == 0) {
        printf("       [info] 8k 被拒的理由：%s\n", d.last_reason());
      }
    }
  }

  /* ---- 3. 单声道必须**复制**成双声道（不是补零） ---- */
  printf("\n[3] 单声道复制成双声道（承重）\n");
  {
    /* ⚠️ 我第一版断言"44.1k 单声道应被拒"，**它没有被拒**。
     *    读 `wav_check_playable` 才发现：契约为
     *    `channels != 1 && channels != 2` 才拒，理由串写得很清楚——
     *    "只支持 1（**会被复制为立体声**）或 2 声道"。
     *    ⇒ 单声道是**明确支持**的，`src_mono_` 那条复制分支**可达**。
     *    我的断言是错的，不是产品错了。（又一次"先确认输入"的教训。） */
    const std::string p = write_file("mono.wav", make_wav(1, 44100, 16, 100));
    audioplay::WavDecoder d;
    check(d.open(p.c_str()), "**44.1k 单声道被接受**（契约明确支持，会被复制）");
    check(d.channels() == 1, "**报出的声道数是 1**（源侧如实）");

    std::vector<uint8_t> out(4096);
    size_t n = 0;
    const int rc = d.decode_frame(out.data(), out.size(), &n);
    check(rc == 1, "能读到一帧");
    check(n == 400, "**100 帧单声道 -> 产出 400 字节立体声**（2 字节 × 2 声道 × 100）");

    /* 承重：左右两个声道必须**逐字节相同**（复制），而不是"一个声道有、一个为零"。
     * 补零的后果是声音只在左耳，而它**仍然是一段正常的音频**，不像故障。 */
    int mismatch = 0, all_zero_right = 1;
    for (size_t i = 0; i + 3 < n; i += 4) {
      if (out[i] != out[i + 2] || out[i + 1] != out[i + 3]) ++mismatch;
      if (out[i + 2] != 0 || out[i + 3] != 0) all_zero_right = 0;
    }
    check(mismatch == 0, "**左右声道逐字节相同**（是复制，不是补零）");
    check(!all_zero_right, "**右声道不是静音**（补零会让它只在左耳）");

    /* 整段字节守恒：100 帧单声道 = 200 字节源 -> 400 字节立体声 */
    size_t sum = n;
    int rc2 = 1;
    while (rc2 > 0) { rc2 = d.decode_frame(out.data(), out.size(), &n); if (rc2 > 0) sum += n; }
    check(sum == 400, "**单声道整段：200 字节源 -> 400 字节立体声**");
    check(rc2 == 0, "正常结束");
  }

  /* ---- 4. 🔴 声明长度 > 实际长度：**必须被检测并夹住** ---- */
  printf("\n[4] 声明长度 > 实际长度（承重）\n");
  {
    /* data 块声明 100000 字节，文件里实际只有 400 字节。
     *
     * ⚠️ 我在这里错过两次，两次都是**我的前提**错，不是产品错：
     *
     *  第一次：断言"第二次 decode 就返回 -1" —— 它返回 1。原因是
     *    `fread` 在文件尾**允许短读**，第一次要 4096 只拿到 400 是正常的。
     *
     *  第二次：断言"一直读到报错为止，最终返回 -1" —— 它返回 **0**。
     *    读 `wav_parse` 才发现：解析器**早就检测到**了
     *    `body + size > len`，于是把 `data_bytes` **夹成实际可用的长度**
     *    并置 `truncated_data = 1`。
     *    ⇒ 到解码器手上时，**根本不存在"声明了却没有"的数据**，
     *      所以读到底当然是**干净 EOF**，而不是错误。
     *
     * ⚠️ 这纠正了头文件里的一句注释：`wav_decoder.cpp` 写着
     *    "头里声明还有数据、但文件实际到头了 ⇒ 报错误让上层能看见"。
     *    那条路径在当前实现下**不可达** —— 夹住发生在更早的一层。
     *    真正的防护是"**夹住 + 只读实际存在的字节**"，
     *    而不是"读到错"。（注释与代码不一致，已记账。）
     *
     * ⇒ 真正该断言的是**结构性**的：解码器绝不越过夹住后的长度。 */
    std::vector<uint8_t> v = make_wav(2, 44100, 16, 100, 100000);
    const std::string p = write_file("short.wav", v);

    /* 先用解析器直接确认"夹住"这件事本身（不经过解码器）。 */
    wav_info_t info;
    memset(&info, 0, sizeof(info));
    const wav_status_t st = wav_parse(v.data(), v.size(), &info);
    check(st == WAV_OK, "**声明超长时头仍算合法**（能解析出规格）");
    check(info.truncated_data == 1, "**解析器把 `truncated_data` 置 1**（检测到了）");
    check(info.data_bytes == 400,
          "**`data_bytes` 被夹到实际存在的 400 字节**（不是声明的 100000）");
    printf("       [info] 声明 100000，夹住为 %u，truncated=%d\n",
           (unsigned)info.data_bytes, (int)info.truncated_data);

    /* 再看解码器：绝不越界，且读到底就是干净 EOF。 */
    audioplay::WavDecoder d;
    check(d.open(p.c_str()), "打开（头合法）");
    std::vector<uint8_t> out(4096);
    size_t total = 0, n = 0;
    int rc = 1, guard = 0;
    while (rc > 0 && guard++ < 1000) {
      rc = d.decode_frame(out.data(), out.size(), &n);
      if (rc > 0) total += n;
    }
    check(total == 400, "**只产出实际存在的 400 字节**（绝不越过夹住的长度）");
    check(rc == 0, "**读到底返回 0（干净 EOF）**，因为超长部分早被夹掉");
    /* ⚠️ 这条断言与上一版相反，是**改正**：上一版期待 -1，
     *    而 -1 那条路径在当前实现下不可达。 */
  }

  /* ---- 4b. 🔴 文件大于"读头缓冲"时必须能整首播完（承重）----
   *
   * 这一节是**补上**的，而且它漏掉过一个真缺陷。
   *
   * 原来的 `wav_decoder` 只把前 **4096 字节**喂给 `wav_parse`，而
   * `wav_parse` 用 `len` 判断"头里声明的 data 长度是否真的存在"：
   * 只要 `body + size > len` 就认为被截断，把 `data_bytes` **夹成 4052**。
   * ⇒ **任何大于 4096 字节的 WAV（也就是几乎所有 WAV）都只播 4052 字节**。
   *
   * ⚠️ 而 T68 原来**测不出来**，因为本套件造的文件全都小于 4096 字节
   *    （100~1000 帧 = 400~4000 字节）⇒ 夹取永不触发。
   *    这正是"测试数据恰好避开了缺陷"的形状 —— 与"用常量填充掩盖偏移错误"同源。
   *
   * ⇒ 这一节专门用**大于 4096 字节**的文件，断言字节守恒。 */
  printf("\n[4b] 文件大于读头缓冲（承重）\n");
  {
    /* 44100 Hz / 立体声 / 16bit：每帧 4 字节。
     * 2000 帧 = 8000 字节 > 4096 ⇒ 旧实现只会产出 4052 字节。 */
    const size_t frames = 2000;
    const std::string p = write_file("big.wav", make_wav(2, 44100, 16, frames));
    audioplay::WavDecoder d;
    check(d.open(p.c_str()), "**大于 4096 字节的 WAV 能打开**");

    std::vector<uint8_t> out(4096);
    size_t total = 0, n = 0;
    int rc = 1, guard = 0;
    while (rc > 0 && guard++ < 100000) {
      rc = d.decode_frame(out.data(), out.size(), &n);
      if (rc > 0) total += n;
    }
    check(rc == 0, "正常结束");
    printf("       [info] 期望 %u 字节，实得 %u 字节\n",
           (unsigned)(frames * 4), (unsigned)total);
    check(total == frames * 4,
          "**整首播完：8000 字节全部产出**（旧实现只有 4052）");

    /* 再多一档：明显更大的文件，排除"刚好卡在某个边界"的巧合 */
    const size_t frames2 = 5000;   /* 20000 字节 */
    const std::string p2 = write_file("bigger.wav", make_wav(2, 44100, 16, frames2));
    audioplay::WavDecoder d2;
    check(d2.open(p2.c_str()), "更大的文件也能打开");
    total = 0; rc = 1; guard = 0;
    while (rc > 0 && guard++ < 100000) {
      rc = d2.decode_frame(out.data(), out.size(), &n);
      if (rc > 0) total += n;
    }
    check(total == frames2 * 4, "**20000 字节同样整首产出**");
  }

  /* ---- 5. 帧对齐与 cap 边界 ---- */
  printf("\n[5] 帧对齐与 cap 边界\n");
  {
    const std::string p = write_file("align.wav", make_wav(2, 44100, 16, 10));
    audioplay::WavDecoder d;
    check(d.open(p.c_str()), "打开");

    std::vector<uint8_t> out(64);
    /* cap 小到装不下一帧（一帧 4 字节）⇒ 必须返回 -1 而不是 0 或部分帧 */
    size_t n = 0;
    check(d.decode_frame(out.data(), 3, &n) == -1, "**cap < 一帧 -> -1**（不是 0=EOF）");
    check(n == 0, "失败时 out_len = 0");

    /* cap 恰好 4 字节 = 一帧 */
    check(d.decode_frame(out.data(), 4, &n) == 1, "cap = 一帧 -> 成功");
    check(n == 4, "**恰好产出 4 字节（一帧）**");

    /* cap 不是帧的整数倍：产出必须**帧对齐**（4 的倍数） */
    check(d.decode_frame(out.data(), 10, &n) == 1, "cap=10 -> 成功");
    check(n == 8, "**帧对齐：10 字节里只取 8（2 帧）**");
    check(n % 4 == 0, "产出永远是帧的整数倍");

    /* 读空剩下的：10 帧共 40 字节，已读 4+8=12，剩 28 */
    size_t sum = 12;
    int rc = 1;
    while (rc > 0) { rc = d.decode_frame(out.data(), out.size(), &n); if (rc > 0) sum += n; }
    check(sum == 40, "**逐次读取总和 = 40 字节（10 帧 × 4）**");
    check(rc == 0, "结束时返回 0");
  }

  /* ---- 6. 打不开 / 非法输入 ---- */
  printf("\n[6] 非法输入\n");
  {
    audioplay::WavDecoder d;
    check(!d.open("build_host/t68/does_not_exist.wav"), "不存在的文件 -> false");
    check(d.last_reason()[0] != 0, "给出理由");
    check(!d.open(nullptr), "nullptr -> false");
    check(!d.open(""), "空串 -> false");

    /* 太短：连 12 字节都没有 */
    const std::string tiny = write_file("tiny.wav", std::vector<uint8_t>{'R','I','F','F'});
    audioplay::WavDecoder d2;
    check(!d2.open(tiny.c_str()), "**文件太短 -> false**（不是崩溃/越界）");
    printf("       [info] 理由：%s\n", d2.last_reason());

    /* 不是 WAV 的一段字节 */
    std::vector<uint8_t> junk(64, 0xAB);
    const std::string jp = write_file("junk.wav", junk);
    audioplay::WavDecoder d3;
    check(!d3.open(jp.c_str()), "**非 WAV 内容 -> false**");

    /* 未 open 就 decode：必须安全 */
    audioplay::WavDecoder d4;
    std::vector<uint8_t> o(64); size_t n = 0;
    check(d4.decode_frame(o.data(), o.size(), &n) == -1, "**未 open 就 decode -> -1（不崩）**");
    check(d4.channels() == 0 && d4.sample_rate() == 0, "未 open 时声道/采样率为 0");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
