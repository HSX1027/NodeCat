/**
 * @file test_media_path.cpp
 * @brief `media_path_parse` 的单元测试 —— **路径解析的安全规则**。
 *
 * 为什么这一组值得单独写：`media_store.cpp` 依赖 ESP-IDF 的 VFS/FAT，
 * **宿主机编不过**，所以"路径怎么拆、哪些必须拒绝"这件事从来没有被断言过。
 * 而它恰好是**安全边界**所在（目录穿越、写到别的目录）。
 *
 * T31 还交叉断言目录前缀与 `meme_library` 的索引前缀一致 ——
 * 那正是 v0.8.35/36 那条"索引存相对路径、而读取要 (type,name)"的缺口。
 */
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "media_path.h"
#include "meme_library.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static media_path_t P;

int main() {
  printf("=== media_path 单元测试 ===\n\n");

  /* ---- 1. 正常解析 ---- */
  printf("[1] 正常解析\n");
  {
    check(media_path_parse("media/image/001_cheer.bmp", &P) == 1, "image 路径解析成功");
    check(P.type == MEDIA_TYPE_IMAGE, "类型 = IMAGE");
    check(strcmp(P.name, "001_cheer.bmp") == 0, "文件名 = 001_cheer.bmp");

    check(media_path_parse("media/music/song01.mp3", &P) == 1, "music 路径解析成功");
    check(P.type == MEDIA_TYPE_MUSIC, "类型 = MUSIC");
    check(strcmp(P.name, "song01.mp3") == 0, "文件名正确");

    check(media_path_parse("media/text/lrc.txt", &P) == 1, "text 路径解析成功");
    check(P.type == MEDIA_TYPE_TEXT, "类型 = TEXT");

    /* 中文/空格文件名（用户上传的音乐名可能长这样） */
    check(media_path_parse("media/text/a b c.txt", &P) == 1, "含空格的文件名可解析");
    check(strcmp(P.name, "a b c.txt") == 0, "空格被保留");

    /* 合法但"看起来可疑"的名字：含 .. 但不是穿越 */
    check(media_path_parse("media/image/a..b.bmp", &P) == 1,
          "**`a..b.bmp` 是合法文件名**（不做\"含 .. 就拒\"的粗糙检查）");
    check(strcmp(P.name, "a..b.bmp") == 0, "并且名字完整保留");
    check(media_path_parse("media/image/...bmp", &P) == 1, "`...bmp` 也合法");
  }

  /* ---- 2. 🔴 必须拒绝的（安全边界） ---- */
  printf("\n[2] 拒绝规则\n");
  {
    struct Case { const char* rel; const char* why; };
    const Case bad[] = {
      { nullptr,                          "nullptr" },
      { "",                               "空串" },
      { "media/image/",                   "**以 / 结尾：文件名为空**" },
      { "media//x.bmp",                   "**双斜杠：目录名为空**" },
      { "image/001.bmp",                  "**缺 media/ 前缀**" },
      { "/media/image/001.bmp",           "**绝对路径**" },
      { "../../etc/passwd",               "**目录穿越**" },
      { "media/image/../../secret",       "**目录穿越（在文件名前）**" },
      { "media/image/..",                 "文件名恰为 .." },
      { "media/image/.",                  "文件名恰为 ." },
      { "media/image/sub/001.bmp",        "**文件名里还有 /（想再下钻）**" },
      { "media/image/sub\\001.bmp",       "**反斜杠同样拒绝**" },
      { "media/other/001.bmp",            "**未知目录**" },
      { "media/imageonly/001.bmp",        "**目录名是 imageonly（前缀像但不是）**" },
      { "media/image",                    "只有目录、没有文件名" },
      { "media/",                         "只有 media/" },
      { "media",                          "只有 media" },
      { "MEDIA/image/x.bmp",              "**大小写敏感**：MEDIA 不算" },
    };
    int failed = 0;
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
      if (media_path_parse(bad[i].rel, &P) != 0) {
        ++failed;
        printf("      [diag] 本该拒绝却通过了: %s\n", bad[i].why);
      }
    }
    check(failed == 0, "**全部 18 条非法路径都被拒绝**");
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
      char what[128];
      snprintf(what, sizeof(what), "拒绝：%s", bad[i].why);
      check(media_path_parse(bad[i].rel, &P) == 0, what);
    }

    check(media_path_parse("media/image/x.bmp", nullptr) == 0, "out=nullptr -> 拒绝");
  }

  /* ---- 2b. 🔴 文件名长度的边界（`>=` 而不是 `>`）----
   *
   * `out->name` 是 128 字节的定长数组，所以**恰好 128 字符**的名字必须被拒 ——
   * 否则结尾的 `\0` 会写到数组外。我原来只测了正常长度的名字，
   * 于是把 `>=` 改成 `>` 的扰动**不会变红**（那条守卫够不到）。
   * 这里把边界两侧都钉上：127 通过、128 拒绝。 */
  printf("\n[2b] 文件名长度边界\n");
  {
    const int kCap = (int)sizeof(P.name);            /* 128 */
    std::string rel;

    /* ① **整个文件名的长度** 127 字符（含 ".bmp"）⇒ 通过。
     *    ⚠️ 我第一版写成"127 个 a 再加 .bmp" = 131 字符，于是被正确拒绝，
     *       而断言写的是"应当通过" —— **是断言算错了**，不是实现错了。
     *       边界要对**整个文件名**算，不是对主干算。 */
    rel = std::string("media/image/") + std::string((size_t)kCap - 1 - 4, 'a') + ".bmp";
    check(media_path_parse(rel.c_str(), &P) == 1, "**整个文件名 127 字符可通过**");
    check((int)strlen(P.name) == kCap - 1, "名字长度恰好 127");
    check(strcmp(P.name + strlen(P.name) - 4, ".bmp") == 0, "扩展名保留在末尾");

    /* ② 128 字符 ⇒ 必须拒绝：没有位置放结尾的 0 */
    rel = std::string("media/image/") + std::string((size_t)kCap, 'b');
    check(media_path_parse(rel.c_str(), &P) == 0,
          "**恰好 128 字符的文件名必须被拒**（`nlen >= sizeof(name)`）");
    /* ③ 129 字符同样拒绝 */
    rel = std::string("media/image/") + std::string((size_t)kCap + 1, 'c');
    check(media_path_parse(rel.c_str(), &P) == 0, "129 字符同样被拒");
  }
  /* ---- 3. 🔴 失败时**不留半成品** ---- */
  printf("\n[3] 失败不留半成品\n");
  {
    /* 先放一份有效结果，再用一个非法路径去解析：
     * 若实现"边解析边写 out"，失败后 out 会被改坏 —— 调用方若忘了看返回值，
     * 就会拿着**上一次的类型 + 一半的新名字**去读文件。 */
    check(media_path_parse("media/music/keep.mp3", &P) == 1, "先放一份有效结果");
    const media_type_t saved_type = P.type;
    char saved_name[128];
    strncpy(saved_name, P.name, sizeof(saved_name));

    check(media_path_parse("media/image/../../evil", &P) == 0, "非法路径被拒绝");
    check(P.type == saved_type, "**拒绝后 type 未被改动**");
    check(strcmp(P.name, saved_name) == 0, "**拒绝后 name 未被改动**");
  }

  /* ---- 4. 目录表与媒体类型枚举一致 ---- */
  printf("\n[4] 目录表\n");
  {
    check(strcmp(media_path_dir(MEDIA_TYPE_IMAGE), "media/image") == 0, "IMAGE 目录 = media/image");
    check(strcmp(media_path_dir(MEDIA_TYPE_MUSIC), "media/music") == 0, "MUSIC 目录 = media/music");
    check(strcmp(media_path_dir(MEDIA_TYPE_TEXT),  "media/text")  == 0, "TEXT 目录 = media/text");
    check(media_path_dir((media_type_t)99) == nullptr, "越界类型 -> nullptr");
    check(media_path_dir((media_type_t)-1) == nullptr, "负类型 -> nullptr");

    /* 每个类型都必须能被解析回来（目录表与解析器同一份真源） */
    int rt_fail = 0;
    for (int t = 0; t < MEDIA_TYPE_COUNT; ++t) {
      char rel[128];
      snprintf(rel, sizeof(rel), "%s/probe.bin", media_path_dir((media_type_t)t));
      if (media_path_parse(rel, &P) != 1 || P.type != (media_type_t)t) ++rt_fail;
    }
    check(rt_fail == 0, "**每个类型的目录都能往返解析**（目录表与解析器一致）");
  }

  /* ---- 5. 🔴 与 meme_library 的索引路径对齐（这条正是当初的缺口） ---- */
  printf("\n[5] 与表情索引对齐\n");
  {
    int total = 0, bad = 0;
    for (int i = 0; i < meme_library_count(); ++i) {
      const meme_entry_t* e = meme_library_at(i);
      if (!e) continue;
      ++total;
      /* 索引里存的是相对路径；它**必须**能被解析成 (type, name)，
       * 否则设备侧永远取不到这张图 —— 这就是 v0.8.35/36 记下的阻塞。 */
      if (media_path_parse(e->file, &P) != 1) {
        ++bad;
        printf("      [diag] 索引路径无法解析: %s\n", e->file);
        continue;
      }
      if (P.type != MEDIA_TYPE_IMAGE) {
        ++bad;
        printf("      [diag] 索引路径不是 image 类型: %s\n", e->file);
      }
    }
    printf("       [info] 索引 %d 条，无法解析 %d 条\n", total, bad);
    check(total > 0, "索引非空（否则这条测不出东西）");
    check(bad == 0, "**索引里的每一条路径都能解析成 (image, 文件名)**（原来的缺口已闭合）");
  }

  /* ---- 6. 前缀必须一致（两份表的关系，而不是各自的名字清单） ---- */
  printf("\n[6] 前缀一致性\n");
  {
    /* 索引前缀是硬编码的 "media/image/"，而解析器认的目录来自 kDir。
     * 两者若不一致，第 5 节会红 —— 这里再显式钉一次前缀字面量，
     * 这样"有人改了目录名"会直接指出是哪里。 */
    const char* img_dir = media_path_dir(MEDIA_TYPE_IMAGE);
    check(strncmp(img_dir, "media/", 6) == 0, "目录以 media/ 开头");
    int all_prefixed = 1;
    for (int i = 0; i < meme_library_count(); ++i) {
      const meme_entry_t* e = meme_library_at(i);
      if (!e) continue;
      if (strncmp(e->file, img_dir, strlen(img_dir)) != 0) all_prefixed = 0;
    }
    check(all_prefixed, "**每条索引路径都以 image 目录为前缀**");
  }

  /* ---- MIG(ML-0310)：目录表**必须与枚举同步** ----
   *
   * 🔴 这条用例的由来是一次**真事故**：给 `media_type_t` 加了 `MEDIA_TYPE_VOICE`
   *    之后，忘了往本模块的 `kDir[]` 补一项。数组是按 `MEDIA_TYPE_COUNT` 定长的，
   *    于是 `media_path_dir(VOICE)` **越界读** —— 结果不是"某条断言变红"，
   *    而是**整个测试进程访问违例、一条用例都跑不出来**。
   *
   *    也就是说：两份表不同步的代价是**灾难性的**，不是渐进的。
   *    ⇒ 必须有一条**直接遍历枚举**的断言，把"漏一项"变成一条红色的用例，
   *      而不是一次崩溃。
   *
   * ⚠️ 这类"同一个事实写两份"的地方，本项目已经有过多次教训
   *    （`media_store.cpp` 的 `kDirRel` 与本模块的 `kDir` 是刻意分开的，
   *    目的是让偏离被**交叉断言**抓住 —— 而前提是真的有那条断言）。 */
  printf("\n[dir_table]\n");
  {
    int all_present = 1, all_distinct = 1, all_wellformed = 1;
    const char* seen[MEDIA_TYPE_COUNT];
    for (int i = 0; i < MEDIA_TYPE_COUNT; ++i) {
      seen[i] = nullptr;
    }
    for (int i = 0; i < MEDIA_TYPE_COUNT; ++i) {
      const char* d = media_path_dir((media_type_t)i);
      if (!d) { all_present = 0; printf("      [diag] 类型 %d 没有目录\n", i); continue; }
      seen[i] = d;
      if (strncmp(d, "media/", 6) != 0) {
        all_wellformed = 0;
        printf("      [diag] 类型 %d 的目录不以 media/ 开头: %s\n", i, d);
      }
      for (int j = 0; j < i; ++j) {
        if (seen[j] && strcmp(seen[j], d) == 0) {
          all_distinct = 0;
          printf("      [diag] 类型 %d 与 %d 共用目录 %s\n", i, j, d);
        }
      }
    }
    check(all_present, "**每一种类型都有目录**（漏一项会越界读，这里先抓住）");
    check(all_wellformed, "每种目录都以 media/ 开头");
    check(all_distinct, "**没有两种类型共用目录**（共用会让清理误删用户资产）");

    /* 越界值必须安全返回 nullptr，而不是读数组之外 */
    check(media_path_dir((media_type_t)MEDIA_TYPE_COUNT) == nullptr,
          "**越界类型 -> nullptr**（不越界读）");
    check(media_path_dir((media_type_t)99) == nullptr, "远越界 -> nullptr");
    check(media_path_dir((media_type_t)-1) == nullptr, "负值 -> nullptr");

    /* 并且目录名要能真的解析回来 —— 两处表**互相**印证 */
    int roundtrip = 1;
    for (int i = 0; i < MEDIA_TYPE_COUNT; ++i) {
      const char* d = media_path_dir((media_type_t)i);
      if (!d) continue;
      char rel[128];
      snprintf(rel, sizeof(rel), "%s/probe.mp3", d);
      media_path_t pp;
      if (media_path_parse(rel, &pp) != 1 || pp.type != (media_type_t)i) {
        roundtrip = 0;
        printf("      [diag] %s 解析回来是类型 %d，应为 %d\n", rel, (int)pp.type, i);
      }
    }
    check(roundtrip, "**每种目录都能解析回它自己的类型**（表与解析器互证）");
  }
  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
