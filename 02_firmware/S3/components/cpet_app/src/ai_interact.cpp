/**
 * @file ai_interact.cpp
 * @brief 需求澄清阶段的实现。理由与边界见 `ai_interact.h`。
 *
 * ⚠️ 本文件**不含任何硬件调用、不发网络请求** —— 它只决定"现在该说哪一句"。
 *    这正是它能被宿主逐分支断言的原因。
 */
#include "ai_interact.h"

#include <string.h>
#include <stdio.h>

/* ── 给模型的指令（**不是**给用户看的文案）────────────────────────────────
 * 三段各有明确的任务，避免"边问边写"这种最糟的混合体： */
static const char* kDirectiveAsk =
    "【澄清阶段 · 只提问，不许输出程序】"
    "用户的需求通常缺少几个**会改变程序行为**的关键点。请只提出最多 3 个问题，"
    "每个问题都应当是：①用户不用懂技术也能回答；②答案会真的改变程序怎么写；"
    "③在本设备能力范围内。"
    "若某个点你打算用默认值代替，**不要问**它 —— 留到复述阶段写出来。"
    "禁止输出 JSON 程序，禁止输出 {\"unsupported\":true}。"
    "输出格式：每行一个问题，以 \"1. \" \"2. \" \"3. \" 开头。";

static const char* kDirectiveConfirm =
    "【复述阶段 · 只复述，不许输出程序】"
    "把用户的需求用**你自己的话**概括成 1~2 句，然后列出："
    "①你**确定**的（来自用户明确说过的）；②你**按默认值**处理的（并说明默认是什么）；"
    "③**明确不做**的（超出本设备能力或本次范围的部分）。"
    "最后一行问一句：这样可以开始了吗？"
    "禁止输出 JSON 程序，禁止输出 {\"unsupported\":true}。";

static const char* kDirectiveBuild =
    "【实现阶段 · 现在才写程序】"
    "按已经确认的需求输出一份合法 DSL JSON（只输出 JSON，不要解释文字）。"
    "若确认过程中留下的默认值会影响结果，按默认值直接实现。";

static const char* kDirectiveAnswer =
    "【能力说明阶段】用户是在问**设备能做什么**，不是在给需求。"
    "用直白的话回答，并明确说出**做不到**的部分与替代做法。"
    "禁止输出 JSON 程序，禁止输出 {\"unsupported\":true}。";

/* ══════════════════════════════════════════════════════════════════════════
 * 能力边界（**给模型看的真源**）
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 每一条都对应一个**已确认的硬件事实**，不是推测。改动前先查：
 *   · `cpet_pins.h`（引脚）· `hwgraph.py`（硬件图谱）
 *   · `hardware_hal.h`（能力面）
 *
 * ⚠️ "做不到"的部分必须写出来，而且**不写技术名词**：
 *    用户说"原装触控板的手感"时，他关心的是"跟不跟手""有没有双指"，
 *    不是我们用了什么芯片。 */

const char* ai_interact_boundary(void) {
  return
      /* —— 能做到的 —— */
      "能读：触摸坐标 touch_x/touch_y（面板原始值 0~4095）、是否按下 touch_down、"
      "四个按键 key1~key4、以及温度/气压/湿度/陀螺仪/加速度/电量/步数。"
      "能做：灯（设置/闪烁/呼吸）、背光、震动（只有开关，没有强度）、"
      "改屏幕上的文字/表情/页面、控制音乐播放、"
      "以及**蓝牙鼠标/键盘**（移动、左中右键、发按键键码）。"
      "能把东西存进 TF 卡、能在程序里记住变量、能带 wait 的循环长期运行。"
      /* —— 做不到的（全是真的）—— */
      "做不到：①**没有喇叭**——`beep` 实际是震动，任何'发出声音'的需求都只能"
      "经蓝牙耳机出声；②**S3 本身没有任何无线功能**——联网/蓝牙都必须经 PICO，"
      "离线时这些都不可用；③触摸面板**只报单点坐标**，"
      "**没有双指/多指/手势识别**，也没有压感；"
      "④`wait` 不会真的阻塞，只是'记下这段时间在等'，所以"
      "**做不到毫秒级精确的节拍**；⑤屏幕不能播放视频，只能显示文字/表情/贴图。";
}

