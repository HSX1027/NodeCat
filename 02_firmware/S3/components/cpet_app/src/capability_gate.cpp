/**
 * @file capability_gate.cpp
 * @brief 能力 → 资源的绑定与统一准入（纯逻辑）。理由见头文件。
 */
#include "capability_gate.h"

/* ── 绑定表：**这是全项目唯一允许声明"某能力需要某资源"的地方** ──────────
 *
 * 每一条的依据都在网表/硬件事实里，不是推断：
 *   · CAMERA → USB_HOST：相机挂在唯一的 Type-C 口上，且 host 模式会拉死充电；
 *   · CHARGE → CHARGING：与上面成对；
 *   · SD_ACCESS → SD_CARD：SDMMC 一次一个访问者；
 *   · AUDIO_PLAY/RECORD → AUDIO_OUT/IN：全双工未在真机验证前按互斥处理。
 *
 * 注意这里**只写"需要什么"**，不写"和谁冲突" ——
 * 冲突关系归 `resource_arbiter` 的冲突表，避免两处各写一份而漂移。 */
typedef struct { capability_t cap; resource_id_t need; } cap_binding_t;

static const cap_binding_t kBindings[] = {
  { CAP_CAMERA,       RES_USB_HOST  },
  { CAP_CHARGE,       RES_CHARGING  },
  { CAP_SD_ACCESS,    RES_SD_CARD   },
  { CAP_AUDIO_PLAY,   RES_AUDIO_OUT },
  { CAP_AUDIO_RECORD, RES_AUDIO_IN  },
};
static const int kBindingCount = (int)(sizeof(kBindings) / sizeof(kBindings[0]));

resource_id_t capability_needs(capability_t cap) {
  if (cap <= CAP_NONE || cap >= CAP__COUNT) return RES_NONE;
  for (int i = 0; i < kBindingCount; ++i)
    if (kBindings[i].cap == cap) return kBindings[i].need;
  return RES_NONE;
}

const char* capability_name(capability_t cap) {
  switch (cap) {
    case CAP_NONE:         return "none";
    case CAP_CAMERA:       return "camera";
    case CAP_CHARGE:       return "charge";
    case CAP_SD_ACCESS:    return "sd_access";
    case CAP_AUDIO_PLAY:   return "audio_play";
    case CAP_AUDIO_RECORD: return "audio_record";
    default:               return "?";
  }
}

/** 把"谁占着什么"翻译成一句人能懂的话。
 * 用户看到"现在不能拍照"时必须同时知道**为什么** ——
 * 否则他会以为设备坏了（这一条是 `resource_arbiter` 设计时就定下的）。 */
static const char* why(const resource_id_t blocker, const resource_owner_t held_by) {
  if (blocker == RES_CHARGING) return "正在充电：USB 口被充电占用，插相机需先断开充电";
  if (blocker == RES_USB_HOST) return "正在使用 USB 设备：此时无法充电（同一个 Type-C 口）";
  if (blocker == RES_AUDIO_OUT) return "正在播放：录音与播放暂不能同时进行";
  if (blocker == RES_AUDIO_IN)  return "正在录音：此时不能播放";
  if (blocker == RES_SD_CARD) {
    if (held_by == OWNER_AI_PROGRAM) return "存储卡正被一个 AI 程序占用";
    if (held_by == OWNER_BUILTIN_APP) return "存储卡正被一个内建应用占用";
    return "存储卡正在被使用";
  }
  return "所需硬件资源当前不可用";
}

