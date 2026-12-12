/**
 * @file kb_store.cpp
 * @brief 本地沙箱自编程知识库与 BM25 检索实现
 */

#include "kb_store.h"
#include <stdio.h>
#include <string.h>

static const kb_example_t kGoldenExamples[] = {
    {
        "pomodoro",
        "25分钟专注番茄钟",
        "番茄钟 专注 计时 倒计时 提醒 学习 工作 时间",
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"pomodoro\","
        "\"limits\":{\"max_elapsed_ms\":1500000,\"max_ticks\":2000},"
        "\"code\":["
        "{\"op\":\"led_pulse\",\"color\":[0,200,80],\"ms\":600},"
        "{\"op\":\"face\",\"id\":\"happy\"},"
        "{\"op\":\"text\",\"s\":\"人，25分钟专注开始啦！\"},"
        "{\"op\":\"wait\",\"ms\":1000},"
        "{\"op\":\"loadc\",\"n\":25},"
        "{\"op\":\"out\"}]}"
    },
    {
        "pedometer",
        "实时计步器与运动鼓励",
        "计步 步数 走路 运动 跑步 健身 steps",
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"pedometer\","
        "\"limits\":{\"max_elapsed_ms\":600000,\"max_ticks\":1200},"
        "\"code\":["
        "{\"op\":\"sensor\",\"id\":\"steps\"},"
        "{\"op\":\"store\",\"k\":\"steps\"},"
        "{\"op\":\"text\",\"s\":\"猫正在帮人数步数:{steps}\"},"
        "{\"op\":\"wait\",\"ms\":500},"
        "{\"op\":\"load\",\"k\":\"steps\"},"
        "{\"op\":\"out\"}]}"
    },
    {
        "env_monitor",
        "温湿度与气压环境管家",
        "温度 湿度 气压 环境 天气 冷 热 报警 temperature humidity pressure",
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"env_monitor\","
        "\"code\":["
        "{\"op\":\"sensor\",\"id\":\"temperature\"},"
        "{\"op\":\"store\",\"k\":\"temp\"},"
        "{\"op\":\"load\",\"k\":\"temp\"},"
        "{\"op\":\"loadc\",\"n\":3000},"
        "{\"op\":\"gt\"},"
        "{\"op\":\"jz\",\"target\":\"COOL\"},"
        "{\"op\":\"led_flash\",\"color\":[255,60,0],\"count\":2,\"period\":300},"
        "{\"op\":\"text\",\"s\":\"人，室温偏高注意补水\"},"
        "{\"op\":\"label\",\"id\":\"COOL\"},"
        "{\"op\":\"load\",\"k\":\"temp\"},"
        "{\"op\":\"out\"}]}"
    },
    {
        "water_remind",
        "久坐喝水与伸懒腰提醒",
        "喝水 久坐 休息 提醒 震动 闹钟 健康",
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"water_remind\","
        "\"code\":["
        "{\"op\":\"vibrate\",\"ms\":300},"
        "{\"op\":\"led_flash\",\"color\":[0,180,255],\"count\":2,\"period\":250},"
        "{\"op\":\"text\",\"s\":\"人，起来喝口水伸个懒腰吧！\"},"
        "{\"op\":\"loadc\",\"n\":1},"
        "{\"op\":\"out\"}]}"
    },
    {
        "gyro_mouse",
        "陀螺仪空中飞鼠",
        "鼠标 陀螺仪 蓝牙 体感 移动 飞鼠 gyro hid_move",
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"gyro_mouse\","
        "\"limits\":{\"max_elapsed_ms\":600000,\"max_ticks\":2000},"
        "\"code\":["
        "{\"op\":\"label\",\"id\":\"L\"},"
        "{\"op\":\"sensor\",\"id\":\"gyro_y\"},{\"op\":\"mulc\",\"n\":1},{\"op\":\"store\",\"k\":\"gx\"},"
        "{\"op\":\"sensor\",\"id\":\"gyro_x\"},{\"op\":\"neg\"},{\"op\":\"store\",\"k\":\"gy\"},"
        "{\"op\":\"load\",\"k\":\"gx\"},{\"op\":\"load\",\"k\":\"gy\"},{\"op\":\"hid_move\"},"
        "{\"op\":\"wait\",\"ms\":15},"
        "{\"op\":\"jmp\",\"target\":\"L\"}]}"
    }
};

static const size_t kGoldenCount = sizeof(kGoldenExamples) / sizeof(kGoldenExamples[0]);

void kb_store_init(kb_store_t* kb) {
    if (!kb) return;
    memset(kb, 0, sizeof(*kb));
}

size_t kb_store_builtin_count(void) {
    return kGoldenCount;
}

const kb_example_t* kb_store_builtin_get(size_t idx) {
    if (idx >= kGoldenCount) return NULL;
    return &kGoldenExamples[idx];
}

