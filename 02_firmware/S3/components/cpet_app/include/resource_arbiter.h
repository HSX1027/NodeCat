#ifndef RESOURCE_ARBITER_H
#define RESOURCE_ARBITER_H

/**
 * @file resource_arbiter.h
 * @brief **硬件冲突的集中裁决**：谁现在能占用什么，不能占用的原因是什么。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么必须集中（这一节是全部理由）
 * ══════════════════════════════════════════════════════════════════════════
 * 本项目已多次印证一条规律：**同一条判据写在第 N 处，第 N+1 处必然忘**
 * （见架构文档 §四之一：连续 8 次"能力在、而没人调用/没人喂"）。
 * 硬件冲突正是这种判据，而且它的**依据在网表里，不在代码里**：
 *
 *   · `USB_HOST_MODE=1` 会拉死 TP4056 的 `CE` ⇒ **进 host 就断充**；
 *   · 而整板**只有一个 Type-C 口**，它同时是数据口与充电口；
 *   · `USB_HOST_MODE` 的信号还在 **PICO 的 IO7**，S3 侧是经 HSPI 转发的
 *     ⇒ 判断天然跨芯片，更不可能只靠某一侧的局部 `if`。
 *
 * 结论（这也是用户那个"边充边拍"需求做不到的原因，是**电路事实**不是软件限制）：
 * 任何"我要用相机/我要充电/我要读卡/我要录音"的地方，
 * **都必须来问这里**，而不是自己写 `if`。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 设计要点
 * ══════════════════════════════════════════════════════════════════════════
 *   · **返回原因**，不只返回成败 —— 用户看到"现在不能拍照"时，
 *     界面该能说出"因为正在充电"，否则他会以为是坏了。
 *   · **独占型资源**（卡、音频）只允许一个持有者；**冲突型**（host/充电）
 *     允许共存检查 + 可抢占。
 *   · 本模块**无状态时钟、无 HAL 调用**，纯逻辑 ⇒ 宿主机可逐条断言，
 *     并且可以穷举"申请顺序"来验证不会漏判。
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 需要仲裁的硬件资源。 */
typedef enum {
  RES_NONE = 0,
  RES_USB_HOST,    /**< S3 做 USB host（接相机/外设）。与 RES_CHARGING 硬互斥 */
  RES_CHARGING,    /**< 充电（TP4056 工作）。被 RES_USB_HOST 抢占 */
  RES_SD_CARD,     /**< TF 卡访问，独占 */
  RES_AUDIO_IN,    /**< 麦克风采集（ES7210/I2S），独占 */
  RES_AUDIO_OUT,   /**< 音频播放（I2S 输出）。全双工未验证前与 AUDIO_IN 互斥 */
  RES__COUNT
} resource_id_t;

/** 占用者标识：谁在申请。用枚举而不是指针，便于日志与断言。 */
typedef enum {
  OWNER_NONE = 0,
  OWNER_AI_PROGRAM,   /**< AI 自编程产物（T3） */
  OWNER_BUILTIN_APP,  /**< 内建应用（T2） */
  OWNER_BASE,         /**< 基座自身（开机动画、配网、自检…） */
  OWNER__COUNT
} resource_owner_t;

/** 裁决结果。 */
typedef enum {
  RES_ACQ_GRANTED = 0,     /**< 拿到 */
  RES_ACQ_GRANTED_PREEMPT, /**< 拿到，且**抢占了**别的占用者 */
  RES_ACQ_DENIED_HELD,     /**< 被同一资源上已有的占用者挡住 */
  RES_ACQ_DENIED_CONFLICT, /**< 与另一个**不同**资源冲突（且对方不可抢占） */
  RES_ACQ_BAD_ARG          /**< 参数非法 */
} resource_acquire_result_t;

/** 一次裁决的结论。`reason` 是给用户/日志看的一句话。 */
typedef struct {
  resource_acquire_result_t result;
  resource_id_t blocker;      /**< 挡住它的那个资源（DENIED_CONFLICT 时有意义） */
  resource_owner_t held_by;   /**< 挡住它的是谁（DENIED_HELD / PREEMPT 时有意义） */
  const char* reason;
} resource_decision_t;

