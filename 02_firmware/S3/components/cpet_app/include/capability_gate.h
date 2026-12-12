#ifndef CAPABILITY_GATE_H
#define CAPABILITY_GATE_H

/**
 * @file capability_gate.h
 * @brief **能力 → 所需资源**的绑定与统一准入：让"能不能做这件事"只有一个答案来源。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 它补的是什么（以及为什么必须有）
 * ══════════════════════════════════════════════════════════════════════════
 * `resource_arbiter`（v0.8.24）已经把**冲突关系**集中了，
 * 但它**一个调用点都没有**（实测 `resource_arbiter` 引用数 = 0）。
 * 而冲突的**依据**还在网表里：
 *
 *   · `USB_HOST_MODE=1` 拉死 TP4056 的 `CE` ⇒ **进 host 就断充**；
 *   · 整板只有一个 Type-C 口，数据与充电共用；
 *   · 信号还在 **PICO IO7**，S3 侧经 HSPI 转发。
 *
 * 现状是：`hal_usb_host_mode()` 直接转发 HSPI，**没有任何前置检查** ——
 * 也就是说，"用了相机就不能充电"这件事**没有任何代码知道**。
 * 用户会遇到"插着相机怎么充不进电"，而设备不会给出任何解释。
 *
 * 本模块补的是中间那一层：**能力**（"我要用相机"）→ **资源**（`USB_HOST`）。
 * 调用方只问一次 `capability_check()`，理由是**同一句话**：
 * 不这样做，冲突判据就会在 N 个调用点各抄一份，而第 N+1 处必然忘
 * （本项目已连续 11 次印证这个规律）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 分层（不要合并）
 * ══════════════════════════════════════════════════════════════════════════
 *   `resource_arbiter`  —— **谁占着什么**，冲突对是什么（纯状态机）
 *   `capability_gate`   —— **想做这件事需要什么**，以及给用户的理由（本模块）
 *   `hal_bridge`        —— 真正去动硬件（调用方）
 *
 * 本模块**不碰硬件、不持有时钟**，纯逻辑 ⇒ 宿主机可逐条断言。
 */

#include <stdint.h>
#include "resource_arbiter.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 需要准入判断的能力。**只列真的需要资源的** ——
 * 点灯/蜂鸣/显示/振动/传感器 这些不需要仲裁，不该出现在这里
 * （否则这张表会变成"所有能力清单"，反而没人看）。 */
typedef enum {
  CAP_NONE = 0,
  CAP_CAMERA,        /**< 用相机 / USB 外设 ⇒ 需要 USB_HOST（与充电互斥） */
  CAP_CHARGE,        /**< 充电 ⇒ 需要 CHARGING */
  CAP_SD_ACCESS,     /**< 读写 TF 卡 ⇒ 需要 SD_CARD */
  CAP_AUDIO_PLAY,    /**< 播放 ⇒ 需要 AUDIO_OUT */
  CAP_AUDIO_RECORD,  /**< 录音 ⇒ 需要 AUDIO_IN */
  CAP__COUNT
} capability_t;

/** 准入结论。 */
typedef struct {
  int ok;                     /**< 1 = 可以做；0 = 现在不行 */
  resource_id_t need;         /**< 需要哪个资源 */
  resource_id_t blocker;      /**< 被哪个资源挡住（ok=0 时有效） */
  resource_owner_t held_by;   /**< 被谁占着（ok=0 且是"被占"时有效） */
  const char* reason;         /**< 给用户/日志的一句话；**必须能解释"为什么"** */
} capability_verdict_t;

/** 哪个资源是"基座自己持有"的（用于抢占前先让路）。 */
#define CAP_OWNER_BASE OWNER_BASE

/** 该能力需要哪个资源（CAP_NONE 不需要 ⇒ 返回 RES_NONE）。 */
resource_id_t capability_needs(capability_t cap);

/** 人类可读名字。 */
const char* capability_name(capability_t cap);

/**
 * @brief 只**查询**能不能做，不改状态。
 *
 * 给"先看能不能，再决定要不要做"的场景用（例如 UI 上把相机按钮置灰）。
 */
int capability_check(const resource_arbiter_t* a, capability_t cap,
                     capability_verdict_t* out);

/**
 * @brief 申请做某件事：内部做**让路 → 申请**，成功即占用该资源。
 *
 * @param a      仲裁器
 * @param cap    能力
 * @param owner  谁要做（AI 产物 / 内建应用 / 基座）
 * @param out    结论（可传 nullptr）
 * @return 1 = 可以做（资源已归 owner）；0 = 不行（out->reason 说明为什么）
 *
 * ⚠️ "让路"只对**可被本申请抢占**的基座占用生效（例如基座占着充电，
 *    相机上线需要它让出）。基座**不会**被 AI 产物抢走录音/播放 ——
 *    那条冲突声明里 `preemptible=0`，所以会正常返回"被占用"。
 *    这个区别由 `resource_arbiter` 的冲突表决定，**不在这里再写一遍**。
 */
int capability_acquire(resource_arbiter_t* a, capability_t cap,
                       resource_owner_t owner, capability_verdict_t* out);

/** 用完释放。 */
/**
 * @brief 释放 `owner` 名下**所有**已占资源，返回释放了几个（`-1` = 参数非法）。
 *
 * 🔴 **v0.8.65：为什么需要它 —— 一个"永远不释放"的真缺陷。**
 *
 * `app_invoke.cpp` 顶部那段注释自己就写明了这个失败模式：
 *
 *   > `music.pause` 的 need 是 `CAP_NONE`，但它必须把播放资源放掉。
 *   > 若只写 `CAP_NONE`，`app_invoke_release()` 会直接返回 0、
 *   > **于是播放资源永远不释放：AI 一播，录音就再也拿不到。**
 *
 * 为此还专门写了 `resource_capability()` 来区分"申请什么"与"动到哪个"，
 * 并配了用例。**但 `app_invoke_release()` 在固件里从未被调用过** ——
 * 于是那句话**原样成立**：AI 播过之后，`OWNER_AI_PROGRAM` 一直占着
 * `RES_AUDIO_OUT`，`voice.listen` 再也拿不到 `RES_AUDIO_IN`。
 *
 * ⇒ 程序结束时必须把它的资源**全部**收回来，无论它是跑完、崩溃、被中止，
 *   还是被卸载。这是**运行边界的责任**，不该依赖"程序自己记得释放"。
 *
 * ⚠️ 为什么放在这里（而不是让每个动词自己 release）：
 *    AI 程序是**解释执行**的，它可以在任意一条指令处被切片、超预算、崩溃、
 *    或被用户按停 —— 指望它在每条退出路径上都调用 release 是不现实的。
 *    资源属于**这一次运行**，所以由运行的边界统一回收。
 */
int capability_release_all(resource_arbiter_t* a, resource_owner_t owner);
int capability_release(resource_arbiter_t* a, capability_t cap,
                       resource_owner_t owner);

#ifdef __cplusplus
}
#endif

#endif /* CAPABILITY_GATE_H */
