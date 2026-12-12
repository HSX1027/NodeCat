/**
 * @file test_wav_parse.cpp
 * @brief WAV 头解析（T59）。
 *
 * 解析 WAV 头的失败模式不是"报错"，而是**算出一个偏移、然后拿它去当数据**：
 * 偏移错一个字节 ⇒ 之后全是噪声，而**每一层都觉得自己成功**。
 *
 * | 断言 | 防的是 |
 * |---|---|
 * | `data` 在 `fmt ` **之前** | 假定"第一个块是 fmt"|
 * | 夹一个**奇数长度**的块 | 忘了跳 padding ⇒ 之后块头全错位 |
 * | `data` 长度写 **0** / **0xFFFFFFFF** | 当成"没有数据"⇒ 整首曲子消失 |
 * | `wFormatTag = 2/3`（ADPCM/浮点）| 按 PCM 放 ⇒ **噪声而不报错** |
 * | `block_align` 与算出来的**不一致** | 帧边界错 ⇒ 噪声，且**没人知道** |
 * | 声明长度**超过缓冲** | 当成合法的短数据 ⇒ 尾部噪声 |
 *
 * ⚠️ 本套**不测**"能不能播放" —— 本轮只交付解析器，`.wav` **仍在白名单外**
 *    （见 `wav_parse.h` 的分层说明）。它能证明的是"头解析对了"，
 *    **不能**证明"WAV 能放"。
 *
 * ⚠️ 我在同一个 helper 上连错三次，三次都表现为
 *    **"断言看起来在测某个输入，而那个输入从来没被构造出来"**：
 *    `data_size_field ? x : 真实长度` 把 0 回填掉了；接着又把哨兵与真实
 *    长度弄反；`put_fmt` 同一个写法。⇒ 最后统一成一条规则：
 *    `0xFFFFFFFF` 是默认值 = "写真实长度"，**其它值一律原样写入**。
 */
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <vector>
#include <string>

#include "wav_parse.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static void put32(std::vector<uint8_t>& v, uint32_t x) {
  v.push_back((uint8_t)(x & 0xFF));
  v.push_back((uint8_t)((x >> 8) & 0xFF));
  v.push_back((uint8_t)((x >> 16) & 0xFF));
  v.push_back((uint8_t)((x >> 24) & 0xFF));
}
static void put16(std::vector<uint8_t>& v, uint16_t x) {
  v.push_back((uint8_t)(x & 0xFF));
  v.push_back((uint8_t)((x >> 8) & 0xFF));
}
static void putcc(std::vector<uint8_t>& v, const char* cc) {
  for (int i = 0; i < 4; ++i) v.push_back((uint8_t)cc[i]);
}
static void patch32(std::vector<uint8_t>& v, size_t at, uint32_t x) {
  v[at + 0] = (uint8_t)(x & 0xFF);
  v[at + 1] = (uint8_t)((x >> 8) & 0xFF);
  v[at + 2] = (uint8_t)((x >> 16) & 0xFF);
  v[at + 3] = (uint8_t)((x >> 24) & 0xFF);
}

/** `fmt ` 块。`size_override` 默认 `0xFFFFFFFF` = 写标准的 16。 */
static void put_fmt(std::vector<uint8_t>& v, uint16_t tag, uint16_t ch, uint32_t rate,
                    uint16_t bits, uint16_t block_align_override = 0,
                    uint32_t size_override = 0xFFFFFFFFu) {
  const uint16_t align = block_align_override ? block_align_override
                                              : (uint16_t)(ch * (bits / 8));
  putcc(v, "fmt ");
  put32(v, (size_override == 0xFFFFFFFFu) ? 16u : size_override);
  put16(v, tag);
  put16(v, ch);
  put32(v, rate);
  put32(v, rate * align);
  put16(v, align);
  put16(v, bits);
}