/**
 * @brief **硬件探测回调**（可选）：该资源是不是正被**硬件自身**占着。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么必须有它（MIG(ML-0299)：一个实测缺口）
 * ══════════════════════════════════════════════════════════════════════════
 * 到 v0.8.38，仲裁器只会因为**软件显式 `resource_acquire()`** 才知道资源被占。
 * 而 `RES_CHARGING` 的现实是：**板子可能真的在充电，而没有任何软件申请过它** ——
 * 因为充电是插上 USB 之后**硬件自动**发生的。
 *
 * 实测：`HardwareHal::charging_status()` 在整个工程里**零调用者**。
 * 于是"用 USB 主机模式就不能充电"这条保护，在真机上**是瞎的**：
 * 它只知道"没人申请过充电"，不知道"现在正在充电"。
 *
 * ⇒ 需要一条**从硬件读状态**的路，让仲裁器把"硬件占着"也算成占用。
 *
 * ⚠️ 语义要点：探到的占用者记作 `OWNER_BASE`（基座/硬件），
 *    并且**不可被抢占** —— 软件没有权力"抢走"正在进行的充电；
 *    想用 USB 主机就只能等，或者由用户显式决定。
 *
 * @param r     资源
 * @param user  调用方上下文（本回调自己解释）
 * @return 1 = 硬件正占着；0 = 没有
 */
typedef int (*resource_probe_fn)(resource_id_t r, void* user);

/** 仲裁器状态：每个资源记一个当前占用者 + 一个可选的硬件探测器。 */
typedef struct {
  resource_owner_t holder[RES__COUNT];
  /** MIG(ML-0299)：可选；nullptr = 只按软件占用判断（既有行为不变）。 */
  resource_probe_fn probe;
  void* probe_user;
} resource_arbiter_t;

void resource_arbiter_init(resource_arbiter_t* a);

/**
 * @brief 装上硬件探测器。传 nullptr 卸载。
 *
 * ⚠️ 与"资源持有表"**并列**而不是合并：探测器是**只读查询**，
 *    不会写入 `holder[]` —— 否则一次探测就把瞬时状态固化成了软件占用，
 *    插拔 USB 之后还得有人来清。**只读查询不能有副作用。**
 */
void resource_arbiter_set_probe(resource_arbiter_t* a, resource_probe_fn fn, void* user);

/** 该资源是否被**硬件**占着（没装探测器时恒为 0）。 */
int resource_hw_held(const resource_arbiter_t* a, resource_id_t r);

/** 该资源现在被谁占着（没人占返回 OWNER_NONE）。 */
resource_owner_t resource_holder(const resource_arbiter_t* a, resource_id_t r);

/** 该资源是否空闲。 */
int resource_free(const resource_arbiter_t* a, resource_id_t r);

/**
 * @brief 申请一个资源。
 *
 * @param a        仲裁器
 * @param r        要申请的资源
 * @param owner    谁在申请
 * @param out      结论（可传 nullptr）
 * @return 1 = 拿到了（含抢占成功）；0 = 没拿到
 */
int resource_acquire(resource_arbiter_t* a, resource_id_t r,
                     resource_owner_t owner, resource_decision_t* out);

/**
 * @brief 释放一个资源。**只有持有者本人能释放** —— 防止 A 把 B 的东西关掉。
 * @return 1 = 释放成功；0 = 本来就不是它占的 / 参数非法
 */
int resource_release(resource_arbiter_t* a, resource_id_t r, resource_owner_t owner);

/**
 * @brief 强制释放（基座特权：用户显式关掉相机/断开外设时用）。
 * @return 1 = 确实释放了；0 = 本来就空闲
 */
int resource_force_release(resource_arbiter_t* a, resource_id_t r);

/** 该资源与哪些资源冲突（遍历回调；返回 1 = 继续遍历）。 */
void resource_for_each_conflict(resource_id_t r,
                                int (*cb)(resource_id_t other, int preemptible, void* ctx),
                                void* ctx);

/** 人类可读的名字。 */
const char* resource_name(resource_id_t r);
const char* resource_owner_name(resource_owner_t o);

#ifdef __cplusplus
}
#endif

#endif /* RESOURCE_ARBITER_H */
