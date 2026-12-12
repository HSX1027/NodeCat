/**
 * @file test_meme_fetch.cpp
 * @brief 热梗下载的"选条目 + 取路径"层（`meme_fetch`）的宿主机测试。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这一层存在的理由（也就是本文件在验什么）
 * ══════════════════════════════════════════════════════════════════════════
 * 到 v0.8.69 为止，下载链路的**每一段**都在：`download` 动词、`OP_DOWNLOAD`、
 * `media_fetch`、`media_downloader`、以及会按索引路径取字节的 `meme_render`。
 * **而中间没有任何东西把它们连起来** —— 索引里那三条热梗条目
 * （`media/image/100_trend1.jpg` 等，`builtin = 0`）**没有规定**
 * "下载必须落到那个名字上"：全仓库搜 `trend_hot` 只能搜到索引表自己。
 *
 * ⇒ 后果：AI 得自己猜出 `100_trend1.jpg` 这个**内部编号**填进 `download`，
 *    才可能让热梗显示出来；而提示词里没有、也不该有这个约定。
 *    结果是**热梗永远显示不出来，且没有任何地方报错**。
 *
 * 本文件钉住的就是"约定已经变成代码"这件事。
 */
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>
#include <map>

#include "meme_fetch.h"
#include "media_path.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* ── 记录回调收到了什么 ── */
struct Sink {
  int calls = 0;
  std::string last_path;
  std::string last_url;
  int last_type = -1;
  int ret = 1;                       /* 默认受理 */
  /* 想让第 n 次调用被拒：ret_seq 非空时按序号取 */
  std::vector<int> ret_seq;
};
static Sink g_sink;

static int sink_fn(const char* path, uint8_t type, const char* url, void* user) {
  Sink* s = (Sink*)user;
  if (!s) return 0;
  ++s->calls;
  s->last_path = path ? path : "";
  s->last_url = url ? url : "";
  s->last_type = (int)type;
  if (!s->ret_seq.empty()) {
    const size_t i = (size_t)(s->calls - 1);
    return (i < s->ret_seq.size()) ? s->ret_seq[i] : 0;
  }
  return s->ret;
}
static void reset_sink() { g_sink = Sink(); }

