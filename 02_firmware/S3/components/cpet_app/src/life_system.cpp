/**
 * @file life_system.cpp
 * @brief 生命体征状态机实现：资源层(体力/疲劳) + 情感层(情绪引擎 -> 心情/语气)
 */
#include "life_system.h"
#include "esp_attr.h"
#include "cpet_compat.h"

EXT_RAM_BSS_ATTR LifeSystem cyber_pet;    /* v0.9.1: see io_engine.cpp for the rationale */

void LifeSystem::begin() {
  stats_.mood = 70;
  stats_.energy = 100;
  stats_.fatigue = 0;
  stats_.age_days = 0;
  last_tick_ms_ = millis();
  last_interaction_ms_ = millis();
  Serial.println("[Life] pet born.");
}

void LifeSystem::tick(uint32_t now_ms) {
  if (now_ms - last_tick_ms_ >= 10000) {
    last_tick_ms_ = now_ms;
    decay();
    /* 空闲计时增长 -> 无聊/孤独维度 (由 emotion evaluate 消费) */
    if (now_ms - last_interaction_ms_ > 60000UL) {
      evaluate_emotion();   /* 无新传感器时也按时间刷新情绪 */
    }
  }
}

void LifeSystem::update_sensors(const EnvironmentalSense& s) {
  sense_ = s;
  evaluate_emotion();
}

void LifeSystem::evaluate_emotion() {
  pet::Snapshot snap;
  snap.temp_c = sense_.temperature;
  snap.humidity_pct = sense_.humidity;
  snap.pressure_hpa = sense_.pressure_hPa;
  snap.battery_pct = sense_.battery_pct;
  snap.hour = sense_.hour;
  snap.night = sense_.night;
  snap.motion = sense_.shaking ? 1.0 : 0.0;
  snap.outdoor = sense_.outdoor;
  snap.charging = sense_.charging;
  snap.idle_min = (millis() - last_interaction_ms_) / 60000.0;  /* 距上次互动分钟数 */

  emotion_result_ = emotion_.evaluate(snap, millis() / 60000.0);
  emotion_valid_ = true;

  /* 情感层 valence(0~1) 映射回资源层 mood(0~100) */
  stats_.mood = (uint8_t)(emotion_result_.dims[0] * 100.0);
}

void LifeSystem::impulse(pet::Event e, double intensity) {
  if (e == pet::Event::FEED) {
    uint32_t gain = (uint32_t)(20.0 * (intensity > 0.0 ? intensity : 1.0));
    if (gain < 5u) gain = 5u;
    stats_.energy = (stats_.energy + gain > 100u) ? 100u : (stats_.energy + gain);
    stats_.fatigue = (stats_.fatigue > 15u) ? (uint8_t)(stats_.fatigue - 15u) : 0u;
  } else if (e == pet::Event::PRAISE || e == pet::Event::SOOTHE) {
    stats_.energy = (stats_.energy + 8u > 100u) ? 100u : (stats_.energy + 8u);
    stats_.fatigue = (stats_.fatigue > 10u) ? (uint8_t)(stats_.fatigue - 10u) : 0u;
  } else if (e == pet::Event::PLAY) {
    stats_.energy = (stats_.energy + 5u > 100u) ? 100u : (stats_.energy + 5u);
    stats_.fatigue = (stats_.fatigue > 5u) ? (uint8_t)(stats_.fatigue - 5u) : 0u;
  }
  emotion_.impulse(e, intensity, millis() / 60000.0);
  evaluate_emotion();
}

void LifeSystem::note_interaction() {
  last_interaction_ms_ = millis();
  evaluate_emotion();
}

const char* LifeSystem::mood_name() const {
  return emotion_valid_ ? pet::EmotionEngine::mood_name(emotion_result_.mood)
                        : "平静";
}

String LifeSystem::tone_prompt() const {
  if (!emotion_valid_) return String("心情：平静；语气风格：平和；亲昵度 50%；活力 50%；话痨度 50%。");
  return String(pet::EmotionEngine::tone_prompt(emotion_result_).c_str());
}

void LifeSystem::decay() {
  if (stats_.energy > 0) stats_.energy--;
  if (stats_.fatigue < 100) stats_.fatigue++;
}
