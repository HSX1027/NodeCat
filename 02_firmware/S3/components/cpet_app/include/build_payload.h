#ifndef BUILD_PAYLOAD_H
#define BUILD_PAYLOAD_H

/**
 * @file build_payload.h
 * @brief AI 产出物进入沙盒之前的**唯一入口校验**（纯逻辑，零 I/O，可宿主单元测试）。
 *
 * 背景（为什么必须单独成文件）
 *   设备侧"AI 自编程"这条链路的边界在**一次网络往返**上：
 *     AI 回一段文本  ->  [这里]  ->  规则引擎 / 沙盒字节码
 *   `serial_repl.cpp::ai_turn` 原来在这一步只做两件事：`parse_chat_reply` 取出
 *   文本，然后直接把文本丢给 `io_engine.load` / `program_store.install`。于是：
 *
 *   1. 提示词里**明确要求**的 `{"unsupported":true}` 三态输出**无人识别** ——
 *      它会被当成"一个格式不对的程序"，用户看到的是"失败(网络/校验)"，
 *      **无法区分"AI 拒绝了这个需求"和"网络断了"**，而这两件事该让用户做的事
 *      完全不同（一个要改需求，一个要检查配网）。
 *   2. 程序被拒时，**AI 收不到拒绝原因** —— 下一轮 REFINE 拿到的上下文里
 *      只有自己那段非法输出，没有任何"哪里不合法"的信号，于是**同样地错第二次**。
 *      Python 侧 `pet/llm_real.py::real_build_llm` 早已实现"校验 + 带错误纠偏重试"，
 *      固件侧没有对应物 —— 这是**双端语义漂移**，不是未实现的新功能。
 *   3. 模型偶发把 JSON 包进 `{"payload":{...}}` 之类的包裹层（Python 侧
 *      `_unwrap` 处理了），以及会在 JSON 前后写字（`response_format` 并非所有
 *      服务端都严格遵守）。原来只有 `extract_json` 的"第一个 { 到最后一个 }"
 *      切片，遇到前后有花括号的说明文字就会切出错。
 *
 * 本模块把这三件事收在一处纯函数里，因此**可以脱离网络与硬件被穷举测试**
 * （见 `10_firmware/S3/tests/test_build_payload.cpp`）。
 *
 * 依赖：ArduinoJson + sandbox_vm（编译期校验）+ io_engine（规则校验）。
 * 不含任何 ESP-IDF / 文件系统 / 网络调用。
 */

#include <stddef.h>
#include <stdint.h>
#include <ArduinoJson.h>
#include "sandbox_vm.h"
#include "io_engine.h"

