/**
 * @file daydream.cpp
 * @brief 后台白日梦反刍引擎实现
 */

#include "daydream.h"
#include "build_payload.h"
#include "utf8_safe.h"
#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

void daydream_init(daydream_state_t* st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
}

static bool is_in_quiet_hours(uint16_t local_min, uint16_t q_start, uint16_t q_end) {
    if (q_start == q_end) return false;
    if (q_start < q_end) {
        return (local_min >= q_start && local_min < q_end);
    }
    /* 跨午夜，例如 23:00 (1380) -> 08:00 (480) */
    return (local_min >= q_start || local_min < q_end);
}

bool daydream_should_run(daydream_state_t* st, const cpet_config_t* cfg, const daydream_env_t* env) {
    if (!st || !cfg || !env) return false;
    if (env->in_conversation) return false;

    if (st->day_index != env->day_index) {
        st->day_index   = env->day_index;
        st->daily_count = 0;
    }

    if (cfg->daily_daydream_cap > 0 && st->daily_count >= cfg->daily_daydream_cap) {
        return false;
    }
    if (!env->charging && env->battery_pct < DAYDREAM_MIN_BATT_PCT) {
        return false;
    }
    if (is_in_quiet_hours(env->local_minute, cfg->quiet_start_min, cfg->quiet_end_min)) {
        return false;
    }
    if (env->idle_ms < DAYDREAM_MIN_IDLE_MS) {
        return false;
    }
    if (st->last_run_ms != 0 && (env->now_ms - st->last_run_ms) < DAYDREAM_COOLDOWN_MS) {
        return false;
    }
    return true;
}

size_t daydream_build_user_prompt(const cpet_config_t* cfg, const memory_store_t* ms,
                                  const char* sensor_summary, char* out, size_t cap) {
    if (!out || cap == 0) return 0;
    const char* cat_name = config_store_effective_pet_name(cfg);
    size_t pos = 0;
    int n = snprintf(out + pos, cap - pos,
                     "我是%s，现在“人”不在身边。当前环境：%s。",
                     cat_name, (sensor_summary && sensor_summary[0]) ? sensor_summary : "安静平稳");
    if (n > 0 && pos + (size_t)n < cap) pos += (size_t)n;

    if (ms && ms->recent_count > 0 && pos + 24 < cap) {
        n = snprintf(out + pos, cap - pos, "最近和“人”的对话：");
        if (n > 0 && pos + (size_t)n < cap) pos += (size_t)n;
        for (size_t i = 0; i < ms->recent_count && pos + 16 < cap; i++) {
            n = snprintf(out + pos, cap - pos, "[%s]%s ",
                         ms->recent[i].is_user ? "人" : cat_name,
                         ms->recent[i].text);
            if (n > 0 && pos + (size_t)n < cap) pos += (size_t)n;
        }
    }
    return cpet_utf8_sanitize_inplace(out, true);
}

bool daydream_apply_reply(daydream_state_t* st, memory_store_t* ms,
                          uint32_t now_ms, uint32_t timestamp_sec,
                          const char* raw_json) {
    if (!st || !raw_json) return false;
    char obj[768];
    if (!build_payload::extract_json_object(raw_json, obj, sizeof(obj))) {
        return false;
    }
    JsonDocument doc;
    if (deserializeJson(doc, obj) || !doc.is<JsonObject>()) {
        return false;
    }
    const char* diary     = doc["diary"]     | "";
    const char* core_fact = doc["core_fact"] | "";
    const char* topic     = doc["topic"]     | "";
    if (diary[0] == '\0' && topic[0] == '\0') {
        return false;
    }

    st->last_run_ms = now_ms;
    st->daily_count++;

    if (diary[0] != '\0') {
        snprintf(st->last_diary, sizeof(st->last_diary), "%s", diary);
        if (ms) {
            memory_store_add_journal(ms, timestamp_sec, diary);
        }
    }
    if (core_fact[0] != '\0' && ms) {
        memory_store_add_core_fact(ms, core_fact);
    }
    if (topic[0] != '\0') {
        snprintf(st->pending_topic, sizeof(st->pending_topic), "%s", topic);
        st->has_pending_topic = true;
    }
    return true;
}

bool daydream_pop_proactive_topic(daydream_state_t* st, char* out, size_t cap) {
    if (!st || !out || cap == 0 || !st->has_pending_topic || st->pending_topic[0] == '\0') {
        return false;
    }
    snprintf(out, cap, "%s", st->pending_topic);
    st->has_pending_topic = false;
    st->pending_topic[0]  = '\0';
    return true;
}
