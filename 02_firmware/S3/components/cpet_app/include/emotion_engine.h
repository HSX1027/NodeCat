// -*- coding: utf-8 -*-
// emotion_engine.h — pet/emotion.py 的 C++ 忠实移植（无依赖，可宿主机测试）。
//
// 这是"基于传感器的非 AI 纯线性情绪引擎"的固件版：确定性、可解释、无大模型，
// 输出 6 个情绪维度(0~1) -> 心情标签 + 语气参数(直接控制大模型输出语气)。
// 与 Python 版逐行对齐（见 pet/emotion.py），权重/脉冲/半衰期全部一致。
//
// 设计约定：所有运算用 double（对应 Python float），维度 round 到 4 位、
// 语气参数 round 到 2 位，与 Python round() 同语义（宿主测试用容差比对）。
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace pet {

enum class Mood { EXCITED, CONTENT, CALM, CURIOUS, BORED, TIRED, IRRITATED, GLOOMY };
enum class Style { LIVELY, LAZY, NEUTRAL, SAD, LISTLESS };
enum class Event { PRAISE, SCOLD, PLAY, FEED, IGNORE, REUNION, SCARE, SOOTHE };

struct Snapshot {
    double temp_c = 25.0;
    double humidity_pct = 50.0;
    double pressure_hpa = 1013.25;
    double battery_pct = 80.0;
    double hour = 12.0;
    bool night = false;        // light in {night, dark}
    double motion = 0.0;
    bool outdoor = false;
    double idle_min = 0.0;
    bool charging = false;
};

struct Tone {
    double warmth, energy, verbosity, sticker;
    Style style;
};

struct Result {
    double dims[6];            // valence, arousal, energy, affection, boredom, curiosity
    Mood mood;
    Tone tone;
};

// ============ 权重/脉冲/半衰期 表（与 pet/emotion.py 完全一致） ============
// 特征下标：0 temp_comfort, 1 humid_comfort, 2 weather_ok, 3 battery_ok,
//          4 charging, 5 late, 6 dark, 7 motion, 8 outdoor, 9 lonely, 10 bored
static const double WEIGHTS[6][11] = {
    // valence
    {0.15, 0.05, 0.20, 0.15, 0.15, 0.0, 0.0, 0.0, 0.0, -0.30, 0.0},
    // arousal
    {0.0, 0.0, 0.0, 0.0, -0.05, -0.25, -0.20, 0.40, 0.20, 0.0, 0.0},
    // energy
    {0.10, 0.0, 0.0, 0.15, 0.10, -0.30, -0.15, -0.10, 0.0, 0.0, 0.0},
    // affection
    {0.0, 0.0, 0.0, 0.0, 0.10, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0},
    // boredom
    {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, -0.20, 0.0, 0.20, 0.50},
    // curiosity
    {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.20, 0.40, 0.0, 0.20},
};

// 脉冲表 [8 事件][6 维]，事件序：PRAISE, SCOLD, PLAY, FEED, IGNORE, REUNION, SCARE, SOOTHE
static const double IMPULSES[8][6] = {
    {0.30, 0.10, 0.0,  0.20, 0.0,  0.0},   // praise
    {-0.30, 0.0, -0.10, -0.15, 0.0, 0.0},  // scold
    {0.15, 0.25, -0.10, 0.0,  0.0,  0.0},  // play
    {0.20, 0.0,  0.20, 0.10, 0.0,  0.0},   // feed
    {-0.10, 0.0, 0.0,  0.0,  0.25, 0.0},   // ignore
    {0.25, 0.15, 0.0,  0.25, 0.0,  0.0},   // reunion
    {-0.20, 0.35, 0.0, 0.0,  0.0,  0.0},   // scare
    {0.15, -0.30, 0.0, 0.15, 0.0,  0.0},   // soothe
};

// 各维度脉冲半衰期（分钟）
static const double TAU[6] = {30.0, 10.0, 20.0, 60.0, 20.0, 25.0};

class EmotionEngine {
public:
    // 注入离散事件脉冲（event 类型 + 强度 + 时刻min），随时间指数衰减
    void impulse(Event e, double intensity = 1.0, double now_min = 0.0) {
        events_.push_back({e, intensity, now_min});
    }

    Result evaluate(const Snapshot& s, double now_min = 0.0) const {
        double f[11];
        features(s, f);

        double raw[6];
        for (int d = 0; d < 6; d++) {
            double v = 0.5;
            for (int k = 0; k < 11; k++) v += WEIGHTS[d][k] * f[k];
            v += pulses(d, now_min);
            raw[d] = clamp(v);
        }

        Result r;
        for (int d = 0; d < 6; d++) r.dims[d] = round4(raw[d]);
        r.mood = mood_of(r.dims);
        tone_of(r.dims, r.tone);
        return r;
    }

    static const char* mood_name(Mood m) {
        switch (m) {
            case Mood::EXCITED: return "兴奋开心";
            case Mood::CONTENT: return "满足";
            case Mood::CALM:    return "平静";
            case Mood::CURIOUS: return "好奇";
            case Mood::BORED:   return "无聊";
            case Mood::TIRED:   return "疲惫犯困";
            case Mood::IRRITATED: return "烦躁";
            case Mood::GLOOMY:   return "低落";
        }
        return "?";
    }

    static const char* style_name(Style s) {
        switch (s) {
            case Style::LIVELY: return "活泼";
            case Style::LAZY:   return "慵懒";
            case Style::NEUTRAL: return "平和";
            case Style::SAD:    return "委屈/低气压";
            case Style::LISTLESS: return "无精打采想找事做";
        }
        return "?";
    }

    // 情绪 -> 语气提示词片段（与 pet/persona.py CHAT_SKELETON 逐字对齐），
    // 固件侧可直接拼进 chat system 提示词，实现"情绪直接控制语气"。
    static std::string tone_prompt(const Result& r) {
        char buf[256];
        snprintf(buf, sizeof(buf),
                 "心情：%s；语气风格：%s；亲昵度 %d%%；活力 %d%%；话痨度 %d%%。",
                 mood_name(r.mood), style_name(r.tone.style),
                 (int)std::lround(r.tone.warmth * 100.0),
                 (int)std::lround(r.tone.energy * 100.0),
                 (int)std::lround(r.tone.verbosity * 100.0));
        return std::string(buf);
    }

private:
    struct Ev { Event type; double intensity; double t0; };
    std::vector<Ev> events_;

    static double clamp(double v, double lo = 0.0, double hi = 1.0) {
        return v < lo ? lo : (v > hi ? hi : v);
    }
    static double ramp(double x, double x0, double x1) {
        return clamp((x - x0) / (x1 - x0));
    }
    static double band(double x, double lo, double hi, double lo_edge, double hi_edge) {
        if (x >= lo && x <= hi) return 1.0;
        if (x < lo) return clamp((x - lo_edge) / (lo - lo_edge));
        return clamp((hi_edge - x) / (hi_edge - hi));
    }
    static double round4(double v) { return std::round(v * 10000.0) / 10000.0; }
    static double round2(double v) { return std::round(v * 100.0) / 100.0; }

    static void features(const Snapshot& s, double f[11]) {
        double t = s.temp_c, h = s.humidity_pct, p = s.pressure_hpa, b = s.battery_pct;
        double idle = s.idle_min;
        f[0] = band(t, 18.0, 26.0, 5.0, 32.0);
        f[1] = band(h, 40.0, 60.0, 20.0, 90.0);
        f[2] = -ramp(std::fabs(p - 1013.25), 5.0, 25.0);
        f[3] = band(b, 50.0, 100.0, 5.0, 100.0);
        f[4] = s.charging ? 1.0 : 0.0;
        f[5] = (s.hour >= 22.0 || s.hour <= 5.0) ? 1.0 : 0.0;
        f[6] = s.night ? 1.0 : 0.0;
        f[7] = clamp(s.motion);
        f[8] = s.outdoor ? 1.0 : 0.0;
        f[9] = ramp(idle, 10.0, 120.0);
        f[10] = ramp(idle, 5.0, 60.0);
    }

    double pulses(int dim, double now_min) const {
        double sum = 0.0;
        for (const Ev& e : events_) {
            double d = IMPULSES[(int)e.type][dim];
            if (d == 0.0) continue;
            double age = (now_min > e.t0) ? (now_min - e.t0) : 0.0;
            sum += e.intensity * d * std::exp(-age / TAU[dim]);
        }
        return sum;
    }

    static Mood mood_of(const double d[6]) {
        if (d[2] < 0.32) return Mood::TIRED;
        if (d[4] > 0.62) return Mood::BORED;
        if (d[0] > 0.65 && d[1] > 0.55) return Mood::EXCITED;
        if (d[0] > 0.60) return Mood::CONTENT;
        if (d[0] < 0.35 && d[1] > 0.60) return Mood::IRRITATED;
        if (d[0] < 0.35) return Mood::GLOOMY;
        if (d[5] > 0.60) return Mood::CURIOUS;
        return Mood::CALM;
    }

    static void tone_of(const double d[6], Tone& t) {
        t.warmth = round2(d[3]);
        t.energy = round2(d[2]);
        t.verbosity = round2(0.4 + 0.6 * d[2]);
        t.sticker = round2(0.25 + 0.55 * (d[0] + d[1]) / 2.0);

        if (d[2] > 0.55) t.style = Style::LIVELY;
        else if (d[2] < 0.32) t.style = Style::LAZY;
        else t.style = Style::NEUTRAL;
        if (d[0] < 0.35) t.style = Style::SAD;
        else if (d[4] > 0.62) t.style = Style::LISTLESS;
    }
};

} // namespace pet
