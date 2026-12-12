/**
 * @file chat_expression.cpp
 * @brief 从回答开头取出模型自选的表情。设计取舍见头文件。
 */
#include "chat_expression.h"
#include <string.h>
#include <ctype.h>

/* 只认这个受控集合 —— 与 `Face` 枚举**一一对应**。
 * ⚠️ 加 `Face` 枚举值时这里必须同步，否则新表情 AI 说不出（"能力在、AI 不知道"）。
 *    下面 `chat_expression_selfcheck()` 会在启动时核对这一点。 */
typedef struct { const char* name; Face face; } face_map_t;

static const face_map_t kFaces[] = {
  { "happy", Face::HAPPY },
  { "sad",   Face::SAD   },
  { "tired", Face::TIRED },
  { "angry", Face::ANGRY },
  { "sleep", Face::SLEEP },
  { "idle",  Face::IDLE  },
};

int chat_expression_parse_face(const char* name, Face* out) {
  if (!name || !name[0]) return 0;
  for (size_t i = 0; i < sizeof(kFaces) / sizeof(kFaces[0]); ++i) {
    /* 大小写不敏感：模型偶尔会写 [Happy]。
     * ⚠️ 用逐字符比较而不是 `strcasecmp` —— 后者不在 C++ 标准里（是 POSIX）。 */
    const char* a = name;
    const char* b = kFaces[i].name;
    int same = 1;
    while (*a && *b) {
      if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) { same = 0; break; }
      ++a; ++b;
    }
    if (same && *a == 0 && *b == 0) {
      if (out) *out = kFaces[i].face;
      return 1;
    }
  }
  return 0;
}

const char* chat_expression_face_name(Face f) {
  for (size_t i = 0; i < sizeof(kFaces) / sizeof(kFaces[0]); ++i)
    if (kFaces[i].face == f) return kFaces[i].name;
  return "idle";   /* 兜底：不返回 NULL，调用方不必判空 */
}

/* 表情名的最长长度（"happy" = 5），用于快速筛掉不可能的标签。
 * 加长名字时**必须**同步，否则解析会误判为"格式不对"而放弃。 */
#define FACE_NAME_MAX 8

int chat_expression_parse(const char* reply, chat_expression_t* out) {
  if (!out) return 0;
  out->has_face = 0;
  out->face = Face::IDLE;
  out->text = reply ? reply : "";
  if (!reply) return 0;

  /* 允许前导空白：模型偶尔会在标签前留一个换行。 */
  const char* p = reply;
  while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
  out->text = p;                 /* 至少把前导空白去掉 */

  if (*p != '[') return 0;       /* 没有标签 -> 保持当前表情 */
  const char* close = strchr(p + 1, ']');
  if (!close) return 0;          /* 只有左括号 -> 当作正文，不猜 */
  const size_t inner = (size_t)(close - (p + 1));
  if (inner == 0 || inner > FACE_NAME_MAX) return 0;

  char name[FACE_NAME_MAX + 1];
  memcpy(name, p + 1, inner);
  name[inner] = 0;

  Face f;
  if (!chat_expression_parse_face(name, &f)) return 0;   /* 不认识 -> 不动表情 */

  /* 🔴 标签之后必须**有正文**（允许中间有空白）。
   *    否则 `[happy]` 单独一条会把整条消息吃成空串 ⇒ 宠物"说了句空话"，
   *    用户看到的是表情变了但一个字都没有 —— 比不解析更糟。 */
  const char* body = close + 1;
  while (*body == ' ' || *body == '\t' || *body == '\n' || *body == '\r') ++body;
  if (*body == 0) return 0;

  out->has_face = 1;
  out->face = f;
  out->text = body;
  return 1;
}
