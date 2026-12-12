/**
 * @file test_card_config_reload.cpp
 * @brief 卡上两份配置的（重新）载入决策（T50）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * "重新载入"看起来只是再调一次解析。**实际要做三个判断**，
 * 而每个判断选错方向的代价都不对称 —— 这是本组用例的全部内容。
 * ══════════════════════════════════════════════════════════════════════════
 *
 * ① 🔴 **解析失败时：保留旧配置，还是清空？**
 *    * 清空 -> `enforce` 变 false -> **边界静默放宽**（用户以为还开着）；
 *    * 保留旧 -> 用户的修改没生效，但**边界不降级**。
 *    ⇒ 必须**保留旧配置**。安全策略的失败方向是"维持原状"，
 *      绝不是"因为改了所以放开"。
 *    ⚠️ 这一条有一个很隐蔽的变体：**用户改坏一个字符，结果比不改更危险。**
 *      用例专门钉这个。
 *
 * ② 🔴 **`net.json` 变了 -> `trends.json` 必须一起重载。**
 *    清单里的 URL 在解析时按当时的白名单筛过。只换白名单的话，
 *    清单里那些"按旧白名单通过"的 URL 带着**已失效的授权**继续存在 ——
 *    白名单收紧了、而清单还留着旧条目。这是一条**很难发现的越权路径**。
 *
 * ③ **首次与重载的"文件不在"含义不同**：
 *    首次 = 用户没配（正常）；重载 = 用户刚删掉（要明确报出来）。
 */
#include <cstdio>
#include <cstring>
#include <string>

#include "card_config_reload.h"
#include "net_policy_apply.h"
#include "meme_library.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static const char* first_downloadable(void) {
  for (int i = 0; i < meme_library_count(); ++i) {
    const meme_entry_t* e = meme_library_at(i);
    if (e && !e->builtin && e->file) return e->file;
  }
  return nullptr;
}

static std::string net_json(const char* host, bool enforce) {
  std::string s = "{\"enforce\":";
  s += enforce ? "true" : "false";
  s += ",\"allow_hosts\":[\"";
  s += host;
  s += "\"]}";
  return s;
}
static std::string trends_json(const char* path, const char* url) {
  std::string s = "{\"items\":[{\"path\":\"";
  s += path; s += "\",\"url\":\""; s += url; s += "\"}]}";
  return s;
}

struct In { std::string net, trends; };
static card_cfg_result_t apply(card_cfg_state_t* st, const In& in) {
  card_cfg_input_t i;
  i.net_text = in.net.empty() ? nullptr : in.net.c_str();
  i.net_len  = in.net.empty() ? -1 : (int)in.net.size();
  i.trends_text = in.trends.empty() ? nullptr : in.trends.c_str();
  i.trends_len  = in.trends.empty() ? -1 : (int)in.trends.size();
  return card_cfg_apply(st, &i);
}
/** 用 `url_policy` 问一句"现在这份白名单允许这个主机吗" —— 端到端验证。 */
static int allows(const card_cfg_state_t* st, const char* url) {
  net_policy_view_t v;
  net_policy_view_fill(&st->net, &v);
  char host[URL_POLICY_MAX_HOST + 1];
  return url_policy_check(url, v.ptrs, v.count, host, sizeof(host)) == URL_OK;
}

