#ifndef PROACTIVE_ENGINE_H
#define PROACTIVE_ENGINE_H

/**
 * @file proactive_engine.h
 * @brief **机械触发器 → 仲裁 → 主动行为提案**：让 pet 有"自己想做点什么"的能力。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 设计立场（这是本节最重要的部分）
 * ══════════════════════════════════════════════════════════════════════════
 * 用户的原话是："ai 必须要有主动互动的意识，而不是只回答问题响应需求，
 * 因此需要设置一个**机械 trigger**（可以是传感器数值变化，某个特定时刻，
 * 音频触发，或者其他的来源，但是必须**高频**）触发白日梦、自言自语或向用户
 * 发起聊天等。"
 *
 * 关键在"**机械**"二字：触发**不由 AI 判断**。
 *   · 若让 AI 自己决定"现在要不要主动说话"，那它就成了一个有自己时钟的进程，
 *     而 AI 的实际形态是**一问一答的请求**——它没有"现在"。
 *   · 所以"现在"必须来自**设备**：一个计数器、一次传感器跳变、一段音频能量。
 *     这些是纯机械事件，不涉及任何语义判断。
 *
 * 因此本模块**不含任何模型调用**，只有：
 *
 *     机械条件是否成立 ──→ 该不该提案 ──→ 提案哪一种（白日梦/自言自语/找用户聊）
 *
 * AI 只在**拿到提案之后**才被调用，且由它自由决定说什么、怎么说。
 * 这样"主动性"是**结构性的**（设备保证它会时不时想点事），
 * 而不是"提示词里拜托模型主动一点"（那种做法不可靠）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 高频触发 + **不许烦人** 是同一件事的两面
 * ══════════════════════════════════════════════════════════════════════════
 * 触发必须高频（否则"主动性"形同虚设），但**提案**必须低频（否则用户会烦）。
 * 这两个要求把模块切成两层，**不要合并**：
 *
 *   ① **高频层**：每个 tick（20~100ms）+ 每个传感器/音频事件都"喂"进来，
 *      记录候选触发。这一层**几乎总是产生候选** —— 这是设计的意图。
 *   ② **仲裁层**：候选不等于提案。只有通过全部闸门才向上抛一个提案。
 *
 * 所以本模块同时输出 `suppressed` 计数（被闸门压掉的候选数）。
 * 那个数字**很大是正常的**，它正是"高频触发没有变成高频骚扰"的证据。
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 机械触发来源。全部与语义无关 —— 它们只说明"设备上发生了什么"。 */
typedef enum {
  PRO_TRIG_NONE = 0,
  PRO_TRIG_HEARTBEAT,     /**< 周期心跳（最基础、最可靠的高频源） */
  PRO_TRIG_IDLE,          /**< 静置/闲置：用户很久没互动 */
  PRO_TRIG_SENSOR_DELTA,  /**< 传感器数值发生有意义的变化（温/压/湿/姿态） */
  PRO_TRIG_AUDIO,         /**< 音频能量越过基线（"那边有动静"） */
  PRO_TRIG_CLOCK,         /**< 特定时刻（整点、清晨、深夜） */
  PRO_TRIG_BOOT,          /**< 刚开机/刚唤醒 */
  PRO_TRIG_CHARGE,        /**< 充电状态变化（插上/拔下） */
  PRO_TRIG__COUNT
} proactive_trigger_t;

/** 提案种类 —— 这是交给 AI 的"题目"，不是台词。 */
typedef enum {
  PRO_ACT_NONE = 0,
  PRO_ACT_DAYDREAM,    /**< 白日梦：不打扰用户，内部活动（可不出声、不显示） */
  PRO_ACT_SELF_TALK,   /**< 自言自语：出声或显示，但不要求用户回应 */
  PRO_ACT_REACH_OUT    /**< 主动找用户聊：需要用户注意（最"重"的一种） */
} proactive_action_t;

