#ifndef DL_REQUEST_H
#define DL_REQUEST_H

/**
 * @file dl_request.h
 * @brief **构造 `WRITE_DL_BEGIN` 的请求载荷**（纯逻辑，可宿主断言）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么值得单独成一个模块
 * ══════════════════════════════════════════════════════════════════════════
 * `media_downloader.cpp` 原来是这么写的：
 *
 * ```c
 * char tx[320];
 * size_t txn = serializeJson(req, tx, sizeof(tx));   // ← 截断时**不报错**
 * hspi_transact(WRITE_DL_BEGIN, ..., tx, txn, ...);
 * ```
 *
 * 两个问题：
 *
 * **① 缓冲只有 320 B，而它要装 URL + 类型 + 序号 + 超时。**
 *    一张长 URL（带查询串的签名链接）很容易超过。而
 *    `serializeJson(doc, buf, n)` 在放不下时**返回已写入长度并留下一个
 *    被截断的 JSON** —— 不报错、不置位。于是 PICO 侧收到**半个 JSON**，
 *    解析失败，而错误信息会指向"PICO 解析失败"，
 *    **真正的原因（S3 侧缓冲太小）在日志里完全看不到**。
 *
 * **② 语音合成要 POST + JSON body。**
 *    而 `DL_BEGIN` 目前只带 GET 的 URL。把 body 加进来会让载荷**更大**，
 *    于是上面那个截断问题从"可能发生"变成"**必然发生**"。
 *    ⇒ 这一轮先把**容量检查**做对，再加 body。
 *
 * ⚠️ 本模块**不做 HSPI 调用、不认识 PICO** —— 它只把载荷拼出来并如实报告
 *    "放得下 / 放不下"。真机上"PICO 是否支持 body"是另一件事（协议扩展）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 现状：body 字段是**前向兼容的扩展**
 * ══════════════════════════════════════════════════════════════════════════
 * `body` 为空时**完全不写这个键**（而不是写 `"body":""`）——
 * 这样老 PICO 固件看到的请求与以前**逐字节相同**，
 * 不会因为多了一个它不认识的键而改变行为（多数 JSON 解析器会忽略未知键，
 * 但"完全不加"比"指望对方忽略"更可靠）。
 */

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 下载类型名（与 `media_type_name()` 一致；这里自带一份以便脱离 ESP-IDF 测试）。 */
typedef enum {
  DL_KIND_IMAGE = 0,
  DL_KIND_MUSIC,
  DL_KIND_TEXT,
  DL_KIND_VOICE,   /**< 合成的语音音频（新增；用于 TTS 落盘）*/
} dl_kind_t;

/** 默认载荷缓冲：**1024 B**（原来的 320 B 装不下长 URL + body）。 */
#define DL_REQUEST_CAP_DEFAULT 1024
/**
 * POST body 上限。
 * ⚠️ 设上限的理由不是"JSON 放不下"，而是**HSPI 单事务 MTU 是 4096 B**：
 *    载荷再怎么大也只能发一个事务。留足头尾之后，body 取 1 KB 量级是安全的。
 */
#define DL_REQUEST_BODY_MAX 1024

typedef struct {
  const char* url;
  dl_kind_t   kind;
  uint32_t    expect;      /**< 预期字节数（0 = 未知）*/
  uint32_t    timeout_ms;
  /**
   * POST body（**可空** = GET）。
   * 为空时不会在 JSON 里出现 `body` 键，见头文件说明。
   */
  const char* body;
  size_t      body_len;    /**< 0 且 body 非空时按 strlen 计算 */
} dl_request_t;

/** 结果：载荷与它的真实长度。 */
typedef struct {
  char   json[DL_REQUEST_CAP_DEFAULT];
  size_t len;              /**< 实际写入长度（不含结尾 NUL）*/
  int    truncated;        /**< **1 = 缓冲放不下，载荷不可用** */
} dl_request_out_t;

/**
 * @brief 拼出 `WRITE_DL_BEGIN` 的载荷。
 *
 * @param out 输出（`json` 已以 NUL 结尾）
 * @return 1 = 成功且**完整**；0 = 失败（参数非法，或**放不下**）
 *
 * 🔴 **放不下必须返回 0 并置 `truncated = 1`**，绝不能"发出去让对面猜"。
 *    被截断的 JSON 在 PICO 侧表现为**语法错误**，
 *    而错误信息会把排查方向引到 PICO，而不是"S3 的缓冲太小"。
 */
int dl_request_build(const dl_request_t* req, dl_request_out_t* out);

/** 类型名（`DL_KIND_VOICE` -> "voice"）。 */
const char* dl_kind_name(dl_kind_t k);

/**
 * @brief 反查类型名 —— **PICO 侧要靠它对上目录**。
 *
 * @return 认识则返回枚举；不认识返回 -1
 *
 * ⚠️ 与 `dl_kind_name` 必须**往返一致**：新增一种类型时，
 *    两边漏改任何一处都会让"AI 下载了却找不到文件"。
 */
int dl_kind_from_name(const char* name);

#ifdef __cplusplus
}
#endif

#endif /* DL_REQUEST_H */