int main() {
  printf("=== meme_fetch（热梗：选条目 + 取索引路径）===\n\n");

  /* ---- 1. 索引里确实有可下载条目，且路径是内部编号 ---- */
  printf("[1] 索引前提\n");
  {
    int dl = 0;
    for (int i = 0; i < meme_library_count(); ++i) {
      const meme_entry_t* e = meme_library_at(i);
      if (e && !e->builtin) ++dl;
    }
    printf("       [info] 可下载条目 = %d\n", dl);
    /* 🔴 这条是整组的**前提**：若索引里没有 builtin=0 的条目，
     *    下面所有"选不到"的断言都会变成恒真而毫无意义。 */
    check(dl > 0, "**索引里存在 builtin=0 的条目**（否则本组断言全是恒真）");
  }

  /* ---- 2. 正常路径：拿到的是**索引里的路径**，不是调用方拼的 ---- */
  printf("\n[2] 取到的路径来自索引\n");
  {
    reset_sink();
    meme_fetch_result_t res;
    const meme_fetch_status_t st =
        meme_fetch_url(MEME_MOOD_EXCITED, MEME_TAG_TREND,
                       "https://example.com/a.jpg", sink_fn, &g_sink, 0, &res);
    printf("       [info] status=%s candidates=%d path=%s\n",
           meme_fetch_status_name(st), res.candidates, res.path);
    check(st == MEME_FETCH_OK, "**按情绪+标签能选出可下载条目并受理**");
    check(g_sink.calls == 1, "回调被调用一次");
    check(g_sink.last_url == "https://example.com/a.jpg", "URL 原样透传");
    check(g_sink.last_type == (int)MEDIA_TYPE_IMAGE, "**类型是 IMAGE**（由索引目录推出）");
    check(res.chosen != nullptr, "报告了选中的条目");
    if (res.chosen) {
      /* 🔴 核心断言：回调收到的路径**逐字节等于索引里那条**。
       *    这条钉住"路径从索引取" —— 若哪天有人在中间拼路径，它会红。 */
      check(std::string(res.chosen->file) == g_sink.last_path,
            "**回调收到的路径 == 索引里的路径**（不由调用方拼）");
    }
    check(strncmp(res.path, "media/image/", 12) == 0, "路径在 media/image/ 下");
    /* 路径必须能被设备侧真正的解析器接受 */
    media_path_t mp;
    check(media_path_parse(res.path, &mp), "**索引路径能被 media_path_parse 接受**");
  }

  /* ---- 3. 🔴 内置素材**绝不允许**被当作下载目标 ---- */
  printf("\n[3] 内置素材不可覆盖\n");
  {
    /* 用一个只命中内置条目的组合：挑一个内置条目的情绪与标签，
     * 但要保证该组合下没有 builtin=0 的条目。做法是**穷举**
     * 所有 (mood, 单标签) 组合，凡是"只有内置候选"的都必须被拒。 */
    int only_builtin_cases = 0, rejected_ok = 0, wrongly = 0;
    for (int m = 0; m < MEME_MOOD__COUNT; ++m) {
      for (int t = 0; t < 8; ++t) {
        const uint16_t tag = (uint16_t)(1u << t);
        /* 该组合下的候选（含内置） */
        const meme_entry_t* items[32];
        meme_candidates_t cand;
        cand.items = items; cand.cap = 32; cand.count = 0;
        if (meme_library_query((meme_mood_t)m, tag, 0, &cand) <= 0) continue;
        int dl = 0, bi = 0;
        for (int i = 0; i < cand.count; ++i) {
          if (!cand.items[i]) continue;
          if (cand.items[i]->builtin) ++bi; else ++dl;
        }
        if (bi == 0 || dl > 0) continue;      /* 只关心"清一色内置"的组合 */
        ++only_builtin_cases;
        reset_sink();
        meme_fetch_result_t res;
        const meme_fetch_status_t st = meme_fetch_url(
            (meme_mood_t)m, tag, "https://example.com/x.jpg", sink_fn, &g_sink, 0, &res);
        if (st == MEME_FETCH_ERR_NO_ENTRY) ++rejected_ok;
        else {
          ++wrongly;
          printf("       [diag] mood=%d tag=0x%04X -> %s（应 NO_ENTRY）\n",
                 m, tag, meme_fetch_status_name(st));
        }
        if (g_sink.calls != 0) {
          printf("       [diag] **回调被调用了**（内置被当成下载目标）\n");
          ++wrongly;
        }
      }
    }
    printf("       [info] 只有内置候选的组合 = %d，正确拒绝 = %d\n",
           only_builtin_cases, rejected_ok);
    check(wrongly == 0,
          "**任何只有内置候选的组合都 -> NO_ENTRY，且回调一次都没被调**");
    /* 若这类组合一个都没有，说明本节的断言是**空转**的 —— 如实报出来 */
    check(only_builtin_cases > 0,
          "**确实存在【只有内置候选】的组合**（否则本节断言是空转的）");
  }

  /* ---- 4. 没有热梗的情绪 -> NO_ENTRY（不是崩溃、也不是拿内置顶替）---- */
  printf("\n[4] 无候选\n");
  {
    /* 用一个**没有任何条目**的标签组合。先穷举出一个来，避免我猜错位。 */
    int found_none = 0;
    for (int m = 0; m < MEME_MOOD__COUNT && !found_none; ++m) {
      for (int t = 0; t < 16 && !found_none; ++t) {
        const uint16_t tag = (uint16_t)(1u << t);
        const meme_entry_t* items[8];
        meme_candidates_t cand;
        cand.items = items; cand.cap = 8; cand.count = 0;
        if (meme_library_query((meme_mood_t)m, tag, 0, &cand) != 0) continue;
        reset_sink();
        meme_fetch_result_t res;
        const meme_fetch_status_t st = meme_fetch_url(
            (meme_mood_t)m, tag, "https://example.com/x.jpg", sink_fn, &g_sink, 0, &res);
        check(st == MEME_FETCH_ERR_NO_ENTRY, "没有任何条目 -> **NO_ENTRY**");
        check(g_sink.calls == 0, "**回调没有被调用**（不拿内置顶替）");
        found_none = 1;
      }
    }
    check(found_none != 0, "**找到了一个空组合**（否则上面的断言是空转的）");
  }

  /* ---- 5. 种子决定选哪一条：同 seed 同结果、不同 seed 能换 ---- */
  printf("\n[5] 种子\n");
  {
    /* 找一个有 >=2 个可下载候选的组合 */
    int m2 = -1; uint16_t t2 = 0; int n2 = 0;
    for (int m = 0; m < MEME_MOOD__COUNT && m2 < 0; ++m) {
      for (int t = 0; t < 16; ++t) {
        const uint16_t tag = (uint16_t)(1u << t);
        const meme_entry_t* items[32];
        meme_candidates_t cand;
        cand.items = items; cand.cap = 32; cand.count = 0;
        if (meme_library_query((meme_mood_t)m, tag, 0, &cand) <= 0) continue;
        int dl = 0;
        for (int i = 0; i < cand.count; ++i)
          if (cand.items[i] && !cand.items[i]->builtin) ++dl;
        if (dl >= 2) { m2 = m; t2 = tag; n2 = dl; break; }
      }
    }
    printf("       [info] 有 %d 个可下载候选的组合：mood=%d tag=0x%04X\n", n2, m2, t2);
    if (m2 < 0) {
      printf("       [info] 索引里没有【同一组合下 >=2 个可下载候选】；跳过轮转断言\n");
      check(true, "（索引现状下无法测轮转 —— 如实跳过，不假装通过）");
    } else {
      reset_sink();
      meme_fetch_result_t a, b;
      meme_fetch_url((meme_mood_t)m2, t2, "u", sink_fn, &g_sink, 0, &a);
      const std::string pa = a.path;
      reset_sink();
      meme_fetch_url((meme_mood_t)m2, t2, "u", sink_fn, &g_sink, 0, &b);
      check(pa == b.path, "**同一个 seed -> 同一条**（完全可复现）");

      /* 遍历所有 seed，必须能覆盖到不止一条 */
      std::map<std::string, int> seen;
      for (uint32_t s = 0; s < 32; ++s) {
        reset_sink();
        meme_fetch_result_t r;
        if (meme_fetch_url((meme_mood_t)m2, t2, "u", sink_fn, &g_sink, s, &r) == MEME_FETCH_OK)
          seen[r.path]++;
      }
      printf("       [info] 32 个 seed 覆盖到 %u 条不同路径\n", (unsigned)seen.size());
      check(seen.size() >= 2, "**不同 seed 能换到不同的条目**（不是永远第一条）");
    }
  }

  /* ---- 6. 回调拒绝 -> 换下一条，且如实报 REJECTED ---- */
  printf("\n[6] 回调拒绝\n");
  {
    /* 找有 >=2 个可下载候选的组合，让第一次拒绝 */
    int m3 = -1; uint16_t t3 = 0;
    for (int m = 0; m < MEME_MOOD__COUNT && m3 < 0; ++m) {
      for (int t = 0; t < 16; ++t) {
        const uint16_t tag = (uint16_t)(1u << t);
        const meme_entry_t* items[32];
        meme_candidates_t cand;
        cand.items = items; cand.cap = 32; cand.count = 0;
        if (meme_library_query((meme_mood_t)m, tag, 0, &cand) <= 0) continue;
        int dl = 0;
        for (int i = 0; i < cand.count; ++i)
          if (cand.items[i] && !cand.items[i]->builtin) ++dl;
        if (dl >= 2) { m3 = m; t3 = tag; break; }
      }
    }
    if (m3 < 0) {
      printf("       [info] 索引里没有【>=2 个可下载候选】的组合；跳过\n");
      check(true, "（索引现状下无法测重试 —— 如实跳过）");
    } else {
      reset_sink();
      g_sink.ret_seq.push_back(0);          /* 第一次拒绝 */
      g_sink.ret_seq.push_back(1);          /* 第二次受理 */
      meme_fetch_result_t res;
      const meme_fetch_status_t st =
          meme_fetch_url((meme_mood_t)m3, t3, "u", sink_fn, &g_sink, 0, &res);
      printf("       [info] status=%s calls=%d\n", meme_fetch_status_name(st), g_sink.calls);
      check(st == MEME_FETCH_OK, "**第一条被拒后换下一条并成功**");
      check(g_sink.calls == 2, "回调确实被调了两次（不是一次就放弃）");

      /* 全部拒绝 -> REJECTED（与"没有候选"区分开） */
      reset_sink();
      g_sink.ret = 0;
      meme_fetch_result_t res2;
      const meme_fetch_status_t st2 =
          meme_fetch_url((meme_mood_t)m3, t3, "u", sink_fn, &g_sink, 0, &res2);
      printf("       [info] 全部拒绝 -> %s（调了 %d 次）\n",
             meme_fetch_status_name(st2), g_sink.calls);
      check(st2 == MEME_FETCH_ERR_REJECTED,
            "**全部被拒 -> REJECTED**（与 NO_ENTRY 区分：前者重试、后者没素材）");
    }
  }

  /* ---- 7. 参数与状态名 ---- */
  printf("\n[7] 参数与状态名\n");
  {
    reset_sink();
    meme_fetch_result_t res;
    check(meme_fetch_url(MEME_MOOD_EXCITED, MEME_TAG_TREND, nullptr, sink_fn, &g_sink, 0, &res)
          == MEME_FETCH_ERR_BAD_ARG, "url=nullptr -> BAD_ARG");
    check(meme_fetch_url(MEME_MOOD_EXCITED, MEME_TAG_TREND, "", sink_fn, &g_sink, 0, &res)
          == MEME_FETCH_ERR_BAD_ARG, "url=\"\" -> BAD_ARG");
    check(meme_fetch_url(MEME_MOOD_EXCITED, MEME_TAG_TREND, "u", nullptr, nullptr, 0, &res)
          == MEME_FETCH_ERR_BAD_ARG, "fn=nullptr -> BAD_ARG");
    check(meme_fetch_url((meme_mood_t)99, MEME_TAG_TREND, "u", sink_fn, &g_sink, 0, &res)
          == MEME_FETCH_ERR_BAD_ARG, "情绪越界 -> BAD_ARG");
    check(g_sink.calls == 0, "以上非法调用**一次都没碰回调**");

    /* res 可传 nullptr */
    reset_sink();
    check(meme_fetch_url(MEME_MOOD_EXCITED, MEME_TAG_TREND, "u", sink_fn, &g_sink, 0, nullptr)
          == MEME_FETCH_OK, "res=nullptr 时仍能工作");

    /* 状态名非空、互不重复 */
    std::vector<std::string> names;
    for (int i = 0; i <= (int)MEME_FETCH_ERR_REJECTED; ++i) {
      const char* n = meme_fetch_status_name((meme_fetch_status_t)i);
      names.push_back(n ? n : "");
    }
    int bad = 0;
    for (size_t i = 0; i < names.size(); ++i) {
      if (names[i].empty()) ++bad;
      for (size_t j = i + 1; j < names.size(); ++j) if (names[i] == names[j]) ++bad;
    }
    check(bad == 0, "**每个状态都有非空且互不重复的名字**（日志可区分）");
  }


  /* ---- 8. 🔴 `meme_fetch_resolve()`：设备侧真正会借的那个入口 ----
   *
   * `hal_bridge` 的 `media_fetch()` 收到 `trend:<mood>:<tag>` 形式的
   * `name_hint` 时，用它把"想下哪个热梗"翻成**索引里的文件名**。
   * 所以这条路径**必须在设备侧之前就被钉住** ——
   * 否则设备上表现为"下载成功但图还是显示不出来"，而日志上看不出原因。 */
  printf("\n[8] resolve（只映射、不下载）\n");
  {
    char path[96];
    const meme_entry_t* e = nullptr;
    const meme_fetch_status_t st =
        meme_fetch_resolve(MEME_MOOD_EXCITED, MEME_TAG_TREND, 0, path, sizeof(path), &e);
    printf("       [info] resolve -> %s path=%s\n", meme_fetch_status_name(st), path);
    check(st == MEME_FETCH_OK, "**能解析出一个可下载条目**");
    check(e != nullptr && e->builtin == 0, "**解析出的条目确非内置**");
    check(e != nullptr && std::string(e->file) == std::string(path),
          "**解析结果逐字节等于索引里的路径**");
    media_path_t mp;
    check(media_path_parse(path, &mp), "解析出的路径能被 media_path_parse 接受");

    /* 解析与下载必须**指同一条**：同 seed 下两者结果一致。
     * 若不一致，就是"能解析出的路径"与"会去下载的集合"分叉了 ——
     * 表现为某条目永远选不到。 */
    reset_sink();
    meme_fetch_result_t res;
    meme_fetch_url(MEME_MOOD_EXCITED, MEME_TAG_TREND, "u", sink_fn, &g_sink, 0, &res);
    check(std::string(path) == res.path,
          "**resolve 与 download 在同 seed 下指向同一条**");
    check(g_sink.last_path == std::string(path), "回调收到的也是同一条");

    /* 内置条目不可被解析为下载目标 */
    int checked_builtin = 0, resolved_builtin = 0;
    for (int m = 0; m < MEME_MOOD__COUNT; ++m) {
      for (int t = 0; t < 8; ++t) {
        const uint16_t tag = (uint16_t)(1u << t);
        const meme_entry_t* items[32];
        meme_candidates_t cand;
        cand.items = items; cand.cap = 32; cand.count = 0;
        if (meme_library_query((meme_mood_t)m, tag, 0, &cand) <= 0) continue;
        int bi = 0, dl = 0;
        for (int i = 0; i < cand.count; ++i) {
          if (!cand.items[i]) continue;
          if (cand.items[i]->builtin) ++bi; else ++dl;
        }
        if (bi == 0 || dl > 0) continue;
        ++checked_builtin;
        char p2[96];
        const meme_entry_t* e2 = nullptr;
        if (meme_fetch_resolve((meme_mood_t)m, tag, 0, p2, sizeof(p2), &e2) == MEME_FETCH_OK) {
          ++resolved_builtin;
          printf("       [diag] **resolve 对纯内置组合返回了路径**：%s\n", p2);
        }
      }
    }
    printf("       [info] 纯内置组合 = %d，其中被错误解析 = %d\n",
           checked_builtin, resolved_builtin);
    check(resolved_builtin == 0, "**纯内置组合一律解析失败**（不可覆盖）");

    /* 参数边界 */
    check(meme_fetch_resolve(MEME_MOOD_EXCITED, MEME_TAG_TREND, 0, nullptr, 96, nullptr)
          == MEME_FETCH_ERR_BAD_ARG, "out_path=nullptr -> BAD_ARG");
    check(meme_fetch_resolve(MEME_MOOD_EXCITED, MEME_TAG_TREND, 0, path, 0, nullptr)
          == MEME_FETCH_ERR_BAD_ARG, "out_cap=0 -> BAD_ARG");
    check(meme_fetch_resolve((meme_mood_t)99, MEME_TAG_TREND, 0, path, sizeof(path), nullptr)
          == MEME_FETCH_ERR_BAD_ARG, "情绪越界 -> BAD_ARG");

    /* 容量不足时必须**截断并保持 0 结尾**，绝不能溢出 */
    char tiny[8];
    memset(tiny, 0x7F, sizeof(tiny));
    const meme_fetch_status_t st_tiny =
        meme_fetch_resolve(MEME_MOOD_EXCITED, MEME_TAG_TREND, 0, tiny, sizeof(tiny), nullptr);
    printf("       [info] 容量 8 时 -> %s \"%s\"\n", meme_fetch_status_name(st_tiny), tiny);
    check(st_tiny == MEME_FETCH_OK, "容量不足仍成功（截断）");
    check(strlen(tiny) == sizeof(tiny) - 1, "**严格截断到 cap-1 且以 0 结尾**");
  }
  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