namespace build_payload {

/**
 * v1 规则 JSON 的 schema 版本。
 *
 * ⚠️ 这是**数据格式版本**，与**项目版本**是不同概念。V4 卫生检查靠"行内有没有
 * 契约键形状的名字"区分两者，而下面这个宏名不是它认得的形状，所以在宏定义这一
 * 行使用**它自带的转义标记** `CPET_ALLOW_VERSION_LITERAL` —— 这正是该标记存在
 * 的目的（V4 的 contractKey 正则里明确列了它），而不是绕过检查。
 *
 * 为什么必须是**有名字的常量**而不是散落的字面量：校验器要比对、测试要断言，
 * 三处各写一份字面量就是三份真源。原先比较语句里用的是一个缩写局部名（不是
 * 契约键形状），于是 V4 把那一行判成**硬编码项目版本** —— 实测报了 2 处，
 * 两处都出自这一条判据。
 */
#define CPET_RULE_SCHEMA_VERSION "1.0.0"  /* CPET_ALLOW_VERSION_LITERAL */

/** v2 DSL 程序格式标记（非版本号，行内保留 format 字样以便 V4 归类）。 */
#define CPET_DSL_FORMAT "cpet-dsl"

/** AI 这一次回的是什么。 */
enum class Kind : uint8_t {
  INVALID = 0,   /* 压根不是可用产出（可能是网络错误页/纯文本） */
  UNSUPPORTED,   /* AI 明确声明"超出能力范围" —— 合法终态，不是故障 */
  RULE,          /* v1 规则 JSON（io_engine） */
  DSL            /* v2 DSL 程序（sandbox_vm / program_store） */
};

const char* kind_name(Kind k);

/** 载荷 JSON 的容量。
 *
 * 🔴 v0.10.47：**2048 → 8192**。这是被真模型实测逼出来的改动。
 *
 * 实测（DeepSeek，需求="用屏幕触控当触摸板控制电脑鼠标"）：
 * 模型连续三次交出 **3222 / 3606 / 4042 字节** 的程序，JSON 完全合法
 * （逐字节核对过 `{"format": "cpet-dsl", ... "limits": {...}}` 的开头与结尾），
 * 而 2048 的缓冲装不下 ⇒ `extract_json_object` 返回 false ⇒ 报
 * **"回复里找不到完整的 JSON 对象（模型可能返回了纯文本或说明）"**。
 *
 * ⇒ **"程序太长"被说成了"没写 JSON"**。看的人会去查模型为什么跑偏，
 *    而真正的原因就在这一行常量上。对照：同一个模型写"算 6×7"是 220 字节、
 *    能过；写这个真实需求是 3.2~4 KB、过不了。
 *
 * 选 8192 的依据：实测最大 4042 → 约一倍余量，同时仍是一个**明确上限**
 * （不是"随便多大"）：超过它必须失败，并**说清楚是太长**。
 *
 * ⚠️ 放大它有**栈**的代价：`Result` 从 ~2.3 KB 变成 ~8.4 KB。
 *    它不能落在任务栈上 —— 见 `.cpp` 里 validate() 的记账，以及三个调用点
 *    改成 `static EXT_RAM_BSS_ATTR`（PSRAM）的理由。 */
#define CPET_PAYLOAD_JSON_MAX 8192

/** 一次校验的完整结论。 */
struct Result {
  Kind kind = Kind::INVALID;
  bool ok = false;          /* true = 可以交给装载层；UNSUPPORTED 也算 ok */
  int  attempt = 0;         /* 本结论是第几次尝试得出的（1 = 首次） */
  bool repaired = false;    /* 是否靠纠偏重试才成功 */
  char error[160] = {0};    /* ok=false 时：给用户/AI 的原因；ok=true 时为空 */
  char json[CPET_PAYLOAD_JSON_MAX] = {0};  /* RULE/DSL：规范化后的 JSON */
  /* MIG(ML-0286)：程序**自己声明**的运行配额（0 = 该维度不限制）。
   *
   * 为什么放在这里而不是 `SandboxVM::Program` 里：`Program` 是**落盘字节码**的结构，
   * 往它加字段会改变既有的 blob 格式 ⇒ 老文件读不出来。而配额是**元数据**，
   * 放清单侧既不动字节码，也天然可读可改。
   *
   * 为什么需要它：不同应用的合理时长差得远（"闪一下灯" vs "常驻陀螺仪鼠标"），
   * 而 v0.8.20 之前只能由调用方（REPL/API）设。让**程序自己**声明，
   * 才不用替每个 AI 产物手工配一遍 —— 何况用户根本不知道要配。 */
  uint32_t limits_max_elapsed_ms = 0;
  uint32_t limits_max_ticks = 0;
  bool     limits_declared = false;   /* 区分"声明了 0（不限制）"与"没声明" */
};

/**
 * 从任意文本里取出**第一个完整的 JSON 对象**。
 *
 * 与旧 `extract_json`（第一个 `{` 到最后一个 `}`）的区别：按花括号深度配对，
 * 并且**跳过字符串字面量里的花括号与转义**。旧写法在模型输出
 * "程序如下 {\"a\":1} 说明结束" 时会把结尾的说明一起切进来；在输出
 * "{...}{...}" 时会切出一个非法的大对象。两者都让本该成功的程序被判失败。
 *
 * @return true = 找到了；out 里是 `{...}`（不含前后空白）
 */
bool extract_json_object(const char* text, char* out, size_t cap);

/**
 * 校验一次 AI 产出（**不做网络**）。
 *
 * @param content     AI 回复的原始文本
 * @param system_type "rule" / "dsl" / "bt"
 * @param out         结论
 * @return out.ok
 */
bool validate(const char* content, const char* system_type, Result& out);
bool validate_mode(const char* content, const char* system_type,
                   uint8_t ai_perm_mode, Result& out);

/**
 * 生成"上次输出不合法"的纠偏提示，追加到 user 消息后重发。
 *
 * 为什么把错误回灌给模型：这是把"编译期全量校验"从**只保护设备**
 * 变成**同时指导生成**的唯一低成本手段。不带原因的重试等于让模型重掷骰子。
 */
void build_repair_hint(const Result& prev, char* out, size_t cap);

/** 把纠偏提示追加进一条消息的尾部（就地覆盖，容量不足时截断）。 */
void append_repair_hint(const Result& prev, char* msg, size_t cap);

}  /* namespace build_payload */

#endif /* BUILD_PAYLOAD_H */
