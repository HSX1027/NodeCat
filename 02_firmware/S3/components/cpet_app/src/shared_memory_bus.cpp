/**
 * @file shared_memory_bus.cpp
 * @brief 全 AI 统一共享记忆总线实现（陪伴对话 <-> VibeCoding IDE 双向上下文同步）
 */

#include "shared_memory_bus.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static void appendf(char* out, size_t cap, size_t* pos, const char* fmt, ...) {
    if (!out || !pos || cap == 0 || *pos + 1 >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(out + *pos, cap - *pos, fmt, ap);
    va_end(ap);
    if (n > 0) {
        const size_t avail = cap - 1u - *pos;
        *pos += ((size_t)n <= avail) ? (size_t)n : avail;
    }
}

/** 截断后去掉尾部可能被拦腰切断的不完整 UTF-8 序列 */
static void trim_incomplete_utf8(char* s, size_t len) {
    if (!s || len == 0) return;
    size_t i = len;
    while (i > 0 && (((unsigned char)s[i - 1] & 0xC0u) == 0x80u)) {
        --i;
    }
    if (i > 0 && ((unsigned char)s[i - 1] & 0x80u) != 0u) {
        const unsigned char lead = (unsigned char)s[i - 1];
        size_t expected = 1u;
        if ((lead & 0xE0u) == 0xC0u) expected = 2u;
        else if ((lead & 0xF0u) == 0xE0u) expected = 3u;
        else if ((lead & 0xF8u) == 0xF0u) expected = 4u;
        if ((len - (i - 1u)) < expected) {
            s[i - 1u] = '\0';
        }
    }
}

static bool is_nonempty(const char* s) {
    return s != NULL && s[0] != '\0';
}

size_t shared_mem_build_companion_prompt(const memory_store_t* mem,
                                         const shared_mem_app_summary_t* apps,
                                         size_t app_count,
                                         char* out,
                                         size_t out_cap) {
    if (!out || out_cap == 0) return 0;
    out[0] = '\0';

    size_t pos = 0;

    /* 1. 复用 memory_store_format_prompt_block() 输出核心记忆与情景日记 */
    if (mem) {
        const size_t base_len = memory_store_format_prompt_block(mem, "", out, out_cap);
        pos = (base_len < out_cap) ? base_len : strlen(out);

        /* 附带近期工作记忆（最近对话轮次，便于陪伴衔接） */
        if (mem->recent_count > 0 && pos + 24u < out_cap) {
            appendf(out, out_cap, &pos, "%s[RECENT_DIALOGUE]\n", pos > 0 ? "\n" : "");
            for (size_t i = 0; i < mem->recent_count && pos + 8u < out_cap; ++i) {
                const char* role = mem->recent[i].is_user ? "人" : "猫";
                appendf(out, out_cap, &pos, "- %s: %s\n", role, mem->recent[i].text);
            }
        }
    }

    /* 2. 追加桌面已安装的 AI 自造应用清单 */
    if (pos + 24u < out_cap) {
        appendf(out, out_cap, &pos, "%s[INSTALLED_AI_APPS]\n", pos > 0 ? "\n" : "");
        if (apps && app_count > 0) {
            for (size_t i = 0; i < app_count && pos + 16u < out_cap; ++i) {
                const char* id = is_nonempty(apps[i].app_id) ? apps[i].app_id : "unknown";
                const char* nm = is_nonempty(apps[i].name) ? apps[i].name : id;
                const char* sm = is_nonempty(apps[i].summary) ? apps[i].summary : "无简介";
                appendf(out, out_cap, &pos, "- %s (%s, v%u): %s\n",
                        id, nm, (unsigned)apps[i].version, sm);
            }
        } else {
            appendf(out, out_cap, &pos, "(none)\n");
        }
    }

    return pos;
}

