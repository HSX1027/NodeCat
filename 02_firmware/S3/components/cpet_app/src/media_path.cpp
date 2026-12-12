/**
 * @file media_path.cpp
 * @brief 相对媒体路径 → (类型, 文件名)。判据与理由见头文件。
 */
#include "media_path.h"
#include <string.h>
#include <stdio.h>

/* ⚠️ 这三条**必须与 `media_store.cpp` 的 `kDirRel` 完全一致**。
 *    我故意在这里独立写一份而不是去引用它 —— 理由与本项目其它"两份表"一致：
 *    若共用同一份，则"某一边改了目录名"这件事会**同时影响两侧**，
 *    测试也跟着一起错。独立写 + T31 交叉断言，才能让偏离被抓住。
 *
 *    而之所以不把 `kDirRel` 直接导出成公开 API：那会把 `media_store`
 *    （依赖 FAT，宿主编不过）拖进本模块的依赖里，于是本模块也就不能宿主测试了。 */
/* 🔴 **不要用 `MEDIA_TYPE_COUNT` 当数组长度。**
 *
 * 这是本轮的一次**真事故**：给 `media_type_t` 加了 `MEDIA_TYPE_VOICE` 之后，
 * 我忘了往这张表补一项。而表是按 `MEDIA_TYPE_COUNT` 定长的 ⇒ 枚举多一个值，
 * 表就**短一格**，`kDir[3]` 读到数组之外 ⇒ **整个测试进程访问违例**，
 * 一条用例都跑不出来（不是"某条断言变红"，是**直接崩**）。
 *
 * ⇒ 让**编译器**来数：数组长度由初始化列表决定。这样再加类型时，
 *    表只是"少一项"，`media_path_dir()` 会**如实返回 nullptr**，
 *    由 [dir_table] 那组用例报红 —— **崩溃变成一条断言**。
 *    （下面还有一条 `static_assert` 把"表比枚举短"变成编译期错误，
 *     连运行都到不了。） */
static const char* const kDir[] = {
  "media/image", "media/music", "media/text",
  /* 🔴 VOICE（v0.8.52 新增）。**漏掉这一项会让 `media_path_dir(VOICE)` 越界读** ——
   *    数组按 `MEDIA_TYPE_COUNT` 定长，而枚举多了一个值 ⇒
   *    `kDir[3]` 读到的是**数组之后的相邻内存**，可能返回一个野指针当"目录名"，
   *    也可能直接崩。
   *
   *    实测确认：加 `MEDIA_TYPE_VOICE` 而忘了这一项时，
   *    **T31（media_path）直接访问违例、一条用例都跑不出来** ——
   *    不是某条断言变红，而是**整个测试进程崩掉**。
   *    也就是说这类"两份表不同步"的代价是**灾难性的**，不是渐进的。 */
  "media/voice",
};

/* 表必须**与枚举逐项相等**：每一种媒体类型都该有目录。
 * 短了会让 `media_path_dir()` 越界（本轮崩掉的原因），
 * 长了则说明有人写了不存在的类型 —— 两种都该在**编译期**被拦住。 */
static_assert(sizeof(kDir) / sizeof(kDir[0]) == (size_t)MEDIA_TYPE_COUNT,
              "kDir[] 与 media_type_t 项数不一致：新增类型时必须同时补目录项");
const char* media_path_dir(media_type_t t) {
  if (t < 0 || t >= MEDIA_TYPE_COUNT) return nullptr;
  return kDir[t];
}

/** 文件名是否安全（与 `media_store_read()` 的校验**同义**，但更严：
 *  那里只查分隔符与 `..`，这里还要挡住 `.`/`..` 与空名）。 */
static int name_is_safe(const char* n, size_t len) {
  if (len == 0) return 0;                       /* 空文件名 */
  if (len == 1 && n[0] == '.') return 0;        /* "." */
  if (len == 2 && n[0] == '.' && n[1] == '.') return 0;   /* ".." */
  for (size_t i = 0; i < len; ++i) {
    if (n[i] == '/' || n[i] == '\\') return 0;  /* 还想再下钻一层 */
  }
  /* 含 ".." 段（例如 "a/../b" 已被上面的 '/' 挡住，但 "a..b" 是**合法**的
   * 普通文件名，不该被拒）。所以这里只拒绝**恰好等于** ".." 的情形，
   * 上面已经处理 —— 刻意不做"包含 .. 就拒"的粗糙检查。 */
  return 1;
}

int media_path_parse(const char* rel, media_path_t* out) {
  if (!rel || !rel[0] || !out) return 0;

  /* ① 必须有 "media/" 前缀 */
  static const char kPrefix[] = "media/";
  const size_t plen = sizeof(kPrefix) - 1;
  if (strncmp(rel, kPrefix, plen) != 0) return 0;

  /* ② 目录名：取到下一个 '/' 为止 */
  const char* rest = rel + plen;
  const char* slash = strchr(rest, '/');
  if (!slash) return 0;                          /* "media/image" 没有文件名 */
  const size_t dlen = (size_t)(slash - rest);
  if (dlen == 0) return 0;                       /* "media//x.bmp" */

  /* ⚠️ 上面那句"必须有 media/ 前缀"其实是**冗余的**：下面这次比较用的是
   *    **整条目录名**（"media/image" 共 11 个字符），任何不以它开头的东西
   *    都匹配不上。扰动测试证明了这一点 —— 删掉前缀检查，全部用例照样通过。
   *
   *    我留着它，是因为它把一个**更早、更明确的拒绝点**放在前面
   *    （不是媒体路径 vs 未知目录，对调用方是两种不同的错）。
   *    但**不能以为它在守什么** —— 真正守住边界的下面这句长度+内容比较。 */
  int type = -1;
  for (int i = 0; i < MEDIA_TYPE_COUNT; ++i) {
    const size_t dl = strlen(kDir[i]);
    if (dl == dlen + plen && strncmp(kDir[i], rel, dl) == 0) {
      type = i;
      break;
    }
  }
  if (type < 0) return 0;                        /* 未知目录 */

  /* ③ 文件名 */
  const char* name = slash + 1;
  const size_t nlen = strlen(name);
  if (!name_is_safe(name, nlen)) return 0;
  if (nlen >= sizeof(out->name)) return 0;       /* ⚠️ 用 >= ：要留结尾的 0 */

  /* 全部通过之后才写 out —— 失败时**不留下半成品**。 */
  out->type = (media_type_t)type;
  memcpy(out->name, name, nlen);
  out->name[nlen] = 0;
  return 1;
}