/* 整数化 BM25 相关性评分：考量词元命中频次 tf、文档长度归一化与标题高权重 */
static int bm25_score_doc(const char* query, const kb_example_t* ex) {
    if (!query || !ex) return 0;
    int score = 0;
    size_t doc_len = strlen(ex->keywords) + strlen(ex->title);
    int norm_div = (int)(10 + doc_len / 16);

    const unsigned char* p = (const unsigned char*)query;
    while (*p) {
        size_t clen = 1;
        if ((*p & 0xE0u) == 0xC0u && p[1]) clen = 2;
        else if ((*p & 0xF0u) == 0xE0u && p[1] && p[2]) clen = 3;
        else if ((*p & 0xF8u) == 0xF0u && p[1] && p[2] && p[3]) clen = 4;

        if (clen >= 3 || (clen == 1 && ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')))) {
            char tok[5] = {0};
            memcpy(tok, p, clen);
            int tf = 0;
            if (strstr(ex->title, tok) != NULL)    tf += 3;
            if (strstr(ex->keywords, tok) != NULL) tf += 2;
            if (strstr(ex->id, tok) != NULL)       tf += 2;
            if (tf > 0) {
                /* BM25 饱和曲线近似: (tf * 220) / (tf + norm_div) */
                score += (tf * 220) / (tf + norm_div);
            }
        }
        p += clen;
    }
    return score;
}

size_t kb_store_retrieve_bm25(const char* query,
                              const kb_example_t** out_examples,
                              size_t max_out) {
    if (!out_examples || max_out == 0) return 0;
    int scores[KB_MAX_EXAMPLES] = {0};
    for (size_t i = 0; i < kGoldenCount; i++) {
        scores[i] = bm25_score_doc(query, &kGoldenExamples[i]);
    }

    bool used[KB_MAX_EXAMPLES] = {false};
    size_t picked = 0;
    while (picked < max_out && picked < kGoldenCount) {
        int best_s = -1;
        size_t best_i = 0;
        for (size_t i = 0; i < kGoldenCount; i++) {
            if (!used[i] && scores[i] > best_s) {
                best_s = scores[i];
                best_i = i;
            }
        }
        used[best_i] = true;
        out_examples[picked++] = &kGoldenExamples[best_i];
    }
    return picked;
}

bool kb_store_record_postmortem(kb_store_t* kb, const char* error_sig, const char* fix_hint) {
    if (!kb || !error_sig || !fix_hint || error_sig[0] == '\0' || fix_hint[0] == '\0') {
        return false;
    }
    for (size_t i = 0; i < kb->postmortem_count; i++) {
        if (strcmp(kb->postmortems[i].error_sig, error_sig) == 0) {
            snprintf(kb->postmortems[i].fix_hint, sizeof(kb->postmortems[i].fix_hint), "%s", fix_hint);
            return true;
        }
    }
    if (kb->postmortem_count < KB_MAX_POSTMORTEMS) {
        size_t idx = kb->postmortem_count++;
        snprintf(kb->postmortems[idx].error_sig, sizeof(kb->postmortems[idx].error_sig), "%s", error_sig);
        snprintf(kb->postmortems[idx].fix_hint, sizeof(kb->postmortems[idx].fix_hint), "%s", fix_hint);
    } else {
        for (size_t i = 1; i < KB_MAX_POSTMORTEMS; i++) {
            kb->postmortems[i - 1] = kb->postmortems[i];
        }
        snprintf(kb->postmortems[KB_MAX_POSTMORTEMS - 1].error_sig,
                 sizeof(kb->postmortems[0].error_sig), "%s", error_sig);
        snprintf(kb->postmortems[KB_MAX_POSTMORTEMS - 1].fix_hint,
                 sizeof(kb->postmortems[0].fix_hint), "%s", fix_hint);
    }
    return true;
}

size_t kb_store_format_prompt_context(const kb_store_t* kb, const char* query,
                                      char* out, size_t cap) {
    if (!out || cap == 0) return 0;
    out[0] = '\0';

    const kb_example_t* top[2] = {NULL, NULL};
    size_t n = kb_store_retrieve_bm25(query, top, 2);

    size_t pos = 0;
    if (n > 0) {
        int w = snprintf(out + pos, cap - pos,
                         "【本地知识库参考范例 (%s)】%s ",
                         top[0]->title, top[0]->dsl_json);
        if (w > 0 && pos + (size_t)w < cap) pos += (size_t)w;
    }

    int w = snprintf(out + pos, cap - pos,
                     "【编译器避坑红线】1.loadc/addc/mulc立即数键名必须是n；"
                     "2.hid_move必须先压dx再压dy；3.循环必须含wait与非零limits。");
    if (w > 0 && pos + (size_t)w < cap) pos += (size_t)w;

    if (kb && kb->postmortem_count > 0 && pos + 32 < cap) {
        const kb_postmortem_t* last = &kb->postmortems[kb->postmortem_count - 1];
        w = snprintf(out + pos, cap - pos, "【历史自愈经验】若遇(%s)->%s。",
                     last->error_sig, last->fix_hint);
        if (w > 0 && pos + (size_t)w < cap) pos += (size_t)w;
    }
    return pos;
}