size_t ai_interact_boundary_len(void) { return strlen(ai_interact_boundary()); }

size_t ai_interact_render_boundary(char* buf, size_t cap) {
  const char* s = ai_interact_boundary();
  const size_t need = strlen(s);
  if (!buf || cap == 0) return need;
  const size_t n = (need < cap - 1) ? need : cap - 1;
  memcpy(buf, s, n);
  buf[n] = 0;
  return need;
}

/* ── 判定用的关键词 ─────────────────────────────────────────────────────── */

/* 明确的肯定。**刻意不含"嗯""哦""还行""行"** —— 见头文件里那条记账。
 *
 * 🔴 为什么连单字"行"都不能收：实测 "还行" 里就含 "行"，
 *    于是**含糊的敷衍被当成了确认**（这一条是本套件自己抓到的）。
 *    单字判定的问题在于它太容易被别的词包含 ——
 *    "不行""哪行""行不行"里都有"行"。
 * ⇒ 只收**至少两个字、且不会被否定词包含**的说法。 */
static const char* kYes[] = {
  "可以", "好", "就这样", "开始", "没错", "确认", "同意",
  "没问题", "ok", "OK", "yes", "继续", "就按这个",
  "这样就行", "开吧", "动手吧",
};

/* 否定词：出现就**不算确认**（"不行""不好""不对"）。 */
static const char* kNo[] = {
  "不行", "不好", "不对", "不要", "别", "no", "NO", "等等", "还是",
};

/* 能力边界问题（元问题，不是需求）。 */
static const char* kCapQ[] = {
  "能做什么", "能不能", "可不可以", "支持吗", "支持什么", "有什么功能",
  "能做到", "做不到", "有没有", "可以吗", "能吗", "行不行",
};

static bool contains_any(const char* text, const char* const* table, size_t n) {
  if (!text) return false;
  for (size_t i = 0; i < n; ++i) {
    if (table[i] && table[i][0] && strstr(text, table[i])) return true;
  }
  return false;
}

bool ai_interact_is_confirm(const char* text) {
  if (!text || !text[0]) return false;
  /* 有否定词就不算确认 —— "不行""不好""先等等"都不是点头。 */
  if (contains_any(text, kNo, sizeof(kNo) / sizeof(kNo[0]))) return false;
  return contains_any(text, kYes, sizeof(kYes) / sizeof(kYes[0]));
}

bool ai_interact_is_capability_question(const char* text) {
  if (!text || !text[0]) return false;
  /* ⚠️ 顺序重要：一个**明确确认**的句子即使含"可以"也不该被当成问句。
   *    但"可以吗？"这种既含"可以"又是问句的，归 ANSWER 更安全
   *    （先答清楚再往下走，比把疑问当确认好）。 */
  const bool q = contains_any(text, kCapQ, sizeof(kCapQ) / sizeof(kCapQ[0]));
  const bool has_qmark = strchr(text, '?') != nullptr || strstr(text, "？") != nullptr;
  return q || (has_qmark && strstr(text, "能") != nullptr);
}

void ai_interact_reset(ai_interact_t* st) {
  if (!st) return;
  st->turn = 0;
  st->questions_asked = 0;
  st->confirmed = false;
}

void ai_interact_note_questions(ai_interact_t* st, int n) {
  if (!st) return;
  if (n > 0) st->questions_asked += n;
}

void ai_interact_note_answer(ai_interact_t* st, bool answered) {
  if (!st) return;
  /* ⚠️ 没答上来就**不推进轮次** —— 用户没答（或答非所问）不该消耗他
   *    宝贵的澄清次数；下一次仍然问同一批问题。 */
  if (!answered) return;
  /* 只有**推进了轮次**，`next()` 才知道"该从提问切到复述了"。
   * 这里**不置 confirmed** —— "回答追问"不等于"确认复述"。 */
  ++st->turn;
}

