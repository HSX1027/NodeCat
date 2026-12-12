/**
 * @file resource_arbiter.cpp
 * @brief 硬件冲突集中裁决（纯逻辑）。理由见头文件。
 */
#include "resource_arbiter.h"

/* `preemptible` 的含义：**行的 a 能否抢占 b**。
 *   · CHARGING 被 USB_HOST 抢占 = 1（插相机就断充，这是硬件决定的，拦不住）
 *   · USB_HOST **不能**被 CHARGING 抢占 = 0（已经在用 USB 时，充电申请必须被拒）
 *   · 其余为 0（独占资源不允许被悄悄抢走）
 *
 * 🔴 **冲突必须成对声明。** 我第一版只写了 `{USB_HOST, CHARGING, 1}` 这一条，
 *    以为"能抢占"就够了 —— 结果反向（已占 host 再申请充电）**没有规则命中**，
 *    于是两者可以同时被占。穷举 3375 个申请顺序直接抓出 **486 次不变式违例**。
 *    单点用例当时只测了一个方向，所以没发现。
 *    ⇒ 教训：**对称关系必须显式写两遍**；靠"另一条会兜住"一定会漏。 */
typedef struct {
  resource_id_t a, b;
  int preemptible_a_over_b;   /* a 能否抢占 b */
} conflict_rule_t;

static const conflict_rule_t kConflicts[] = {
  { RES_USB_HOST, RES_CHARGING,  1 },   /* 相机上线 -> 断充 */
  { RES_CHARGING, RES_USB_HOST,  0 },   /* host 在用 -> 充电只能等 */
  { RES_AUDIO_IN, RES_AUDIO_OUT, 0 },
  { RES_AUDIO_OUT, RES_AUDIO_IN, 0 },
};

static const int kConflictCount = (int)(sizeof(kConflicts) / sizeof(kConflicts[0]));

/** 查 a 与 b 的冲突规则；返回 1 = 冲突，*out_preempt = a 能否抢占 b。 */
static int find_conflict(resource_id_t a, resource_id_t b, int* out_preempt) {
  for (int i = 0; i < kConflictCount; ++i) {
    if (kConflicts[i].a == a && kConflicts[i].b == b) {
      if (out_preempt) *out_preempt = kConflicts[i].preemptible_a_over_b;
      return 1;
    }
  }
  return 0;
}

static int valid_resource(resource_id_t r) {
  return (r > RES_NONE && r < RES__COUNT);
}

static int valid_owner(resource_owner_t o) {
  return (o > OWNER_NONE && o < OWNER__COUNT);
}

void resource_arbiter_init(resource_arbiter_t* a) {
  if (!a) return;
  for (int i = 0; i < RES__COUNT; ++i) a->holder[i] = OWNER_NONE;
  /* MIG(ML-0299)：探测默认**不装** ⇒ 既有行为逐位不变（本项目的一贯要求）。 */
  a->probe = nullptr;
  a->probe_user = nullptr;
}

void resource_arbiter_set_probe(resource_arbiter_t* a, resource_probe_fn fn, void* user) {
  if (!a) return;
  a->probe = fn;
  a->probe_user = user;
}

int resource_hw_held(const resource_arbiter_t* a, resource_id_t r) {
  if (!a || !a->probe || !valid_resource(r)) return 0;
  return a->probe(r, a->probe_user) ? 1 : 0;
}

resource_owner_t resource_holder(const resource_arbiter_t* a, resource_id_t r) {
  if (!a || !valid_resource(r)) return OWNER_NONE;
  return a->holder[r];
}

int resource_free(const resource_arbiter_t* a, resource_id_t r) {
  /* 🔴 硬件占着也算"不空闲"（MIG(ML-0299)）。漏掉这一条，
   *    `capability_check()` 会对一个**正在充电**的设备说"充电资源空闲"，
   *    于是放行 USB 主机模式 —— 而那会把充电掐掉。 */
  if (resource_hw_held(a, r)) return 0;
  return resource_holder(a, r) == OWNER_NONE;
}

const char* resource_name(resource_id_t r) {
  switch (r) {
    case RES_NONE:      return "none";
    case RES_USB_HOST:  return "usb_host";
    case RES_CHARGING:  return "charging";
    case RES_SD_CARD:   return "sd_card";
    case RES_AUDIO_IN:  return "audio_in";
    case RES_AUDIO_OUT: return "audio_out";
    default:            return "?";
  }
}

const char* resource_owner_name(resource_owner_t o) {
  switch (o) {
    case OWNER_NONE:        return "none";
    case OWNER_AI_PROGRAM:  return "ai_program";
    case OWNER_BUILTIN_APP: return "builtin_app";
    case OWNER_BASE:        return "base";
    default:                return "?";
  }
}

