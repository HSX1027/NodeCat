/**
 * @file first_run.c
 * @brief 初次使用引导的决策实现。理由与流程见 `first_run.h`。
 *
 * ⚠️ 本文件**不含任何硬件调用** —— 它只把"已知事实"翻译成"该显示什么"。
 *    这正是它能被宿主逐分支断言的原因。
 *
 * ⚠️ 文案里的 AP 名与地址**与 PICO 侧同源**（这里写死是因为 S3 不该依赖 PICO 头）：
 *    PICO: `PICO_PROV_AP_SSID = "CyberPet-Setup"` · `PICO_PROV_AP_IP = "192.168.4.1"`
 *    ⇒ 若 PICO 改了这两个常量，**这里必须同步**。已在本注释与版本记录登记。
 */
#include "first_run.h"
#include "hspi_protocol.h"   /* HSPI_WIFI_ST_* —— 状态取值只有一处定义 */

const char* first_run_stage_name(first_run_stage_t s) {
  switch (s) {
    case FR_ONBOARD_AP:     return "ONBOARD_AP";
    case FR_CONNECTING:     return "CONNECTING";
    case FR_NEED_API_KEY:   return "NEED_API_KEY";
    case FR_READY:          return "READY";
    case FR_CONNECT_FAILED: return "CONNECT_FAILED";
    case FR_OFFLINE:        return "OFFLINE";
    default:                return "?";
  }
}

first_run_view_t first_run_view(int wifi_state, bool has_api_key, bool ever_online) {
  first_run_view_t v;
  v.stage = FR_ONBOARD_AP;
  v.title = "";
  v.line1 = "";
  v.line2 = "";
  v.line3 = "";
  v.show_ap = false;

  switch (wifi_state) {
    case HSPI_WIFI_ST_ONLINE:
      if (has_api_key) {
        /* ④ 一切就绪 —— 正常界面会接管，这里给一句可显示的问候 */
        v.stage = FR_READY;
        v.title = "READY";
        v.line1 = "Say hello!";
      } else {
        /* ③ 🔴 有网但没 Key —— 真实且常见的中间态。
         *    不单独给一屏的话，用户会看到"已联网"却怎么都聊不上，且**毫无提示**。 */
        v.stage = FR_NEED_API_KEY;
        v.title = "NEED API KEY";
        v.line1 = "Wi-Fi OK, but no API key.";
        v.line2 = "Open the setup page and fill";
        v.line3 = "the LLM API Key, then reboot.";
        v.show_ap = true;
      }
      break;

    case HSPI_WIFI_ST_PROVISIONED:
      /* ② / ⑤ / ⑥ 已配置，未连上 —— 三种子情况要分开，因为排查方向不同 */
      if (ever_online) {
        /* ⑥ 曾连上过又断了 ⇒ 多半是信号/路由器，而不是密码 */
        v.stage = FR_OFFLINE;
        v.title = "OFFLINE";
        v.line1 = "Was online, now lost.";
        v.line2 = "Check signal or router.";
      } else {
        /* ⑤ 配了但从没连上 ⇒ 先怀疑密码。
         *    ⚠️ 关键：**不要再引导他去配网** —— 他已经配过了，
         *    重复配网只会让他以为是配网坏了。 */
        v.stage = FR_CONNECT_FAILED;
        v.title = "CANNOT CONNECT";
        v.line1 = "Wi-Fi saved but not connected.";
        v.line2 = "Check the password, or move";
        v.line3 = "closer to the router.";
      }
      break;

    case HSPI_WIFI_ST_UNPROVISIONED:
    default:
      /* ① 从未配置 —— 给完整的三步指引。
       *    ⚠️ `default` 也落在这里：**未知状态按"没配好"处理是保守的** ——
       *    最多让用户多看一眼配网页；反过来（当成已就绪）会让他对着聊不上的设备发愣。 */
      v.stage = FR_ONBOARD_AP;
      v.title = "WELCOME";
      v.line1 = "1. Phone: connect Wi-Fi";
      v.line2 = "   CyberPet-Setup";
      v.line3 = "2. Open 192.168.4.1";
      v.show_ap = true;
      break;
  }
  return v;
}

bool first_run_blocks_chat(first_run_stage_t s) {
  /* 只有 READY 放行。其余一律拦 —— 包括 NEED_API_KEY：
   * 没 Key 就没法对话，放行只会得到一条网络失败，反而让人以为是网络问题。 */
  return s != FR_READY;
}

/* ══════════════════════════════════════════════════════════════════════════
 * MIG(ML-0311)：装置侧状态机
 * ══════════════════════════════════════════════════════════════════════════ */
struct fr_state_t {
  int   wifi_state;
  bool  ever_online;
  bool  key_present;
  first_run_view_t view;
  first_run_stage_t last_pushed;
  bool  pushed;
};

static struct fr_state_t s_fr = {
  HSPI_WIFI_ST_UNPROVISIONED, false, false,
  { FR_ONBOARD_AP, "", "", "", "", false }, FR_COUNT, false
};

