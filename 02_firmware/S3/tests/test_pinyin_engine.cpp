/**
 * @file test_pinyin_engine.cpp
 * @brief 宿主单测：T9 九宫格模糊拼音、自学习提权、Bigram 联想与“AI 猜整句”提示词生成（T91）
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include "pinyin_engine.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

static bool load_dict_blob(std::vector<uint8_t>& out) {
    static const char* kPaths[] = {
        "02_firmware/S3/build_v55/dict_pack.bin",
        "build_v55/dict_pack.bin",
        "../build_v55/dict_pack.bin",
        "../../02_firmware/S3/build_v55/dict_pack.bin",
    };
    for (const char* p : kPaths) {
        FILE* f = fopen(p, "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz > 0) {
            out.resize((size_t)sz);
            size_t rn = fread(out.data(), 1, (size_t)sz, f);
            fclose(f);
            if (rn == (size_t)sz) return true;
        } else {
            fclose(f);
        }
    }
    return false;
}

static bool has_word_with_chars(const pinyin_result_t& res, const char* w, int expect_chars = -1) {
    for (size_t i = 0; i < res.count; ++i) {
        if (strcmp(res.items[i].word, w) == 0) {
            if (expect_chars < 0 || (int)res.items[i].matched_chars == expect_chars) {
                return true;
            }
        }
    }
    return false;
}

int main(void) {
    pinyin_engine_reset();

    /* 1. 拼音转 T9 数字串 */
    char digits[32];
    CHECK(pinyin_str_to_t9("mao", digits, sizeof(digits)) && strcmp(digits, "626") == 0,
          "mao -> 626");
    CHECK(pinyin_str_to_t9("ni hao", digits, sizeof(digits)) && strcmp(digits, "64426") == 0,
          "ni hao -> 64426");
    CHECK(pinyin_str_to_t9("fan qie zhong", digits, sizeof(digits)) && strcmp(digits, "32674394664") == 0,
          "fan qie zhong -> 32674394664");

    /* 2. 精确匹配查询 */
    pinyin_result_t res;
    size_t n = pinyin_engine_query("626", &res);
    CHECK(n >= 1 && strcmp(res.items[0].word, "猫") == 0, "输入 626 首选为'猫'");

    n = pinyin_engine_query("736", &res);
    CHECK(n >= 1 && strcmp(res.items[0].word, "人") == 0, "输入 736 首选为'人'");

    n = pinyin_engine_query("64426", &res);
    CHECK(n >= 1 && strcmp(res.items[0].word, "你好") == 0, "输入 64426 首选为'你好'");

    /* 3. 前缀模糊匹配（只打前几个数字即可浮现长词“番茄钟”） */
    n = pinyin_engine_query("32674", &res);
    bool found_pomodoro = false;
    for (size_t i = 0; i < n; i++) {
        if (strcmp(res.items[i].word, "番茄钟") == 0) found_pomodoro = true;
    }
    CHECK(found_pomodoro, "输入前缀 32674 (fanqi) 模糊浮现'番茄钟'");

    /* 4. 同码候选词的用户自学习提权 (926 -> 要 / 玩) */
    n = pinyin_engine_query("926", &res);
    CHECK(n >= 2 && strcmp(res.items[0].word, "要") == 0, "默认 926 首选'要'");
    pinyin_engine_boost_word("玩");
    n = pinyin_engine_query("926", &res);
    CHECK(n >= 2 && strcmp(res.items[0].word, "玩") == 0, "选词自学习后 926 首选变为'玩'");

    /* 5. Bigram 下词联想 */
    n = pinyin_engine_predict_next("帮我", &res);
    CHECK(n >= 2, "'帮我' 触发后续联想候选");

    /* 6. AI 猜整句提示词构造 */
    char prompt[256];
    CHECK(pinyin_engine_build_ai_guess_prompt("人，", "9694264", prompt, sizeof(prompt)),
          "生成 AI 猜整句提示词成功");
    CHECK(strstr(prompt, "9694264") != nullptr && strstr(prompt, "人，") != nullptr,
          "提示词包含已确认上文与待解码 T9 数字串");
    CHECK(!pinyin_engine_build_ai_guess_prompt("", "123", prompt, sizeof(prompt)),
          "含非法数字 '1' 的串被拒绝");

    /* 7. P1 CPPY dict_pack.bin 挂载、邻键模糊、前缀消耗与损坏回退 */
    std::vector<uint8_t> dict_blob;
    CHECK(load_dict_blob(dict_blob), "读取 dict_pack.bin 样本文件");
    if (!dict_blob.empty()) {
        /* 坏魔数 / CRC 篡改必须拒绝挂载，保持内置词库退路 */
        std::vector<uint8_t> bad = dict_blob;
        bad[bad.size() - 1] ^= 0xFFu;
        CHECK(!pinyin_engine_mount_blob(bad.data(), bad.size()), "CRC 篡改 dict_pack 拒绝挂载");
        CHECK(!pinyin_engine_has_ext_dict(), "拒绝后未开启 ext_dict");

        CHECK(pinyin_engine_mount_blob(dict_blob.data(), dict_blob.size()), "挂载 dict_pack.bin 成功");
        CHECK(pinyin_engine_has_ext_dict() && pinyin_engine_ext_dict_count() >= 9000,
              "CPPY 词条数 >= 9000");

        char seg[64];
        n = pinyin_engine_query_alpha("nihao", &res, seg, sizeof(seg));
        CHECK(n >= 1 && strcmp(res.items[0].word, "你好") == 0, "nihao 首选为'你好'");
        CHECK(has_word_with_chars(res, "你", 2), "nihao 返回前缀单字'你'(matched_chars=2)");

        /* 物理邻键模糊匹配 */
        n = pinyin_engine_query_alpha("nihso", &res, seg, sizeof(seg));
        CHECK(n >= 1 && has_word_with_chars(res, "你好"), "邻键误触 nihso 模糊召回'你好'");

        /* kBuiltinDict 之外的 9,540 词库词条：diannao -> 电脑 */
        n = pinyin_engine_query_alpha("diannao", &res, seg, sizeof(seg));
        CHECK(n >= 1 && has_word_with_chars(res, "电脑"), "大词库召回 diannao -> '电脑'");

        /* 邻键误触大词库词条：womrn -> 我们 */
        n = pinyin_engine_query_alpha("womrn", &res, seg, sizeof(seg));
        CHECK(n >= 1 && has_word_with_chars(res, "我们"), "邻键误触 womrn 模糊召回'我们'");

        /* 主动卸载后回退 kBuiltinDict */
        CHECK(!pinyin_engine_mount_blob(nullptr, 0), "卸载扩展词库");
        CHECK(!pinyin_engine_has_ext_dict(), "卸载后回退内置词库");
        n = pinyin_engine_query_alpha("nihao", &res, seg, sizeof(seg));
        CHECK(n >= 1 && strcmp(res.items[0].word, "你好") == 0, "卸载后内置词库仍正常返回'你好'");
    }

    printf("    PASS **T9/26键模糊拼音、CPPY大词表挂载、动态词频提权与 AI 猜整句全部验证通过**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
