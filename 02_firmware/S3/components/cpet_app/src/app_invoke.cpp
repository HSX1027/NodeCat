/**
 * @file app_invoke.cpp
 * @brief T3 → T2 受控调用（纯判定，不执行、不碰硬件）。理由见头文件。
 */
#include "app_invoke.h"
#include "mcp_tool_policy.h"
#include <string.h>

/* ══════════════════════════════════════════════════════════════════════════
 * 白名单表：**这是全项目唯一允许声明"AI 可以调用内建应用的哪些动作"的地方**
 *
 * 三条设计决定，都写在这里而不是散在代码里：
 *
 * ① **逐动作登记**，不写通配。
 *    登记 `("music","play")` 而不是 `("music","*")` —— 后者等于把整个
 *    播放器 UI 交给 AI，"不得直接改 T2 状态"那条约束就形同虚设。
 *
 * ② **不开放查询类动作**。
 *    表里**没有任何 getter**（如 `current_track`），这是有意的：
 *    用户明确要求"不返回内部状态"。AI 想知道用户在听什么，
 *    应该**问用户**，而不是偷看播放器。
 *
 * ③ **只列已能兑现的动作**。
 *    表里没有"计划中"的动作。（T2 应用本身仍未实现 —— 见
 *    `功能分级与能力框架.md` §2.2；本表是**权限契约**，不是实现。）
 * ══════════════════════════════════════════════════════════════════════════ */
typedef struct {
  const char* app;
  const char* action;
  capability_t need;      /**< 执行它需要哪个能力（`CAP_NONE` = 不需要资源） */
} app_action_t;

static const app_action_t kWhitelist[] = {
  /* 音乐：只给播放控制，**不给查询**，也不给"改播放列表" */
  { "music", "play",     CAP_AUDIO_PLAY },
  /* ⚠️ `pause` 的 `need` 是 `CAP_NONE`，但它**仍然要动播放资源** ——
   *    因为它要把"正在占着播放资源的状态"放掉。
   *    若只写 `CAP_NONE`，`app_invoke_release()` 会直接返回 0、
   *    于是**播放资源永远不释放**：AI 一播，录音就再也拿不到。
   *    所以下面有一个 `resource_capability()` 专门表达"这个动作动哪个资源"，
   *    与"准入需要申请哪个资源"分开 —— 两者对 pause 恰好相反。 */
  { "music", "pause",    CAP_NONE       },
  { "music", "next",     CAP_AUDIO_PLAY },
  { "music", "prev",     CAP_AUDIO_PLAY },

  /* 语音输入：按住说话。录音与播放互斥，由 capability_gate 负责 */
  { "voice", "listen",   CAP_AUDIO_RECORD },

  /* 相册：只给"显示已有内容"，**不给删除/导入**（那会写卡） */
  { "gallery", "show",   CAP_SD_ACCESS },
};
static const int kWhitelistCount = (int)(sizeof(kWhitelist) / sizeof(kWhitelist[0]));

/** 这个动作**触及**哪个资源（用于释放）。
 *
 * 与表里的 `need` 的区别：`need` 是"执行前要不要先申请"，
 * 这里是"它会动到哪个资源"。对 `music.pause` 两者不同 ——
 * 它不需要申请（暂停时不占播放资源），但需要把已申请的放掉。 */
static capability_t resource_capability(const char* app, const char* action) {
  if (app && action && strcmp(app, "music") == 0 && strcmp(action, "pause") == 0) {
    return CAP_AUDIO_PLAY;
  }
  for (int i = 0; i < kWhitelistCount; ++i) {
    if (strcmp(kWhitelist[i].app, app) == 0 && strcmp(kWhitelist[i].action, action) == 0) {
      return kWhitelist[i].need;
    }
  }
  return CAP_NONE;
}

/* ── 已知存在但**明确不给 AI** 的动作 ────────────────────────────────────
 * 与上面那张表成对：凡是"应用有、但 AI 不许调"的，**必须在这里显式登记**，
 * 否则 `app_invoke_check` 会把它报成 `NOT_WHITELISTED` ——
 * 那也没错，但用户会分不清"没开放"和"写错了名字"。
 *
 * 这条与 capability 契约里"豁免表不能是垃圾桶"是同一个思路：
 * **取舍要写成数据，不能靠记忆**。 */
typedef struct { const char* app; const char* action; } app_action_denied_t;
static const app_action_denied_t kDenied[] = {
  { "music",   "set_playlist" },   /* 改播放列表 = 直接改 T2 状态 */
  { "music",   "current_track" },  /* 查询 = 返回内部状态，用户明确不要 */
  { "gallery", "delete" },         /* 删除用户照片 */
  { "gallery", "import" },         /* 任意写入 */
  { "voice",   "transcribe" },     /* 转写在 T2 内部做，不由 AI 触发原始录音 */
};
static const int kDeniedCount = (int)(sizeof(kDenied) / sizeof(kDenied[0]));

