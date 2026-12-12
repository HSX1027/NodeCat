/**
 * @file card_config_reload.cpp
 * @brief 卡上两份配置的载入决策。三个判断与它们的取舍见头文件。
 */
#include "card_config_reload.h"
#include "net_policy_apply.h"
#include <cstdlib>
#include <string.h>

const char* card_cfg_result_name(card_cfg_result_t r) {
  switch (r) {
    case CARD_CFG_APPLIED:          return "applied";
    case CARD_CFG_KEPT_OLD_NET:     return "kept_old_net";
    case CARD_CFG_KEPT_OLD_TRENDS:  return "kept_old_trends";
    case CARD_CFG_ABSENT_FIRST:     return "absent_first";
    case CARD_CFG_NOTHING_PRESENT:  return "nothing_present";
  }
  return "?";
}

/** 把（可能是新解析出来的）白名单摊平成指针数组，用于校验清单里的 URL。
 *
 * ⚠️ 用的是 `st->net`（**刚刚定下来的**那一个），而不是调用方传的 —— 见头文件。 */
static void fill_view(const net_policy_config_t* net, net_policy_view_t* v) {
  (void)net_policy_view_fill(net, v);
}

card_cfg_result_t card_cfg_apply(card_cfg_state_t* st, const card_cfg_input_t* in) {
  if (!st) return CARD_CFG_ABSENT_FIRST;

  const int first_time = (st->loaded == 0);
  const int have_net    = (in && in->net_text    && in->net_len    > 0);
  const int have_trends = (in && in->trends_text && in->trends_len > 0);

  /* net_policy_config_t / net_policy_view_t / trend_manifest_t 合计约 15.5 KB，
   * 放栈上会在 cpet_main -> repl_poll -> RELOAD 链路消耗绝大部分任务栈；
   * 改为作用域 RAII 堆缓冲，保证任意路径不泄漏且不改变"失败维持原状"契约。 */
  struct Scratch {
    net_policy_config_t net_cand;
    net_policy_view_t   view;
    trend_manifest_t    trends_cand;
  };
  struct ScratchGuard {
    Scratch* ptr;
    explicit ScratchGuard() : ptr(static_cast<Scratch*>(std::calloc(1, sizeof(Scratch)))) {}
    ~ScratchGuard() { std::free(ptr); }
    ScratchGuard(const ScratchGuard&) = delete;
    ScratchGuard& operator=(const ScratchGuard&) = delete;
  } scratch;

  /* ── ① 白名单 ────────────────────────────────────────────────────────
   *
   * 🔴 **解析失败 -> 保留旧配置**（不是清空）。
   *    清空会让 `enforce` 变 false ⇒ **边界静默放宽**，
   *    而用户以为自己还开着。安全策略的失败方向必须是"维持原状"。
   *    "你的改动没生效"这件事由返回值 + 调用方的日志说清楚。 */
  int net_replaced = 0;
  if (have_net && scratch.ptr) {
    const net_cfg_status_t ns =
        net_policy_config_parse(in->net_text, (size_t)in->net_len, &scratch.ptr->net_cand);
    if (ns == NET_CFG_OK) {
      st->net = scratch.ptr->net_cand;
      net_replaced = 1;
    } else {
      /* 保留旧的。注意 `net_policy_config_parse` 已经把 `cand` 清零了，
       * 而我们**不**碰 `st->net` —— 这正是"失败即维持原状"。 */
    }
  }

  /* ── ② 清单 ──────────────────────────────────────────────────────────
   *
   * 🔴 **用刚刚定下来的白名单校验清单。**
   *    若本次白名单换新了，清单就按**新的**筛（旧授权不保留）；
   *    若白名单坏了（留旧的），清单就按**旧的**筛。
   *    这样"白名单收紧了而清单还留着旧条目"这条越权路径**结构上不存在**。 */
  int trends_replaced = 0;
  if (have_trends && scratch.ptr) {
    fill_view(&st->net, &scratch.ptr->view);
    const trend_status_t ts = trend_manifest_parse(
        in->trends_text, (size_t)in->trends_len,
        scratch.ptr->view.ptrs, scratch.ptr->view.count, &scratch.ptr->trends_cand);
    if (ts == TREND_OK) {
      st->trends = scratch.ptr->trends_cand;
      trends_replaced = 1;
    }
    /* 失败则保留旧清单（理由同上：失败即维持原状） */
  }

  st->loaded = 1;

  /* ── ③ 结果分类 ─────────────────────────────────────────────────────
   *
   * ⚠️ 首次与重载的"文件不在"**含义不同**：
   *    首次 = 用户没配（正常）；重载 = 用户刚删掉了（要说出来）。 */
  if (!have_net && !have_trends) {
    return first_time ? CARD_CFG_ABSENT_FIRST : CARD_CFG_NOTHING_PRESENT;
  }
  if (!net_replaced) return CARD_CFG_KEPT_OLD_NET;
  if (!trends_replaced) {
    /* 清单本来就没有 vs 清单在但坏了 —— 对调用方而言都要说，
     * 但只有"在却坏了"才是问题。这里用 `have_trends` 区分。 */
    return have_trends ? CARD_CFG_KEPT_OLD_TRENDS : CARD_CFG_APPLIED;
  }
  return CARD_CFG_APPLIED;
}