/** 喂给引擎的设备状态。字段都是"机械量"，没有语义。 */
typedef struct {
  uint32_t now_ms;          /**< 单调毫秒 */
  uint32_t local_minute;    /**< 本地时间：一天中的第几分钟 0..1439（用于静音时段/整点） */
  uint32_t idle_ms;         /**< 距上次用户互动已经多久 */
  int32_t  sensor_delta;    /**< 本 tick 传感器变化量的**绝对值**（任一维度取最大） */
  int32_t  audio_level;     /**< 当前音频能量（任意单位，与基线同量纲） */
  int32_t  audio_baseline;  /**< 环境音频基线（滑动平均） */
  int32_t  battery_pct;     /**< 0..100 */
  uint8_t  charging;        /**< 1 = 充电中 */
  uint8_t  user_present;    /**< 1 = 感知到用户在场（触摸/按键/声音/最近互动） */
  uint8_t  in_conversation; /**< 1 = 正在对话中 —— 此时**绝不**主动插话 */
} proactive_input_t;

/** 仲裁参数。全部可调，且都集中在**一处**，便于真机调参。 */
typedef struct {
  uint32_t min_gap_ms;         /**< 两次主动行为之间的最小间隔（防烦人） */
  uint32_t daily_max;          /**< 每天主动行为的次数上限（0 = 不限） */
  uint32_t reach_out_min_idle_ms; /**< 静置多久才允许"找用户聊"（最重的动作门槛最高） */
  uint32_t heartbeat_period_ms;   /**< 心跳触发的周期 */
  uint32_t boot_grace_ms;      /**< 开机后的静默期（给开机动画/配网让路） */
  uint32_t quiet_start_min;    /**< 静音时段起（含），一天中的分钟数 */
  uint32_t quiet_end_min;      /**< 静音时段止（不含）；跨越午夜时 start > end */
  int32_t  audio_trigger_margin;  /**< 音频需高出基线多少才算"有动静" */
  int32_t  sensor_trigger_delta;  /**< 传感器变化多少才算"有意义" */
} proactive_config_t;

/** 引擎状态。调用方持有，不要手工改字段。 */
typedef struct {
  uint32_t last_fire_ms;      /**< 上次真正提案的时刻 */
  uint32_t fired_today;       /**< 今天已提案次数 */
  uint32_t day_index;         /**< 当前"第几天"，跨天时清零计数 */
  uint32_t last_heartbeat_ms; /**< 上次心跳触发的时刻 */
  uint32_t quiet_runs;        /**< 连续因静音时段被压掉的次数（观测用） */
} proactive_state_t;

/** 一次评估的结果。 */
typedef struct {
  proactive_action_t action;    /**< PRO_ACT_NONE = 这次不提案 */
  proactive_trigger_t trigger;  /**< 触发来源（action != NONE 时有效） */
  uint32_t suppressed_total;    /**< 历史累计被压掉的候选数（观测用） */
  const char* reason;           /**< 为什么是这个结论（给日志/调试，英文短标识） */
} proactive_decision_t;

/** 默认参数。数值取"不至于烦人但确实会主动"的量级。 */
proactive_config_t proactive_config_default(void);

void proactive_reset(proactive_state_t* st, uint32_t now_ms);

/**
 * @brief 评估一次。**每个 tick 都可以调**（这就是"高频"的落点）。
 *
 * @param st    引擎状态
 * @param cfg   参数
 * @param in    当前设备状态
 * @param out   结论；`action == PRO_ACT_NONE` 表示这次不提案
 * @return 1 = 本次产生了提案（调用方应当去叫 AI）；0 = 不提案
 *
 * ⚠️ 无论是否提案，`out->suppressed_total` 都会被更新 —— 它记的是
 *    "**高频触发里有多少被闸门挡下来了**"。这个数字大是**设计意图**，
 *    不是异常；它正是"高频不扰民"的度量。
 */
int proactive_evaluate(proactive_state_t* st, const proactive_config_t* cfg,
                       const proactive_input_t* in, proactive_decision_t* out);

/** 用户互动了 —— 重置静置计时（由调用方维护 idle_ms，这里提供语义入口）。 */
void proactive_note_interaction(proactive_state_t* st, uint32_t now_ms);

const char* proactive_trigger_name(proactive_trigger_t t);
const char* proactive_action_name(proactive_action_t a);

/** 在静音时段内？跨越午夜（start > end）也正确。 */
int proactive_in_quiet_hours(const proactive_config_t* cfg, uint32_t local_minute);

#ifdef __cplusplus
}
#endif

#endif /* PROACTIVE_ENGINE_H */