/* 装配快照。**每次重算都要走这里**，不要在别处再拼一个 view ——
 * 两份拼法就一定会有一天不一致，而不一致的表现是"日志说 READY、屏上还在叫配网"。 */
static void fr_rebuild(void) {
  s_fr.view = first_run_view(s_fr.wifi_state, s_fr.key_present, s_fr.ever_online);

  /* 🔴 **有 Key 就是就绪**，不再看遥测。
   *
   * 为什么需要这条优先规则（它不是补充，是修一个真实的死锁）：
   *   `wifi_state` 是**周期性**从网关报上来的（1 s 一次），在配网那一刻
   *   它必然已经过时 —— 用户刚在配网页上填完 SSID/密码/Key，PICO 正在重启进 STA，
   *   这一秒的遥测还是"未配置"。若严格按遥测判，屏上会一直显示"请去配网"，
   *   而设备其实已经配好了 ⇒ **用户被引导去做一件已经做完的事**，
   *   并且会怀疑是自己没填对。
   *
   *   而"手上有 API Key"是**本地直接可查的事实**，不需要等网关：
   *   Key 是配网流程的最后一步，能拿到它就意味着配置确实走完过。
   *   ⇒ 它比遥测更新，应当覆盖遥测。
   *
   * ⚠️ 反向不成立：拿不到 Key 时**不能**因此判"没配好" ——
   *    没配好、配好但没填 Key、配好填了但同步失败，是三种不同的事，
   *    必须留给 `first_run_view()` 按遥测分开。 */
  if (s_fr.key_present) {
    s_fr.view.stage = FR_READY;
    s_fr.view.show_ap = false;
  }
}

void first_run_reset(void) {
  s_fr.wifi_state = HSPI_WIFI_ST_UNPROVISIONED;
  s_fr.ever_online = false;
  s_fr.key_present = false;
  s_fr.pushed = false;
  s_fr.last_pushed = FR_COUNT;
  fr_rebuild();
}

void first_run_note_key(bool has_api_key) {
  /* 只增不减：Key 拿到之后不会自己消失（用户清掉它需要重新配网，
   * 那必然伴随一次重启）。若允许它变回 false，那么一次**读取失败**
   * 就会把已经配好的设备打回"请去配网" —— 而读取失败本来就会发生。 */
  if (has_api_key && !s_fr.key_present) s_fr.key_present = true;
}

void first_run_note_telemetry(int wifi_state) {
  /* `ever_online` 的记忆点在**所有取值**上：它要回答的是"这台设备到底
   * 连上过没有"，而"现在是否连着"是另一个问题。只看瞬时状态时，
   * "刚连上又断了"与"从来没连上"在日志里长得一样。 */
  if (wifi_state == HSPI_WIFI_ST_ONLINE) s_fr.ever_online = true;
  s_fr.wifi_state = wifi_state;
}

const first_run_view_t* first_run_current_view(void) {
  /* 🔴 每次都重算，而不是返回 `s_fr.view` 缓存。
   *
   * 读缓存的想法是"tick 会更新它"，但那给调用方加了一条**看不见的前置条件**：
   * 必须先 tick 过，读到的才是真的。漏了它不会报错 —— 只会拿到开机那一屏
   * （"请去配网"），而调用方无从判断这是"还没配"还是"没人 tick"。
   * 重算是纯函数调用，代价可以忽略；把这条前置条件去掉更值。 */
  fr_rebuild();
  return &s_fr.view;
}
first_run_stage_t first_run_current_stage(void) {
  /* 走同一个入口，避免出现"阶段名对、视图没重算"这种两者不同步的情况。 */
  return first_run_current_view()->stage;
}

bool first_run_chat_allowed(void) {
  /* ⚠️ 这里**重新装配一次**而不是读 `s_fr.view.stage`。
   *    区别在"刚观测到 Key、还没 tick"的那一拍：读缓存会得到旧的
   *    NEED_API_KEY ⇒ 用户填完 Key 立刻说话会被拦一次，而屏上已经写着 READY。
   *    重算是纯函数调用，代价可以忽略；"闸门"和"屏上写的"必须来自同一次计算。 */
  first_run_view_t v = first_run_view(s_fr.wifi_state, s_fr.key_present, s_fr.ever_online);
  if (s_fr.key_present) v.stage = FR_READY;
  return !first_run_blocks_chat(v.stage);
}

bool first_run_tick(uint32_t now_ms, first_run_render_fn render_out, void* user) {
  (void)now_ms;   /* 当前实现**不使用时间**。保留参数是为了将来"引导超时"能加进来
                   * 而不改所有调用点；也为了宿主用例能显式推进时间。 */
  fr_rebuild();

  bool changed = false;
  if (!s_fr.pushed || s_fr.view.stage != s_fr.last_pushed) {
    s_fr.pushed = true;
    s_fr.last_pushed = s_fr.view.stage;
    changed = true;
    if (render_out) render_out(&s_fr.view, user);
  }
  return changed;
}
