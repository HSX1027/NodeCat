#ifndef LIFE_SYSTEM_H
#define LIFE_SYSTEM_H

/**
 * @file life_system.h
 * @brief 生命体征状态机: 情绪/体力/疲劳 + 传感器情绪语料。
 *
 * 情绪分层（与 软件推进计划 §4 对齐）:
 *   - 资源层 (energy/fatigue): 体力/疲劳 随时间衰变, 属"物理躯体"。
 *   - 情感层 (pet::EmotionEngine): 确定性情绪引擎 (6 维 -> 心情 + 语气),
 *     由环境快照(温湿气压/电量/时段/动静/户外/充电) 驱动, 输出语气直接喂给 AI。
 * 人格边界: 本模块的 stats 由官方基线 + 关系记忆 + 传感器情绪构成,
 *          不暴露任何"编辑性格"的接口 (DSL/规则均无写入口)。
 */

#include <stdint.h>
#include "cpet_compat.h"
#include "emotion_engine.h"

struct CyberLifeStats {
  uint8_t mood = 70;       /* 0-100, 由情绪引擎 valence 映射 (50 平静) */
  uint32_t energy = 100;
  uint16_t age_days = 0;
  uint8_t fatigue = 0;     /* 0-100 */
  uint8_t memory_decay = 0;
};

struct EnvironmentalSense {
  float temperature = 25.0f;
  float pressure_hPa = 1013.0f;
  float humidity = 50.0f;
  int32_t steps = 0;
  bool shaking = false;
  uint8_t battery_pct = 100;
  /* 情绪语料附加字段 (无 RTC 时由外部注入, 默认白天) */
  float hour = 12.0f;      /* 0-24, 深夜/凌晨检测 */
  bool night = false;      /* 环境光线是否黑暗 */
  bool outdoor = false;    /* 是否户外 (GNSS 有定位) */
  bool charging = false;   /* 是否充电中 (TCA9534 U15 CHRG/STDBY) */
};

class LifeSystem {
public:
  void begin();

  /* 心跳 (main 每循环调用, 内部按 10s 一次衰变) */
  void tick(uint32_t now_ms);

  void update_sensors(const EnvironmentalSense& s);
  void set_shaking(bool sh) { sense_.shaking = sh; }

  /* 离散事件脉冲 (夸奖/批评/玩耍/喂食/冷落/重逢/惊吓/安抚) -> 情绪维度 */
  void impulse(pet::Event e, double intensity = 1.0);

  /* 记录一次互动 (重置 idle 计时, 影响无聊/孤独维度) */
  void note_interaction();

  /* 情感层对外: 心情名 + 语气提示词 (直接拼进 AI system prompt) */
  const char* mood_name() const;
  String tone_prompt() const;
  bool emotion_valid() const { return emotion_valid_; }

  const CyberLifeStats& stats() const { return stats_; }
  const EnvironmentalSense& sense() const { return sense_; }

  /**
   * v0.8.93: the most recent emotion evaluation, for callers needing more than
   * the single mood number.
   *
   * `stats().mood` is only `dims[0]` rescaled to 0..100, so anything wanting
   * the other five dimensions had no way to read them. Exposing a const
   * reference mirrors `stats()` and `sense()` above and costs nothing.
   *
   * Callers must check emotion_valid() first: before any evaluation this holds
   * a default-constructed value that means nothing.
   */
  const pet::Result& emotion_result() const { return emotion_result_; }

private:
  void decay();
  void evaluate_emotion();

  CyberLifeStats stats_;
  EnvironmentalSense sense_;

  pet::EmotionEngine emotion_;
  pet::Result emotion_result_;
  bool emotion_valid_ = false;

  uint32_t last_tick_ms_ = 0;
  uint32_t last_interaction_ms_ = 0;
};

extern LifeSystem cyber_pet;

#endif /* LIFE_SYSTEM_H */