int capability_check(const resource_arbiter_t* a, capability_t cap,
                     capability_verdict_t* out) {
  if (out) {
    out->ok = 0; out->need = RES_NONE; out->blocker = RES_NONE;
    out->held_by = OWNER_NONE; out->reason = "bad argument";
  }
  if (!a) return 0;

  const resource_id_t need = capability_needs(cap);
  if (need == RES_NONE) {
    if (out) { out->ok = 0; out->reason = "unknown capability"; }
    return 0;
  }
  if (out) out->need = need;

  /* ① 自己被谁占着？（同一资源上的别的占用者） */
  const resource_owner_t holder = resource_holder(a, need);
  if (holder != OWNER_NONE) {
    if (out) {
      out->ok = 0; out->blocker = need; out->held_by = holder;
      out->reason = why(need, holder);
    }
    return 0;
  }

  /* ② 跨资源冲突：遍历与 `need` 冲突的资源，看有没有被占。
   *    冲突关系**只从 arbiter 的冲突表读**，这里不重复声明。
   *
   *    规则：冲突对象被占 **且** 本申请**不能**抢占它 ⇒ 挡住。
   *    （可抢占的情形是 `capability_acquire` 里"让路"处理的，
   *      `check` 只回答"现在行不行"，不改状态。） */
  resource_id_t found_blocker = RES_NONE;
  resource_owner_t found_holder = OWNER_NONE;
  {
    struct Find { const resource_arbiter_t* a; resource_id_t blocker; resource_owner_t holder; };
    Find f; f.a = a; f.blocker = RES_NONE; f.holder = OWNER_NONE;
    resource_for_each_conflict(need,
      [](resource_id_t other, int preemptible, void* ctx) -> int {
        Find* q = (Find*)ctx;
        if (preemptible) return 1;                   /* 可以抢占 ⇒ 不算挡住 */
        const resource_owner_t h = resource_holder(q->a, other);
        if (h == OWNER_NONE) return 1;               /* 没人占 ⇒ 不算挡住 */
        q->blocker = other; q->holder = h;
        return 0;                                    /* 找到第一个就停 */
      }, &f);
    found_blocker = f.blocker;
    found_holder = f.holder;
  }

  if (found_blocker != RES_NONE) {
    if (out) {
      out->ok = 0; out->blocker = found_blocker; out->held_by = found_holder;
      out->reason = why(found_blocker, found_holder);
    }
    return 0;
  }

  if (out) { out->ok = 1; out->reason = "ok"; }
  return 1;
}

int capability_acquire(resource_arbiter_t* a, capability_t cap,
                       resource_owner_t owner, capability_verdict_t* out) {
  if (!a) {
    if (out) { out->ok = 0; out->need = RES_NONE; out->blocker = RES_NONE;
               out->held_by = OWNER_NONE; out->reason = "bad argument"; }
    return 0;
  }
  const resource_id_t need = capability_needs(cap);
  if (need == RES_NONE) {
    if (out) { out->ok = 0; out->need = RES_NONE; out->blocker = RES_NONE;
               out->held_by = OWNER_NONE; out->reason = "unknown capability"; }
    return 0;
  }

  /* ── 关于"让路"：**这里刻意不做** ──────────────────────────────────────
   *
   * 我原本在这里写了一段"先 force_release 掉可抢占的既有占用，再申请"。
   * **扰动测试证明它是死代码**：删掉之后 56 项用例**全部照旧通过**。
   * 原因是 `resource_arbiter::resource_acquire()` 内部已经处理了抢占 ——
   * 冲突表里 `preemptible=1` 那条，acquire 会自己把对方放掉并返回
   * `GRANTED_PREEMPT`。
   *
   * ⇒ 抢占只在**一处**发生（arbiter），gate 不再重复一遍。
   *   两处都写，将来改了一处就会出现"到底谁放掉它"的歧义。
   *
   * ⚠️ 顺带一个结论：**"扰动没红"也可能是在告诉你代码多余**，
   *    而不是测试不够。这次是前者 —— 我一开始以为是后者。 */

  /* ── 申请 ─────────────────────────────────────────────────────────── */
  resource_decision_t d;
  const int got = resource_acquire(a, need, owner, &d);
  if (out) {
    out->ok = got;
    out->need = need;
    out->blocker = got ? RES_NONE : (d.blocker != RES_NONE ? d.blocker : need);
    out->held_by = got ? OWNER_NONE : d.held_by;
    out->reason = got ? "ok" : why(out->blocker, out->held_by);
  }
  return got;
}

int capability_release(resource_arbiter_t* a, capability_t cap,
                       resource_owner_t owner) {
  if (!a) return 0;
  const resource_id_t need = capability_needs(cap);
  if (need == RES_NONE) return 0;
  return resource_release(a, need, owner);
}

int capability_release_all(resource_arbiter_t* a, resource_owner_t owner) {
  if (!a) return -1;
  int released = 0;
  for (int r = 0; r < (int)RES__COUNT; ++r) {
    const resource_id_t r2 = (resource_id_t)r;
    if (resource_holder(a, r2) == owner) {
      /* 用 `resource_release`（而不是 force）：**只放这个 owner 自己占的**。
       * 若这里用 force，一次 AI 程序结束会顺手把基座占的卡也放掉 ——
       * 那是"清理"变成了"越权"。 */
      if (resource_release(a, r2, owner)) ++released;
    }
  }
  return released;
}
