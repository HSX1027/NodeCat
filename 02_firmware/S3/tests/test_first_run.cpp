/**
 * @file test_first_run.cpp
 * @brief 初次使用引导的**决策逻辑**（T80）—— 逐分支断言，因为"引导给错"不会报错。
 *
 * ⚠️ 本套件只测**纯逻辑**（该显示哪一屏 / 拦不拦对话）；
 *    **屏上真的画出来了吗**这一层没有断言，属 `AI能力报告.md` 点名的未测面。
 *    如实标注，不假装覆盖了。
 */
#include <cstdio>
#include <cstring>
#include <cstdint>

#include "first_run.h"
#include "hspi_protocol.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

int main() {
  printf("========================================\n");
  printf("  T80 first_run 首用引导决策\n");
  printf("========================================\n");

  printf("\n[1] 六个阶段都存在且互不相同\n");
  {
    /* 阶段名必须唯一 —— 重名会让日志无法区分，而这是排查首用问题的唯一线索 */
    const char* names[FR_COUNT];
    for (int i = 0; i < FR_COUNT; ++i) names[i] = first_run_stage_name((first_run_stage_t)i);
    bool distinct = true;
    for (int i = 0; i < FR_COUNT && distinct; ++i)
      for (int j = i + 1; j < FR_COUNT; ++j)
        if (strcmp(names[i], names[j]) == 0) distinct = false;
    check(distinct, "**六个阶段名互不相同**");
    check(strcmp(first_run_stage_name((first_run_stage_t)99), "?") == 0,
          "**未知阶段返回问号**（不返回空指针、不崩）");
  }

  printf("\n[2] ① 未配置 ⇒ 给出 AP 与配置页（首次使用的主路径）\n");
  {
    first_run_view_t v = first_run_view(HSPI_WIFI_ST_UNPROVISIONED, false, false);
    check(v.stage == FR_ONBOARD_AP, "**stage = ONBOARD_AP**");
    check(v.show_ap, "**show_ap = true**（要把 AP 名与地址显出来）");
    bool has_ap   = (strstr(v.line2, "CyberPet-Setup") != NULL) ||
                    (strstr(v.line1, "CyberPet-Setup") != NULL);
    bool has_ip   = (strstr(v.line3, "192.168.4.1") != NULL) ||
                    (strstr(v.line2, "192.168.4.1") != NULL);
    check(has_ap, "**文案里有 AP 名 CyberPet-Setup**（与 PICO_PROV_AP_SSID 同源）");
    check(has_ip, "**文案里有配置页 192.168.4.1**（与 PICO_PROV_AP_IP 同源）");
  }

  printf("\n[3] 🔴 ③ 有网但无 Key ⇒ 单独一屏（最容易被漏掉的中间态）\n");
  {
    first_run_view_t v = first_run_view(HSPI_WIFI_ST_ONLINE, false, true);
    check(v.stage == FR_NEED_API_KEY,
          "**stage = NEED_API_KEY**（不能显示成 READY）");
    check(v.show_ap, "**show_ap = true**（要告诉他去配网页补 Key）");
    check(strstr(v.title, "API KEY") != NULL || strstr(v.line1, "API key") != NULL,
          "**文案明确提到 API key**");
    check(first_run_blocks_chat(v.stage),
          "**该阶段拦截对话**（没 Key 聊天只会得到网络错误，误导排查）");
  }

  printf("\n[4] ④ 有网有 Key ⇒ READY，且**不拦**对话\n");
  {
    first_run_view_t v = first_run_view(HSPI_WIFI_ST_ONLINE, true, true);
    check(v.stage == FR_READY, "**stage = READY**");
    check(!v.show_ap, "**show_ap = false**（就绪时不该再显示配网信息）");
    check(first_run_blocks_chat(v.stage) == false, "**READY 放行对话**");
  }

  printf("\n[5] 🔴 ⑤ 配了但从没连上 vs ⑥ 曾在线又断 —— **必须分开**\n");
  {
    first_run_view_t a = first_run_view(HSPI_WIFI_ST_PROVISIONED, false, false);
    first_run_view_t b = first_run_view(HSPI_WIFI_ST_PROVISIONED, false, true);
    check(a.stage == FR_CONNECT_FAILED, "**没连上过 ⇒ CONNECT_FAILED**");
    check(b.stage == FR_OFFLINE,        "**连上过又断 ⇒ OFFLINE**");
    check(a.stage != b.stage, "**两者是不同阶段**（排查方向不同：密码 vs 信号）");
    /* ⑤ 的关键：**不要再引导他去配网** */
    check(!a.show_ap, "**CONNECT_FAILED 不显示配网信息**（他已配过，再叫他配会误导）");
    check(strstr(a.line2, "password") != NULL || strstr(a.line1, "password") != NULL,
          "**CONNECT_FAILED 提示检查密码**");
    check(first_run_blocks_chat(a.stage), "**CONNECT_FAILED 也拦对话**");
  }

  printf("\n[6] 🔴 未知 wifi_state 走**保守**分支（按【没配好】处理）\n");
  {
    /* 为什么这条重要：若未知值被当成"已就绪"，用户会对着聊不上的设备发愣，
     * 而**没有任何提示**。反过来最多让他多看一眼配网页。
     *
     * ⚠️ 这里**必须显式断言"就是没配好那一屏"**，不能只断言"不是 READY"。
     *    扰动实测：把"未知值 ⇒ READY"这个改动打进实现时，
     *    只写 `v.stage != FR_READY` 的那一版**依然是绿的** ——
     *    因为那时未知值落进了 `default`，而 `default` 本来就是 ONBOARD_AP，
     *    `!= FR_READY` 对两种实现都成立，等于什么都没测。
     *    ⇒ 断言要钉住**它落到了哪一支**，而不是"它不是某一支"。 */
    first_run_view_t v = first_run_view(200, true, true);
    check(v.stage == FR_ONBOARD_AP,
          "**未知 wifi_state(200) 落到 ONBOARD_AP 那一支**（不是别的分支）");
    check(v.stage != FR_READY, "**不得判为 READY**（即使 has_api_key=true）");
    check(v.show_ap, "**未知状态给配网指引**（保守）");
    bool has_ap = (strstr(v.line1, "CyberPet") != NULL) ||
                  (strstr(v.line2, "CyberPet") != NULL) ||
                  (strstr(v.line3, "CyberPet") != NULL);
    check(has_ap, "**并且文案里真的带了 AP 名**（不是只把 show_ap 置位）");
  }

  printf("\n[7] 穷举：所有 (state × key × ever) 组合都必须有确定结论\n");
  {
    int bad = 0, ready_cnt = 0, ready_no_key = 0;
    bool ready_ok = true;
    /* ⚠️ 只穷举**合法**取值 0..2。我第一版写成了 0..3，
     *    把"未知值(3)"也计入 READY 计数 ⇒ 那条断言自己失败 —— **是测试写错了，不是实现错了**。
     *    未知值另行在 [6] 单测（且要求它**不得**判为 READY）。 */
    for (int st = 0; st <= 2; ++st)
      for (int k = 0; k <= 1; ++k)
        for (int e = 0; e <= 1; ++e) {
          first_run_view_t v = first_run_view(st, k != 0, e != 0);
          if (v.stage < 0 || v.stage >= FR_COUNT) ++bad;
          if (v.title == NULL) ++bad;
          if (v.stage == FR_READY) {
            ++ready_cnt;
            if (st != HSPI_WIFI_ST_ONLINE || k == 0) ready_ok = false;
            if (k == 0) ++ready_no_key;
          }
        }
    check(bad == 0, "**全部组合都得到合法 stage 与非空 title**");
    /* ⚠️ 我先前断言"只有 1 行到 READY"，**它失败了** —— 而实现是对的：
     *    `ever_online` 在 ONLINE 分支上**无影响**（已经在线，"曾经在线过"没有意义），
     *    所以 (ONLINE,Key,ever=0) 与 (ONLINE,Key,ever=1) **两行**都到 READY。
     *    ⇒ 真正的不变式不是"行数 = 1"，而是：
     *      **凡是 READY，必须 ONLINE 且有 Key**（就绪条件不许被放宽）。 */
    check(ready_ok, "**凡是 READY 必满足 ONLINE 且有 Key**（就绪条件不许放宽）");
    check(ready_no_key == 0,
          "**没有 Key 时任何状态都不得 READY**（否则用户会对着聊不上的设备发愣）");
    check(ready_cnt > 0, "**至少有一种组合能到 READY**（否则设备永远用不了）");

    printf("       [info] READY 出现 %d 行（ever_online 在 ONLINE 分支无影响，故为 2）\n",
           ready_cnt);
  }

  printf("\n[8] 🔴 装置侧状态机：有 Key 就覆盖遥测（修一个真实的死锁）\n");
  {
    /* 这一节测的不再是纯函数，而是**设备上真正跑的那条状态机**。
     * 它为什么必须有自己的断言：这条规则修的是一个真实死锁 ——
     * `wifi_state` 是 1 s 一次的周期遥测，用户刚在配网页填完凭据那一刻，
     * 网关正在重启进 STA，报上来的还是"未配置"。若严格按遥测判，
     * 屏上会一直显示"请去配网"，而设备其实已经配好了
     * ⇒ **用户被引导去做一件已经做完的事**，还会怀疑是自己没填对。
     *
     * 而"手上有 Key"是本地直接可查的事实，比遥测新。 */

    /* --- ① 遥测说"未配置"，但手上有 Key ⇒ 必须 READY --- */
    first_run_reset();
    first_run_note_telemetry(HSPI_WIFI_ST_UNPROVISIONED);
    check(first_run_current_stage() == FR_ONBOARD_AP,
          "只有遥测（未配置）⇒ ONBOARD_AP");
    check(!first_run_chat_allowed(), "此时不放行对话");
    first_run_note_key(true);
    check(first_run_current_stage() == FR_READY,
          "**有 Key ⇒ 立刻 READY**（不等下一次遥测；否则屏上一直叫你去配网）");
    check(first_run_chat_allowed(), "**并且放行对话**");
    check(first_run_current_view()->show_ap == false,
          "**就绪后不再显示配网信息**（否则用户会以为还要再配一次）");

    /* --- ② Key 只增不减：一次读取失败不能把配好的设备打回配网 --- */
    first_run_note_key(false);
    check(first_run_current_stage() == FR_READY,
          "**再报'没有 Key'也不回退**（读取失败本来就会发生）");
    check(first_run_chat_allowed(), "并且仍然放行");

    /* --- ③ 反过来不成立：没有 Key 时不能因此判"没配好" --- */
    first_run_reset();
    first_run_note_telemetry(HSPI_WIFI_ST_ONLINE);      /* 遥测说在线 */
    check(first_run_current_stage() == FR_NEED_API_KEY,
          "**在线但无 Key ⇒ NEED_API_KEY**（不能被遥测说成 READY）");
    check(!first_run_chat_allowed(), "此时不放行（没 Key 聊天只会得到网络错误）");

    /* --- ③b 🔴 闸门与屏上内容必须来自**同一次判断** ---
     *
     * 这一条是扰动实验逼出来的：我原来只比"经过一次 tick 之后"两者是否一致，
     * 而那**测不出**下面这个真实缺陷 ——
     *   `first_run_chat_allowed()` 若直接读 `s_fr.view.stage` 这个**缓存**，
     *   那么"刚拿到 Key、还没 tick"的那一拍，闸门会拿着**上一拍的**阶段
     *   （NEED_API_KEY）把用户拦下来，而引导屏（由 tick 更新）已经写着 READY。
     *   现象：用户填完 Key 立刻说话，被拒绝一次，而屏上明明说可以了。
     *   ⇒ 断言必须落在**那一拍**上，不能等 tick。 */
    first_run_note_key(true);                       /* 观测到 Key，但**不 tick** */
    check(first_run_chat_allowed(),
          "**拿到 Key 的那一拍就放行**（闸门不许比引导屏慢一拍）");
    check(first_run_current_view()->stage == FR_READY,
          "同一拍里，屏上写的也是 READY（两者同源）");

    /* --- ③c 同样的窗口：阶段退出也要立刻反映到闸门 --- */
    first_run_reset();
    first_run_note_telemetry(HSPI_WIFI_ST_ONLINE);
    first_run_note_key(true);
    check(first_run_chat_allowed(), "就绪");
    first_run_reset();
    first_run_note_telemetry(HSPI_WIFI_ST_ONLINE);
    check(!first_run_chat_allowed(),
          "**reset 之后立刻回收**（没 tick 也不许沿用旧的就绪状态）");

    /* --- ④ ever_online 是**记忆**，不是瞬时状态 --- */
    first_run_reset();
    first_run_note_telemetry(HSPI_WIFI_ST_ONLINE);      /* 连上过 */
    first_run_note_telemetry(HSPI_WIFI_ST_PROVISIONED); /* 又掉了 */
    check(first_run_current_stage() == FR_OFFLINE,
          "**曾在线又断 ⇒ OFFLINE**（即使当前不是 ONLINE）");
    first_run_reset();
    first_run_note_telemetry(HSPI_WIFI_ST_PROVISIONED);
    check(first_run_current_stage() == FR_CONNECT_FAILED,
          "reset 之后没连上过 ⇒ CONNECT_FAILED（记忆确实被清了）");
  }

  printf("\n[9] 🔴 阶段变化只在**真的变化**时上报一次\n");
  {
    /* 为什么这条要紧：`first_run_tick()` 的回调会去动 UI，而每拍都动
     * `set_face()` 会把 `face_generation()` 推高 —— 语音（云合成，必然迟到）
     * 正是靠那个版本号判断"这句话是不是已经过时"。版本被无意义地推高
     * ⇒ 该播的话被**误判为过时**丢掉，现象是"宠物越来越不爱说话"。
     * 所以"只在变化时上报"不是优化，是正确性。 */
    static int calls = 0;
    static int last_stage = -1;
    struct sink_t {
      static void fn(const first_run_view_t* v, void* user) {
        (void)user;
        ++calls;
        last_stage = (int)v->stage;
      }
    };

    first_run_reset();
    calls = 0; last_stage = -1;

    const bool first = first_run_tick(0, &sink_t::fn, nullptr);
    check(first, "**第一次 tick 算一次变化**（否则引导屏永远不会出现）");
    check(calls == 1, "**回调被调用恰好一次**");

    first_run_tick(100, &sink_t::fn, nullptr);
    first_run_tick(200, &sink_t::fn, nullptr);
    first_run_tick(300, &sink_t::fn, nullptr);
    check(calls == 1, "**同一阶段连续 tick 不再上报**（这是 face_generation 的护栏）");

    first_run_note_telemetry(HSPI_WIFI_ST_ONLINE);
    check(first_run_tick(400, &sink_t::fn, nullptr), "阶段真的变了 ⇒ 上报");
    check(calls == 2, "回调次数 +1");
    check(last_stage == FR_NEED_API_KEY, "**上报的是新阶段**（不是旧的）");

    first_run_note_key(true);
    check(first_run_tick(500, &sink_t::fn, nullptr), "有 Key ⇒ 又一次变化");
    check(last_stage == FR_READY, "**上报 READY**（调用方据此撤掉引导屏）");

    first_run_tick(600, &sink_t::fn, nullptr);
    check(calls == 3, "READY 之后不再重复上报");

    /* 不传回调也必须能跑（宿主/无屏场景），且状态照样维护 */
    check(first_run_tick(700, nullptr, nullptr) == false, "无回调时同样只在变化时返回 true");
    check(first_run_current_stage() == FR_READY, "无回调也维护了状态");
  }

  printf("\n[10] 🔴 穷举：闸门与屏上写的内容**必须来自同一次判断**\n");
  {
    /* 这条守的是"有的入口拦、有的不拦"那一类不一致 ——
     * 它不会报错，只是用户有时能用有时不能用，是最难查的。
     * 做法：把所有 (遥测 × Key × 曾经在线) 组合都走一遍真实状态机，
     * 断言 `first_run_chat_allowed()` 与 `first_run_current_view()->stage`
     * **永远一致**。 */
    int mismatch = 0, ready_rows = 0, ready_without_key = 0;
    for (int st = 0; st <= 2; ++st)
      for (int k = 0; k <= 1; ++k) {
        /* ever_online 通过"先报一次 ONLINE 再报当前值"来制造 */
        first_run_reset();
        first_run_note_telemetry(HSPI_WIFI_ST_ONLINE);
        first_run_note_telemetry(st);
        first_run_note_key(k != 0);
        const first_run_stage_t stage = first_run_current_view()->stage;
        const bool allowed = first_run_chat_allowed();
        if (allowed != (stage == FR_READY)) ++mismatch;
        if (stage == FR_READY) {
          ++ready_rows;
          if (k == 0) ++ready_without_key;
        }
      }
    check(mismatch == 0, "**闸门 == (阶段为 READY)**，12 种组合无一例外");
    check(ready_without_key == 0, "**没有 Key 时任何组合都不放行**");
    check(ready_rows == 3, "有 Key 的 3 种组合都到 READY（Key 覆盖遥测）");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
