/**
 * @file memory_store.cpp
 * @brief 三层记忆引擎实现（核心档案 + 情景日记 + 近期对话 + Top-3 相关性检索）
 */

#include "memory_store.h"
#include "utf8_safe.h"
#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

void memory_store_init(memory_store_t* ms) {
    if (!ms) return;
    memset(ms, 0, sizeof(*ms));
}

static void clean_copy(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (!src) return;
    while (*src && (unsigned char)*src <= 0x20) src++;
    cpet_utf8_sanitize_copy(dst, cap, src, false);
    size_t n = strlen(dst);
    while (n > 0 && (unsigned char)dst[n - 1] <= 0x20) {
        dst[--n] = '\0';
    }
}

bool memory_store_add_core_fact(memory_store_t* ms, const char* fact) {
    if (!ms || !fact) return false;
    char tmp[MEM_FACT_MAX_LEN];
    clean_copy(tmp, sizeof(tmp), fact);
    if (tmp[0] == '\0') return false;

    /* 去重：若已存在相同事实则直接返回 true */
    for (size_t i = 0; i < ms->core_count; i++) {
        if (strcmp(ms->core_facts[i], tmp) == 0) {
            return true;
        }
    }

    if (ms->core_count < MEM_MAX_CORE_FACTS) {
        snprintf(ms->core_facts[ms->core_count++], MEM_FACT_MAX_LEN, "%s", tmp);
    } else {
        for (size_t i = 1; i < MEM_MAX_CORE_FACTS; i++) {
            memcpy(ms->core_facts[i - 1], ms->core_facts[i], MEM_FACT_MAX_LEN);
        }
        snprintf(ms->core_facts[MEM_MAX_CORE_FACTS - 1], MEM_FACT_MAX_LEN, "%s", tmp);
    }
    return true;
}

bool memory_store_add_journal(memory_store_t* ms, uint32_t timestamp_sec, const char* entry_text) {
    if (!ms || !entry_text) return false;
    char tmp[MEM_JOURNAL_TEXT_MAX];
    clean_copy(tmp, sizeof(tmp), entry_text);
    if (tmp[0] == '\0') return false;

    size_t idx = (ms->journal_head + ms->journal_count) % MEM_MAX_JOURNAL;
    if (ms->journal_count == MEM_MAX_JOURNAL) {
        idx = ms->journal_head;
        ms->journal_head = (ms->journal_head + 1) % MEM_MAX_JOURNAL;
    } else {
        ms->journal_count++;
    }
    ms->journal[idx].timestamp_sec = timestamp_sec;
    snprintf(ms->journal[idx].text, MEM_JOURNAL_TEXT_MAX, "%s", tmp);
    return true;
}

void memory_store_push_turn(memory_store_t* ms, bool is_user, const char* text) {
    if (!ms || !text || text[0] == '\0') return;
    if (ms->recent_count < MEM_RECENT_TURNS_MAX) {
        ms->recent[ms->recent_count].is_user = is_user;
        clean_copy(ms->recent[ms->recent_count].text, MEM_TURN_TEXT_MAX, text);
        ms->recent_count++;
    } else {
        for (size_t i = 1; i < MEM_RECENT_TURNS_MAX; i++) {
            ms->recent[i - 1] = ms->recent[i];
        }
        ms->recent[MEM_RECENT_TURNS_MAX - 1].is_user = is_user;
        clean_copy(ms->recent[MEM_RECENT_TURNS_MAX - 1].text, MEM_TURN_TEXT_MAX, text);
    }
}