/** `data_size_field` 默认 `0xFFFFFFFF` = **写真实长度**；其它值**原样写入**。 */
static std::vector<uint8_t> make_wav(uint16_t ch, uint32_t rate, uint16_t bits,
                                     size_t data_bytes,
                                     uint32_t data_size_field = 0xFFFFFFFFu) {
  std::vector<uint8_t> v;
  putcc(v, "RIFF");
  const size_t riff_size_at = v.size();
  put32(v, 0);
  putcc(v, "WAVE");
  put_fmt(v, 1, ch, rate, bits);
  putcc(v, "data");
  put32(v, (data_size_field == 0xFFFFFFFFu) ? (uint32_t)data_bytes : data_size_field);
  for (size_t i = 0; i < data_bytes; ++i) v.push_back((uint8_t)(i & 0xFF));
  patch32(v, riff_size_at, (uint32_t)(v.size() - 8));
  return v;
}

int main() {
  printf("=== WAV 头解析（T59）===\n\n");

  printf("[1] 常规\n");
  {
    const std::vector<uint8_t> w = make_wav(2, 44100, 16, 4000);
    wav_info_t info;
    const wav_status_t s = wav_parse(w.data(), w.size(), &info);
    printf("       [info] %s  ch=%u rate=%u bits=%u data@%u len=%u\n",
           wav_status_name(s), info.channels, info.sample_rate, info.bits,
           (unsigned)info.data_offset, (unsigned)info.data_bytes);
    check(s == WAV_OK, "标准 44.1k/立体声/16bit 解析成功");
    check(info.channels == 2 && info.sample_rate == 44100 && info.bits == 16, "规格正确");
    check(info.data_offset == 44, "**data 偏移 = 44**（12 + 8+16 + 8）");
    check(info.data_bytes == 4000, "data 长度正确");
    check(!info.data_len_unknown && !info.truncated_data, "未标记异常");
    check(wav_frame_bytes(&info) == 4, "帧长 = 2ch x 2B = 4");
    check(wav_block_align_agrees(&info) == 1, "block_align 与算出来的一致");
    printf("       [info] 时长 %u ms\n", (unsigned)wav_duration_ms(&info));
    check(wav_duration_ms(&info) == 22, "时长 1000/44100 s = 22ms");
  }

  printf("\n[2] 块顺序不保证\n");
  {
    std::vector<uint8_t> v;
    putcc(v, "RIFF"); put32(v, 0); putcc(v, "WAVE");
    putcc(v, "data"); put32(v, 8);
    for (int i = 0; i < 8; ++i) v.push_back((uint8_t)i);
    put_fmt(v, 1, 1, 8000, 16);
    patch32(v, 4, (uint32_t)(v.size() - 8));

    wav_info_t info;
    const wav_status_t s = wav_parse(v.data(), v.size(), &info);
    printf("       [info] %s  data@%u len=%u\n", wav_status_name(s),
           (unsigned)info.data_offset, (unsigned)info.data_bytes);
    check(s == WAV_OK, "**data 在 fmt 之前也能解析**（顺序不保证）");
    check(info.data_bytes == 8 && info.sample_rate == 8000, "两块的字段都取到了");
  }

  printf("\n[3] 奇数长度块\n");
  {
    std::vector<uint8_t> v;
    putcc(v, "RIFF"); put32(v, 0); putcc(v, "WAVE");
    put_fmt(v, 1, 1, 8000, 16);
    putcc(v, "LIST"); put32(v, 3);
    v.push_back('a'); v.push_back('b'); v.push_back('c');
    v.push_back(0);
    putcc(v, "data"); put32(v, 16);
    for (int i = 0; i < 16; ++i) v.push_back((uint8_t)i);
    patch32(v, 4, (uint32_t)(v.size() - 8));

    wav_info_t info;
    const wav_status_t s = wav_parse(v.data(), v.size(), &info);
    printf("       [info] %s  data@%u len=%u\n", wav_status_name(s),
           (unsigned)info.data_offset, (unsigned)info.data_bytes);
    check(s == WAV_OK, "夹了奇数长度的块仍能解析");
    check(info.data_bytes == 16, "**data 长度对**（说明 padding 跳过了）");
    check(info.data_offset < v.size() && v[info.data_offset] == 0,
          "**data 偏移指向真正的第一个数据字节**（值 0）");
    check(v[info.data_offset + 1] == 1, "第二个数据字节是 1（顺序对）");
  }

  printf("\n[4] data 长度写 0\n");
  {
    const std::vector<uint8_t> w = make_wav(1, 8000, 16, 100, 0u);
    wav_info_t info;
    const wav_status_t s = wav_parse(w.data(), w.size(), &info);
    printf("       [info] size_field=0 -> %s len=%u unknown=%d\n",
           wav_status_name(s), (unsigned)info.data_bytes, info.data_len_unknown);
    check(s == WAV_OK, "data 长度写 0 仍能解析");
    check(info.data_len_unknown == 1, "**标记为长度未知**");
    check(info.data_bytes == 100, "**退化成到文件尾 = 100 字节**（不是 0）");
    check(wav_duration_ms(&info) == 0, "未知长度不报时长（不假装知道）");

    const std::vector<uint8_t> r = make_wav(1, 8000, 16, 100, 100u);
    wav_info_t ri;
    const wav_status_t rs = wav_parse(r.data(), r.size(), &ri);
    printf("       [info] size_field=100 -> %s len=%u unknown=%d\n",
           wav_status_name(rs), (unsigned)ri.data_bytes, ri.data_len_unknown);
    check(rs == WAV_OK && ri.data_len_unknown == 0,
          "**真实长度 -> unknown=0**（对照，证明上面那条有区分度）");
    check(wav_duration_ms(&ri) > 0, "已知长度能算出时长");
  }

  printf("\n[5] data 长度写 0xFFFFFFFF\n");
  {
    std::vector<uint8_t> u = make_wav(1, 8000, 16, 100, 100u);
    patch32(u, 40, 0xFFFFFFFFu);
    wav_info_t info;
    const wav_status_t s = wav_parse(u.data(), u.size(), &info);
    printf("       [info] size_field=0xFFFFFFFF -> %s len=%u unknown=%d\n",
           wav_status_name(s), (unsigned)info.data_bytes, info.data_len_unknown);
    check(s == WAV_OK, "0xFFFFFFFF 仍能解析");
    check(info.data_len_unknown == 1, "**0xFFFFFFFF -> 标记长度未知**");
    check(info.data_bytes == 100, "退化成到文件尾（100 字节）");
    check(wav_duration_ms(&info) == 0, "未知长度不报时长");
  }

  printf("\n[6] 声明长度超过缓冲\n");
  {
    const std::vector<uint8_t> w = make_wav(2, 44100, 16, 4000);
    wav_info_t info;
    const wav_status_t s = wav_parse(w.data(), 60, &info);
    printf("       [info] %s  len=%u truncated=%d\n", wav_status_name(s),
           (unsigned)info.data_bytes, info.truncated_data);
    check(s == WAV_OK, "头完整、数据不全 仍算解析成功");
    check(info.truncated_data == 1, "**标记数据被截断**");
    check(info.data_bytes == 60 - 44, "**夹到缓冲内的字节数**（16）");
  }

  printf("\n[7] 非 PCM\n");
  {
    std::vector<uint8_t> v;
    putcc(v, "RIFF"); put32(v, 0); putcc(v, "WAVE");
    put_fmt(v, 2, 1, 8000, 4);
    putcc(v, "data"); put32(v, 8);
    for (int i = 0; i < 8; ++i) v.push_back(0);
    patch32(v, 4, (uint32_t)(v.size() - 8));
    wav_info_t info;
    check(wav_parse(v.data(), v.size(), &info) == WAV_ERR_NOT_PCM,
          "**wFormatTag=2（ADPCM）-> NOT_PCM**（不按 PCM 硬放）");

    std::vector<uint8_t> f;
    putcc(f, "RIFF"); put32(f, 0); putcc(f, "WAVE");
    put_fmt(f, 3, 1, 8000, 32);
    putcc(f, "data"); put32(f, 8);
    for (int i = 0; i < 8; ++i) f.push_back(0);
    patch32(f, 4, (uint32_t)(f.size() - 8));
    check(wav_parse(f.data(), f.size(), &info) == WAV_ERR_NOT_PCM,
          "**浮点 WAV（tag=3）-> NOT_PCM**");
  }

  printf("\n[8] block_align 不一致\n");
  {
    std::vector<uint8_t> v;
    putcc(v, "RIFF"); put32(v, 0); putcc(v, "WAVE");
    put_fmt(v, 1, 2, 44100, 16, 99);
    putcc(v, "data"); put32(v, 40);
    for (int i = 0; i < 40; ++i) v.push_back(0);
    patch32(v, 4, (uint32_t)(v.size() - 8));

    wav_info_t info;
    const wav_status_t s = wav_parse(v.data(), v.size(), &info);
    check(s == WAV_OK, "block_align 坏掉**不是**致命错误（能解析）");
    check(info.block_align == 99, "坏值被如实带出来（诊断用）");
    check(wav_frame_bytes(&info) == 4, "**帧长按通道x位深算，不用坏掉的 block_align**");
    check(wav_block_align_agrees(&info) == 0,
          "**不一致能被发现**（否则偶发噪声永远查不出原因）");
  }

  printf("\n[9] 坏头\n");
  {
    wav_info_t info;
    check(wav_parse(nullptr, 0, &info) == WAV_ERR_NULL, "buf=nullptr -> NULL");
    const std::vector<uint8_t> w = make_wav(1, 8000, 16, 8);
    check(wav_parse(w.data(), w.size(), nullptr) == WAV_ERR_NULL, "out=nullptr -> NULL");
    check(wav_parse(w.data(), 4, &info) == WAV_ERR_TRUNCATED, "太短 -> TRUNCATED");
    {
      std::vector<uint8_t> bad = w; bad[0] = 'X';
      check(wav_parse(bad.data(), bad.size(), &info) == WAV_ERR_NOT_RIFF, "非 RIFF -> NOT_RIFF");
      std::vector<uint8_t> bad2 = w; bad2[8] = 'X';
      check(wav_parse(bad2.data(), bad2.size(), &info) == WAV_ERR_NOT_WAVE, "非 WAVE -> NOT_WAVE");
    }
    {
      std::vector<uint8_t> v;
      putcc(v, "RIFF"); put32(v, 4); putcc(v, "WAVE");
      putcc(v, "data"); put32(v, 0);
      check(wav_parse(v.data(), v.size(), &info) == WAV_ERR_NO_FMT, "缺 fmt -> NO_FMT");
    }
    {
      std::vector<uint8_t> v;
      putcc(v, "RIFF"); put32(v, 0); putcc(v, "WAVE");
      put_fmt(v, 1, 1, 8000, 16);
      patch32(v, 4, (uint32_t)(v.size() - 8));
      check(wav_parse(v.data(), v.size(), &info) == WAV_ERR_NO_DATA, "缺 data -> NO_DATA");
    }
    {
      std::vector<uint8_t> v;
      putcc(v, "RIFF"); put32(v, 0); putcc(v, "WAVE");
      putcc(v, "fmt "); put32(v, 12);
      for (int i = 0; i < 12; ++i) v.push_back(0);
      putcc(v, "data"); put32(v, 0);
      patch32(v, 4, (uint32_t)(v.size() - 8));
      check(wav_parse(v.data(), v.size(), &info) == WAV_ERR_BAD_FMT_SIZE, "fmt 太短 -> BAD_FMT_SIZE");
    }
    {
      const std::vector<uint8_t> bw = make_wav(1, 8000, 12, 8);
      check(wav_parse(bw.data(), bw.size(), &info) == WAV_ERR_BAD_BITS, "位深 12 -> BAD_BITS");
    }
    {
      const std::vector<uint8_t> z = make_wav(1, 0, 16, 8);
      check(wav_parse(z.data(), z.size(), &info) == WAV_ERR_BAD_RATE, "采样率 0 -> BAD_RATE");
    }
    {
      const std::vector<uint8_t> z = make_wav(0, 8000, 16, 8);
      check(wav_parse(z.data(), z.size(), &info) == WAV_ERR_BAD_CHANNELS, "通道 0 -> BAD_CHANNELS");
    }
    int unnamed = 0;
    for (int i = 0; i <= (int)WAV_ERR_BAD_BITS; ++i) {
      if (strcmp(wav_status_name((wav_status_t)i), "?") == 0) ++unnamed;
    }
    check(unnamed == 0, "每个失败状态都有可读原因");
  }

  printf("\n[10] 合法规格\n");
  {
    struct T { int ch; uint32_t rate; int bits; uint32_t frame; };
    const T ts[] = {
      { 1,  8000,  8, 1 },
      { 1, 16000, 16, 2 },
      { 2, 44100, 16, 4 },
      { 2, 48000, 24, 6 },
      { 1, 48000, 32, 4 },
    };
    int bad = 0;
    for (size_t i = 0; i < sizeof(ts)/sizeof(ts[0]); ++i) {
      const std::vector<uint8_t> w = make_wav((uint16_t)ts[i].ch, ts[i].rate,
                                              (uint16_t)ts[i].bits, 64);
      wav_info_t info;
      const wav_status_t s = wav_parse(w.data(), w.size(), &info);
      if (s != WAV_OK || wav_frame_bytes(&info) != ts[i].frame || !wav_block_align_agrees(&info)) {
        ++bad;
        printf("       [diag] %dch/%u/%dbit -> %s frame=%u\n", ts[i].ch, ts[i].rate, ts[i].bits,
               wav_status_name(s), (unsigned)wav_frame_bytes(&info));
      }
    }
    check(bad == 0, "**五种常见规格全部解析正确且帧长自洽**");
  }
  /* ---- 11. 🔴 A2DP 契约：能不能放（不是能不能解析）---- */
  printf("\n[11] 🔴 A2DP 契约检查\n");
  {
    /* ⚠️ 这一节是**承重**的：不检查的后果不是报错，而是"听起来不对"。
     *    8kHz 单声道按 44.1kHz 送 = **慢 5.5 倍**；24bit 当 16bit 解 = **噪声**。
     *    三种都不报错 ⇒ 用户以为文件坏了或 AI 写错了。 */
    wav_info_t info;
    char why[256];

    /* ① 正例：正好符合 A2DP 契约 */
    {
      const std::vector<uint8_t> w = make_wav(2, 44100, 16, 4000);
      wav_parse(w.data(), w.size(), &info);
      const wav_play_status_t s = wav_check_playable(&info, why, sizeof(why));
      printf("       [info] 44.1k/2ch/16bit -> %s (\"%s\")\n", wav_play_status_name(s), why);
      check(s == WAV_PLAY_OK, "**44.1k/2ch/16bit -> 可放**");
      check(why[0] == 0, "成功时不写原因（不是一句废话）");
    }
    /* ② 单声道也允许（解码器会复制成立体声）*/
    {
      const std::vector<uint8_t> w = make_wav(1, 44100, 16, 4000);
      wav_parse(w.data(), w.size(), &info);
      check(wav_check_playable(&info, why, sizeof(why)) == WAV_PLAY_OK,
            "**44.1k/1ch/16bit -> 可放**（单声道会被复制）");
    }

    /* ③ 🔴 采样率不对 —— 最容易被误认为"文件坏了"的那条 */
    {
      static const uint32_t kRates[] = { 8000u, 16000u, 22050u, 48000u, 96000u };
      int bad = 0;
      for (size_t i = 0; i < sizeof(kRates)/sizeof(kRates[0]); ++i) {
        const std::vector<uint8_t> w = make_wav(2, kRates[i], 16, 400);
        wav_parse(w.data(), w.size(), &info);
        const wav_play_status_t s = wav_check_playable(&info, why, sizeof(why));
        if (s != WAV_PLAY_ERR_RATE) { ++bad; printf("       [diag] %u Hz 未被拒\n", kRates[i]); }
        /* 原因里必须**带上实际采样率**，否则用户不知道该转成什么 */
        char num[16]; snprintf(num, sizeof(num), "%u", kRates[i]);
        if (!strstr(why, num)) { ++bad; printf("       [diag] %u Hz 的原因没说采样率: %s\n", kRates[i], why); }
      }
      check(bad == 0, "**非 44.1k 一律拒绝，且原因里带上实际采样率**");
      const std::vector<uint8_t> w = make_wav(2, 8000, 16, 400);
      wav_parse(w.data(), w.size(), &info);
      wav_check_playable(&info, why, sizeof(why));
      printf("       [info] 8kHz 的原因 = \"%s\"\n", why);
    }

    /* ④ 🔴 位深不对 */
    {
      static const uint16_t kBits[] = { 8u, 24u, 32u };
      int bad = 0;
      for (size_t i = 0; i < sizeof(kBits)/sizeof(kBits[0]); ++i) {
        const std::vector<uint8_t> w = make_wav(2, 44100, kBits[i], 400);
        wav_parse(w.data(), w.size(), &info);
        if (wav_check_playable(&info, why, sizeof(why)) != WAV_PLAY_ERR_BITS) ++bad;
      }
      check(bad == 0, "**8/24/32 bit 一律拒绝**（按 16bit 解释会是噪声）");
    }

    /* ⑤ 声道数：只允许 1 或 2 */
    {
      const std::vector<uint8_t> w = make_wav(6, 44100, 16, 400);
      wav_parse(w.data(), w.size(), &info);
      check(wav_check_playable(&info, why, sizeof(why)) == WAV_PLAY_ERR_CHANNELS,
            "**6 声道 -> 拒绝**（不做下混）");
    }

    /* ⑥ 长度未知：拒绝（状态机依赖长度报进度）*/
    {
      std::vector<uint8_t> u = make_wav(2, 44100, 16, 400, 400u);
      patch32(u, 40, 0xFFFFFFFFu);
      wav_parse(u.data(), u.size(), &info);
      check(wav_check_playable(&info, why, sizeof(why)) == WAV_PLAY_ERR_LENGTH,
            "**长度未知 -> 拒绝**（放到一半卡住比一开始说不支持更糟）");
    }

    /* ⑦ 没有数据 */
    {
      const std::vector<uint8_t> w = make_wav(2, 44100, 16, 0);
      wav_parse(w.data(), w.size(), &info);
      check(wav_check_playable(&info, why, sizeof(why)) == WAV_PLAY_ERR_NO_DATA,
            "**零长度数据 -> 拒绝**");
    }

    /* ⑧ 契约常量与 A2DP 一致（写死数字会漂）*/
    check(WAV_PLAY_RATE == 44100u && WAV_PLAY_BITS == 16u,
          "**契约常量 = 44100/16**（与 a2dp_source.h 一致）");
    check(wav_check_playable(nullptr, why, sizeof(why)) != WAV_PLAY_OK,
          "nullptr 头 -> 拒绝（不崩）");
    check(wav_check_playable(nullptr, nullptr, 0) != WAV_PLAY_OK,
          "nullptr 原因缓冲也安全");
    {
      int unnamed = 0;
      for (int i = 0; i <= (int)WAV_PLAY_ERR_NO_DATA; ++i) {
        if (strcmp(wav_play_status_name((wav_play_status_t)i), "?") == 0) ++unnamed;
      }
      check(unnamed == 0, "每个播放失败状态都有可读原因");
    }
  }


  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