void ai_interact_confirm(ai_interact_t* st) {
  if (!st) return;
  st->confirmed = true;
}

static void set_line(ai_interact_out_t* out, const char* s) {
  if (!s) { out->screen_line[0] = 0; return; }
  size_t n = strlen(s);
  if (n > AI_LINE_MAX - 1) n = AI_LINE_MAX - 1;
  memcpy(out->screen_line, s, n);
  out->screen_line[n] = 0;
}

ai_interact_out_t ai_interact_next(ai_interact_t* st, const char* user_text) {
  ai_interact_out_t out;
  memset(&out, 0, sizeof(out));
  out.reply = AI_REPLY_ASK;
  out.directive = kDirectiveAsk;
  out.can_ask_more = true;

  if (!st) {
    /* 没有状态可谈 —— 直接进实现，不装作能澄清。
     * （这类"空参数"分支必须也能走通，否则调用方一次疏忽就死锁。） */
    out.reply = AI_REPLY_BUILD;
    out.directive = kDirectiveBuild;
    out.can_ask_more = false;
    set_line(&out, "");
    return out;
  }

  /* ① 用户已确认 ⇒ 直接去做，**不再问**。点头了还问就是骚扰。 */
  if (st->confirmed) {
    out.reply = AI_REPLY_BUILD;
    out.directive = kDirectiveBuild;
    out.can_ask_more = false;
    set_line(&out, "");
    return out;
  }

  const bool is_cap = ai_interact_is_capability_question(user_text);
  const bool is_yes = ai_interact_is_confirm(user_text);

  /* ② 能力边界问题：先答，**不消耗澄清轮次**（他是在确认边界，不是给需求）。 */
  if (is_cap && !is_yes) {
    out.reply = AI_REPLY_ANSWER;
    out.directive = kDirectiveAnswer;
    out.can_ask_more = true;   /* 答完还要回到澄清 */
    set_line(&out, "");
    return out;
  }

  ++st->turn;

  /* ③ 轮次用完 ⇒ **强制**往下做，并把"按默认值处理"写进指令。
   *    理由：一个永远问不完的 AI 比一个猜错的 AI 更让人恼火。 */
  if (st->turn > AI_MAX_TURNS) {
    out.reply = AI_REPLY_BUILD;
    out.directive =
        "【实现阶段 · 澄清轮次已用完，按已确认的部分实现】"
        "把还没确认的点按下述默认处理，并在程序的可显示文字里说明："
        "默认 = 最保守、最容易改的那一档。"
        "按已确认的需求输出一份合法 DSL JSON（只输出 JSON，不要解释文字）。";
    out.can_ask_more = false;
    set_line(&out, "按默认做，之后可改");
    return out;
  }

  /* ④ 还没问过 ⇒ 先问，别急着写。
   *
   * 🔴 判据是 `questions_asked == 0`，**不是** `turn == 1`。
   *    我第一版用 turn 判，于是"用户回答完第一轮"（turn 已经是 2）
   *    就直接跳到复述 —— 而他只答了一轮问题，AI 还没机会问第二轮。
   *    ⇒ 该问的没问，等于把澄清做成了走过场。 */
  if (st->questions_asked == 0) {
    out.reply = AI_REPLY_ASK;
    out.directive = kDirectiveAsk;
    out.can_ask_more = true;
    set_line(&out, "先确认几点需求");
    return out;
  }

  /* ⑤ 问过但还没确认 ⇒ 复述，等点头。
   *    🔴 这一步是**唯一**能在写代码之前发现"理解偏了"的环节：
   *    用户说"触控板"，模型可能理解成"绝对定位（点哪跳哪）"，
   *    而真实意图是"相对移动"。两种写法**都能跑通、都不报错**。 */
  out.reply = AI_REPLY_CONFIRM;
  out.directive = kDirectiveConfirm;
  out.can_ask_more = st->turn < AI_MAX_TURNS;
  set_line(&out, "我理解对了吗？");
  return out;
}
