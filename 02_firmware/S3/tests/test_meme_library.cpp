/**
 * @file test_meme_library.cpp
 * @brief 表情包索引与检索的单元测试（纯逻辑）。
 *
 * 两组断言最要紧：
 *
 *   §3 **情绪词表与情绪引擎逐项一致** —— 本项目反复栽在"两份表各自维护、
 *      对不上时没有任何东西报错"。这里是同一个陷阱的新位置：
 *      表情库若另造一套情绪词，就会出现"引擎说 CURIOUS、库里查不到"。
 *
 *   §6 **每个情绪至少一条内置** —— 否则"想发图却发不出来"，
 *      而这是用户**直接能感觉到**的失败，不是内部细节。
 */
#include <cstdio>
#include <cstring>
#include <vector>
#include <string>
#include "meme_library.h"
#include "emotion_engine.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static const meme_entry_t* items[64];
static meme_candidates_t C;

static void fresh() { C.items = items; C.cap = 64; C.count = 0; }

int main() {
  printf("=== meme_library 单元测试 ===\n\n");

  /* ---- 1. 基本访问 ---- */
  printf("[1] 基本访问\n");
  {
    check(meme_library_count() > 0, "库非空");
    printf("       [info] 索引共 %d 条\n", meme_library_count());
    check(meme_library_at(0) != nullptr, "at(0) 可用");
    check(meme_library_at(-1) == nullptr, "at(-1) -> nullptr");
    check(meme_library_at(meme_library_count()) == nullptr, "越界 -> nullptr");
    check(meme_library_find("happy_cheer") != nullptr, "按 id 查得到");
    check(meme_library_find("no_such_id") == nullptr, "查不到的 id -> nullptr");
    check(meme_library_find(nullptr) == nullptr, "id=nullptr -> nullptr");
    check(meme_library_find("") == nullptr, "id=\"\" -> nullptr");

    const meme_entry_t* e = meme_library_find("happy_cheer");
    check(e && e->file && e->file[0], "条目带文件路径");
    check(e && e->builtin == 1, "happy_cheer 是内置的");
    check(e && e->tags != 0, "条目带标签");
  }

  /* ---- 2. 表自身的自洽（不写死清单，交叉校验） ---- */
  printf("\n[2] 表自洽\n");
  {
    int bad_mood = 0, bad_tags = 0, bad_file = 0, bad_id = 0, bad_weight = 0;
    for (int i = 0; i < meme_library_count(); ++i) {
      const meme_entry_t* e = meme_library_at(i);
      if (!e) continue;
      if (e->mood >= MEME_MOOD__COUNT) ++bad_mood;
      if (e->tags == 0) ++bad_tags;
      if (!e->file || !e->file[0]) ++bad_file;
      if (!e->id || !e->id[0]) ++bad_id;
      if (e->weight == 0) ++bad_weight;          /* 权重 0 = 没表达"多贴切" */
    }
    check(bad_mood == 0, "每条的 mood 都在枚举范围内");
    check(bad_tags == 0, "**每条都至少有一个标签**（否则检索永远命中不了）");
    check(bad_file == 0, "每条都有文件路径");
    check(bad_id == 0, "每条都有 id");
    check(bad_weight == 0, "每条的 weight 非零（权重 0 等于没表态）");

    /* id 必须唯一 —— 否则"按 id 查"会有歧义 */
    int dup = 0;
    for (int i = 0; i < meme_library_count(); ++i)
      for (int j = i + 1; j < meme_library_count(); ++j) {
        const meme_entry_t* a = meme_library_at(i);
        const meme_entry_t* b = meme_library_at(j);
        if (a && b && strcmp(a->id, b->id) == 0) {
          ++dup;
          printf("      [diag] 重复 id: %s\n", a->id);
        }
      }
    check(dup == 0, "**id 互不重复**");
  }

  /* ---- 3. 🔴 情绪词表与 `emotion_engine` 逐项一致 ---- */
  printf("\n[3] 情绪词表一致性（与情绪引擎）\n");
  {
    /* 这是本文件最重要的一条：项目已经吃过"两份表各自维护"的亏。
     * 做法与 T15/T24 一致 —— 断言**两份表的关系**，而不是各自的名字清单。 */
    struct Pair { int engine_mood; const char* name; };
    const Pair pairs[] = {
      { (int)pet::Mood::EXCITED,   "excited"   },
      { (int)pet::Mood::CONTENT,   "content"   },
      { (int)pet::Mood::CALM,      "calm"      },
      { (int)pet::Mood::CURIOUS,   "curious"   },
      { (int)pet::Mood::BORED,     "bored"     },
      { (int)pet::Mood::TIRED,     "tired"     },
      { (int)pet::Mood::IRRITATED, "irritated" },
      { (int)pet::Mood::GLOOMY,    "gloomy"    },
    };
    int mismatch = 0;
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i) {
      const char* mine = meme_mood_name((meme_mood_t)pairs[i].engine_mood);
      if (strcmp(mine, pairs[i].name) != 0) {
        ++mismatch;
        printf("      [diag] 情绪 %d: 表情库='%s' 期望='%s'\n",
               pairs[i].engine_mood, mine, pairs[i].name);
      }
    }
    check(mismatch == 0, "**8 个情绪的编号与名字和情绪引擎逐项一致**");

    /* 反向：表情库的情绪数量必须等于情绪引擎的数量 ——
     * 否则一边加了新情绪，另一边悄悄少一个。 */
    int engine_n = 0;
    /* 用 pairs 的长度当"引擎已知情绪数"的独立真源（不依赖引擎内部计数）。 */
    engine_n = (int)(sizeof(pairs) / sizeof(pairs[0]));
    check(MEME_MOOD__COUNT == engine_n,
          "**表情库的情绪个数 == 情绪引擎的情绪个数**（都是 8）");
    check(MEME_MOOD__COUNT == 8, "当前为 8 个情绪");
  }

  /* ---- 4. 按情绪检索 ---- */
  printf("\n[4] 按情绪检索\n");
  {
    for (int m = 0; m < MEME_MOOD__COUNT; ++m) {
      fresh();
      const int n = meme_library_query((meme_mood_t)m, 0, 0, &C);
      char what[96];
      snprintf(what, sizeof(what), "情绪 %s 查得到条目（%d 条）",
               meme_mood_name((meme_mood_t)m), n);
      check(n > 0, what);
      /* 第一趟收的必须是**精确情绪**的 —— 排序契约 */
      check(C.count > 0 && C.items[0]->mood == (uint8_t)m,
            "排序：**第一条是精确匹配该情绪的**");
    }

    /* 权重降序 */
    fresh();
    meme_library_query(MEME_MOOD_EXCITED, 0, 0, &C);
    int descending = 1;
    for (int i = 1; i < C.count; ++i)
      if (C.items[i]->weight > C.items[i - 1]->weight) descending = 0;
    check(descending, "同情绪内按 **weight 降序**");
    /* 🔴 并且**全部都是该情绪的** —— 这条才是抓住"返回别的情绪"那句 bug 的断言。
     *    只查"降序"在"结果里混了别的情绪"时照样能通过。 */
    int wrong_mood = 0;
    for (int i = 0; i < C.count; ++i)
      if (C.items[i]->mood != (uint8_t)MEME_MOOD_EXCITED) ++wrong_mood;
    check(wrong_mood == 0,
          "**结果里没有其它情绪的条目**（曾因第二游标收集【标签命中但情绪不对】而失败）");

    /* 非法情绪 -> 0 */
    fresh();
    check(meme_library_query((meme_mood_t)MEME_MOOD__COUNT, 0, 0, &C) == 0, "越界情绪 -> 0");
    check(meme_library_query((meme_mood_t)-1, 0, 0, &C) == 0, "负情绪 -> 0");
  }

  /* ---- 5. 标签检索与内置过滤 ---- */
  printf("\n[5] 标签与内置过滤\n");
  {
    /* 只要内置：热梗（builtin=0）必须被排除 */
    fresh();
    const int all_trend = meme_library_query(MEME_MOOD_EXCITED, MEME_TAG_TREND, 0, &C);
    check(all_trend > 0, "热梗标签在**含下载**的检索里命中");
    int has_downloadable = 0;
    for (int i = 0; i < C.count; ++i) if (!C.items[i]->builtin) has_downloadable = 1;
    check(has_downloadable, "结果里确实有**非内置**条目");

    fresh();
    const int bi_trend = meme_library_query(MEME_MOOD_EXCITED, MEME_TAG_TREND, 1, &C);
    check(bi_trend == 0, "**只要内置时热梗被排除**（没网就不该选中要下载的）");
    for (int i = 0; i < C.count; ++i) check(C.items[i]->builtin == 1, "内置过滤生效");

    /* 标签交集语义：TEASE|ANGRY 应有命中 */
    fresh();
    check(meme_library_query(MEME_MOOD_IRRITATED, MEME_TAG_ANGRY, 1, &C) > 0,
          "按 ANGRY 标签检索有命中");
    /* 任何标签都不命中的组合 -> 0 */
    fresh();
    const int calm_sleepy = meme_library_query(MEME_MOOD_CALM, MEME_TAG_SLEEPY, 1, &C);
    check(calm_sleepy == 0,
          "CALM + SLEEPY 无命中（该标签在此情绪下不存在）");
    check(C.count == 0, "并且**候选也是空的**（不是返回了别的情绪的图）");

    /* `want_tags = 0` 表示不限标签 */
    fresh();
    const int no_restrict = meme_library_query(MEME_MOOD_CALM, 0, 1, &C);
    check(no_restrict >= 2, "want_tags=0 表示不限标签（CALM 下都能出来）");
  }

  /* ---- 6. 🔴 每个情绪都有内置兜底 ---- */
  printf("\n[6] 兜底（想发图就一定发得出来）\n");
  {
    for (int m = 0; m < MEME_MOOD__COUNT; ++m) {
      const meme_entry_t* f = meme_library_fallback((meme_mood_t)m);
      char what[96];
      snprintf(what, sizeof(what), "情绪 %s 有内置兜底", meme_mood_name((meme_mood_t)m));
      check(f != nullptr, what);
      if (f) {
        check(f->builtin == 1, "**兜底一定是内置的**（没网也能发）");
        check(f->mood == (uint8_t)m, "兜底的**情绪与请求一致**");
      }
    }
    /* 越界情绪退到 CONTENT 而不是崩 */
    const meme_entry_t* f = meme_library_fallback((meme_mood_t)99);
    check(f != nullptr && f->builtin == 1, "越界情绪 -> 退到某个内置条目（不返回空）");

    /* 兜底必须与"该情绪下 weight 最高者"一致（可预测） */
    fresh();
    meme_library_query(MEME_MOOD_TIRED, 0, 1, &C);
    const meme_entry_t* best = nullptr;
    for (int i = 0; i < C.count; ++i)
      if (!best || C.items[i]->weight > best->weight) best = C.items[i];
    const meme_entry_t* fb = meme_library_fallback(MEME_MOOD_TIRED);
    check(best && fb && strcmp(best->id, fb->id) == 0,
          "兜底 == 该情绪下权重最高的内置条目");
  }

  /* ---- 7. `pick` 的确定性（宿主可复现） ---- */
  printf("\n[7] pick 的确定性\n");
  {
    fresh();
    meme_library_query(MEME_MOOD_EXCITED, 0, 1, &C);
    check(C.count > 0, "先有候选");
    const meme_entry_t* a = meme_library_pick(&C, 7);
    const meme_entry_t* b = meme_library_pick(&C, 7);
    check(a && b && strcmp(a->id, b->id) == 0, "**同一个 seed 必得同一条**（可复现）");
    const meme_entry_t* c1 = meme_library_pick(&C, 8);
    check(c1 != nullptr, "不同 seed 也能取到");
    /* seed 遍历应当覆盖所有候选 */
    std::vector<std::string> seen;
    for (uint32_t s = 0; s < (uint32_t)C.count * 3u; ++s) {
      const meme_entry_t* p = meme_library_pick(&C, s);
      bool dup_i = false;
      for (size_t i = 0; i < seen.size(); ++i) if (seen[i] == p->id) dup_i = true;
      if (!dup_i) seen.push_back(p->id);
    }
    check((int)seen.size() == C.count, "**seed 遍历能覆盖全部候选**（没有取不到的条目）");

    meme_candidates_t empty; empty.items = items; empty.cap = 64; empty.count = 0;
    check(meme_library_pick(&empty, 0) == nullptr, "空候选 -> nullptr");
    check(meme_library_pick(nullptr, 0) == nullptr, "c=nullptr -> nullptr");
  }

  /* ---- 8. 🔴 缓冲截断：返回"命中总数"而不是"填了几个" ---- */
  printf("\n[8] 缓冲截断的语义\n");
  {
    static const meme_entry_t* small[2];
    meme_candidates_t sc; sc.items = small; sc.cap = 2; sc.count = 0;
    const int total = meme_library_query(MEME_MOOD_EXCITED, 0, 0, &sc);
    printf("       [info] 命中 %d 条，缓冲只能装 2 条，实填 %d\n", total, sc.count);
    check(sc.count == 2, "缓冲装满即停");
    check(total > sc.count, "**返回值是命中总数**（调用方据此知道被截断）");
    /* 截断时留下的必须是**更贴切**的那些（weight 高的） */
    check(sc.items[0]->weight >= sc.items[1]->weight,
          "截断时优先保留高权重的（排序先于截断）");

    /* 非法缓冲 */
    fresh(); C.cap = 0;
    check(meme_library_query(MEME_MOOD_CALM, 0, 0, &C) == 0, "cap=0 -> 0");
    check(meme_library_query(MEME_MOOD_CALM, 0, 0, nullptr) == 0, "out=nullptr -> 0");
    static meme_candidates_t noitems; noitems.items = nullptr; noitems.cap = 8; noitems.count = 0;
    check(meme_library_query(MEME_MOOD_CALM, 0, 0, &noitems) == 0, "items=nullptr -> 0");
  }

  /* ---- 9. 路径与部署约定 ---- */
  printf("\n[9] 路径约定\n");
  {
    /* 路径必须落在 media_store 的 image 目录下，且是 BMP（v0.8.32 能解的那种）——
     * 这是"索引里的东西真的能被显示链路消费"的可判定形式。 */
    int bad_dir = 0, bad_ext = 0;
    for (int i = 0; i < meme_library_count(); ++i) {
      const meme_entry_t* e = meme_library_at(i);
      if (!e) continue;
      if (strncmp(e->file, "media/image/", 12) != 0) ++bad_dir;
      const size_t n = strlen(e->file);
      /* 🔴 这里断言的是"扩展名必须是**当前解码器真的能解的那种**"。
       *
       * v0.8.62 把卡上素材从 .bmp 换成了 .jpg（同样的图，小 94.5%），
       * 所以这条断言必须**跟着走** —— 否则它会继续要求 .bmp，
       * 而库里已经没有 .bmp 了，于是它对**正确的**索引报红。
       *
       * ⚠️ 反过来也要防：**不能改成"随便什么扩展名都行"** ——
       *    那这条断言就退化成了恒真，等于没有。
       *    它要钉的是"索引里的格式是解码器支持的那一种"。
       *    `meme_render` 用**魔数**判格式（不看扩展名），
       *    所以扩展名写错不会让它失败，只会让索引与卡不一致 ——
       *    那正是 `check_assets.ps1` 负责抓的，这里只管"是不是支持的格式"。 */
      /* v0.8.68：PNG 也进了白名单，且卡上**故意混用一种 .png**（见 meme_library.cpp），
       *          所以这里必须跟着认它 —— 否则它会对**正确的**索引报红。 */
      const int is_jpg = (n >= 4 && strcmp(e->file + n - 4, ".jpg") == 0);
      const int is_bmp = (n >= 4 && strcmp(e->file + n - 4, ".bmp") == 0);
      const int is_png = (n >= 4 && strcmp(e->file + n - 4, ".png") == 0);
      if (!is_jpg && !is_bmp && !is_png) ++bad_ext;
    }
    check(bad_dir == 0, "路径都在 `media/image/` 下（与 media_store 布局一致）");
    check(bad_ext == 0, "**扩展名都是解码器支持的那种**（.jpg / .bmp / .png）");
  }

  /* ---- 10. 名字 ⇄ 值 的双向一致（DSL 靠它把 AI 写的名字编成索引/掩码） ----
   * 这一组是 `show_meme` 动词的地基：编译器用 `meme_mood_from_name()` /
   * `meme_tag_from_name()` 在**编译期**解析 AI 写的名字，写错就编不过。 */
  printf("\n[10] 名字 ⇄ 值的双向一致\n");
  {
    /* 情绪：每个名字都能解析回自己的序号，且**没有两个情绪同名** */
    int bad = 0, dup = 0;
    std::vector<std::string> names;
    for (int m = 0; m < MEME_MOOD__COUNT; ++m) {
      const char* n = meme_mood_name((meme_mood_t)m);
      if (!n || !n[0] || strcmp(n, "?") == 0) { ++bad; continue; }
      const int back = meme_mood_from_name(n);
      if (back != m) { ++bad; printf("      [diag] %s 解析回 %d（应为 %d）\n", n, back, m); }
      names.push_back(n);
    }
    check(bad == 0, "**每个情绪名都能解析回自己的序号**（名字表与枚举同源）");
    for (size_t i = 0; i < names.size(); ++i)
      for (size_t j = i + 1; j < names.size(); ++j)
        if (names[i] == names[j]) ++dup;
    check(dup == 0, "情绪名互不重复");
    check(meme_mood_from_name("no_such_mood") == -1, "未知情绪名 -> -1");
    check(meme_mood_from_name("") == -1, "空情绪名 -> -1");
    check(meme_mood_from_name(nullptr) == -1, "nullptr -> -1");
    check(meme_mood_from_name("Bored") == -1, "**大小写敏感**：Bored -> -1");

    /* 标签：同样双向，且位互不重复 */
    int tbad = 0;
    std::vector<uint16_t> bits;
    for (int i = 0; i < meme_tag_count(); ++i) {
      const uint16_t b = meme_tag_at(i);
      if (b == 0) { ++tbad; continue; }
      const char* n = meme_tag_name(b);
      if (!n || strcmp(n, "?") == 0) { ++tbad; continue; }
      if (meme_tag_from_name(n) != b) {
        ++tbad; printf("      [diag] 标签 %s 解析回 %u（应为 %u）\n", n,
                       (unsigned)meme_tag_from_name(n), (unsigned)b);
      }
      bits.push_back(b);
    }
    check(tbad == 0, "**每个标签名都能解析回自己的位**");
    int bdup = 0;
    for (size_t i = 0; i < bits.size(); ++i)
      for (size_t j = i + 1; j < bits.size(); ++j)
        if (bits[i] == bits[j]) ++bdup;
    check(bdup == 0, "**标签位互不重复**（重复会让两个名字指向同一件事）");
    check(meme_tag_count() == 12, "当前 12 个标签");
    check(meme_tag_at(-1) == 0 && meme_tag_at(999) == 0, "标签索引越界 -> 0");
    check(meme_tag_from_name("nope") == 0, "未知标签名 -> 0");
    check(meme_tag_from_name(nullptr) == 0, "nullptr -> 0");

    /* 组合写法：按位或 */
    const uint16_t combo = meme_tag_from_name("funny|cheer");
    check(combo == (MEME_TAG_FUNNY | MEME_TAG_CHEER), "**\"a|b\" 组合按位或**");
    check(meme_tag_from_name("funny|cheer|tease") ==
          (uint16_t)(MEME_TAG_FUNNY | MEME_TAG_CHEER | MEME_TAG_TEASE), "三个组合也对");
    check(meme_tag_from_name("funny|") == 0, "**尾随竖线 -> 0（空段算不认识）**");
    check(meme_tag_from_name("|funny") == 0, "**前导竖线 -> 0**");
    check(meme_tag_from_name("funny|nope") == 0,
          "**组合里有一段不认识就整体失败**（不静默丢弃那一段）");
    check(meme_tag_from_name("funny|funny") == MEME_TAG_FUNNY, "重复段不叠加成两位");

    /* 组合掩码确实能用于检索 */
    fresh();
    const int hits = meme_library_query(MEME_MOOD_EXCITED, combo, 1, &C);
    check(hits > 0, "组合掩码可用于检索");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
