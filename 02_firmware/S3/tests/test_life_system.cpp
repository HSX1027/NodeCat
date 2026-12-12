/**
 * @file test_life_system.cpp
 * @brief 生命体征状态机 + 情绪引擎（T62）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么这两个模块值得单独一套
 * ══════════════════════════════════════════════════════════════════════════
 * 实测：`life_system.cpp` 与 `emotion_engine.cpp` **在 40_tools/run_host_tests.ps1
 * 里一次都没被引用** —— 也就是说它们**零宿主用例**。
 * 而它们：
 *   · 决定宠物**心情**（8 种）与**语气**（5 种风格）；
 *   · `LifeSystem::tone_prompt()` 的输出**直接拼进 AI 的 system prompt**
 *     ⇒ 它就是"AI 自编程"那一侧**语气的来源**；
 *   · 全是**确定性**逻辑（给同样的时间与传感器，结果必须一样），
 *     **没有任何 I/O** —— 正是最适合宿主测试的那一类。
 *
 * > 一个决定宠物性格的模块，此前**没有一条断言在守着它**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 时间怎么注入
 * ══════════════════════════════════════════════════════════════════════════
 * 与 `test_program_store.cpp` / `test_ai_loop.cpp` **同一套做法**：
 * 定义 `extern "C" uint32_t millis(void)` 返回一个可写的全局量。
 * 于是"10 秒一次衰减""60 秒算空闲"这类**时间相关**的行为可以**逐秒断言**，
 * 而不是"睡一会儿看它变没变"。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 承重的三条
 * ══════════════════════════════════════════════════════════════════════════
 * ① **衰减的节流**：`tick()` 是"每 10 秒一次"，**不是每次调用一次** ——
 *    写反了会让体力在**每次主循环**里掉，几秒内耗尽而**没人会怀疑这里**。
 * ② **能量/疲劳的钳位**：能量到 0 不能变负（`uint32_t` 变负会变成巨大值 ⇒
 *    宠物**永远精力充沛**），疲劳到 100 不能溢出回绕（⇒ 宠物**永远不累**）。
 * ③ **无聊/孤独是"时间"喂出来的**：空闲越久 bored 越高、mood 越低。
 *    这条断了的话，宠物会**永远兴致勃勃**，而那看起来像"AI 很活泼"，
 *    不像 bug。
 */
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>

/* 时间：产品 `cpet_compat.h` 把 `millis()` 定义成 `cpet_millis()`，
 * 而它读的是 `host_idf_stubs.cpp` 里那个**单调递增的假时钟**。
 * ⇒ 本套件不自己定义 `millis()`（那会与产品宏冲突，已实测），
 *    而是直接用 `cpet_millis()`。 */
/* ══════════════════════════════════════════════════════════════════════════
 * 时间与日志怎么接进来（这一段的顺序**是必须的**，不是风格）
 * ══════════════════════════════════════════════════════════════════════════
 * `life_system.cpp` 会包含**产品**的 `cpet_compat.h`，而它会：
 *   · 拖进 `esp_log.h` / `esp_timer.h` / `driver/gpio.h` / FreeRTOS
 *     ⇒ 由 `idf_stub/` 这套**T62 专用**替身顶上；
 *   · 把 `millis()` 定义成 `cpet_millis()` —— **在 `#ifndef millis` 保护下**。
 *
 * 🔴 关键就在那个保护：**先定义 `millis`，产品的宏就不会生效**。
 *    这样时间由本套件完全掌握，而不是被 `esp_timer_get_time()` 的粒度决定。
 *
 * ⚠️ 我一开始在 `-include host_prelude.h` 之后**才**定义 `millis`，
 *    结果产品宏先生效，测试的定义被改写成 `cpet_millis` 的调用
 *    （实测：macro 'millis' passed 1 arguments, but takes just 0）。
 *    ⇒ **顺序错了，功能就完全不同**，而这一点从报错里看不出来。
 *
 * ⚠️ 还有一条：`Serial` 的类型在两个头里**不是同一个**
 *    （产品 `CpetSerial`，宿主平台头 `CpetHostSerial`），
 *    两个都声明成 `Serial` ⇒ 同时可见就 conflicting declaration。
 *    所以这里**只用宿主平台头的那个**（`-include` 已经引了它）。
 */
#include "cpet_host_platform.h"