void resource_for_each_conflict(resource_id_t r,
                                int (*cb)(resource_id_t other, int preemptible, void* ctx),
                                void* ctx) {
  if (!cb || !valid_resource(r)) return;
  for (int i = 0; i < kConflictCount; ++i) {
    if (kConflicts[i].a == r) {
      if (!cb(kConflicts[i].b, kConflicts[i].preemptible_a_over_b, ctx)) return;
    }
  }
}

int resource_acquire(resource_arbiter_t* a, resource_id_t r,
                     resource_owner_t owner, resource_decision_t* out) {
  if (out) { out->result = RES_ACQ_BAD_ARG; out->blocker = RES_NONE;
             out->held_by = OWNER_NONE; out->reason = "bad argument"; }
  if (!a || !valid_resource(r) || !valid_owner(owner)) return 0;

  /* ① 同一资源已被同一个占用者持有 ⇒ 幂等成功。
   *    为什么需要：调用方可能重复申请（重试、状态机重启），
   *    报"失败"会让上层以为系统异常。 */
  if (a->holder[r] == owner) {
    if (out) { out->result = RES_ACQ_GRANTED; out->reason = "already held by self"; }
    return 1;
  }

  /* ② 同一资源被别人占着 ⇒ 独占失败（本表里没有"可共享"的资源） */
  if (a->holder[r] != OWNER_NONE) {
    if (out) {
      out->result = RES_ACQ_DENIED_HELD;
      out->held_by = a->holder[r];
      out->reason = "resource is held by another owner";
    }
    return 0;
  }

  /* ②b 🔴 **硬件**正占着 ⇒ 拒绝，且**不可抢占**（MIG(ML-0299)）。
   *     软件没有权力"抢走"正在进行的充电 —— 那是物理事实，不是软件状态。
   *     放在冲突检查之前：被硬件占着是最直接的原因，比"与某资源冲突"更贴近
   *     用户看到的现象（"我正在充电"）。
   *     ⚠️ 只**查询**，不写 holder[] —— 只读查询不产生副作用。 */
  if (resource_hw_held(a, r)) {
    if (out) {
      out->result = RES_ACQ_DENIED_HELD;
      out->held_by = OWNER_BASE;
      out->reason = "resource is held by the hardware itself";
    }
    return 0;
  }

  /* ③ 跨资源冲突检查 */
  for (int i = 0; i < kConflictCount; ++i) {
    if (kConflicts[i].a != r) continue;
    const resource_id_t other = kConflicts[i].b;
    const resource_owner_t oh = a->holder[other];
    if (oh == OWNER_NONE) continue;

    if (!kConflicts[i].preemptible_a_over_b) {
      if (out) {
        out->result = RES_ACQ_DENIED_CONFLICT;
        out->blocker = other;
        out->held_by = oh;
        out->reason = "conflicts with another in-use resource";
      }
      return 0;                         /* 不可抢占 ⇒ 直接否 */
    }
    /* 可抢占 ⇒ 记下来，等所有冲突都过关再真正抢占。
     * 为什么不在循环里直接抢：若后面还有一条**不可抢占**的冲突，
     * 提前抢占就会造成"抢了又失败"的状态破坏 —— 那是比失败更糟的结果。 */
  }

  /* ④ 所有冲突都可通过 ⇒ 真正执行抢占 */
  int preempted = 0;
  resource_owner_t victim = OWNER_NONE;
  for (int i = 0; i < kConflictCount; ++i) {
    if (kConflicts[i].a != r) continue;
    const resource_id_t other = kConflicts[i].b;
    if (a->holder[other] != OWNER_NONE && kConflicts[i].preemptible_a_over_b) {
      victim = a->holder[other];
      a->holder[other] = OWNER_NONE;
      preempted = 1;
    }
  }

  a->holder[r] = owner;
  if (out) {
    out->result = preempted ? RES_ACQ_GRANTED_PREEMPT : RES_ACQ_GRANTED;
    out->held_by = preempted ? victim : OWNER_NONE;
    out->reason = preempted ? "granted, preempted a conflicting holder" : "granted";
  }
  return 1;
}

int resource_release(resource_arbiter_t* a, resource_id_t r, resource_owner_t owner) {
  if (!a || !valid_resource(r) || !valid_owner(owner)) return 0;
  if (a->holder[r] != owner) return 0;    /* 只有持有者本人能释放 */
  a->holder[r] = OWNER_NONE;
  return 1;
}

int resource_force_release(resource_arbiter_t* a, resource_id_t r) {
  if (!a || !valid_resource(r)) return 0;
  if (a->holder[r] == OWNER_NONE) return 0;
  a->holder[r] = OWNER_NONE;
  return 1;
}
