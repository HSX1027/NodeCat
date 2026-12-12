/**
 * @file test_app_invoke.cpp
 * @brief T3 → T2 受控调用的单元测试（纯逻辑）。
 *
 * 用户对这件事定了四条约束，本文件**逐条把它们变成断言** ——
 * 因为"写在文档里"和"代码真的这么做"是两件事，本项目已经为此付过代价：
 *
 *   > **可以，但需显式授权 + 白名单**；粒度是**动作**而不是应用；
 *   > **不返回内部状态**；**不得直接改 T2 的状态**。
 *
 * 对应关系：
 *   §2 白名单精确匹配 · §3 粒度是动作（没有通配）· §4 不返回内部状态
 *   §5 只能请求不能篡改 · §6 资源经 capability_gate · §7 拒绝理由可区分
 */
#include <cstdio>
#include <cstring>
#include "app_invoke.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static resource_arbiter_t A;
static app_invoke_verdict_t V;

int main() {
  printf("=== app_invoke 单元测试 ===\n\n");

  /* ---- 1. 清单可枚举（但不含任何状态） ---- */
  printf("[1] 应用与动作清单\n");
  {
    check(app_invoke_app_count() == 3, "登记了 3 个内建应用");
    check(strcmp(app_invoke_app_name(0), "music") == 0, "第 0 个是 music");
    check(app_invoke_app_name(-1) == nullptr, "越界索引 -> nullptr");
    check(app_invoke_app_name(99) == nullptr, "越界索引 -> nullptr");
    check(app_invoke_action_count("music") == 4, "music 导出 4 个动作");
    check(app_invoke_action_count("nope") == 0, "未知应用 -> 0 个动作");
    check(strcmp(app_invoke_action_name("music", 0), "play") == 0, "music 动作 0 = play");
    check(app_invoke_action_name("music", 99) == nullptr, "动作越界 -> nullptr");
  }

  /* ---- 2. 白名单是**精确匹配** ---- */
  printf("\n[2] 白名单精确匹配\n");
  {
    check(app_invoke_check("music", "play", &V) == 1, "music.play 允许");
    check(V.ok == 1 && V.code == APP_INVOKE_OK, "结论 = OK");
    check(V.need == CAP_AUDIO_PLAY, "并且指出需要 AUDIO_PLAY");

    check(app_invoke_check("music", "pause", &V) == 1, "music.pause 允许");
    check(V.need == CAP_NONE, "pause 不需要**申请**资源（它要放掉）");

    check(app_invoke_check("voice", "listen", &V) == 1, "voice.listen 允许");
    check(V.need == CAP_AUDIO_RECORD, "需要 AUDIO_RECORD");

    check(app_invoke_check("gallery", "show", &V) == 1, "gallery.show 允许");
    check(V.need == CAP_SD_ACCESS, "需要 SD_ACCESS");

    /* 大小写敏感 —— "Play" 不是 "play" */
    check(app_invoke_check("music", "Play", &V) == 0, "**大小写敏感**：Play 被拒");
    check(V.code == APP_INVOKE_DENIED_NOT_WHITELISTED, "原因 = 未列入白名单");
  }

  /* ---- 3. 🔴 粒度是**动作**，不是应用 ---- */
  printf("\n[3] 粒度是动作（不是应用）\n");
  {
    /* 若粒度是应用，那么"登记了 music"就意味着 music 的**任何**动作都放行。
     * 这条断言证明不是：同一个应用里，有的动作放行、有的被拒。 */
    check(app_invoke_check("music", "play", &V) == 1, "同一个应用里 play 放行");
    check(app_invoke_check("music", "stop_everything", &V) == 0,
          "**同一个应用里未登记的动作被拒**（证明粒度是动作，不是应用）");

    /* 通配符不能被当成"全部放行"。
     * ⚠️ 注意这两条的**理由码**：`*` 之所以被拒，是因为代码里**根本没有
     *    "处理通配符"这条路径** —— 它只是一个没被登记的名字。
     *    所以断言必须是 `NOT_WHITELISTED`（"没登记"），而不是笼统的"被拒"。
     *    我第一版只断言"== 0"，结果扰动测试**没能变红**：
     *    即便有人给 `find_app` 加上 `"*"` 特判放行，那条断言也照样过。
     *    锚定**具体理由码**才能真的守住"没有通配语义"。 */
    check(app_invoke_check("music", "*", &V) == 0, "**`*` 不是通配符**，被拒");
    check(V.code == APP_INVOKE_DENIED_NOT_WHITELISTED,
          "而且理由是'**没登记**'（证明代码里没有通配语义）");
    check(app_invoke_check("*", "play", &V) == 0, "`*` 作应用名同样被拒");
    check(V.code == APP_INVOKE_DENIED_NO_SUCH_APP,
          "应用名的 `*` 理由是'**没有这个应用**'（同样没有通配语义）");
    check(app_invoke_action_count("music") == 4,
          "music 的导出动作数是**具体数字**，不是'全部'");
  }

  /* ---- 4. 🔴 **不返回内部状态**（这条靠"接口根本不存在"来保证） ---- */
  printf("\n[4] 不返回内部状态\n");
  {
    /* 用户明确要求不返回内部状态。实现方式是：**表里没有任何查询类动作**。
     * 所以这里断言的是"查询类动作被**明确拒绝**"，而不是"暂时没实现"。 */
    check(app_invoke_check("music", "current_track", &V) == 0,
          "music.current_track 被拒");
    check(V.code == APP_INVOKE_DENIED_NOT_FOR_AI,
          "原因 = **明确不给 AI**（不是'没开放'，也不是'写错名字'）");

    check(app_invoke_check("music", "get_state", &V) == 0, "get_state 被拒");
    check(app_invoke_check("music", "status", &V) == 0, "status 被拒");
    check(app_invoke_check("voice", "transcribe", &V) == 0,
          "voice.transcribe 被拒（转写在 T2 内部做）");

    /* 反过来：**接口层面**也没有任何 getter。
     * 头文件里只有 check/admit/release 与"列名字" —— 列名字给 UI 用，
     * 不暴露"用户正在听什么"。这条用"调用清单之外的名字一律被拒"来体现。 */
    const char* probes[] = { "now_playing", "current", "volume", "query" };
    int all_denied = 1;
    for (size_t i = 0; i < sizeof(probes) / sizeof(probes[0]); ++i)
      if (app_invoke_check("music", probes[i], &V) != 0) all_denied = 0;
    check(all_denied, "4 个典型查询名**全部**被拒（表里没有 getter）");
  }

  /* ---- 5. 只能请求、不能篡改 ---- */
  printf("\n[5] 只能请求，不能篡改\n");
  {
    check(app_invoke_check("music", "set_playlist", &V) == 0,
          "music.set_playlist 被拒（改播放列表 = 直接改 T2 状态）");
    check(V.code == APP_INVOKE_DENIED_NOT_FOR_AI, "原因 = 明确不给 AI");
    check(app_invoke_check("gallery", "delete", &V) == 0, "gallery.delete 被拒");
    check(app_invoke_check("gallery", "import", &V) == 0, "gallery.import 被拒（任意写入）");

    /* 三个"明确不给"的动作，理由码必须是 NOT_FOR_AI 而不是 NOT_WHITELISTED ——
     * 否则用户分不清"没开放"与"名字写错"。 */
    const char* notfor[] = { "set_playlist", "delete", "import", "transcribe" };
    const char* apps[]    = { "music",        "gallery","gallery", "voice" };
    int all_marked = 1;
    for (size_t i = 0; i < sizeof(notfor) / sizeof(notfor[0]); ++i) {
      app_invoke_check(apps[i], notfor[i], &V);
      if (V.code != APP_INVOKE_DENIED_NOT_FOR_AI) all_marked = 0;
    }
    check(all_marked, "所有'明确不给 AI'的动作都标记为 NOT_FOR_AI（可区分）");
  }

  /* ---- 6. 资源经 capability_gate（含"AI 抢不走基座"） ---- */
  printf("\n[6] 资源准入\n");
  {
    /* 6a: 卡空 -> 受理并占用 */
    resource_arbiter_init(&A);
    check(app_invoke_admit(&A, "music", "play", &V) == 1, "卡空时 music.play 受理");
    check(resource_holder(&A, RES_AUDIO_OUT) == OWNER_AI_PROGRAM,
          "**播放资源已归 AI 程序**");
    check(app_invoke_release(&A, "music", "play") == 1, "释放成功");
    check(resource_free(&A, RES_AUDIO_OUT), "资源已空闲");

    /* 6b: 🔴 pause 必须能放掉播放资源（否则 AI 一播，录音永远拿不到） */
    resource_arbiter_init(&A);
    app_invoke_admit(&A, "music", "play", &V);
    check(resource_holder(&A, RES_AUDIO_OUT) == OWNER_AI_PROGRAM, "先占住播放");
    check(app_invoke_release(&A, "music", "pause") == 1,
          "**`pause` 能释放播放资源**（它的 need 是 CAP_NONE，但必须放掉）");
    check(resource_free(&A, RES_AUDIO_OUT), "播放资源确实空闲了");

    /* 6c: 基座正在录音 -> AI 抢不走 */
    resource_arbiter_init(&A);
    capability_verdict_t cv;
    capability_acquire(&A, CAP_AUDIO_RECORD, OWNER_BASE, &cv);
    check(app_invoke_admit(&A, "music", "play", &V) == 0,
          "**基座在录音时，AI 的 music.play 被拒**（音频互斥）");
    check(resource_holder(&A, RES_AUDIO_IN) == OWNER_BASE,
          "基座的录音**没有被抢走**");
    check(V.reason && V.reason[0], "并给出了理由");

    /* 6d: 白名单都没过时，**根本不去碰资源** */
    resource_arbiter_init(&A);
    check(app_invoke_admit(&A, "music", "current_track", &V) == 0, "未授权动作被拒");
    check(resource_free(&A, RES_AUDIO_OUT) && resource_free(&A, RES_AUDIO_IN),
          "**没有占用任何资源**（判定在申请之前）");

    /* 6e: 不需要资源的动作，传 nullptr 仲裁器也能受理 */
    check(app_invoke_admit(nullptr, "music", "pause", &V) == 1,
          "不需要资源的动作，无仲裁器也可受理");
    /* 需要资源的动作，没有仲裁器 -> 拒绝（而不是假装成功） */
    check(app_invoke_admit(nullptr, "music", "play", &V) == 0,
          "**需要资源但没给仲裁器 -> 拒绝**（不假装成功）");
    check(app_invoke_admit(nullptr, "nope", "play", &V) == 0, "未知应用 -> 拒绝");
  }

  /* ---- 7. 拒绝理由可区分 ---- */
  printf("\n[7] 拒绝理由的区分度\n");
  {
    resource_arbiter_init(&A);
    /* 三个不同的失败，必须有三个不同的码 —— 否则用户不知道该改什么 */
    app_invoke_check("nosuch", "play", &V);
    const app_invoke_code_t c1 = V.code;
    app_invoke_check("music", "current_track", &V);
    const app_invoke_code_t c2 = V.code;
    app_invoke_check("music", "nonexistent", &V);
    const app_invoke_code_t c3 = V.code;
    printf("       [info] 未知应用=%d · 明确不给=%d · 未列入=%d\n",
           (int)c1, (int)c2, (int)c3);
    check(c1 == APP_INVOKE_DENIED_NO_SUCH_APP, "未知应用 -> NO_SUCH_APP");
    check(c2 == APP_INVOKE_DENIED_NOT_FOR_AI, "明确不给 -> NOT_FOR_AI");
    check(c3 == APP_INVOKE_DENIED_NOT_WHITELISTED, "未列入 -> NOT_WHITELISTED");
    check(c1 != c2 && c2 != c3 && c1 != c3, "**三个码互不相同**（可区分）");
  }

  /* ---- 8. 稳健性与边界 ---- */
  printf("\n[8] 稳健性\n");
  {
    resource_arbiter_init(&A);
    check(app_invoke_check(nullptr, "play", &V) == 0, "app=nullptr -> 0");
    check(app_invoke_check("music", nullptr, &V) == 0, "action=nullptr -> 0");
    check(app_invoke_check("", "play", &V) == 0, "app=\"\" -> 0");
    check(app_invoke_check("music", "", &V) == 0, "action=\"\" -> 0");
    check(V.code == APP_INVOKE_DENIED_BAD_ARG, "空参数 -> BAD_ARG");
    check(app_invoke_check("music", "play", nullptr) == 1, "out=nullptr 可用");
    check(app_invoke_admit(&A, nullptr, nullptr, &V) == 0, "admit 空参数 -> 0");
    check(app_invoke_release(&A, "music", "play") == 0, "没占有时 release -> 0");
    check(app_invoke_release(nullptr, "music", "play") == 0, "release 无仲裁器 -> 0");
    check(app_invoke_release(&A, "bogus", "x") == 0, "release 未授权 -> 0");
    check(app_invoke_action_count(nullptr) == 0, "action_count(nullptr) -> 0");
    check(app_invoke_action_name(nullptr, 0) == nullptr, "action_name(nullptr) -> nullptr");
  }

  /* ---- 9. 🔴 表自身的完整性（防止"表里有、其实没有"或反之） ----
   * 与本项目既有的"断言两份表的关系"一致：不写死清单，而是交叉校验。 */
  printf("\n[9] 表自身的完整性\n");
  {
    /* 9a: 每个应用**至少**有一个可调用动作 —— 否则登记它没有意义 */
    int empty_apps = 0;
    for (int i = 0; i < app_invoke_app_count(); ++i) {
      const char* a = app_invoke_app_name(i);
      if (app_invoke_action_count(a) == 0) {
        ++empty_apps;
        printf("      [diag] 应用 %s 没有任何可调用动作\n", a);
      }
    }
    check(empty_apps == 0, "每个登记的应用都至少有一个可调用动作");

    /* 9b: 枚举出来的每个 (app, action) **都必须真的能通过 check** ——
     * 防"列在清单里但 check 拒绝"这种自相矛盾。 */
    int inconsistent = 0;
    for (int i = 0; i < app_invoke_app_count(); ++i) {
      const char* a = app_invoke_app_name(i);
      for (int j = 0; j < app_invoke_action_count(a); ++j) {
        const char* act = app_invoke_action_name(a, j);
        if (app_invoke_check(a, act, &V) != 1) {
          ++inconsistent;
          printf("      [diag] 清单里有 %s.%s 但 check 拒绝\n", a, act);
        }
      }
    }
    check(inconsistent == 0, "**枚举出的每个动作都真的被 check 放行**（表自洽）");

    /* 9c: 反向 —— 枚举出的动作数之和 == 白名单条目数（没有漏枚举的） */
    int total = 0;
    for (int i = 0; i < app_invoke_app_count(); ++i)
      total += app_invoke_action_count(app_invoke_app_name(i));
    check(total == 6, "白名单共 6 条且全部可枚举（当前 4+1+1）");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