/* The clock itself lives in the shared stub (`cpet_host_now_ms`); see
 * idf_stub/README.md for why a test-side `millis()` cannot work here. The
 * alias keeps the assertions below readable. */
extern uint32_t cpet_host_now_ms;
#define g_now_ms cpet_host_now_ms

#include "life_system.h"

/* 出生时那一行日志。**定义在这里**是因为产品的 `cpet_compat.h`（经
 * `life_system.h` 引入）自己声明了 `extern CpetSerial Serial;` ——
 * 用它自己的类型定义，就不会有"同名不同类型"的冲突。
 *
 * ⚠️ 用宿主平台头的 `CpetHostSerial` 会 conflicting declaration，
 *    因为两个头都把这一个变量名声明成各自的结构（实测）。 */
CpetSerial Serial;

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* 出生（相对时钟推进 t0）。
 *
 * ⚠️ `begin()` **只重置 stats 与两个时间戳**，它**不清空 `EmotionEngine`
 *    里累积的脉冲**（那是成员对象，没有重置入口）。
 *    ⇒ 需要"干净的基线"的用例必须**用一个新对象**，而不是指望 `begin()`，
 *      也不是简单地把时钟拨回去 —— 拨回去反而让旧脉冲的 age 变成 0，
 *      于是它们**满强度**地叠在新测量上。
 *    实测症状：基线 0.850、表扬后 1.000（钳到上限），而**责骂后还是 0.850**
 *    —— 看起来像"责骂没有效果"，其实是**同一时刻的旧脉冲把它抵掉了**。 */
static void birth(LifeSystem& ls, uint32_t t0 = 1000) {
  g_now_ms = t0;
  ls.begin();
}