size_t shared_mem_build_vibecoding_prompt(const memory_store_t* mem,
                                          const char* target_app_id,
                                          const char* target_app_name,
                                          uint32_t current_version,
                                          char* out,
                                          size_t out_cap) {
    if (!out || out_cap == 0) return 0;
    out[0] = '\0';

    size_t pos = 0;

    /* 1. [SHARED_USER_HABITS]：从陪伴记忆注入用户长期习惯与近期情景 */
    appendf(out, out_cap, &pos, "[SHARED_USER_HABITS]\n");
    bool any_habit = false;
    if (mem && mem->core_count > 0) {
        any_habit = true;
        appendf(out, out_cap, &pos, "core_facts:\n");
        for (size_t i = 0; i < mem->core_count && pos + 8u < out_cap; ++i) {
            appendf(out, out_cap, &pos, "- %s\n", mem->core_facts[i]);
        }
    }
    if (mem && mem->journal_count > 0 && pos + 16u < out_cap) {
        any_habit = true;
        appendf(out, out_cap, &pos, "recent_journal:\n");
        /* 从最新到较旧输出最多 6 条，确保关键习惯与近期事件优先进入上下文 */
        const size_t limit = (mem->journal_count < 6u) ? mem->journal_count : 6u;
        for (size_t k = 0; k < limit && pos + 8u < out_cap; ++k) {
            const size_t rev = mem->journal_count - 1u - k;
            const size_t idx = (mem->journal_head + rev) % MEM_MAX_JOURNAL;
            appendf(out, out_cap, &pos, "- %s\n", mem->journal[idx].text);
        }
    }
    if (!any_habit) {
        appendf(out, out_cap, &pos, "(none)\n");
    }

    /* 2. [EDITING_TARGET]：当前造应用 / 二次编辑目标应用上下文 */
    if (pos + 24u < out_cap) {
        const bool has_id   = is_nonempty(target_app_id);
        const bool has_name = is_nonempty(target_app_name);
        const char* id_str   = has_id ? target_app_id : "(new)";
        const char* name_str = has_name ? target_app_name : (has_id ? target_app_id : "(untitled)");
        const char* mode_str = (current_version > 0u) ? "edit" : "create";

        appendf(out, out_cap, &pos, "\n[EDITING_TARGET]\n");
        appendf(out, out_cap, &pos, "mode=%s\napp_id=%s\nname=%s\ncurrent_version=v%u\n",
                mode_str, id_str, name_str, (unsigned)current_version);
    }

    return pos;
}

bool shared_mem_record_app_event(memory_store_t* mem,
                                 shared_mem_app_event_t evt,
                                 const char* app_id,
                                 const char* app_name,
                                 uint32_t version,
                                 const char* detail) {
    if (!mem) return false;

    const char* verb = NULL;
    switch (evt) {
        case APP_EVT_CREATED:     verb = "新建应用"; break;
        case APP_EVT_EDITED:      verb = "修改应用"; break;
        case APP_EVT_ROLLED_BACK: verb = "回滚应用"; break;
        case APP_EVT_DELETED:     verb = "删除应用"; break;
        default:                  return false;
    }

    const char* id_str   = is_nonempty(app_id) ? app_id : "unknown";
    const char* name_str = is_nonempty(app_name) ? app_name : id_str;

    char buf[MEM_JOURNAL_TEXT_MAX];
    if (is_nonempty(detail)) {
        snprintf(buf, sizeof(buf), "%s「%s」(%s) v%u：%s",
                 verb, name_str, id_str, (unsigned)version, detail);
    } else {
        snprintf(buf, sizeof(buf), "%s「%s」(%s) v%u",
                 verb, name_str, id_str, (unsigned)version);
    }
    trim_incomplete_utf8(buf, strlen(buf));

    const time_t now = time(NULL);
    uint32_t ts = (now > 0) ? (uint32_t)now : 0u;
    if (ts == 0u && mem->journal_count > 0u) {
        const size_t last_idx = (mem->journal_head + mem->journal_count - 1u) % MEM_MAX_JOURNAL;
        ts = mem->journal[last_idx].timestamp_sec + 1u;
    }

    return memory_store_add_journal(mem, ts, buf);
}
