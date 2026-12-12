/**
 * @file test_cpet_net_status.cpp
 * @brief 网关联网/耳机状态的**边沿记账**（T72）。纯逻辑，无需替身。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么这一套存在
 * ══════════════════════════════════════════════════════════════════════════
 * 协议里承诺了 `wifi_status` / `ble_status`，而实测**两端各缺一半**：
 * PICO 把两个字段**写死成 0**（而 `pico_net_is_connected()` /
 * `a2dp_source_connected()` 就在同一个文件里被别处用着），
 * S3 **一次都没读过**它们（全工程搜 `wifi_status` 零命中）。
 *
 * ⇒ 用户侧后果很具体：**断网时没有任何地方能看出来** ——
 *    只有等一次 AI 请求超时几十秒后收到一句"网络失败"。
 *
 * 这是本项目反复出现的形状的**又一变体**：不是"实现了没人调"，
 * 而是"**两端各缺一半**" —— 一端发常量，另一端不读。
 * 与 v0.9.6 修的 `a2dp_buf_pct` 完全同源。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 承重的三条（都在头文件里写明了理由，这里逐条断言）
 * ══════════════════════════════════════════════════════════════════════════
 * ① **`changes` 只在真的变化时 +1**。遥测是 1 s 一次；若每报一次都算变化，
 *    这个计数就退化成"运行了几秒"，而它要回答的是
 *    "**断过几次网**" —— 排查网络问题的第一个数字。
 * ② **`ever_online` / `ever_headset` 只增不减**。"这台设备到底有没有连上过"
 *    与"现在是否连着"是**两个问题**；只看瞬时状态时，
 *    "刚连上又断了"与"从来没连上"在日志里长得一样。
 * ③ **初次上报不算变化**。开机第一次 `online=0` 是"从没网到没网"，
 *    不是变化；若算一次，`changes` 初值就是 1 ⇒ 永远多算一次。
 */
#include <cstdio>
#include <cstring>

#include "cpet_net_status.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

int main() {
  printf("========================================\n");
  printf("  T72 网关状态边沿记账\n");
  printf("========================================\n");

  const cpet_net_status_t* st;

  /* ---- 1. 🔴 承重③：初次上报不算变化 ---- */
  printf("\n[1] 初次上报（承重）\n");
  {
    cpet_net_status_reset();
    st = cpet_net_status_get();
    check(st->changes == 0, "复位后 changes = 0");
    check(st->online == 0 && st->headset == 0, "复位后状态为 0");

    cpet_net_status_note(0, 0);          /* 开机第一次：没网、没耳机 */
    st = cpet_net_status_get();
    check(st->changes == 0,
          "**初次上报 online=0 -> changes 仍为 0**（不是 1）");
    check(st->ever_online == 0, "初次没网 -> ever_online = 0");
    check(st->ever_headset == 0, "初次没耳机 -> ever_headset = 0");

    /* 另一个方向：初次就是"已联网" */
    cpet_net_status_reset();
    cpet_net_status_note(1, 1);
    st = cpet_net_status_get();
    check(st->changes == 0, "**初次上报 online=1 -> changes 仍为 0**");
    check(st->online == 1 && st->headset == 1, "状态如实记录");
    check(st->ever_online == 1 && st->ever_headset == 1, "边沿记忆置位");
  }

  /* ---- 2. 🔴 承重①：只有真的变化才计数 ---- */
  printf("\n[2] 只在变化时计数（承重）\n");
  {
    cpet_net_status_reset();
    cpet_net_status_note(0, 0);          /* 初次，changes 保持 0 */

    /* 连续 10 次同样的上报：一次都不该计 */
    for (int i = 0; i < 10; ++i) cpet_net_status_note(0, 0);
    st = cpet_net_status_get();
    check(st->changes == 0,
          "**重复 10 次相同状态 -> changes 仍为 0**（否则它只是秒表）");

    /* 联网：1 次变化 */
    cpet_net_status_note(1, 0);
    st = cpet_net_status_get();
    check(st->changes == 1, "联网 -> changes = 1");
    check(st->online == 1, "online 置位");
    check(st->ever_online == 1, "ever_online 置位");

    /* 再重复：不再计 */
    for (int i = 0; i < 5; ++i) cpet_net_status_note(1, 0);
    check(cpet_net_status_get()->changes == 1, "重复【已联网】不再计数");

    /* 断网：2 次变化 */
    cpet_net_status_note(0, 0);
    st = cpet_net_status_get();
    check(st->changes == 2, "断网 -> changes = 2（**这就是【断过几次网】**）");
    check(st->online == 0, "online 清零");
    check(st->ever_online == 1, "**而 ever_online 保持 1**（曾连上过）");
  }

  /* ---- 3. 🔴 承重②：边沿记忆只增不减 ---- */
  printf("\n[3] 边沿记忆只增不减（承重）\n");
  {
    cpet_net_status_reset();
    cpet_net_status_note(0, 0);

    /* 反复"连上又断"：ever_* 必须一直是 1 */
    for (int cycle = 0; cycle < 5; ++cycle) {
      cpet_net_status_note(1, 1);
      cpet_net_status_note(0, 0);
    }
    st = cpet_net_status_get();
    check(st->ever_online == 1,
          "**反复连上又断 -> ever_online 仍为 1**（回答【到底连上过没有】）");
    check(st->ever_headset == 1, "ever_headset 同样保持 1");
    check(st->online == 0 && st->headset == 0, "而当前状态如实为【未连】");
    /* 5 个来回 = 10 次状态翻转 */
    check(st->changes == 10, "**5 个来回 -> changes = 10**（如实计每一次翻转）");
  }

  /* ---- 4. 两个维度独立计数 ---- */
  printf("\n[4] 两个维度独立\n");
  {
    cpet_net_status_reset();
    cpet_net_status_note(0, 0);
    cpet_net_status_note(0, 1);      /* 只有耳机变了 */
    st = cpet_net_status_get();
    check(st->changes == 1, "只有耳机变化 -> changes = 1");
    check(st->online == 0 && st->headset == 1, "两个维度各自独立");

    cpet_net_status_note(1, 1);      /* 只有网络变了 */
    check(cpet_net_status_get()->changes == 2, "只有网络变化 -> changes = 2");
  }

  /* ---- 5. 非 0/1 输入按"真值"处理 ---- */
  printf("\n[5] 输入规整\n");
  {
    cpet_net_status_reset();
    cpet_net_status_note(0, 0);
    /* PICO 的 ble_status 语义是 0/1/2；只有 2 表示"耳机已连"，
     * 而调用点传的是 `t.ble_status == 2`，所以这里只该看到 0/1。
     * 断言"任意非 0 都归一成 1"，避免出现 headset=2 这种半真状态。 */
    cpet_net_status_note(7, 2);
    st = cpet_net_status_get();
    check(st->online == 1, "**非 0 的网络值归一成 1**（不是原样 7）");
    check(st->headset == 1, "**非 0 的耳机值归一成 1**（不是原样 2）");
    check(st->changes == 1, "一次变化");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
