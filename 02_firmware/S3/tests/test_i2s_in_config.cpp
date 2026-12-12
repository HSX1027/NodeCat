/**
 * @file test_i2s_in_config.cpp
 * @brief I2S 采集配置契约（T54）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这一套为什么值得存在
 * ══════════════════════════════════════════════════════════════════════════
 * I2S 采集是本项目**唯一一个"配错了不报错、只是数据错"**的模块：
 * 采样率会整体错一个比例、通道会错位、每次读回会少一半 ——
 * 三者都**不会崩、不会静默、日志正常**。
 *
 * ⇒ 把"配置是否自洽"写成纯函数，让宿主**先证明一遍**，
 *    设备侧开机再检查一次，失败就**明说是哪一条**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 承重的一条：MCLK 倍数必须与 ES7210 的 LRCK 分频相等
 * ══════════════════════════════════════════════════════════════════════════
 * `es7210.c` 写死 从模式 + `LRCK = MCLK / 256`。
 * 若 IDF 的 `mclk_multiple` 被改成 384（"24 位更兼容"的常见建议），
 * MCLK 变 18.432 MHz，而 ES7210 仍按 /256 分频 ⇒ LRCK = **72 kHz**，
 * 采样率整体偏高 1.5 倍。**没有任何一处报错。**
 *
 * 下面那条断言把这件事钉住：把 384 传进去必须是
 * `I2S_IN_CFG_MCLK_MISMATCH`，而不是 OK。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * ⚠️ 一处刻意的"跨模块一致性"断言
 * ══════════════════════════════════════════════════════════════════════════
 * 槽位字节数必须等于 `AUDIO_CAPTURE_BYTES_PER_SAMPLE`。
 * 两个宏分别定义在两个模块里（"I2S 上一个样本占几个字节"与
 * "累积器认为一个样本占几个字节"），它们**必须一致**，
 * 而 C 里没有别的机制保证这件事。
 * ⇒ 用 `static_assert` 把关系钉住，而不是各写各的 4。
 */
#include <cstdio>
#include <cstring>
#include <cstdint>

#include "i2s_in_config.h"
#include "audio_capture.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* 🔴 跨模块一致性：编译期就钉住，运行期断言只是让它"可见"。 */
static_assert((I2S_IN_SLOT_BITS / 8u) == AUDIO_CAPTURE_BYTES_PER_SAMPLE,
              "I2S slot bytes must equal AUDIO_CAPTURE_BYTES_PER_SAMPLE, "
              "otherwise every read returns half the samples it should");

