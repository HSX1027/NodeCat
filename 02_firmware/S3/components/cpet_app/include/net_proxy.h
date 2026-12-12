#ifndef NET_PROXY_H
#define NET_PROXY_H

/**
 * @file net_proxy.h
 * @brief S3 侧网络代理: 组装请求 -> HSPI WRITE_NET_REQ -> PICO HTTPS -> READ_NET_RESP。
 * S3 无 WiFi, 一切出网经 PICO 网关 (可插拔后端: 换网关/换云只改 PICO 侧)。
 */

#include "cpet_compat.h"

class NetProxy {
public:
  /* 调用 DeepSeek chat/completions, 返回响应 JSON 原文; 阻塞轮询直到超时。
   *
   * ⚠️ **返回值是唯一的可信信号 —— 不要用 `out_resp` 是否为空来判断成败。**
   *    实测（T71）三条路径各不相同：
   *      · 响应 JSON 非法      ⇒ false，且 `out_resp` **保持原值**（提前 return）
   *      ⇒ 合法但 status≠200  ⇒ false，但 `out_resp` **已变成响应里的 body**
   *                              （常见的是一页 HTML 错误页）
   *      · 合法且 status==200  ⇒ true，`out_resp` 是 body（可能为空串）
   *    ⇒ 若调用方看 `out_resp` 非空就当成功，**会把错误页当成模型回复显示给用户**。
   *      两个产品调用点都先判返回值，当前是安全的；T71 把这条钉死。
   *
   * ⚠️ 另一条**更正**（v0.10.0）：这里原来在版本记录里被描述为"忙等"，
   *    那**不准确**。循环体里的 `delay(50)` 展开成 `vTaskDelay(50ms)`，
   *    是**会出让 CPU 的**，不是烧 CPU 的忙等。
   *    真正的问题只有两条：
   *      ① **阻塞**：调用方在这个循环里出不去（REPL 那处会卡住主循环，见版本记录）；
   *      ② **每 50 ms 一次 HSPI 往返**去问"好了吗"，而 PICO 在 `WRITE_NET_REQ`
   *         之后会拉 INT 线 —— **那条线 net_proxy 完全没用**。
   *         一次云往返 1~3 秒 ⇒ 白跑几十次总线事务。
   *    ⇒ 正确方向是**等 INT 或退避轮询**，而不是"把 delay 换成 yield"（它已经是 yield）。
   *      改动属并发语义，待真机验证。 */
  bool deepseek(const String& body, String& out_resp, int timeout_ms = 45000);

  /**
   * @brief v0.16.0：通用网络工具请求（支持 GET / POST 与受控鉴权 Header JSON）。
   */
  bool http_request(const char* method,
                    const char* url,
                    const char* headers_json,
                    const char* body,
                    String& out_resp,
                    int* out_status = nullptr,
                    int timeout_ms = 45000);

  void set_ai_enabled(bool on) { ai_enabled_ = on; }
  bool ai_enabled() const { return ai_enabled_; }

private:
  uint32_t req_id_ = 0;
  bool ai_enabled_ = true;
};

extern NetProxy net_proxy;

#endif /* NET_PROXY_H */