/* 计算 UTF-8 字符（或 ASCII 词元）重合得分 */
static int score_overlap(const char* query, const char* candidate) {
    if (!query || !candidate || query[0] == '\0') return 0;
    int score = 0;
    const unsigned char* p = (const unsigned char*)query;
    while (*p) {
        size_t clen = 1;
        if ((*p & 0xE0u) == 0xC0u && p[1]) clen = 2;
        else if ((*p & 0xF0u) == 0xE0u && p[1] && p[2]) clen = 3;
        else if ((*p & 0xF8u) == 0xF0u && p[1] && p[2] && p[3]) clen = 4;

        /* 跳过常见虚词/标点与空白 */
        if (clen >= 3 || (clen == 1 && ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9')))) {
            char token[5] = {0};
            memcpy(token, p, clen);
            if (strcmp(token, "的") != 0 && strcmp(token, "了") != 0 &&
                strcmp(token, "是") != 0 && strcmp(token, "我") != 0 &&
                strcmp(token, "你") != 0 && strcmp(token, "人") != 0 &&
                strcmp(token, "猫") != 0 && strcmp(token, "，") != 0 &&
                strcmp(token, "。") != 0) {
                if (strstr(candidate, token) != NULL) {
                    score += (clen >= 3) ? 10 : 4;
                }
            }
        }
        p += clen;
    }
    return score;
}

size_t memory_store_retrieve_journal(const memory_store_t* ms, const char* query,
                                     const char** out_entries, size_t max_results) {
    if (!ms || !out_entries || max_results == 0 || ms->journal_count == 0) return 0;

    int scores[MEM_MAX_JOURNAL];
    const char* ptrs[MEM_MAX_JOURNAL];
    for (size_t i = 0; i < ms->journal_count; i++) {
        size_t idx = (ms->journal_head + i) % MEM_MAX_JOURNAL;
        ptrs[i] = ms->journal[idx].text;
        /* 近因加权：越新的日记自带微弱基线分 (1..journal_count) */
        scores[i] = score_overlap(query, ptrs[i]) + (int)(i + 1);
    }

    size_t picked = 0;
    bool used[MEM_MAX_JOURNAL] = {false};
    while (picked < max_results && picked < ms->journal_count) {
        int best_s = -1;
        size_t best_i = 0;
        for (size_t i = 0; i < ms->journal_count; i++) {
            if (!used[i] && scores[i] >= best_s) {
                best_s = scores[i];
                best_i = i;
            }
        }
        used[best_i] = true;
        out_entries[picked++] = ptrs[best_i];
    }
    return picked;
}

size_t memory_store_format_prompt_block(const memory_store_t* ms, const char* query,
                                        char* out, size_t cap) {
    if (!out || cap == 0) return 0;
    out[0] = '\0';
    if (!ms) return 0;

    size_t pos = 0;
    if (ms->core_count > 0) {
        int n = snprintf(out + pos, cap - pos, "【关于“人”的核心记忆】");
        if (n > 0 && pos + (size_t)n < cap) pos += (size_t)n;
        for (size_t i = 0; i < ms->core_count && pos + 8 < cap; i++) {
            n = snprintf(out + pos, cap - pos, "%s%s", (i == 0 ? "" : "；"), ms->core_facts[i]);
            if (n > 0 && pos + (size_t)n < cap) pos += (size_t)n;
        }
        n = snprintf(out + pos, cap - pos, "。");
        if (n > 0 && pos + (size_t)n < cap) pos += (size_t)n;
    }

    const char* top_j[3] = {NULL, NULL, NULL};
    size_t jn = memory_store_retrieve_journal(ms, query, top_j, 3);
    if (jn > 0 && pos + 16 < cap) {
        int n = snprintf(out + pos, cap - pos, "【相关情景回忆】");
        if (n > 0 && pos + (size_t)n < cap) pos += (size_t)n;
        for (size_t i = 0; i < jn && pos + 8 < cap; i++) {
            n = snprintf(out + pos, cap - pos, "%s%s", (i == 0 ? "" : " | "), top_j[i]);
            if (n > 0 && pos + (size_t)n < cap) pos += (size_t)n;
        }
        n = snprintf(out + pos, cap - pos, "。");
        if (n > 0 && pos + (size_t)n < cap) pos += (size_t)n;
    }
    return cpet_utf8_sanitize_inplace(out, true);
}

bool memory_store_to_json(const memory_store_t* ms, char* out, size_t cap) {
    if (!ms || !out || cap < 32) return false;
    JsonDocument doc;
    JsonArray facts = doc["core_facts"].to<JsonArray>();
    for (size_t i = 0; i < ms->core_count; i++) {
        facts.add(ms->core_facts[i]);
    }
    JsonArray jarr = doc["journal"].to<JsonArray>();
    for (size_t i = 0; i < ms->journal_count; i++) {
        size_t idx = (ms->journal_head + i) % MEM_MAX_JOURNAL;
        JsonObject jo = jarr.add<JsonObject>();
        jo["ts"]   = ms->journal[idx].timestamp_sec;
        jo["text"] = ms->journal[idx].text;
    }
    size_t n = serializeJson(doc, out, cap);
    return (n > 0 && n < cap);
}

bool memory_store_from_json(memory_store_t* ms, const char* json, size_t len) {
    if (!ms || !json || len == 0) return false;
    JsonDocument doc;
    if (deserializeJson(doc, json, len) || !doc.is<JsonObject>()) {
        return false;
    }
    memory_store_init(ms);
    if (doc["core_facts"].is<JsonArrayConst>()) {
        for (JsonVariantConst v : doc["core_facts"].as<JsonArrayConst>()) {
            const char* s = v | "";
            if (s[0]) memory_store_add_core_fact(ms, s);
        }
    }
    if (doc["journal"].is<JsonArrayConst>()) {
        for (JsonVariantConst v : doc["journal"].as<JsonArrayConst>()) {
            uint32_t ts = v["ts"] | 0u;
            const char* s = v["text"] | "";
            if (s[0]) memory_store_add_journal(ms, ts, s);
        }
    }
    return true;
}
