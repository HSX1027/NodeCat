/**
 * @file test_meme_render.cpp
 * @brief **端到端**：情绪 → 检索 → 取字节 → 解码 → 贴图，真的画到画布上。
 *
 * 这是本项目第一次把四个零件串起来测。零件各自绿**不等于**通路可用 ——
 * `架构与逻辑.md` §四之一记的就是这件事（"能力存在、已实现，但没有人调用"，
 * 已累计 11 例）。本文件要断言的是**接缝**：
 *   取字节失败怎么办 · 解码失败要不要换一张 · 大图怎么办 · 一张都放不下怎么办。
 *
 * ⚠️ 宿主测试里没有文件系统，所以 provider 是一张**内存表**。
 *    这恰好证明这条通路**不依赖文件系统**，只在设备侧由 provider 接上 TF 卡。
 */
#include <cstdio>
#include <cstring>
#include <vector>
#include <fstream>
#include <string>
#include <map>
#include "meme_render.h"
#include "image_jpeg.h"
#include "image_png.h"
#include "image_bmp.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* ── 内存文件表（替代 TF 卡） ───────────────────────────────────────────── */
static std::map<std::string, std::vector<uint8_t> > g_files;

static int mem_provider(const char* path, meme_blob_t* out, void* user) {
  (void)user;
  if (!path || !out) return 0;
  std::map<std::string, std::vector<uint8_t> >::const_iterator it = g_files.find(path);
  if (it == g_files.end()) return 0;                 /* 文件不存在 */
  out->data = it->second.empty() ? nullptr : &it->second[0];
  out->len = it->second.size();
  return out->data ? 1 : 0;
}

/* ── 造一张 24 位 BMP（BGR，含行填充） ─────────────────────────────────── */
static std::vector<uint8_t> make_bmp24(int w, int h, uint8_t r, uint8_t g, uint8_t b) {
  std::vector<uint8_t> v;
  const size_t rb = ((size_t)w * 3u + 3u) / 4u * 4u;
  const uint32_t pix = (uint32_t)(rb * (size_t)h);
  const uint32_t off = 14 + 40;
  const uint32_t size = off + pix;
  v.push_back('B'); v.push_back('M');
  v.push_back((uint8_t)(size)); v.push_back((uint8_t)(size >> 8));
  v.push_back((uint8_t)(size >> 16)); v.push_back((uint8_t)(size >> 24));
  v.push_back(0); v.push_back(0); v.push_back(0); v.push_back(0);
  v.push_back((uint8_t)off); v.push_back((uint8_t)(off >> 8));
  v.push_back((uint8_t)(off >> 16)); v.push_back((uint8_t)(off >> 24));
  v.push_back(40); v.push_back(0); v.push_back(0); v.push_back(0);
  v.push_back((uint8_t)w); v.push_back((uint8_t)(w >> 8)); v.push_back(0); v.push_back(0);
  v.push_back((uint8_t)h); v.push_back((uint8_t)(h >> 8)); v.push_back(0); v.push_back(0);
  v.push_back(1); v.push_back(0);
  v.push_back(24); v.push_back(0);
  v.push_back(0); v.push_back(0); v.push_back(0); v.push_back(0);
  v.push_back((uint8_t)pix); v.push_back((uint8_t)(pix >> 8));
  v.push_back((uint8_t)(pix >> 16)); v.push_back((uint8_t)(pix >> 24));
  v.push_back(0x13); v.push_back(0x0B); v.push_back(0); v.push_back(0);
  v.push_back(0x13); v.push_back(0x0B); v.push_back(0); v.push_back(0);
  v.push_back(0); v.push_back(0); v.push_back(0); v.push_back(0);
  v.push_back(0); v.push_back(0); v.push_back(0); v.push_back(0);
  for (int y = 0; y < h; ++y) {
    const size_t start = v.size();
    for (int x = 0; x < w; ++x) { v.push_back(b); v.push_back(g); v.push_back(r); }
    while (v.size() - start < rb) v.push_back(0);
  }
  return v;
}

/* 全尺寸画布（与 T13 的教训一致：ui_render_init 只拒绝**比它小**的缓冲，
 * 给它一块小数组它照样返回 0，随后按 UI_W×UI_H 越界写 ⇒ SIGSEGV）。 */
static uint16_t g_canvas[UI_W * UI_H];
static uint16_t g_scratch[64 * 64];
static ui_render_t R;

static int count_nonzero() {
  int n = 0;
  for (int i = 0; i < UI_W * UI_H; ++i) if (g_canvas[i]) ++n;
  return n;
}