/* ── 应用清单 ─────────────────────────────────────────────────────────── */
static const char* const kApps[] = { "music", "voice", "gallery" };
static const int kAppCount = (int)(sizeof(kApps) / sizeof(kApps[0]));

int app_invoke_app_count(void) { return kAppCount; }

const char* app_invoke_app_name(int index) {
  if (index < 0 || index >= kAppCount) return nullptr;
  return kApps[index];
}

static int find_app(const char* app) {
  if (!app) return -1;
  for (int i = 0; i < kAppCount; ++i)
    if (strcmp(kApps[i], app) == 0) return i;
  return -1;
}

int app_invoke_action_count(const char* app) {
  if (find_app(app) < 0) return 0;
  int n = 0;
  for (int i = 0; i < kWhitelistCount; ++i)
    if (strcmp(kWhitelist[i].app, app) == 0) ++n;
  return n;
}

const char* app_invoke_action_name(const char* app, int index) {
  if (find_app(app) < 0 || index < 0) return nullptr;
  int n = 0;
  for (int i = 0; i < kWhitelistCount; ++i) {
    if (strcmp(kWhitelist[i].app, app) != 0) continue;
    if (n == index) return kWhitelist[i].action;
    ++n;
  }
  return nullptr;
}

int app_invoke_check(const char* app, const char* action, app_invoke_verdict_t* out) {
  if (out) {
    out->ok = 0; out->code = APP_INVOKE_DENIED_BAD_ARG;
    out->need = CAP_NONE; out->reason = "bad argument";
  }
  if (!app || !app[0] || !action || !action[0]) return 0;

  if (find_app(app) < 0) {
    if (out) { out->code = APP_INVOKE_DENIED_NO_SUCH_APP; out->reason = "no such built-in app"; }
    return 0;
  }

  /* 先查"明确不给 AI"表：这样"没开放"与"写错名字"能区分开。 */
  for (int i = 0; i < kDeniedCount; ++i) {
    if (strcmp(kDenied[i].app, app) == 0 && strcmp(kDenied[i].action, action) == 0) {
      if (out) {
        out->code = APP_INVOKE_DENIED_NOT_FOR_AI;
        out->reason = "this action exists but is deliberately not exposed to AI";
      }
      return 0;
    }
  }

  for (int i = 0; i < kWhitelistCount; ++i) {
    if (strcmp(kWhitelist[i].app, app) != 0) continue;
    if (strcmp(kWhitelist[i].action, action) != 0) continue;
    mcp_policy_verdict_t mpv;
    if (!mcp_tool_check_app_invoke(app, action, MCP_CALLER_AI, nullptr, 0, &mpv)) {
      if (out) {
        out->ok = 0;
        out->code = APP_INVOKE_DENIED_NOT_FOR_AI;
        out->need = kWhitelist[i].need;
        out->reason = mpv.reason[0] ? mpv.reason : "denied by mcp_tool_policy";
      }
      return 0;
    }
    if (out) {
      out->ok = 1; out->code = APP_INVOKE_OK;
      out->need = kWhitelist[i].need; out->reason = "ok";
    }
    return 1;
  }

  if (out) {
    out->code = APP_INVOKE_DENIED_NOT_WHITELISTED;
    out->reason = "action is not whitelisted for AI";
  }
  return 0;
}

int app_invoke_admit(resource_arbiter_t* arb, const char* app, const char* action,
                     app_invoke_verdict_t* out) {
  app_invoke_verdict_t v;
  if (!app_invoke_check(app, action, &v)) {
    if (out) *out = v;
    return 0;
  }

  /* 需要的资源统一归 `OWNER_AI_PROGRAM` —— 调用方是 AI 产物。
   * 于是"AI 抢不走基座正在用的播放/录音/卡"由仲裁表自动成立。 */
  if (v.need != CAP_NONE) {
    if (!arb) {
      if (out) { *out = v; out->ok = 0; out->reason = "no arbiter provided"; }
      return 0;
    }
    capability_verdict_t cv;
    if (!capability_acquire(arb, v.need, OWNER_AI_PROGRAM, &cv)) {
      if (out) {
        *out = v;
        out->ok = 0;
        out->reason = cv.reason ? cv.reason : "resource unavailable";
      }
      return 0;
    }
  }

  if (out) *out = v;
  return 1;
}

int app_invoke_release(resource_arbiter_t* arb, const char* app, const char* action) {
  app_invoke_verdict_t v;
  if (!app_invoke_check(app, action, &v)) return 0;
  /* ⚠️ 用 `resource_capability()` 而不是 `v.need`：
   *    `music.pause` 的 need 是 CAP_NONE，但它必须把播放资源放掉。 */
  const capability_t c = resource_capability(app, action);
  if (c == CAP_NONE || !arb) return 0;
  return capability_release(arb, c, OWNER_AI_PROGRAM);
}