int main() {
  printf("=== 生命体征 + 情绪引擎（T62）===\n\n");

  /* ---- 1. 出生状态 ---- */
  printf("[1] begin()\n");
  {
    LifeSystem ls;
    birth(ls);
    check(ls.stats().mood == 70, "**出生心情 = 70**（平静基准）");
    check(ls.stats().energy == 100, "**出生体力 = 100**");
    check(ls.stats().fatigue == 0, "出生疲劳 = 0");
    check(!ls.emotion_valid(), "**出生时还没有情绪**（未评估过）");
    /* 没有情绪时也必须给得出语气 —— 否则 AI 会收到空提示词 */
    const std::string tp = ls.tone_prompt().c_str();
    printf("       [info] 未评估时的语气: %s\n", tp.c_str());
    check(!tp.empty(), "**未评估时语气非空**（AI 不会拿到空串）");
    check(strcmp(ls.mood_name(), "平静") == 0, "未评估时心情名 = 平静");
  }

  /* ---- 2. 🔴 tick 的 10 秒节流 ---- */
  printf("\n[2] 🔴 tick 节流（每 10 秒一次衰减）\n");
  {
    LifeSystem ls;
    birth(ls, 1000);
    /* 不到 10 秒：**一次都不该衰减** */
    for (uint32_t t = 1000; t < 11000; t += 500) ls.tick(t);
    printf("       [info] 9.9 秒内反复 tick -> energy=%u fatigue=%u\n",
           (unsigned)ls.stats().energy, (unsigned)ls.stats().fatigue);
    check(ls.stats().energy == 100 && ls.stats().fatigue == 0,
          "**不到 10 秒不衰减**（tick 是节流的，不是每次调用都衰减）");

    /* 刚好 10 秒：衰减一次 */
    ls.tick(11000);
    printf("       [info] 第 10 秒 -> energy=%u fatigue=%u\n",
           (unsigned)ls.stats().energy, (unsigned)ls.stats().fatigue);
    check(ls.stats().energy == 99 && ls.stats().fatigue == 1,
          "**第 10 秒衰减一次**（energy-1, fatigue+1）");

    /* 再过 10 秒：再衰减一次 */
    ls.tick(21000);
    check(ls.stats().energy == 98 && ls.stats().fatigue == 2, "第 20 秒再衰减一次");
  }

  /* ---- 3. 🔴 能量/疲劳钳位 ---- */
  printf("\n[3] 🔴 钳位（不越界）\n");
  {
    LifeSystem ls;
    birth(ls, 0);
    /* 走 200 次衰减（2000 秒）⇒ 能量本该到 -100 */
    for (int i = 1; i <= 200; ++i) ls.tick((uint32_t)(i * 10000));
    printf("       [info] 2000 秒后 energy=%u fatigue=%u\n",
           (unsigned)ls.stats().energy, (unsigned)ls.stats().fatigue);
    check(ls.stats().energy == 0, "**能量停在 0**（不是回绕成巨大值）");
    check(ls.stats().fatigue == 100, "**疲劳停在 100**（不溢出回绕）");
    /* 再走 100 次，两者都必须保持不变 */
    for (int i = 201; i <= 300; ++i) ls.tick((uint32_t)(i * 10000));
    check(ls.stats().energy == 0 && ls.stats().fatigue == 100,
          "**到边界后继续衰减也不变**（不是每轮都【再减一次】）");
  }

  /* ---- 4. 传感器 -> 情绪有效性 ---- */
  printf("\n[4] 传感器评估\n");
  {
    LifeSystem ls;
    birth(ls);
    check(!ls.emotion_valid(), "更新传感器前：无效");
    EnvironmentalSense s;
    s.temperature = 22.0f; s.humidity = 50.0f; s.pressure_hPa = 1013.0f;
    s.battery_pct = 90; s.hour = 14.0f; s.night = false; s.outdoor = true;
    s.charging = true;
    ls.update_sensors(s);
    check(ls.emotion_valid(), "**update_sensors 之后情绪有效**");
    const std::string tp = ls.tone_prompt().c_str();
    printf("       [info] 舒适+户外+充电 -> 心情=%s\n         %s\n", ls.mood_name(), tp.c_str());
    check(!tp.empty() && tp.find("心情") != std::string::npos,
          "**语气提示词里带【心情】字段**（AI 直接拼进 system prompt）");
    /* 边界：极端值不能让维度越界（0~1） */
    EnvironmentalSense bad;
    bad.temperature = -40.0f; bad.humidity = 0.0f; bad.pressure_hPa = 800.0f;
    bad.battery_pct = 0; bad.hour = 3.0f; bad.night = true;    ls.update_sensors(bad);
    const pet::Result& r = ls.emotion_result();
    int oob = 0;
    for (int i = 0; i < 6; ++i) if (r.dims[i] < 0.0 || r.dims[i] > 1.0) ++oob;
    printf("       [info] 极端环境 dims=[%.3f %.3f %.3f %.3f %.3f %.3f]\n",
           r.dims[0], r.dims[1], r.dims[2], r.dims[3], r.dims[4], r.dims[5]);
    check(oob == 0, "**极端传感器值下 6 个维度都在 0~1**（钳位生效）");
  }

  /* ---- 5. 🔴 脉冲：表扬 vs 责骂必须方向相反 ---- */
  printf("\n[5] 🔴 脉冲方向\n");
  {
    LifeSystem ls;
    /* ⚠️ 引擎吃的是 `pet::Snapshot`，不是 `EnvironmentalSense` ——
     *    两者字段很像但**是两个类型**（实测编译错：cannot convert）。
     *    `LifeSystem::evaluate_emotion()` 内部做的正是这个搬运。 */
    EnvironmentalSense neutral;
    neutral.temperature = 25.0f; neutral.humidity = 50.0f;
    neutral.pressure_hPa = 1013.0f; neutral.battery_pct = 80; neutral.hour = 12.0f;

    birth(ls, 100000);
    ls.update_sensors(neutral);
    const double base_valence = ls.emotion_result().dims[0];

    ls.impulse(pet::Event::PRAISE);
    const double after_praise = ls.emotion_result().dims[0];
    printf("       [info] valence: 基线 %.3f --表扬--> %.3f\n", base_valence, after_praise);
    check(after_praise > base_valence, "**表扬让 valence 上升**");

    LifeSystem ls2;
    birth(ls2, 200000);
    ls2.update_sensors(neutral);
    ls2.impulse(pet::Event::SCOLD);
    const double after_scold = ls2.emotion_result().dims[0];
    printf("       [info] valence: 基线 %.3f --责骂--> %.3f\n", base_valence, after_scold);
    check(after_scold < base_valence, "**责骂让 valence 下降**（与表扬方向相反）");

    /* 强度应当放大效果 */
    LifeSystem lw, lst;
    birth(lw, 300000); lw.update_sensors(neutral); lw.impulse(pet::Event::PRAISE, 0.5);
    const double weak = lw.emotion_result().dims[0];
    birth(lst, 300000); lst.update_sensors(neutral); lst.impulse(pet::Event::PRAISE, 2.0);
    const double strong = lst.emotion_result().dims[0];
    printf("       [info] 强度 0.5 -> %.3f ；强度 2.0 -> %.3f\n", weak, strong);

    /* 🔴 真正测"强度生效"的一对：**用负向事件**，因为基线 0.850 到 0 还有余量，
     *    向上却被 1.000 卡住。责骂的 valence 脉冲是 -0.30×强度。 */
    LifeSystem l1, l2;
    birth(l1, 400000); l1.update_sensors(neutral); l1.impulse(pet::Event::SCOLD, 0.2);
    const double mild = l1.emotion_result().dims[0];
    birth(l2, 400000); l2.update_sensors(neutral); l2.impulse(pet::Event::SCOLD, 1.0);
    const double harsh = l2.emotion_result().dims[0];
    printf("       [info] 责骂强度 0.2 -> %.3f ；1.0 -> %.3f\n", mild, harsh);
    check(harsh < mild, "**强度越大 -> 负向效果越强**（这一对避开了上限，有区分度）");
    /* ⚠️ 这里只能断言"不更小"，**不能**断言"严格更大"：
     *    中性环境基线 valence 0.850，而 praise 的 valence 脉冲是 +0.30×强度，
     *    于是 0.5 与 2.0 两种强度**都被钳到 1.000**。
     *    我第一版写了"严格更大"，它红得对 —— 但红的原因是**钳位**，
     *    不是"强度不生效"。
     * ⇒ 改成断言"不更小"，**并另加一条直接测强度响应**（用较小的强度，
     *    避开上限），否则这条断言几乎没有区分度。 */
    check(strong >= weak, "**强度更大 -> 效果不更小**（两者都被钳到上限 1.000）");
  }

  /* ---- 6. 🔴 脉冲随时间衰减 ---- */
  printf("\n[6] 🔴 脉冲衰减\n");
  {
    /* 同一事件、同一量，但评估时刻离脉冲越远，影响越小。
     * ⚠️ 衰减写反（越久影响越大）会让宠物"越不理它越高兴"，
     *    而那看起来像"性格设定"。 */
    LifeSystem ls;
    /* ⚠️ 引擎吃的是 `pet::Snapshot`，不是 `EnvironmentalSense` ——
     *    两者字段很像但**是两个类型**（实测编译错：cannot convert）。
     *    `LifeSystem::evaluate_emotion()` 内部做的正是这个搬运。 */
    pet::Snapshot snap_neutral;

    /* 直接对引擎做，避免 LifeSystem 用 millis() 当 now_min 的干扰 */
    pet::EmotionEngine e1, e2, e3;
    e1.impulse(pet::Event::PRAISE, 1.0, 0.0);
    e2.impulse(pet::Event::PRAISE, 1.0, 0.0);
    e3.impulse(pet::Event::PRAISE, 1.0, 0.0);
    const double v_now  = e1.evaluate(snap_neutral, 0.0).dims[0];
    const double v_1tau = e2.evaluate(snap_neutral, 30.0).dims[0];   /* valence 的 TAU=30 分钟 */
    const double v_5tau = e3.evaluate(snap_neutral, 150.0).dims[0];
    printf("       [info] 脉冲后 valence: t=0 %.3f ; t=30min %.3f ; t=150min %.3f\n",
           v_now, v_1tau, v_5tau);
    check(v_now > v_1tau, "**1 个半衰期后影响变小**");
    check(v_1tau > v_5tau, "**5 个半衰期后更小**（单调衰减）");
    const double base = pet::EmotionEngine().evaluate(snap_neutral, 0.0).dims[0];
    check(v_5tau - base < v_now - base, "距离越远 -> 与基线的差越小");
  }

  /* ---- 7. 🔴 无聊是"时间"喂出来的 ---- */
  printf("\n[7] 🔴 空闲 -> 无聊/孤独\n");
  {
    LifeSystem ls;
    birth(ls, 0);
    EnvironmentalSense s;
    s.temperature = 25.0f; s.humidity = 50.0f; s.pressure_hPa = 1013.0f;
    s.battery_pct = 80; s.hour = 12.0f; s.outdoor = false; s.night = false;

    /* 刚互动过 */
    ls.note_interaction();
    ls.update_sensors(s);
    const double bored_fresh = ls.emotion_result().dims[4];
    const double val_fresh   = ls.emotion_result().dims[0];

    /* 空闲 120 分钟后再评估（同时推进 millis，因为 idle_min 由它算） */
    g_now_ms = 120u * 60000u;   /* 推进到 120 分钟之后（idle_min 由它算） */
    ls.update_sensors(s);
    const double bored_idle = ls.emotion_result().dims[4];
    const double val_idle   = ls.emotion_result().dims[0];
    printf("       [info] bored: 刚互动 %.3f -> 空闲120min %.3f\n", bored_fresh, bored_idle);
    printf("       [info] valence: 刚互动 %.3f -> 空闲120min %.3f\n", val_fresh, val_idle);
    check(bored_idle > bored_fresh, "**空闲越久 -> bored 越高**");
    check(val_idle <= val_fresh, "**空闲越久 -> valence 不升**（lonely 权重为负）");
    /* 而"互动"把它拉回来 */
    ls.note_interaction();
    ls.update_sensors(s);
    const double bored_after = ls.emotion_result().dims[4];
    printf("       [info] 互动之后 bored=%.3f\n", bored_after);
    check(bored_after <= bored_idle, "**互动让 bored 回落**");
  }

  /* ---- 8. mood 与 dims 的映射一致 ---- */
  printf("\n[8] mood 映射\n");
  {
    /* mood 是 valence(dims[0]) 映射到 0~100；两者必须**同向**。 */
    LifeSystem good, bad;
    EnvironmentalSense s;
    s.temperature = 25.0f; s.humidity = 50.0f; s.pressure_hPa = 1013.0f;
    s.battery_pct = 90; s.hour = 12.0f; s.outdoor = true; s.charging = true;
    birth(good, 100000); good.update_sensors(s);
    EnvironmentalSense harsh;
    harsh.temperature = -30.0f; harsh.humidity = 5.0f; harsh.pressure_hPa = 850.0f;
    harsh.battery_pct = 5; harsh.hour = 2.0f; harsh.night = true; harsh.outdoor = false;
    birth(bad, 100000); bad.update_sensors(harsh);
    printf("       [info] 舒适 mood=%u (valence %.3f) ; 恶劣 mood=%u (valence %.3f)\n",
           (unsigned)good.stats().mood, good.emotion_result().dims[0],
           (unsigned)bad.stats().mood, bad.emotion_result().dims[0]);
    check(good.stats().mood > bad.stats().mood,
          "**舒适环境的心情高于恶劣环境**");
    check(good.stats().mood <= 100 && bad.stats().mood <= 100, "两者都不超过 100");
    /* 每个 mood 名都非空且不是"?" */
    int unnamed = 0;
    for (int m = 0; m <= (int)pet::Mood::GLOOMY; ++m) {
      const char* n = pet::EmotionEngine::mood_name((pet::Mood)m);
      if (!n || !n[0] || strcmp(n, "?") == 0) ++unnamed;
    }
    int unstyle = 0;
    for (int st = 0; st <= (int)pet::Style::LISTLESS; ++st) {
      const char* n = pet::EmotionEngine::style_name((pet::Style)st);
      if (!n || !n[0] || strcmp(n, "?") == 0) ++unstyle;
    }
    check(unnamed == 0, "**8 种心情都有可读名字**");
    check(unstyle == 0, "**5 种语气风格都有可读名字**");
  }

  /* ---- 9. 确定性 ---- */
  printf("\n[9] 确定性\n");
  {
    /* 同样的输入必须给同样的输出 —— 否则 AI 的语气会莫名其妙地漂。 */
    LifeSystem a, b;
    EnvironmentalSense s;
    s.temperature = 25.0f; s.humidity = 50.0f; s.pressure_hPa = 1013.0f;
    s.battery_pct = 80; s.hour = 12.0f;
    birth(a, 500000); a.update_sensors(s);
    birth(b, 500000); b.update_sensors(s);
    check(strcmp(a.tone_prompt().c_str(), b.tone_prompt().c_str()) == 0,
          "**同一输入 -> 同一语气提示词**");
    check(a.emotion_result().dims[0] == b.emotion_result().dims[0],
          "同一输入 -> 同一 valence");
    check(strcmp(a.mood_name(), b.mood_name()) == 0, "同一输入 -> 同一心情名");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