int main() {
  printf("=== 卡上配置的（重新）载入（T50）===\n\n");
  const char* dl = first_downloadable();
  check(dl != nullptr, "索引里存在可下载条目（本组前提）");
  if (!dl) return 1;

  /* ---- 1. 首次载入 ---- */
  printf("[1] 首次载入\n");
  {
    card_cfg_state_t st;
    memset(&st, 0, sizeof(st));
    In in;
    in.net = net_json("cdn.images.io", true);
    in.trends = trends_json(dl, "https://cdn.images.io/a.jpg");
    const card_cfg_result_t r = apply(&st, in);
    printf("       [info] result=%s enabled=%d hosts=%d trends=%d\n",
           card_cfg_result_name(r), st.net.enabled, st.net.host_count, st.trends.count);
    check(r == CARD_CFG_APPLIED, "两份都载入 -> APPLIED");
    check(st.net.enabled == 1 && st.net.host_count == 1, "白名单生效");
    check(st.trends.count == 1, "清单生效");
    check(allows(&st, "https://cdn.images.io/x"), "端到端：该主机被允许");
    check(!allows(&st, "https://other.io/x"), "端到端：别的主机被拒");
    check(st.loaded == 1, "标记为已载入");
  }

  /* ---- 2. 🔴 白名单坏了 -> **保留旧的**（不清空）---- */
  printf("\n[2] 白名单坏了：必须保留旧配置\n");
  {
    card_cfg_state_t st;
    memset(&st, 0, sizeof(st));
    In ok;
    ok.net = net_json("cdn.images.io", true);
    ok.trends = trends_json(dl, "https://cdn.images.io/a.jpg");
    apply(&st, ok);
    check(st.net.enabled == 1, "前提：旧白名单是启用的");

    /* 现在把 net.json 改坏（一个语法错） */
    card_cfg_state_t st2 = st;
    In bad;
    bad.net = "{ \"enforce\": tru";          /* 明显坏了 */
    bad.trends = ok.trends;
    const card_cfg_result_t r = apply(&st2, bad);
    printf("       [info] result=%s enabled=%d hosts=%d\n",
           card_cfg_result_name(r), st2.net.enabled, st2.net.host_count);
    check(r == CARD_CFG_KEPT_OLD_NET, "结果如实报 KEPT_OLD_NET");
    /* 🔴 承重断言 */
    check(st2.net.enabled == 1 && st2.net.host_count == 1,
          "**保留旧白名单（而不是清空）** —— 用户改坏一个字符不该让边界消失");
    check(allows(&st2, "https://cdn.images.io/x"), "旧主机仍然被允许");
    check(!allows(&st2, "https://other.io/x"), "**边界没有放宽**（这正是清空会犯的错）");

    /* 对照组：清空会是什么样 —— 用一份"没配"的新状态说明差别 */
    card_cfg_state_t fresh;
    memset(&fresh, 0, sizeof(fresh));
    In none;
    apply(&fresh, none);
    check(fresh.net.enabled == 0, "对照：没配过时 enabled = 0");
    check(fresh.net.enabled != st2.net.enabled,
          "**\"改坏了\"与\"没配过\"在这条路径上结果不同**（前者保留、后者没有）");
  }

  /* ---- 3. 🔴 白名单收紧了 -> 清单必须按新的筛 ---- */
  printf("\n[3] 白名单收紧后，清单要按新的重筛\n");
  {
    card_cfg_state_t st;
    memset(&st, 0, sizeof(st));
    /* 第一次：白名单允许 cdn.images.io，清单指向它 */
    In a;
    a.net = net_json("cdn.images.io", true);
    a.trends = trends_json(dl, "https://cdn.images.io/a.jpg");
    apply(&st, a);
    check(st.trends.count == 1, "前提：清单有 1 条");

    /* 第二次：白名单换成**别的主机**，清单还是指向 cdn.images.io */
    In b;
    b.net = net_json("library.images.io", true);
    b.trends = a.trends;                              /* 清单文本没变 */
    const card_cfg_result_t r = apply(&st, b);
    printf("       [info] result=%s hosts=%d trends=%d rejects=%d\n",
           card_cfg_result_name(r), st.net.host_count, st.trends.count,
           st.trends.rejects_seen);
    check(st.net.host_count == 1, "白名单换成了新的那一条");
    /* 🔴 承重断言：清单里那条 URL 现在**不在**白名单里了，
     *    所以它必须被丢弃 —— 而不是带着旧授权留下。 */
    check(st.trends.count == 0,
          "**清单条目被丢弃（不再带着已失效的授权）**");
    check(st.trends.rejects_seen == 1, "丢弃被记下（用户能看出清单为什么空）");
    check(trend_manifest_lookup(&st.trends, dl) == nullptr,
          "lookup 取不到那条 URL —— **越权路径不存在**");
  }

  /* ---- 4. 🔴 白名单没变（坏了）时，清单按旧白名单筛 ---- */
  printf("\n[4] 白名单保留旧值时，清单按旧值筛\n");
  {
    card_cfg_state_t st;
    memset(&st, 0, sizeof(st));
    In a;
    a.net = net_json("cdn.images.io", true);
    a.trends = trends_json(dl, "https://cdn.images.io/a.jpg");
    apply(&st, a);
    /* 白名单文本坏掉（保留旧的），清单换成另一个主机 */
    In b;
    b.net = "not json";
    b.trends = trends_json(dl, "https://other.io/b.jpg");
    const card_cfg_result_t r = apply(&st, b);
    printf("       [info] result=%s trends=%d rejects=%d\n",
           card_cfg_result_name(r), st.trends.count, st.trends.rejects_seen);
    check(r == CARD_CFG_KEPT_OLD_NET, "白名单保留旧值");
    /* 旧白名单只允许 cdn.images.io，所以 other.io 那条要被丢 */
    check(st.trends.count == 0,
          "**清单按【刚刚定下来的】白名单筛**（旧白名单里没有 other.io）");
  }

  /* ---- 5. 清单坏了 -> 保留旧清单（白名单照常换）---- */
  printf("\n[5] 清单坏了\n");
  {
    card_cfg_state_t st;
    memset(&st, 0, sizeof(st));
    In a;
    a.net = net_json("cdn.images.io", true);
    a.trends = trends_json(dl, "https://cdn.images.io/a.jpg");
    apply(&st, a);
    check(st.trends.count == 1, "前提：清单有 1 条");

    In b;
    b.net = net_json("cdn.images.io", true);   /* 白名单没变 */
    b.trends = "{ \"items\": [ {\"path\":";    /* 坏了 */
    const card_cfg_result_t r = apply(&st, b);
    check(r == CARD_CFG_KEPT_OLD_TRENDS, "结果报 KEPT_OLD_TRENDS");
    check(st.trends.count == 1, "**保留旧清单**（失败即维持原状）");
    check(trend_manifest_lookup(&st.trends, dl) != nullptr, "旧 URL 仍可查");
  }

  /* ---- 6. 首次 vs 重载："文件不在"含义不同 ---- */
  printf("\n[6] 文件不在\n");
  {
    card_cfg_state_t st;
    memset(&st, 0, sizeof(st));
    In none;
    const card_cfg_result_t r1 = apply(&st, none);
    printf("       [info] 首次空 -> %s\n", card_cfg_result_name(r1));
    check(r1 == CARD_CFG_ABSENT_FIRST,
          "**首次都没配 -> ABSENT_FIRST**（正常，不是问题）");
    check(st.loaded == 1, "仍然标记为已载入");

    const card_cfg_result_t r2 = apply(&st, none);
    printf("       [info] 重载空 -> %s\n", card_cfg_result_name(r2));
    check(r2 == CARD_CFG_NOTHING_PRESENT,
          "**重载时都没有 -> NOTHING_PRESENT**（用户刚删了，要说出来）");
    check(r1 != r2, "**两种\"文件不在\"被区分开**");
  }

  /* ---- 7. 只有一份在 ---- */
  printf("\n[7] 只有一份在\n");
  {
    card_cfg_state_t st;
    memset(&st, 0, sizeof(st));
    In only_net;
    only_net.net = net_json("cdn.images.io", true);
    const card_cfg_result_t r = apply(&st, only_net);
    check(r == CARD_CFG_APPLIED, "只有 net.json 且合法 -> APPLIED");
    check(st.net.enabled == 1 && st.trends.count == 0, "白名单生效、清单为空");

    card_cfg_state_t st2;
    memset(&st2, 0, sizeof(st2));
    In only_trends;
    only_trends.trends = trends_json(dl, "https://cdn.images.io/a.jpg");
    const card_cfg_result_t r2 = apply(&st2, only_trends);
    printf("       [info] 只有 trends.json（白名单为空=不限定）-> %s count=%d\n",
           card_cfg_result_name(r2), st2.trends.count);
    /* 白名单为空 = 不限定主机，所以这条 URL 应当被接受 */
    check(st2.trends.count == 1,
          "**白名单为空（不限定）时清单条目被接受**（默认行为没被误收紧）");
  }

  /* ---- 8. 反复重载幂等 ---- */
  printf("\n[8] 幂等\n");
  {
    card_cfg_state_t st;
    memset(&st, 0, sizeof(st));
    In in;
    in.net = net_json("cdn.images.io", true);
    in.trends = trends_json(dl, "https://cdn.images.io/a.jpg");
    card_cfg_result_t r = CARD_CFG_ABSENT_FIRST;
    for (int i = 0; i < 5; ++i) r = apply(&st, in);
    check(r == CARD_CFG_APPLIED, "反复载入同一份内容仍报 APPLIED");
    check(st.net.host_count == 1 && st.trends.count == 1,
          "**反复载入不累积**（hosts/count 没被叠加）");
  }

  /* ---- 9. 空指针安全 ---- */
  printf("\n[9] 边界\n");
  {
    card_cfg_input_t in;
    memset(&in, 0, sizeof(in));
    check(card_cfg_apply(nullptr, &in) == CARD_CFG_ABSENT_FIRST, "st=nullptr 不崩");
    card_cfg_state_t st;
    memset(&st, 0, sizeof(st));
    (void)card_cfg_apply(&st, nullptr);
    check(true, "in=nullptr 不崩");
    /* len > 0 但 text = nullptr：不能解引用 */
    card_cfg_input_t bad;
    bad.net_text = nullptr; bad.net_len = 10;
    bad.trends_text = nullptr; bad.trends_len = 10;
    card_cfg_state_t st2;
    memset(&st2, 0, sizeof(st2));
    (void)card_cfg_apply(&st2, &bad);
    check(true, "len>0 而 text=nullptr 不崩（按\"没有内容\"处理）");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
