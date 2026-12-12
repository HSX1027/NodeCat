#ifndef CPET_PINYIN_ENGINE_H
#define CPET_PINYIN_ENGINE_H

/**
 * @file pinyin_engine.h
 * @brief T9 九宫格模糊拼音与整句联想引擎（C++ 移植自 `local_edge_typist.py`）
 *
 * 核心能力：
 *   1. 标准 T9 键位映射：`2=abc, 3=def, 4=ghi, 5=jkl, 6=mno, 7=pqrs, 8=tuv, 9=wxyz`。
 *   2. 支持单音节/多音节连续数字串模糊匹配（精确匹配优先 + 前缀模糊匹配），
 *      内置高频日常/宠物/自编程词库（如“猫”“人”“你好”“煤球”“小黑”“番茄钟”“倒计时”“提醒”等）。
 *   3. 支持用户选词自学习提权（`pinyin_engine_boost_word()`）与上文 Bigram 联想（`pinyin_engine_predict_next()`）。
 *   4. 支持生成“AI 猜整句”提示词（`pinyin_engine_build_ai_guess_prompt()`）：当用户在小屏上快速盲打一串 T9 数字
 *      （如 `"9694264"`）时，可一键交由 DeepSeek 结合上下文还原完整中文句子。
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PINYIN_MAX_CANDIDATES  12
#define PINYIN_WORD_MAX        24
#define PINYIN_DIGITS_MAX      32

typedef struct {
    char     word[PINYIN_WORD_MAX];    /* 候选汉字/词组（UTF-8） */
    char     pinyin[PINYIN_WORD_MAX];  /* 对应拼音，如 "mao" / "ni hao" */
    uint8_t  matched_digits;           /* 消耗掉的 T9 数字长度 */
    uint8_t  matched_chars;            /* 26 键模式下消耗掉的拼音字母数 */
    int32_t  score;                    /* 综合得分（基础词频 + 精确匹配奖励 + 用户自学习加分） */
} pinyin_candidate_t;

typedef struct {
    size_t             count;
    pinyin_candidate_t items[PINYIN_MAX_CANDIDATES];
} pinyin_result_t;

/** 将单个拉丁字母 ('a'..'z' / 'A'..'Z') 转换为 T9 数字字符 ('2'..'9')；非字母返回 0 */
char pinyin_char_to_t9(char c);

/** 将拼音串（自动跳过空格与声调）转换为 T9 数字串 */
bool pinyin_str_to_t9(const char* pinyin, char* out_digits, size_t cap);

/** 重置用户动态词频表（测试或恢复出厂设置用） */
void pinyin_engine_reset(void);

/**
 * @brief 零堆内存挂载 mmap 后的 `dict` 分区只读模糊拼音词典 (`CPPY` v1)。
 *        传入 (NULL, 0) 可主动卸载扩展词典并回退至内置词表 `kBuiltinDict`。
 * @return true 魔数/版本/边界/CRC32 全部校验通过并完成挂载；false 校验失败或已卸载
 */
bool pinyin_engine_mount_blob(const void* data, size_t len);
bool pinyin_engine_has_ext_dict(void);
size_t pinyin_engine_ext_dict_count(void);

/**
 * @brief 根据输入的 T9 数字串（如 `"626"` -> 猫，`\"64426\"` -> 你好）查询排序后的候选词列表。
 * @return 候选词数量 (`0..PINYIN_MAX_CANDIDATES`)
 */
size_t pinyin_engine_query(const char* digits, pinyin_result_t* out);

/**
 * @brief 26 键连续拼音自动分字（如 "nihao" -> "ni'hao", "fanqiezhong" -> "fan'qie'zhong"）。
 * @return 切分出的音节段数
 */
size_t pinyin_engine_segment(const char* raw_alpha, char* out_seg, size_t cap);

/**
 * @brief 26 键物理邻键模糊拼音查词 + 自动分字。
 *        基于 QWERTY 相邻键加权编辑距离（同键=0、邻键=1、非邻键=3、增删=2），
 *        同时返回前缀音节单字候选（matched_chars 可仅消耗前缀音节）。
 */
size_t pinyin_engine_query_alpha(const char* raw_alpha, pinyin_result_t* out,
                                 char* out_seg, size_t seg_cap);

/** 记录用户选中了某个词，提升其动态词频权重 */
void pinyin_engine_boost_word(const char* word);

/** 根据刚上屏的前一个词（如 `"你"`、`"我是"`、`"帮我"`）给出联想候选词 */
size_t pinyin_engine_predict_next(const char* prev_word, pinyin_result_t* out);

/**
 * @brief 构造“AI 猜整句”请求提示词（供小屏盲打整串 T9 数字后一键交由云端 LLM 解码）。
 */
bool pinyin_engine_build_ai_guess_prompt(const char* committed_prefix,
                                         const char* raw_t9_digits,
                                         char* out_prompt, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* CPET_PINYIN_ENGINE_H */
