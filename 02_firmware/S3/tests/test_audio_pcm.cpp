/**
 * @file test_audio_pcm.cpp
 * @brief `audio_pcm`：ES7210 int32 交错帧 → 单声道 int16。
 *
 * 本文件最要紧的一组是 §2 **削波先于降位**。
 *
 * 直觉写法 `(int16_t)(v >> shift)` 在 C 里是"算术右移 + 取低 16 位"，
 * 于是 `v = 0x00010000`（65536，很响）会变成 **0（静音）** ——
 * 最响的样本被映射成最安静。后果不是噪声，而是**响度被反向编码**：
 * 电平、VAD、主动性触发会全部"看起来在工作但判据相反"。
 *
 * 这是本项目最怕的那类缺陷（不报错、方向错），所以 §2 专门把它钉死。
 */
#include <cstdio>
#include <cstring>
#include <vector>
#include <cmath>
#include "audio_pcm.h"
#include "audio_level.h"
#include "proactive_engine.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

int main() {
  printf("=== audio_pcm 单元测试 ===\n\n");

  /* ---- 1. 夹取 ---- */
  printf("[1] 夹取（clamp16）\n");
  {
    check(audio_pcm_clamp16(0) == 0, "0 -> 0");
    check(audio_pcm_clamp16(32767) == 32767, "32767 保持");
    check(audio_pcm_clamp16(32768) == 32767, "**32768 -> 32767**（不是回绕成 -32768）");
    check(audio_pcm_clamp16(-32768) == -32768, "-32768 保持");
    check(audio_pcm_clamp16(-32769) == -32768, "**-32769 -> -32768**");
    check(audio_pcm_clamp16(2000000000) == 32767, "极大值 -> 32767");
    check(audio_pcm_clamp16(-2000000000) == -32768, "极小值 -> -32768");
  }

  /* ---- 2. 🔴 削波先于降位（回绕防线） ---- */
  printf("\n[2] 回绕防线\n");
  {
    audio_pcm_config_t cfg = audio_pcm_config_default();   /* 左对齐, shift=8 */
    check(cfg.shift == 8, "默认右移 8 位");

    /* 65536 = 0x00010000。>>8 = 256 -> 正常。
     * 而"先截断成 int16 再移位"（或移位后直接截断）会得到 0。 */
    const int16_t got = audio_pcm_convert_one(0x00010000, &cfg);
    printf("       [info] 0x00010000 >> 8 -> int16 = %d（期望 256）\n", (int)got);
    check(got == 256, "**0x00010000 映射成 256，不是 0**");

    /* 关键对照：证明"直接截断"会给出 0 —— 这就是要防的那个错 */
    const int32_t raw = 0x00010000;
    const int16_t naive = (int16_t)raw;            /* 朴素写法：取低 16 位 */
    check(naive == 0, "**朴素写法（取低 16 位）确实得到 0** —— 正是我们要防的");
    check(got != naive, "**两种写法结果不同** ⇒ 这条断言有区分力");

    /* 单调性：越响不应越小。取一串递增的正值，转换结果必须**非递减**。 */
    int nondec = 1;
    int16_t prev = -32768;
    for (int32_t v = 0; v <= 0x00FFFFFF; v += 0x00040000) {
      const int16_t c = audio_pcm_convert_one(v, &cfg);
      if (c < prev) { nondec = 0; printf("      [diag] v=0x%08X -> %d 比前一个 %d 小\n", (unsigned)v, (int)c, (int)prev); break; }
      prev = c;
    }
    check(nondec, "**响度单调**（越响的样本转换结果不会更小）");

    /* 正负对称：满幅正负都应饱和到端值 */
    check(audio_pcm_convert_one(0x7FFFFFFF, &cfg) == 32767, "满幅正 -> 32767");
    check(audio_pcm_convert_one(-0x80000000, &cfg) == -32768, "满幅负 -> -32768");
  }

  /* ---- 3. 右对齐模式 ---- */
  printf("\n[3] 右对齐（不移位）\n");
  {
    audio_pcm_config_t cfg = audio_pcm_config_default();
    cfg.align = AUDIO_ALIGN_RIGHT;
    check(audio_pcm_convert_one(1000, &cfg) == 1000, "右对齐：值原样");
    check(audio_pcm_convert_one(40000, &cfg) == 32767, "右对齐：超范围仍夹取");
    check(audio_pcm_convert_one(-40000, &cfg) == -32768, "右对齐：负向同样夹取");
  }

  /* ---- 4. shift 的边界 ---- */
  printf("\n[4] shift 边界\n");
  {
    audio_pcm_config_t cfg = audio_pcm_config_default();
    cfg.align = AUDIO_ALIGN_LEFT;
    cfg.shift = 0;
    check(audio_pcm_convert_one(30000, &cfg) == 30000, "shift=0 时不移位（只夹取）");
    cfg.shift = 200;                 /* 超出上限 */
    check(audio_pcm_convert_one(0x7FFFFFFF, &cfg) == 127,
          "**shift 超上限被夹到 24**（0x7FFFFFFF>>24 = 127），不会因 UB 乱来");
  }

  /* ---- 5. 帧数与整除 ---- */
  printf("\n[5] 帧数\n");
  {
    audio_pcm_config_t cfg = audio_pcm_config_default();   /* 2 通道 */
    check(audio_pcm_frame_count(8, &cfg) == 4, "8 个样本 = 4 帧");
    check(audio_pcm_frame_count(7, &cfg) == 3, "**7 个样本 = 3 帧**（半个尾巴被丢弃）");
    check(audio_pcm_frame_count(1, &cfg) == 0, "1 个样本 = 0 帧");
    check(audio_pcm_frame_count(0, &cfg) == 0, "0 个样本 = 0 帧");

    cfg.channels = 0;
    check(audio_pcm_frame_count(8, &cfg) == 0, "channels=0 -> 0（不做除零）");
    check(audio_pcm_frame_count(8, nullptr) == 0, "cfg=nullptr -> 0");
  }

  /* ---- 6. 单声道下混的正确性 ---- */
  printf("\n[6] 下混\n");
  {
    audio_pcm_config_t cfg = audio_pcm_config_default();
    /* 两通道都是 0x00010000 >>8 = 256 ⇒ 平均仍是 256 */
    const int32_t src[] = { 0x00010000, 0x00010000, 0x00020000, 0x00020000 };
    int16_t dst[4] = {0};
    const uint32_t n = audio_pcm_downmix(dst, 4, src, 4, &cfg);
    check(n == 2, "4 个样本 -> 2 帧");
    check(dst[0] == 256, "第 0 帧 = 256");
    check(dst[1] == 512, "第 1 帧 = 512");

    /* 一正一负应相互抵消 */
    const int32_t cancel[] = { 0x00010000, -0x00010000 };
    check(audio_pcm_downmix(dst, 4, cancel, 2, &cfg) == 1, "1 帧");
    check(dst[0] == 0, "**一正一负下混为 0**");

    /* 取单通道（不下混） */
    cfg.channel = 1;
    const int32_t two[] = { 100, 200, 300, 400 };
    /* 右对齐便于读值 */
    audio_pcm_config_t r = cfg; r.align = AUDIO_ALIGN_RIGHT;
    check(audio_pcm_downmix(dst, 4, two, 4, &r) == 2, "取通道 1 -> 2 帧");
    check(dst[0] == 200 && dst[1] == 400, "**取的是通道 1**（不是通道 0）");

    /* channel 越界 -> 退回通道 0（而不是读到别的内存） */
    cfg.channel = 99;
    check(audio_pcm_downmix(dst, 4, two, 4, &cfg) == 2, "越界通道仍返回帧数");
    check(dst[0] == audio_pcm_clamp16(two[0] >> 8), "**越界通道退回通道 0**（不越界读）");
  }

  /* ---- 7. 缓冲不足 / 尾巴丢弃 ---- */
  printf("\n[7] 容量与尾巴\n");
  {
    audio_pcm_config_t cfg = audio_pcm_config_default();
    const int32_t src[] = { 0x00010000, 0, 0x00010000, 0, 0x00010000, 0, 0x00010000, 0 };
    int16_t dst[8] = {0};

    check(audio_pcm_downmix(dst, 2, src, 8, &cfg) == 2,
          "**dst_cap 限制写入数**（8 样本 4 帧，只写 2）");
    /* ⚠️ 我第一版写的是 256，**算错了**：下混是**两个通道求平均**，
     *    而这一组数据是 (0x00010000, 0)，所以均值是 0x8000 >> 8 = **128**。
     *    256 是"只取一个通道"的结果。边界算错的是断言，不是实现。 */
    check(dst[0] == 128 && dst[1] == 128, "写进去的是前两帧（下混均值 = 128）");
    check(dst[2] == 0 && dst[3] == 0, "**没有越界写**（后面的元素保持原值）");

    /* 奇数样本：尾巴丢弃，且**不改状态**（np 这里只验返回帧数） */
    check(audio_pcm_downmix(dst, 8, src, 7, &cfg) == 3, "7 个样本 -> 3 帧（尾巴丢弃）");

    check(audio_pcm_downmix(nullptr, 8, src, 8, &cfg) == 0, "dst=nullptr -> 0");
    check(audio_pcm_downmix(dst, 8, nullptr, 8, &cfg) == 0, "src=nullptr -> 0");
    check(audio_pcm_downmix(dst, 8, src, 8, nullptr) == 0, "cfg=nullptr -> 0");
    check(audio_pcm_downmix(dst, 0, src, 8, &cfg) == 0, "dst_cap=0 -> 0");
  }

  /* ---- 8. 🔴 与 audio_level 的契约：帧数一致，且真的驱动它 ---- */
  printf("\n[8] 与 audio_level 衔接\n");
  {
    audio_pcm_config_t pcfg = audio_pcm_config_default();     /* 2ch, 左对齐, shift 8 */
    audio_level_state_t st;
    audio_level_init(&st);
    audio_level_config_t lcfg = audio_level_config_default();
    lcfg.channels = 1;            /* 下混之后是单声道 */
    lcfg.channel  = 0;

    /* 造 4 帧安静 + 4 帧响，验证下混后的数据**真的能驱动电平上升** */
    std::vector<int32_t> src;
    for (int i = 0; i < 4; ++i) { src.push_back(0); src.push_back(0); }                 /* 静音 */
    for (int i = 0; i < 4; ++i) {
      src.push_back(0x00100000); src.push_back(0x00100000);      /* >>8 = 4096，响 */
    }
    int16_t mono[8] = {0};
    const uint32_t n = audio_pcm_downmix(mono, 8, src.data(), (uint32_t)src.size(), &pcfg);
    check(n == 8, "8 帧下混成功");
    check(mono[4] == 4096, "响帧确实是 4096（不是被回绕成 0）");

    audio_level_t lv;
    check(audio_level_feed(&st, &lcfg, mono, n, &lv) == 1, "audio_level 接受下混结果");
    printf("       [info] 下混后：rms=%u peak=%u voice=%d\n",
           (unsigned)lv.rms, (unsigned)lv.peak, (int)lv.voice);
    check(lv.peak == 4096, "**峰值 = 4096**（证明响度没有被反转或丢失）");
    check(lv.rms > 0, "电平非零");
  }

  /* ---- 9. 🔴 端到端意图：下混 → 电平 → 主动性音频触发 ----
   * 这一条把"采集通路"与"主动性"第一次接起来验证：
   * 此前 proactive_engine 的音频触发**在任何输入下都不可能成立**，
   * 因为两个输入值都没有来源。
   *
   * 🔴 时间基必须同时越过**两个**闸门，否则"一次都没触发"是闸门在正常工作，
   *    而不是音频链路坏了 —— 我第一版就踩了这个坑，两次：
   *      · `boot_grace_ms` = 90 s（开机静默期）
   *      · `min_gap_ms`    = 180 s（"不烦人"的主力闸门）
   *    所以起点取 **300 s**（越过 min_gap），块长 1 s。
   *    另一个坑：响亮期**不能一直响** —— 基线会跟上来，
   *    `level - baseline` 归零，音频条件自己就没了（第 39 块就是这样）。
   *    所以响/静交替，让差值反复出现。 */
  printf("\n[9] 下混 → 电平 → 主动性触发\n");
  {
    audio_pcm_config_t pcfg = audio_pcm_config_default();
    audio_level_state_t st;
    audio_level_init(&st);
    audio_level_config_t lcfg = audio_level_config_default();
    lcfg.channels = 1; lcfg.channel = 0;
    lcfg.warmup_frames = 8;

    proactive_state_t pro;
    proactive_reset(&pro, 0);
    proactive_config_t pc = proactive_config_default();

    /* 🔴 把两个"防烦人"闸门调到**测试尺度**，这一点必须说清楚：
     *    `min_gap_ms` 默认 **180 s**、`heartbeat_period_ms` 默认 **150 s**。
     *    用默认值的话，40 个 1 秒的块里，第一次心跳就会占掉整个
     *    `min_gap` 窗口 ⇒ 之后全程被 `min_gap` 压住，
     *    "响亮期没触发"变成了**闸门在正常工作**，而不是音频链路坏了。
     *    也就是说：**用默认参数，这条断言根本测不到音频**（我实测确认过）。
     *
     *    ⇒ 把 `min_gap_ms` 设成 500ms、把心跳推到很晚（不让它抢跑），
     *      让**音频条件成为唯一的候选来源** —— 这样"响才触发"才是对音频的断言。 */
    pc.min_gap_ms = 500;
    pc.heartbeat_period_ms = 3600000u;   /* 1 小时：本次运行内不会触发 */
    pc.boot_grace_ms = 0;                /* 时间基已越过；这里显式清零以免混淆 */
    printf("       [info] 测试用闸门：min_gap=%ums margin=%d（默认 min_gap=180s 会让这条测不到音频）\n",
           (unsigned)pc.min_gap_ms, (int)pc.audio_trigger_margin);

    const uint32_t kT0 = 300000u;       /* 300 s：越过 boot_grace(90s) 与 min_gap(180s) */
    int fed = 0, fired_quiet = 0, fired_loud = 0;
    audio_level_t lv;
    for (int blk = 0; blk < 40; ++blk) {
      /* 前 16 块安静（暖机），之后响/静交替（让"高出基线"反复成立） */
      const bool loud = (blk >= 16) && (blk % 2 == 0);
      std::vector<int32_t> src;
      for (int i = 0; i < 8; ++i) {
        const int32_t s = loud ? 0x00100000 : 0;
        src.push_back(s); src.push_back(s);
      }
      int16_t mono[8] = {0};
      const uint32_t n = audio_pcm_downmix(mono, 8, src.data(), (uint32_t)src.size(), &pcfg);
      if (!audio_level_feed(&st, &lcfg, mono, n, &lv)) continue;
      ++fed;

      proactive_input_t in;
      memset(&in, 0, sizeof(in));
      in.now_ms = kT0 + (uint32_t)blk * 1000u;
      in.audio_level = (int32_t)lv.rms;
      in.audio_baseline = (int32_t)lv.baseline;
      in.user_present = audio_level_baseline_ready(&st, &lcfg) ? 1 : 0;
      proactive_decision_t pr;
      if (proactive_evaluate(&pro, &pc, &in, &pr) && pr.action != PRO_ACT_NONE) {
        if (loud) ++fired_loud; else ++fired_quiet;
      }
    }
    printf("       [info] 喂了 %d 块；静块触发 %d 次，响块触发 %d 次\n",
           fed, fired_quiet, fired_loud);
    check(fed == 40, "40 块都被接受");
    check(fired_loud > 0,
          "**响亮期真的触发了主动性**（此前音频触发永远不可能成立）");
    check(fired_loud > fired_quiet, "**响比静更容易触发**（判据方向正确）");
  }
  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
