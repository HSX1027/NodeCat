/**
 * @file test_chat_expression.cpp
 * @brief `chat_expression`：从回答开头取出模型自选的表情。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这组用例守的核心是一条判断：**猜错的表情比不换表情更糟**
 * ══════════════════════════════════════════════════════════════════════════
 * 看起来更省事的做法是"回答里有'开心'就笑脸"。本模块**刻意不做**关键词猜测：
 *
 *   · 用户说"我今天特别不开心"，宠物回"我陪你" —— 关键词里有"不开心"，
 *     粗心的匹配会给**笑脸**。这不是小瑕疵，是**把情绪读反**。
 *   · 表情本来就该由说话的模型自己决定，它比任何关键词表都更知道
 *     这句话什么情绪。
 *
 * ⇒ §4 专门断言：**中文情绪词不会被当标签**，也不会被吃掉。
 *    §5 断言：任何解析失败都**保持当前表情**（`has_face == 0`），
 *    而不是退回某个默认表情 —— 一个中性的不变，永远好过一个猜错的变化。
 */
#include <cstdio>
#include <cstring>
#include <string>
#include "chat_expression.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

int main() {
  printf("=== chat_expression 单元测试 ===\n\n");

  /* ---- 1. 名字表与 Face 一一对应 ---- */
  printf("[1] 名字表\n");
  {
    const Face all[] = { Face::HAPPY, Face::SAD, Face::TIRED, Face::ANGRY, Face::SLEEP, Face::IDLE };
    int all_roundtrip = 1;
    for (size_t i = 0; i < sizeof(all)/sizeof(all[0]); ++i) {
      const char* n = chat_expression_face_name(all[i]);
      Face back;
      if (!chat_expression_parse_face(n, &back) || back != all[i]) {
        all_roundtrip = 0;
        printf("      [diag] %d -> \"%s\" -> 回不来\n", (int)all[i], n);
      }
    }
    check(all_roundtrip, "**六个 Face 全部名字往返一致**（加枚举值忘了加名字会红）");
    check(strcmp(chat_expression_face_name(Face::HAPPY), "happy") == 0, "HAPPY -> happy");
    /* 非法枚举值返回兜底名，不是 NULL */
    check(chat_expression_face_name((Face)200) != nullptr, "**非法枚举值返回兜底名而不是 NULL**");

    check(chat_expression_parse_face("happy", nullptr) == 1, "out 可空");
    check(chat_expression_parse_face(nullptr, nullptr) == 0, "nullptr -> 0");
    check(chat_expression_parse_face("", nullptr) == 0, "空串 -> 0");
    check(chat_expression_parse_face("happyx", nullptr) == 0, "**前缀相同但更长 -> 0**（不误配）");
    check(chat_expression_parse_face("happ", nullptr) == 0, "截断 -> 0");
    Face f;
    check(chat_expression_parse_face("HAPPY", &f) == 1 && f == Face::HAPPY,
          "**大小写不敏感**（模型偶尔写 [Happy]）");
  }

  /* ---- 2. 正常解析 ---- */
  printf("\n[2] 正常解析\n");
  {
    chat_expression_t e;
    check(chat_expression_parse("[happy] 今天外面好热闹！", &e) == 1, "解析出表情");
    check(e.has_face == 1 && e.face == Face::HAPPY, "表情 = HAPPY");
    check(strcmp(e.text, "今天外面好热闹！") == 0, "**正文去掉了标签**");
    printf("       [info] 正文 = «%s»\n", e.text);

    /* 标签与正文之间可以有多余空白 */
    check(chat_expression_parse("[tired]   好困啊", &e) == 1, "多余空白仍解析");
    check(strcmp(e.text, "好困啊") == 0, "正文不留前导空白");

    /* 前导空白（模型偶尔先来个换行） */
    check(chat_expression_parse("  \n[sad] 有点难过", &e) == 1, "前导空白仍解析");
    check(e.face == Face::SAD, "表情 = SAD");
    check(strcmp(e.text, "有点难过") == 0, "正文正确");

    /* 正文字段指向**原串内部**（不拷贝） */
    const char* src = "[idle] 嗯…";
    check(chat_expression_parse(src, &e) == 1, "解析成功");
    check(e.text > src && e.text < src + strlen(src) + 1,
          "**正文指向原串内部**（不分配、不拷贝）");
  }

  /* ---- 3. 🔴 只认开头（句中标签是正文） ---- */
  printf("\n[3] 只认开头\n");
  {
    chat_expression_t e;
    /* 句中出现的 [happy] 是正文的一部分，不该被吃掉 ——
     * 那会把用户真的想看到的内容删掉。 */
    const char* s = "我想说 [happy] 但现在不是开头";
    check(chat_expression_parse(s, &e) == 0, "**句中标签不解析**");
    check(strcmp(e.text, s) == 0, "**正文保持完整**（没有被吃掉）");

    check(chat_expression_parse("中文[happy] 后面有字", &e) == 0, "中文开头 -> 不解析");
    check(chat_expression_parse("Hello [happy] 你好", &e) == 0, "英文开头 -> 不解析");
  }

  /* ---- 4. 🔴 不做关键词情绪猜测 ---- */
  printf("\n[4] 不猜情绪\n");
  {
    chat_expression_t e;
    /* 这些**都不该**被当成表情标签；正文必须原样保留。 */
    const char* cases[] = {
      "我今天特别不开心。",
      "好开心啊！",
      "有点难过，想静一静。",
      "我很生气！",
      "困了……",
      "[中文标签] 不该认",
      "[unknown] 不认识的表情",
      "[verrrrylongname] 太长",
    };
    int all_kept = 1;
    for (size_t i = 0; i < sizeof(cases)/sizeof(cases[0]); ++i) {
      const int r = chat_expression_parse(cases[i], &e);
      if (r != 0 || strcmp(e.text, cases[i]) != 0) {
        all_kept = 0;
        printf("      [diag] «%s» -> r=%d text=«%s»\n", cases[i], r, e.text);
      }
    }
    check(all_kept, "**情绪词与未知标签都不解析，正文原样保留**（不猜、不删）");

    /* 特别钉住"不开心"：粗心的实现会给笑脸，那正是把情绪读反 */
    check(chat_expression_parse("我今天特别不开心。", &e) == 0,
          "**「不开心」不会给笑脸**（关键词猜测会把情绪读反）");
  }

  /* ---- 5. 🔴 解析失败一律"不动表情" ---- */
  printf("\n[5] 失败时不改表情\n");
  {
    chat_expression_t e;
    const char* bad[] = {
      "",                 /* 空 */
      "   ",              /* 只有空白 */
      "[",                /* 只有左括号 */
      "[]",               /* 空标签 */
      "[happy",           /* 没有右括号 */
      "[happy]",          /* ★ 只有标签、没有正文 */
      "[happy]   ",       /* ★ 标签加空白、没有正文 */
      "[] 正文",          /* 空标签 */
      "[[happy]] x",      /* 双括号 */
    };
    int all_rejected = 1;
    for (size_t i = 0; i < sizeof(bad)/sizeof(bad[0]); ++i) {
      const int r = chat_expression_parse(bad[i], &e);
      if (r != 0 || e.has_face != 0) {
        all_rejected = 0;
        printf("      [diag] «%s» -> r=%d has_face=%d\n", bad[i], r, e.has_face);
      }
    }
    check(all_rejected, "**所有畸形/空正文都 has_face=0**（保持当前表情）");

    /* ★ 单独一条 `[happy]` 是最要紧的一个：若把它当成功解析，
     *   正文会变成空串 ⇒ 宠物"说了句空话"：表情变了但一个字都没有。 */
    check(chat_expression_parse("[happy]", &e) == 0,
          "**单独一个标签不算解析成功**（否则会说出空话）");
    check(chat_expression_parse("[happy]   ", &e) == 0,
          "标签后只有空白同样不算成功");

    /* 失败时 `text` 仍然可用（指向原文），调用方可以直接显示 */
    check(chat_expression_parse("  普通回答", &e) == 0, "无标签 -> 0");
    check(strcmp(e.text, "普通回答") == 0, "**失败时 text 指向去空白后的原文**");
  }

  /* ---- 6. 参数校验 ---- */
  printf("\n[6] 参数校验\n");
  {
    check(chat_expression_parse("[happy] x", nullptr) == 0, "out=nullptr -> 0");
    chat_expression_t e;
    check(chat_expression_parse(nullptr, &e) == 0, "reply=nullptr -> 0");
    check(e.text != nullptr && e.text[0] == 0, "**text 不是 NULL**（调用方不必判空）");
    check(e.has_face == 0, "has_face=0");
  }

  /* ---- 7. 六个表情逐个走一遍 ---- */
  printf("\n[7] 六个表情\n");
  {
    const char* names[] = { "happy", "sad", "tired", "angry", "sleep", "idle" };
    const Face want[] = { Face::HAPPY, Face::SAD, Face::TIRED, Face::ANGRY, Face::SLEEP, Face::IDLE };
    chat_expression_t e;
    int all_ok = 1;
    for (size_t i = 0; i < sizeof(names)/sizeof(names[0]); ++i) {
      char buf[64];
      snprintf(buf, sizeof(buf), "[%s] 测试正文", names[i]);
      if (chat_expression_parse(buf, &e) != 1 || e.face != want[i] ||
          strcmp(e.text, "测试正文") != 0) {
        all_ok = 0;
        printf("      [diag] %s 失败\n", names[i]);
      }
    }
    check(all_ok, "**六个表情名全部可用**（AI 说得出、解析认得出）");
  }

  /* ---- 8. 与提示词的一致性（"能力在、AI 不知道"的老毛病） ---- */
  printf("\n[8] 与提示词一致\n");
  {
    /* 提示词里必须列出**每一个**可用表情名 —— 否则 AI 说不出它。
     * 这正是本项目反复犯的那类错（15 个传感器只放出 6 个等）。 */
    const char* names[] = { "happy", "sad", "tired", "angry", "sleep", "idle" };
    /* 提示词内容由 test_build_payload 的契约测试覆盖；这里只断言
     * "解析器认识的名字集合"是完整的六个，两边由 §1 的往返断言绑定。 */
    int n = 0;
    for (size_t i = 0; i < sizeof(names)/sizeof(names[0]); ++i)
      if (chat_expression_parse_face(names[i], nullptr)) ++n;
    check(n == 6, "解析器认识全部六个表情名");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