int main() {
  printf("=== meme_render 端到端测试 ===\n\n");

  check(ui_render_init(&R, g_canvas, UI_W * UI_H) == 0, "全尺寸画布初始化");

  /* ---- 1. 通路真的通了：一张真 BMP 画到画布上 ---- */
  printf("\n[1] 通路真的通了\n");
  {
    g_files.clear();
    /* 用库里真的存在的一条路径：happy_cheer */
    const meme_entry_t* e = meme_library_find("happy_cheer");
    check(e != nullptr, "库里有 happy_cheer");
    g_files[e->file] = make_bmp24(40, 20, 255, 0, 0);      /* 纯红 */

    ui_render_clear(&R, 0);
    meme_show_req_t req;
    memset(&req, 0, sizeof(req));
    req.mood = MEME_MOOD_EXCITED;
    req.builtin_only = 1;
    req.seed = 0;
    req.provider = mem_provider;
    req.scratch = g_scratch;
    req.scratch_pixels = sizeof(g_scratch) / sizeof(g_scratch[0]);
    req.max_w = 60; req.max_h = 60;
    req.transparent = UI_TRANSPARENT_NONE;

    meme_show_result_t res;
    const meme_show_status_t st = meme_render_show(&R, &req, &res);
    printf("       [info] status=%s shown=%s attempts=%d skipped=%d placed=%dx%d\n",
           meme_show_status_name(st), res.shown ? res.shown->id : "(none)",
           res.attempts, res.skipped, res.placed_w, res.placed_h);
    check(st == MEME_SHOW_OK, "**端到端成功**（检索→取字节→解码→贴图）");
    check(res.shown != nullptr, "报告了显示的条目");
    check(count_nonzero() > 0, "**画布上真的有像素了**（不是空操作）");

    /* 等比：40x20 放进 60x60 应为 60x30 —— 与本项目其它两处同一结论 */
    check(res.placed_w == 60 && res.placed_h == 30,
          "**等比缩放 60x30**（不是被拉伸成 60x60）");

    /* 颜色确实传到了画布上：红色 → 0xF800 */
    const int cx = UI_W / 2, cy = UI_H / 2;
    check(g_canvas[cy * UI_W + cx] == 0xF800,
          "**画布中央像素是红色 0xF800**（解码→贴图颜色没串）");
    /* 目标矩形之外必须没被碰过 */
    check(g_canvas[0] == 0, "目标矩形之外未被触碰");
    check(res.out_of_canvas == 0, "没有超出画布");
  }

  /* ---- 2. 确定性：同 seed 同结果 ---- */
  printf("\n[2] 确定性\n");
  {
    g_files.clear();
    /* 给 EXCITED 的全部内置条目都放图，这样"选哪张"才有多种可能 */
    for (int i = 0; i < meme_library_count(); ++i) {
      const meme_entry_t* e = meme_library_at(i);
      if (e && e->builtin && e->mood == MEME_MOOD_EXCITED)
        g_files[e->file] = make_bmp24(8, 8, 0, 0, 255);
    }
    meme_show_req_t req;
    memset(&req, 0, sizeof(req));
    req.mood = MEME_MOOD_EXCITED; req.builtin_only = 1;
    req.provider = mem_provider;
    req.scratch = g_scratch;
    req.scratch_pixels = sizeof(g_scratch) / sizeof(g_scratch[0]);
    req.max_w = 32; req.max_h = 32;
    req.transparent = UI_TRANSPARENT_NONE;

    std::vector<std::string> picked;
    for (uint32_t s = 0; s < 16; ++s) {
      req.seed = s;
      meme_show_result_t res;
      if (meme_render_show(&R, &req, &res) == MEME_SHOW_OK && res.shown) {
        picked.push_back(res.shown->id);
      }
    }
    check(picked.size() == 16, "16 个种子都出图了");
    int distinct = 0;
    for (size_t i = 0; i < picked.size(); ++i) {
      bool seen = false;
      for (size_t j = 0; j < i; ++j) if (picked[j] == picked[i]) seen = true;
      if (!seen) ++distinct;
    }
    printf("       [info] 16 个种子取到 %d 种不同条目\n", distinct);
    check(distinct > 1, "**不同种子会取到不同条目**（不是恒选第一张）");

    req.seed = 5;
    meme_show_result_t a, b;
    meme_render_show(&R, &req, &a);
    meme_render_show(&R, &req, &b);
    check(a.shown && b.shown && strcmp(a.shown->id, b.shown->id) == 0,
          "**同 seed 两次得到同一条**（可复现）");
  }

  /* ---- 3. 🔴 一张坏了要换下一张，而不是整件事失败 ---- */
  printf("\n[3] 坏图要换一张（而不是失败）\n");
  {
    g_files.clear();
    /* 只给**第一张**放一个坏文件，其余放好的。
     * 于是"换一张"这件事必然发生。 */
    const meme_entry_t* first = nullptr;
    for (int i = 0; i < meme_library_count(); ++i) {
      const meme_entry_t* e = meme_library_at(i);
      if (!e || !e->builtin || e->mood != MEME_MOOD_EXCITED) continue;
      if (!first) {
        first = e;
        /* ⚠️ 这里必须造"**头完好但像素被截断**"的文件，不能只放几个乱七八糟的字节。
         *
         *    我第一版放的是一段以 NOTBMP 开头的垃圾，于是它被 `img_bmp_peek_size()`
         *    **在探测阶段就拒掉**了 —— 结果是"解码失败要换下一张"那条分支
         *    **一次都没被执行**。
         *    证据：我把那个分支改成"直接失败返回"之后，**全部用例仍然通过**。
         *    改成"头对、像素不全"之后，peek 成功而 decode_scaled 报 TRUNCATED，
         *    重试分支才真正被测到。 */
        std::vector<uint8_t> trunc = make_bmp24(8, 8, 0, 255, 0);
        trunc.resize(14 + 40 + 4);                 /* 头完整，像素只剩 4 字节 */
        g_files[e->file] = trunc;
      } else {
        g_files[e->file] = make_bmp24(8, 8, 0, 255, 0);
      }
    }
    check(first != nullptr, "找到第一条内置条目");

    meme_show_req_t req;
    memset(&req, 0, sizeof(req));
    req.mood = MEME_MOOD_EXCITED; req.builtin_only = 1; req.seed = 0;
    req.provider = mem_provider;
    req.scratch = g_scratch;
    req.scratch_pixels = sizeof(g_scratch) / sizeof(g_scratch[0]);
    req.max_w = 32; req.max_h = 32;
    req.transparent = UI_TRANSPARENT_NONE;

    meme_show_result_t res;
    const meme_show_status_t st = meme_render_show(&R, &req, &res);
    printf("       [info] status=%s attempts=%d skipped=%d\n",
           meme_show_status_name(st), res.attempts, res.skipped);
    check(st == MEME_SHOW_OK, "**坏了一张仍然出图**（不是整件事失败）");
    check(res.attempts > 1, "确实尝试了多于一张");
    check(res.skipped > 0, "并且**如实报告跳过几张**（不静默换图）");
    check(res.shown && strcmp(res.shown->id, first->id) != 0, "显示的不是那张坏的");

    /* 🔴 必须**遍历所有起点**，否则"重试"这条分支可能一次都没走到。
     *
     *    为什么：`seed=0` 恰好从**好的那张**起手，于是第一次尝试就成功，
     *    "解不开 -> 换一张"的分支**根本没被执行**。
     *    证据：我把那个分支改成"直接失败返回"之后，**全部用例仍然通过** ——
     *    也就是说那条重试逻辑当时是**没有被测到的**。
     *    （这正是本项目 §四之五 记过的形状：测了，但测的是别的东西。）
     *
     *    遍历每个起点之后，坏文件**必然**成为某个 seed 的第一顺位。 */
    int covered = 0, bad_start = 0;
    for (uint32_t s = 0; s < (uint32_t)8; ++s) {
      req.seed = s;
      meme_show_result_t r2;
      const meme_show_status_t st2 = meme_render_show(&R, &req, &r2);
      if (st2 != MEME_SHOW_OK) { ++bad_start; continue; }
      if (r2.attempts > 1) ++covered;
    }
    printf("       [info] 8 个起点里，%d 个需要重试才出图；失败的 %d\n", covered, bad_start);
    check(bad_start == 0, "**每个起点都能出图**（坏图不会让某个起点永远失败）");
    check(covered > 0, "至少有一个起点**必须先跳过坏图才能出图**（重试真的被执行过）");
  }

  /* ---- 4. 全部取不到 vs 全部解不开：**必须区分开** ---- */
  printf("\n[4] 两种【全失败】要区分\n");
  {
    meme_show_req_t req;
    memset(&req, 0, sizeof(req));
    req.mood = MEME_MOOD_CALM; req.builtin_only = 1; req.seed = 0;
    req.provider = mem_provider;
    req.scratch = g_scratch;
    req.scratch_pixels = sizeof(g_scratch) / sizeof(g_scratch[0]);
    req.max_w = 32; req.max_h = 32;
    req.transparent = UI_TRANSPARENT_NONE;

    g_files.clear();                                /* 一个文件都没有 */
    meme_show_result_t res;
    check(meme_render_show(&R, &req, &res) == MEME_SHOW_ERR_ALL_UNREADABLE,
          "全都没有文件 -> **all_unreadable**（【文件没了】）");
    check(res.shown == nullptr, "失败时不报条目");

    /* 全都有文件、但全是坏的 */
    g_files.clear();
    for (int i = 0; i < meme_library_count(); ++i) {
      const meme_entry_t* e = meme_library_at(i);
      if (e && e->builtin && e->mood == MEME_MOOD_CALM) {
        std::vector<uint8_t> junk(32, 0xAB);
        g_files[e->file] = junk;
      }
    }
    check(meme_render_show(&R, &req, &res) == MEME_SHOW_ERR_ALL_UNDECODABLE,
          "全都有文件但都坏 -> **all_undecodable**（【文件坏了】）");
    printf("       [info] unreadable=%s undecodable=%s\n",
           meme_show_status_name(MEME_SHOW_ERR_ALL_UNREADABLE),
           meme_show_status_name(MEME_SHOW_ERR_ALL_UNDECODABLE));
  }

  /* ---- 5. 缓冲不足：换一张，且如果都不行要报出来 ---- */
  printf("\n[5] 解码缓冲不足\n");
  {
    g_files.clear();
    for (int i = 0; i < meme_library_count(); ++i) {
      const meme_entry_t* e = meme_library_at(i);
      /* 给一张 200x200 的大图：目标区域 64x64，缓冲只给 4x4。 */
      if (e && e->builtin && e->mood == MEME_MOOD_TIRED)
        g_files[e->file] = make_bmp24(200, 200, 10, 20, 30);
    }
    uint16_t tiny[4];
    meme_show_req_t req;
    memset(&req, 0, sizeof(req));
    req.mood = MEME_MOOD_TIRED; req.builtin_only = 1; req.seed = 0;
    req.provider = mem_provider;
    req.scratch = tiny;
    req.scratch_pixels = 4;                        /* 只够 4 像素 */
    req.max_w = 64; req.max_h = 64;                /* 但目标是 64x64 */
    req.transparent = UI_TRANSPARENT_NONE;
    meme_show_result_t res;
    const meme_show_status_t st = meme_render_show(&R, &req, &res);
    printf("       [info] status=%s attempts=%d skipped=%d\n",
           meme_show_status_name(st), res.attempts, res.skipped);
    check(st == MEME_SHOW_ERR_ALL_UNDECODABLE,
          "缓冲不足 -> 换下一张，全不行则如实报 all_undecodable");
    check(res.skipped == res.attempts, "每一张都记了 skipped");
  }

  /* ---- 6. 大图缩到目标区域：缓冲只需目标尺寸（取舍②的可判定形式） ---- */
  printf("\n[6] 大图不必按原尺寸准备缓冲\n");
  {
    g_files.clear();
    const meme_entry_t* e = meme_library_find("angry_huff");
    check(e != nullptr, "库里有 angry_huff");
    g_files[e->file] = make_bmp24(400, 200, 255, 255, 255);   /* 400x200 大图 */

    ui_render_clear(&R, 0);
    meme_show_req_t req;
    memset(&req, 0, sizeof(req));
    req.mood = MEME_MOOD_IRRITATED; req.builtin_only = 1; req.seed = 0;
    req.provider = mem_provider;
    req.scratch = g_scratch;
    /* 缓冲只给 64x64 = 4096 像素，而原图是 80000 像素 ——
     * 若实现"先解整图再缩"，这里必然 OUT_TOO_SMALL。 */
    req.scratch_pixels = 64 * 64;
    req.max_w = 64; req.max_h = 64;
    req.transparent = UI_TRANSPARENT_NONE;
    meme_show_result_t res;
    const meme_show_status_t st = meme_render_show(&R, &req, &res);
    printf("       [info] status=%s placed=%dx%d\n",
           meme_show_status_name(st), res.placed_w, res.placed_h);
    check(st == MEME_SHOW_OK,
          "**400x200 的图只用 4096 像素缓冲就画出来了**（按目标尺寸直接解码）");
    check(res.placed_w == 64 && res.placed_h == 32,
          "等比缩到 64x32（**不是被拉成 64x64**）");
    check(count_nonzero() > 0, "画布上确实有像素");
  }

  /* ---- 7. 参数与边界的拒绝路径 ---- */
  printf("\n[7] 拒绝路径\n");
  {
    meme_show_req_t req;
    memset(&req, 0, sizeof(req));
    req.mood = MEME_MOOD_CONTENT; req.builtin_only = 1;
    req.provider = mem_provider;
    req.scratch = g_scratch;
    req.scratch_pixels = sizeof(g_scratch) / sizeof(g_scratch[0]);
    req.max_w = 32; req.max_h = 32;
    req.transparent = UI_TRANSPARENT_NONE;
    meme_show_result_t res;

    g_files.clear();
    check(meme_render_show(nullptr, &req, &res) == MEME_SHOW_ERR_NO_CANVAS, "r=nullptr");
    check(meme_render_show(&R, nullptr, &res) == MEME_SHOW_ERR_NO_CANVAS, "req=nullptr");

    meme_show_req_t no_scratch = req; no_scratch.scratch = nullptr;
    check(meme_render_show(&R, &no_scratch, &res) == MEME_SHOW_ERR_NO_CANVAS, "scratch=nullptr");
    meme_show_req_t zero_cap = req; zero_cap.scratch_pixels = 0;
    check(meme_render_show(&R, &zero_cap, &res) == MEME_SHOW_ERR_NO_CANVAS, "scratch_pixels=0");
    meme_show_req_t bad_area = req; bad_area.max_w = 0;
    check(meme_render_show(&R, &bad_area, &res) == MEME_SHOW_ERR_NO_CANVAS, "max_w=0");
    meme_show_req_t no_prov = req; no_prov.provider = nullptr;
    check(meme_render_show(&R, &no_prov, &res) == MEME_SHOW_ERR_NO_PROVIDER, "provider=nullptr");

    /* 索引之外的标签组合 -> 无候选 */
    g_files.clear();
    meme_show_req_t none = req;
    none.want_tags = MEME_TAG_SLEEPY;              /* CONTENT 下没有 SLEEPY */
    check(meme_render_show(&R, &none, &res) == MEME_SHOW_ERR_NO_CANDIDATE,
          "检索为空 -> **no_candidate**（不是 all_unreadable）");

    /* 越界情绪 */
    meme_show_req_t bad_mood = req; bad_mood.mood = (meme_mood_t)99;
    check(meme_render_show(&R, &bad_mood, &res) == MEME_SHOW_ERR_NO_CANDIDATE,
          "越界情绪 -> no_candidate");

    /* res=nullptr 也能用（不能崩） */
    g_files.clear();
    check(meme_render_show(&R, &req, nullptr) == MEME_SHOW_ERR_ALL_UNREADABLE,
          "res=nullptr 不崩");
  }

  /* ---- 8. 状态名可读且互不重复 ---- */
  printf("\n[8] 状态名\n");
  {
    const meme_show_status_t all[] = {
      MEME_SHOW_OK, MEME_SHOW_ERR_NO_CANDIDATE, MEME_SHOW_ERR_NO_PROVIDER,
      MEME_SHOW_ERR_ALL_UNREADABLE, MEME_SHOW_ERR_ALL_UNDECODABLE,
      MEME_SHOW_ERR_NO_CANVAS,
    };
    std::vector<std::string> names;
    int bad = 0;
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); ++i) {
      const char* n = meme_show_status_name(all[i]);
      if (!n || !n[0] || strcmp(n, "?") == 0) ++bad;
      names.push_back(n ? n : "");
    }
    check(bad == 0, "每个状态都有非空名字");
    int dup = 0;
    for (size_t i = 0; i < names.size(); ++i)
      for (size_t j = i + 1; j < names.size(); ++j)
        if (names[i] == names[j]) ++dup;
    check(dup == 0, "**状态名互不重复**（日志可区分）");
  }

  /* ---- 9. 兜底通路：检索空手时，上层仍拿得到一张图 ---- */
  printf("\n[9] 兜底（想发图就一定发得出来）\n");
  {
    for (int m = 0; m < MEME_MOOD__COUNT; ++m) {
      const meme_entry_t* fb = meme_library_fallback((meme_mood_t)m);
      if (!fb) { check(false, "兜底非空"); continue; }
      g_files.clear();
      g_files[fb->file] = make_bmp24(16, 16, 0, 128, 255);
      meme_show_req_t req;
      memset(&req, 0, sizeof(req));
      req.mood = (meme_mood_t)m;
      req.builtin_only = 1;
      req.want_tags = 0;
      req.seed = 0;
      req.provider = mem_provider;
      req.scratch = g_scratch;
      req.scratch_pixels = sizeof(g_scratch) / sizeof(g_scratch[0]);
      req.max_w = 48; req.max_h = 48;
      req.transparent = UI_TRANSPARENT_NONE;
      meme_show_result_t res;
      const meme_show_status_t st = meme_render_show(&R, &req, &res);
      char what[120];
      snprintf(what, sizeof(what), "情绪 %s：兜底那条能真的画出来",
               meme_mood_name((meme_mood_t)m));
      check(st == MEME_SHOW_OK, what);
    }
  }

  /* ---- 10. 🔴 JPEG 通路（v0.8.60 新增）----
   *
   * 到这里为止，`meme_render` 只会解 BMP。v0.8.60 让 `image_jpeg` 真的能用了，
   * 本节把它**接进粘合层**并断言端到端可行 ——
   * 注意：**"解码器能解"与"通路会调它"是两件事**，
   * 后者正是本项目反复栽的那个坑（能力存在但没人调用，已累计 11 例）。
   *
   * 用**真实素材**而不是合成字节：合成 JPEG 写不对就等于没测
   * （v0.8.58 我在合成字节流上写错过三条断言）。 */
  printf("\n[10] JPEG 通路\n");
  {
    /* 把一张真 JPEG 读进来，当作库里的素材 */
    const char* kReal = "02_firmware/S3/tests/assets/solid_32x24_q90.jpg";
    std::vector<uint8_t> real;
    {
      std::ifstream in(kReal, std::ios::binary);
      real.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
    check(real.size() > 100, "真 JPEG 素材可读（32x24 纯色 (200,40,60)）");

    /* 该素材在库里的路径：借一条内置条目，只换它的字节 */
    const meme_entry_t* any = nullptr;
    for (int i = 0; i < meme_library_count(); ++i) {
      const meme_entry_t* e = meme_library_at(i);
      if (e && e->builtin) { any = e; break; }
    }
    check(any != nullptr, "库里能取到一条内置条目");
    if (any && real.size() > 100) {
      /* 中间平面缓冲：按源图算，并**故意多留**，避免边界上的假失败 */
      std::vector<uint8_t> planes(img_jpeg_scratch_needed(real.data(), real.size()) + 64, 0);
      printf("       [info] 源图 32x24 需要中间缓冲 %u 字节\n",
             (unsigned)img_jpeg_scratch_needed(real.data(), real.size()));

      struct Ctx { const meme_entry_t* e; const std::vector<uint8_t>* px; } ctx = { any, &real };
      struct H { static int get(const char* path, meme_blob_t* out, void* u) {
        Ctx* c = (Ctx*)u;
        if (!path || !out || !c || !c->e) return 0;
        if (strcmp(path, c->e->file) != 0) return 0;
        out->data = c->px->data(); out->len = c->px->size();
        return 1;
      } };

      /* ① 给了中间缓冲 -> 必须成功 */
      {
        memset(g_canvas, 0, sizeof(g_canvas));
        meme_show_req_t req;
        memset(&req, 0, sizeof(req));
        req.mood = (meme_mood_t)any->mood;
        req.builtin_only = 1;
        req.want_tags = 0;
        req.seed = 0;
        req.provider = H::get;
        req.user = &ctx;
        req.scratch = g_scratch;
        req.scratch_pixels = sizeof(g_scratch) / sizeof(g_scratch[0]);
        req.max_w = 32; req.max_h = 32;
        req.transparent = UI_TRANSPARENT_NONE;
        req.jpeg_scratch = planes.data();
        req.jpeg_scratch_bytes = planes.size();

        meme_show_result_t res;
        const meme_show_status_t st = meme_render_show(&R, &req, &res);
        printf("       [info] status=%s placed=%dx%d skipped=%d\n",
               meme_show_status_name(st), res.placed_w, res.placed_h, res.skipped);
        check(st == MEME_SHOW_OK, "**JPEG 端到端成功**（检索→取字节→JPEG 解码→贴图）");
        check(res.placed_w == 32 && res.placed_h == 24,
              "**等比放置 32x24**（JPEG 的源尺寸也被正确读出）");
        /* 颜色：源图是 (200,40,60)，画布中央应是接近红的 RGB565 */
        const int cx = UI_W / 2, cy = UI_H / 2;
        const uint16_t got = g_canvas[cy * UI_W + cx];
        const int r = ((got >> 11) & 31) * 255 / 31;
        const int g = ((got >> 5) & 63) * 255 / 63;
        const int b = (got & 31) * 255 / 31;
        printf("       [info] 画布中央像素 RGB≈(%d,%d,%d)，源= (200,40,60)\n", r, g, b);
        check(r > 150 && r > g + 60 && r > b + 60,
              "**画布中央是那个红色**（JPEG 解码结果真的贴到了画布上）");
        check(res.skipped == 0, "没有跳过任何一张");
      }

      /* ② 没给中间缓冲 -> 必须**明确跳过**，不是越界写、也不是假装成功 */
      {
        memset(g_canvas, 0, sizeof(g_canvas));
        meme_show_req_t req;
        memset(&req, 0, sizeof(req));
        req.mood = (meme_mood_t)any->mood;
        req.builtin_only = 1;
        req.want_tags = 0;
        req.seed = 0;
        req.provider = H::get;
        req.user = &ctx;
        req.scratch = g_scratch;
        req.scratch_pixels = sizeof(g_scratch) / sizeof(g_scratch[0]);
        req.max_w = 32; req.max_h = 32;
        req.transparent = UI_TRANSPARENT_NONE;
        req.jpeg_scratch = nullptr;          /* 故意不给 */
        req.jpeg_scratch_bytes = 0;

        meme_show_result_t res;
        const meme_show_status_t st = meme_render_show(&R, &req, &res);
        printf("       [info] 无中间缓冲 -> status=%s skipped=%d\n",
               meme_show_status_name(st), res.skipped);
        check(st == MEME_SHOW_ERR_ALL_UNDECODABLE,
              "**没给中间缓冲时如实报【全部解不开】**（不是静默成功）");
        check(res.placed_w == 0 && res.placed_h == 0, "没有放置任何尺寸");
        check(count_nonzero() == 0, "**画布一个像素都没被写**（不越界、不留半成品）");
      }

      /* ③ 中间缓冲**故意差一点点** -> 也要明确跳过 */
      {
        std::vector<uint8_t> small(8, 0);
        memset(g_canvas, 0, sizeof(g_canvas));
        meme_show_req_t req;
        memset(&req, 0, sizeof(req));
        req.mood = (meme_mood_t)any->mood;
        req.builtin_only = 1;
        req.want_tags = 0;
        req.seed = 0;
        req.provider = H::get;
        req.user = &ctx;
        req.scratch = g_scratch;
        req.scratch_pixels = sizeof(g_scratch) / sizeof(g_scratch[0]);
        req.max_w = 32; req.max_h = 32;
        req.transparent = UI_TRANSPARENT_NONE;
        req.jpeg_scratch = small.data();
        req.jpeg_scratch_bytes = small.size();
        meme_show_result_t res;
        const meme_show_status_t st = meme_render_show(&R, &req, &res);
        check(st == MEME_SHOW_ERR_ALL_UNDECODABLE,
              "**中间缓冲太小 -> 明确跳过**（不越界写）");
        check(count_nonzero() == 0, "画布未被触碰");
      }

      /* ④ 认不出的格式 -> 跳过，而不是猜一个解码器去试 */
      {
        std::vector<uint8_t> junk(64, 0x5A);
        struct Ctx2 { const meme_entry_t* e; const std::vector<uint8_t>* px; } c2 = { any, &junk };
        struct H2 { static int get(const char* path, meme_blob_t* out, void* u) {
          Ctx2* c = (Ctx2*)u;
          if (!path || !out || !c || !c->e) return 0;
          if (strcmp(path, c->e->file) != 0) return 0;
          out->data = c->px->data(); out->len = c->px->size();
          return 1;
        } };
        memset(g_canvas, 0, sizeof(g_canvas));
        meme_show_req_t req;
        memset(&req, 0, sizeof(req));
        req.mood = (meme_mood_t)any->mood;
        req.builtin_only = 1;
        req.seed = 0;
        req.provider = H2::get;
        req.user = &c2;
        req.scratch = g_scratch;
        req.scratch_pixels = sizeof(g_scratch) / sizeof(g_scratch[0]);
        req.max_w = 32; req.max_h = 32;
        req.transparent = UI_TRANSPARENT_NONE;
        req.jpeg_scratch = planes.data();
        req.jpeg_scratch_bytes = planes.size();
        meme_show_result_t res;
        const meme_show_status_t st = meme_render_show(&R, &req, &res);
        check(st == MEME_SHOW_ERR_ALL_UNDECODABLE,
              "**魔数认不出的字节 -> 跳过**（不猜格式）");
        check(count_nonzero() == 0, "画布未被触碰");
      }
    }

  /* ---- 11. 🔴 PNG 通路（v0.8.68 新增）----
   *
   * 与 §10 同一形状，但走的是 PNG 分支 —— **新加的分支必须被真实素材走到**，
   * 否则就是"代码在、测试在、而设备上从来不走那条路"。
   *
   * 素材是左右两半的纯色图（左 (200,40,60) 红、右 (0,128,255) 蓝），
   * 这样"像素真的贴到了画布上"可以**逐点检查**，而不是只看有没有非零像素。 */
  printf("\n[11] PNG 通路\n");
  {
    const char* kPng = "02_firmware/S3/tests/assets/png/two_tones_16x16.png";
    std::vector<uint8_t> png;
    {
      std::ifstream in(kPng, std::ios::binary);
      png.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
    check(png.size() > 40, "真 PNG 素材可读（16x16 左红右蓝）");

    const meme_entry_t* any2 = nullptr;
    for (int i = 0; i < meme_library_count(); ++i) {
      const meme_entry_t* e = meme_library_at(i);
      if (e && e->builtin) { any2 = e; break; }
    }
    check(any2 != nullptr, "库里能取到一条内置条目");
    if (any2 && png.size() > 40) {
      const size_t need = img_png_scratch_needed(png.data(), png.size());
      std::vector<uint8_t> planes(need, 0);
      printf("       [info] 源图 16x16 需要中间缓冲 %u 字节\n", (unsigned)need);
      check(need > 0, "**PNG 的 scratch 需求可算出**");

      struct Ctx2 { const meme_entry_t* e; const std::vector<uint8_t>* px; } ctx2 = { any2, &png };
      struct H3 { static int get(const char* path, meme_blob_t* out, void* u) {
        Ctx2* c = (Ctx2*)u;
        if (!path || !out || !c || !c->e) return 0;
        if (strcmp(path, c->e->file) != 0) return 0;
        out->data = c->px->data(); out->len = c->px->size();
        return 1;
      } };

      memset(g_canvas, 0, sizeof(g_canvas));
      meme_show_req_t req;
      memset(&req, 0, sizeof(req));
      req.mood = (meme_mood_t)any2->mood;
      req.builtin_only = 1;
      req.want_tags = 0;
      req.seed = 0;
      req.provider = H3::get;
      req.user = &ctx2;
      req.scratch = g_scratch;
      req.scratch_pixels = sizeof(g_scratch) / sizeof(g_scratch[0]);
      req.max_w = 16; req.max_h = 16;
      req.transparent = UI_TRANSPARENT_NONE;
      req.jpeg_scratch = planes.data();
      req.jpeg_scratch_bytes = planes.size();

      meme_show_result_t res;
      const meme_show_status_t st = meme_render_show(&R, &req, &res);
      printf("       [info] status=%s placed=%dx%d skipped=%d\n",
             meme_show_status_name(st), res.placed_w, res.placed_h, res.skipped);
      check(st == MEME_SHOW_OK, "**PNG 端到端成功**（检索→取字节→PNG 解码→贴图）");
      check(res.placed_w == 16 && res.placed_h == 16, "等比放置 16x16");

      const int x0 = (UI_W - 16) / 2, y0 = (UI_H - 16) / 2;
      const uint16_t left  = g_canvas[(size_t)(y0 + 8) * UI_W + (x0 + 2)];
      const uint16_t right = g_canvas[(size_t)(y0 + 8) * UI_W + (x0 + 13)];
      const int lr = ((left >> 11) & 31) * 255 / 31, lg = ((left >> 5) & 63) * 255 / 63, lb = (left & 31) * 255 / 31;
      const int rr = ((right >> 11) & 31) * 255 / 31, rg = ((right >> 5) & 63) * 255 / 63, rb = (right & 31) * 255 / 31;
      printf("       [info] 左半=(%d,%d,%d) 右半=(%d,%d,%d)\n", lr, lg, lb, rr, rg, rb);
      check(lr > 150 && lr > lg + 60, "**左半是那个红色**");
      check(rb > 150 && rb > rr + 60 && rg > 80, "**右半是那个蓝色**");
      check(lr != rr || lg != rg || lb != rb,
            "**左右两半不同**（不是整张解成单色）");

      memset(g_canvas, 0, sizeof(g_canvas));
      req.jpeg_scratch = nullptr;
      req.jpeg_scratch_bytes = 0;
      meme_show_result_t res2;
      const meme_show_status_t st2 = meme_render_show(&R, &req, &res2);
      check(st2 == MEME_SHOW_ERR_ALL_UNDECODABLE,
            "**没给中间缓冲时 PNG 也如实报【全部解不开】**");
      check(count_nonzero() == 0, "画布一个像素都没被写");
    }
  }
  }
  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
