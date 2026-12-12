/**
 * @file initiative.cpp
 * @brief 提案 → AI 请求。取舍见头文件。
 */
#include "initiative.h"
#include <string.h>
#include <stdio.h>

const char* initiative_period_name(uint32_t local_minute) {
  if (local_minute >= 1440) return "某时";
  const uint32_t h = local_minute / 60;
  if (h < 5)  return "深夜";
  if (h < 8)  return "清晨";
  if (h < 12) return "上午";
  if (h < 14) return "中午";
  if (h < 18) return "下午";
  if (h < 22) return "晚上";
  return "深夜";
}

/* 动作 → 给模型的第一句（**说明它此刻被允许做什么**，而不是命令语气）。
 * 写成第二人称的"你在…"，因为系统提示词里它就是那只宠物。 */
static const char* action_clause(proactive_action_t a) {
  switch (a) {
    case PRO_ACT_DAYDREAM: return "你现在有点走神，脑子里冒出一个念头";
    case PRO_ACT_SELF_TALK: return "你现在想说点什么，哪怕没人接话";
    case PRO_ACT_REACH_OUT: return "你想起用户很久没理你了，想主动跟他说句话";
    default: return nullptr;
  }
}

/* 触发来源 → "为什么此刻"。
 * 🔴 这一段是本模块存在的主要理由：**不说原因，模型只会给泛泛的话**。 */
static const char* trigger_clause(proactive_trigger_t t) {
  switch (t) {
    case PRO_TRIG_AUDIO:        return "你刚听见周围有动静";
    case PRO_TRIG_SENSOR_DELTA: return "你感觉环境变了";
    case PRO_TRIG_HEARTBEAT:    return "只是到了你习惯想事情的时候";
    case PRO_TRIG_IDLE:         return "周围安静了很久";
    case PRO_TRIG_CLOCK:        return "到了一个特别的时刻";
    case PRO_TRIG_BOOT:         return "你刚醒来";
    case PRO_TRIG_CHARGE:       return "你注意到充电的事";
    default:                    return nullptr;
  }
}

int initiative_build(proactive_action_t action, proactive_trigger_t trigger,
                     const initiative_ctx_t* ctx, initiative_req_t* req) {
  if (!req) return 0;
  memset(req, 0, sizeof(*req));
  req->system_type = "chat";
  req->action = action;
  req->trigger = trigger;

  const char* ac = action_clause(action);
  if (!ac) return 0;          /* PRO_ACT_NONE 或未知 -> 拒绝，不产生空请求 */

  const char* tc = trigger_clause(trigger);

  /* 组装。**不用 snprintf 拼命令式指令**，而是给出一段情境描述：
   * 让模型自己决定说什么，而不是让它执行"说一句话"这个动作。 */
  int n = snprintf(req->message, sizeof(req->message), "%s。", ac);
  if (n < 0) return 0;

  if (tc && (size_t)n < sizeof(req->message)) {
    const int n2 = snprintf(req->message + n, sizeof(req->message) - (size_t)n,
                            "%s。", tc);
    if (n2 > 0) n += n2;
  }

  /* 时段：只在给了有效值时加，避免"某时"这种无信息的话占字数。 */
  if (ctx && ctx->local_minute < 1440 && (size_t)n < sizeof(req->message)) {
    const int n3 = snprintf(req->message + n, sizeof(req->message) - (size_t)n,
                            "现在是%s。", initiative_period_name(ctx->local_minute));
    if (n3 > 0) n += n3;
  }

  /* 心情与电量：**作为语气参考**，不是指令，也不暗示它可以查询。 */
  if (ctx && (size_t)n < sizeof(req->message)) {
    if (ctx->mood_name && ctx->mood_name[0]) {
      const int n4 = snprintf(req->message + n, sizeof(req->message) - (size_t)n,
                              "你此刻的心情是「%s」。", ctx->mood_name);
      if (n4 > 0) n += n4;
    }
  }
  if (ctx && (size_t)n < sizeof(req->message)) {
    if (ctx->charging) {
      const int n5 = snprintf(req->message + n, sizeof(req->message) - (size_t)n,
                              "你在充电。");
      if (n5 > 0) n += n5;
    } else if (ctx->battery_pct <= 15) {
      const int n5 = snprintf(req->message + n, sizeof(req->message) - (size_t)n,
                              "你电量不多了（%d%%）。", (int)ctx->battery_pct);
      if (n5 > 0) n += n5;
    }
  }

  /* 收尾：**明确它现在可以只说话、不必做事**。
   * 这一句是必要的：系统提示词本身是为"响应需求"写的，
   * 不点明的话模型可能去生成一个程序 —— 而主动性要的是"说句话"。 */
  if ((size_t)n < sizeof(req->message)) {
    snprintf(req->message + n, sizeof(req->message) - (size_t)n,
             "就自然地说一两句，不要写程序，也不要问用户需要什么。");
  }
  req->message[sizeof(req->message) - 1] = 0;
  return 1;
}
