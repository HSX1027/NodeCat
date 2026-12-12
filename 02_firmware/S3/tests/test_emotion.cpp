// -*- coding: utf-8 -*-
// test_emotion.cpp — 情绪引擎 C++ 移植 与 Python 版 pet/emotion.py 的等价性测试。
//
// 编译（见 dev.py hosttest）:
//   g++ -std=c++11 -I ../include test_emotion.cpp -o test_emotion
// 运行: ./test_emotion  (exit 0 = 全过)
//
// 期望值来自 Python pet/emotion.py（本仓已实测），这里用容差比对（维度 1e-4、语气 1e-2），
// 心情/风格用枚举精确比对。
#include <cstdio>
#include <cmath>
#include "emotion_engine.h"

using namespace pet;

static int g_pass = 0, g_fail = 0;
static void check(bool cond, const char* name) {
    if (cond) { g_pass++; printf("  PASS %s\n", name); }
    else { g_fail++; printf("  FAIL %s\n", name); }
}
static bool near(double a, double b, double eps) { return std::fabs(a - b) <= eps; }

static bool dims_eq(const double a[6], const double b[6], double eps) {
    for (int i = 0; i < 6; i++) if (!near(a[i], b[i], eps)) return false;
    return true;
}

int main() {
    EmotionEngine eng;

    printf("[emotion] 白天开心\n");
    {
        Snapshot s;
        s.temp_c = 24; s.humidity_pct = 50; s.pressure_hpa = 1013; s.battery_pct = 90;
        s.hour = 15; s.night = false; s.motion = 0.7; s.outdoor = true; s.idle_min = 0;
        Result r = eng.evaluate(s);
        const double exp[6] = {0.85, 0.98, 0.68, 0.5, 0.36, 1.0};
        check(dims_eq(r.dims, exp, 1e-4), "维度一致");
        check(r.mood == Mood::EXCITED, "心情=兴奋开心");
        check(near(r.tone.warmth, 0.5, 1e-2) && near(r.tone.energy, 0.68, 1e-2) &&
              near(r.tone.verbosity, 0.81, 1e-2) && near(r.tone.sticker, 0.75, 1e-2),
              "语气参数一致");
        check(r.tone.style == Style::LIVELY, "风格=活泼");
        check(EmotionEngine::tone_prompt(r) ==
              "心情：兴奋开心；语气风格：活泼；亲昵度 50%；活力 68%；话痨度 81%。",
              "语气提示词片段与 persona.py 逐字一致");
    }

    printf("[emotion] 深夜冷落\n");
    {
        Snapshot s;
        s.temp_c = 8; s.humidity_pct = 30; s.pressure_hpa = 995; s.battery_pct = 12;
        s.hour = 23; s.night = true; s.motion = 0; s.outdoor = false; s.idle_min = 200;
        Result r = eng.evaluate(s);
        const double exp[6] = {0.1504, 0.05, 0.0964, 0.5, 1.0, 0.7};
        check(dims_eq(r.dims, exp, 1e-4), "维度一致");
        check(r.mood == Mood::TIRED, "心情=疲惫犯困");
        check(near(r.tone.energy, 0.1, 1e-2) && near(r.tone.verbosity, 0.46, 1e-2) &&
              near(r.tone.sticker, 0.31, 1e-2), "语气参数一致");
        check(r.tone.style == Style::SAD, "风格=委屈/低气压");
        check(EmotionEngine::tone_prompt(r) ==
              "心情：疲惫犯困；语气风格：委屈/低气压；亲昵度 50%；活力 10%；话痨度 46%。",
              "语气提示词片段与 persona.py 逐字一致");
    }

    printf("[emotion] 炎热+坏天气\n");
    {
        Snapshot s;
        s.temp_c = 30; s.humidity_pct = 70; s.pressure_hpa = 990; s.battery_pct = 40;
        s.hour = 13; s.night = false; s.motion = 0.1; s.outdoor = true; s.idle_min = 30;
        Result r = eng.evaluate(s);
        const double exp[6] = {0.463, 0.74, 0.64, 0.5, 0.7436, 1.0};
        check(dims_eq(r.dims, exp, 1e-4), "维度一致");
        check(r.mood == Mood::BORED, "心情=无聊");
        check(near(r.tone.sticker, 0.58, 1e-2), "斗图倾向一致");
        check(r.tone.style == Style::LISTLESS, "风格=无精打采");
    }

    printf("[emotion] 事件脉冲 夸奖后 1 分钟（指数衰减）\n");
    {
        EmotionEngine e2;
        e2.impulse(Event::PRAISE, 1.0, 0.0);
        Snapshot s;
        s.temp_c = 20; s.humidity_pct = 50; s.pressure_hpa = 1013; s.battery_pct = 60;
        s.hour = 12; s.night = false; s.motion = 0.2; s.outdoor = false; s.idle_min = 0;
        Result r = e2.evaluate(s, 1.0);
        const double exp[6] = {1.0, 0.6705, 0.73, 0.6967, 0.46, 0.54};
        check(dims_eq(r.dims, exp, 1e-4), "维度一致");
        check(r.mood == Mood::EXCITED, "心情=兴奋开心");
        check(near(r.tone.warmth, 0.7, 1e-2) && near(r.tone.verbosity, 0.84, 1e-2), "语气一致");
    }

    printf("\n结果: %d/%d 通过\n", g_pass, g_pass + g_fail);
    return g_fail == 0 ? 0 : 1;
}