int main() {
  printf("=== I2S 采集配置契约（T54）===\n\n");

  const i2s_in_cfg_t def = i2s_in_cfg_default();

  /* ---- 1. 发布配置必须自洽 ---- */
  printf("[1] 发布配置\n");
  {
    const i2s_in_cfg_status_t s = i2s_in_cfg_check(&def, I2S_IN_CHANNELS);
    printf("       [info] 默认配置检查 -> %s\n", i2s_in_cfg_status_name(s));
    check(s == I2S_IN_CFG_OK, "**默认（发布）配置通过全部约束**");
    check(def.sample_rate_hz == 48000, "采样率 48 kHz（与 es7210 寄存器表一致）");
    check(def.slot_bits == 32, "槽位 32 位");
    check(def.channels == 2, "2 通道");
    printf("       [info] MCLK=%u Hz  BCLK=%u Hz  DMA 深度=%u ms\n",
           (unsigned)i2s_in_mclk_hz(&def), (unsigned)i2s_in_bclk_hz(&def),
           (unsigned)i2s_in_dma_span_ms(&def));
    check(i2s_in_mclk_hz(&def) == 12288000u,
          "**MCLK = 12.288 MHz**（= 48k × 256，es7210.c 注释里核定的那个数）");
    check(i2s_in_bclk_hz(&def) == 3072000u, "BCLK = 3.072 MHz（= 48k × 32 × 2）");
    check(i2s_in_dma_span_ms(&def) >= 20u,
          "**DMA 总深度 >= 一个主循环节拍（20ms）**");
  }

  /* ---- 2. 🔴 MCLK 与 ES7210 分频必须相等（承重） ---- */
  printf("\n[2] 🔴 MCLK 倍数（承重）\n");
  {
    static const uint32_t mults[] = { 128, 192, 256, 384, 512, 1024 };
    int ok_only_256 = 1;
    for (size_t i = 0; i < sizeof(mults)/sizeof(mults[0]); ++i) {
      i2s_in_cfg_t c = def;
      c.mclk_multiple = mults[i];
      const i2s_in_cfg_status_t s = i2s_in_cfg_check(&c, I2S_IN_CHANNELS);
      const bool want_ok = (mults[i] == 256);
      const bool is_ok = (s == I2S_IN_CFG_OK);
      if (want_ok != is_ok) {
        ok_only_256 = 0;
        printf("       [diag] mclk_multiple=%u -> %s（期望 %s）\n",
               (unsigned)mults[i], i2s_in_cfg_status_name(s),
               want_ok ? "OK" : "MISMATCH");
      }
    }
    check(ok_only_256,
          "**只有 256 通过；384 等一律 MCLK_MISMATCH**");
    {
      i2s_in_cfg_t c = def;
      c.mclk_multiple = 384;
      const i2s_in_cfg_status_t s = i2s_in_cfg_check(&c, I2S_IN_CHANNELS);
      check(s == I2S_IN_CFG_MCLK_MISMATCH,
            "**384 -> MCLK_MISMATCH**（改成 384 会让 LRCK 变 72kHz 而无声报错）");
      check(i2s_in_mclk_hz(&c) == 18432000u, "384 的 MCLK 确实是 18.432 MHz");
    }
  }

  /* ---- 3. 槽位字节必须与消费侧一致 ---- */
  printf("\n[3] 槽位字节\n");
  {
    static const uint32_t slots[] = { 8, 16, 24, 32, 64 };
    int only_32 = 1;
    for (size_t i = 0; i < sizeof(slots)/sizeof(slots[0]); ++i) {
      i2s_in_cfg_t c = def;
      c.slot_bits = slots[i];
      const i2s_in_cfg_status_t s = i2s_in_cfg_check(&c, I2S_IN_CHANNELS);
      const bool want_ok = (slots[i] == 32);
      if (want_ok != (s == I2S_IN_CFG_OK)) {
        only_32 = 0;
        printf("       [diag] slot_bits=%u -> %s\n", (unsigned)slots[i], i2s_in_cfg_status_name(s));
      }
    }
    check(only_32, "**只有 32 位通过**（其余都是 SLOT_BYTES_MISMATCH）");
    {
      i2s_in_cfg_t c = def;
      c.slot_bits = 16;
      check(i2s_in_cfg_check(&c, I2S_IN_CHANNELS) == I2S_IN_CFG_SLOT_BYTES_MISMATCH,
            "16 位 -> SLOT_BYTES_MISMATCH（否则每次读回只拿到一半样本）");
      c.slot_bits = 0;
      check(i2s_in_cfg_check(&c, I2S_IN_CHANNELS) == I2S_IN_CFG_BAD_SLOT_BITS, "0 位 -> BAD_SLOT_BITS");
      c.slot_bits = 33;
      check(i2s_in_cfg_check(&c, I2S_IN_CHANNELS) == I2S_IN_CFG_BAD_SLOT_BITS,
            "非整字节（33）-> BAD_SLOT_BITS");
    }
  }

  /* ---- 4. 通道数必须与消费侧一致 ---- */
  printf("\n[4] 通道数\n");
  {
    i2s_in_cfg_t c = def;
    c.channels = 0;
    check(i2s_in_cfg_check(&c, I2S_IN_CHANNELS) == I2S_IN_CFG_BAD_CHANNELS, "0 通道 -> BAD_CHANNELS");
    c.channels = 1;
    check(i2s_in_cfg_check(&c, I2S_IN_CHANNELS) == I2S_IN_CFG_BAD_CHANNELS,
          "**I2S 说 1 通道而累积器说 2 -> BAD_CHANNELS**（这会导致通道错位）");
    /* consumer_channels = 0 表示"不核对" */
    check(i2s_in_cfg_check(&c, 0) == I2S_IN_CFG_OK, "消费侧传 0 = 不核对通道数");
    c.channels = 2;
    check(i2s_in_cfg_check(&c, 2) == I2S_IN_CFG_OK, "一致时通过");
  }

  /* ---- 5. DMA 深度 ---- */
  printf("\n[5] DMA 深度\n");
  {
    i2s_in_cfg_t c = def;
    c.dma_desc_num = 1;
    c.dma_frame_num = 64;      /* 1×64 帧 = 1.33ms < 20ms */
    const i2s_in_cfg_status_t s = i2s_in_cfg_check(&c, I2S_IN_CHANNELS);
    printf("       [info] 1×64 帧 -> %s（深度 %u ms）\n",
           i2s_in_cfg_status_name(s), (unsigned)i2s_in_dma_span_ms(&c));
    check(s == I2S_IN_CFG_DMA_TOO_SHALLOW,
          "**过浅的 DMA（1.3ms）被拒**（每次主循环阻塞都会溢出）");
    c.dma_desc_num = 0;
    check(i2s_in_cfg_check(&c, I2S_IN_CHANNELS) == I2S_IN_CFG_DMA_TOO_SHALLOW, "0 描述符 -> TOO_SHALLOW");
    c = def;
    c.dma_frame_num = 0;
    check(i2s_in_cfg_check(&c, I2S_IN_CHANNELS) == I2S_IN_CFG_BAD_FRAME_NUM, "0 帧/描述符 -> BAD_FRAME_NUM");
    /* 每描述符字节数 > 累积器容量 */
    c = def;
    c.dma_frame_num = (AUDIO_CAPTURE_MAX_SAMPLES * (uint32_t)sizeof(int32_t)) / 8u + 1u;
    check(i2s_in_cfg_check(&c, I2S_IN_CHANNELS) == I2S_IN_CFG_BAD_FRAME_NUM,
          "**一次读就顶满累积器 -> BAD_FRAME_NUM**（否则溢出丢弃成为常态）");
  }

  /* ---- 6. 边界与非法参数 ---- */
  printf("\n[6] 边界\n");
  {
    i2s_in_cfg_t c = def;
    c.sample_rate_hz = 0;
    check(i2s_in_cfg_check(&c, I2S_IN_CHANNELS) == I2S_IN_CFG_BAD_SAMPLE_RATE, "采样率 0 -> BAD_SAMPLE_RATE");
    check(i2s_in_cfg_check(nullptr, 2) == I2S_IN_CFG_BAD_CHANNELS, "cfg=nullptr -> 明确失败（不崩）");
    check(i2s_in_mclk_hz(nullptr) == 0, "mclk_hz(nullptr) = 0");
    check(i2s_in_bclk_hz(nullptr) == 0, "bclk_hz(nullptr) = 0");
    check(i2s_in_dma_span_ms(nullptr) == 0, "dma_span_ms(nullptr) = 0");
    /* 极端值不该溢出成小数字 */
    c = def; c.sample_rate_hz = 4000000u;
    check(i2s_in_mclk_hz(&c) == 0, "**离谱采样率返回 0 而不是溢出后的数**");
    c = def; c.slot_bits = 200;
    check(i2s_in_bclk_hz(&c) == 0, "离谱槽位返回 0");
    /* 每个状态都有名字（否则日志里会出现 "?"，等于没说明原因） */
    int unnamed = 0;
    for (int i = 0; i <= (int)I2S_IN_CFG_BAD_FRAME_NUM; ++i) {
      const char* n = i2s_in_cfg_status_name((i2s_in_cfg_status_t)i);
      if (strcmp(n, "?") == 0) { ++unnamed; printf("       [diag] 状态 %d 没有名字\n", i); }
    }
    check(unnamed == 0, "**每个状态都有可读的原因说明**（否则日志只说\"失败\"）");
  }

  /* ---- 7. 🔴 与真实消费侧的一致性（跨模块） ---- */
  printf("\n[7] 跨模块一致性\n");
  {
    /* 配置里算出的"每帧字节数"必须与累积器实际消费的一致。
     * 这是两个模块各自的假设**必须对上**的地方。 */
    const uint32_t bytes_per_frame = (def.slot_bits / 8u) * def.channels;
    check(bytes_per_frame == AUDIO_CAPTURE_BYTES_PER_SAMPLE * I2S_IN_CHANNELS,
          "**每帧字节数 = 每样本字节 × 通道数**（两个模块的假设一致）");
    /* 一次读的量必须是整帧 */
    check((I2S_IN_READ_BYTES_MAX % bytes_per_frame) == 0,
          "**一次读的字节数是整帧**（否则累积器每次都要处理半个帧）");
    printf("       [info] 每帧 %u 字节；一次读最多 %u 字节（%u 帧）\n",
           (unsigned)bytes_per_frame, (unsigned)I2S_IN_READ_BYTES_MAX,
           (unsigned)(I2S_IN_READ_BYTES_MAX / bytes_per_frame));
    check(I2S_IN_READ_BYTES_MAX <= AUDIO_CAPTURE_MAX_SAMPLES * sizeof(int32_t),
          "**一次读的字节数放得进累积器**（配置默认值下成立）");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
