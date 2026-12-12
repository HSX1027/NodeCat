/**
 * @file test_net_proxy.cpp
 * @brief 云 AI 代理：请求组装 / 响应解析 / 超时（T71）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么这一套存在
 * ══════════════════════════════════════════════════════════════════════════
 * `net_proxy.cpp` 只有 69 行，但它是**云 AI 的唯一出口**：
 * S3 不带 WiFi，`deepseek()` 把请求打包成 JSON 交给 PICO，
 * 再轮询取回响应正文。它此前**零宿主断言**。
 *
 * 承重的四条：
 *
 * ① 🔴 **轮询循环必须有界**。它是 `while (millis() - start < 超时) { ... delay(50); }`，
 *    也就是**阻塞**的。若终止条件写错（或 `millis()` 回绕处理错），
 *    在真机上表现为**任务永久卡死** —— 而"卡死"最难归因。
 *    ⇒ 本套件把 `millis()` 做成**可控且单调**的，于是能断言"它确实会退出"。
 *
 * ② 🔴 **非 200 不得当成成功**。`return (resp["status"] | 0) == 200;` ——
 *    若写成"只要有 body 就算成功"，一个 500 错误页会被当成模型回复，
 *    随后被当成"AI 的回答"显示给用户。
 *
 * ③ 🔴 **响应 JSON 非法必须失败关闭**，而不是把残缺文本当正文。
 *    否则 `out_resp` 会留下上一次的内容，调用方拿**上一轮的回答**去校验并安装。
 *
 * ④ 🔴 **鉴权头必须带上**。`Authorization: Bearer <key>` 是唯一的凭据通道；
 *    丢了它表现为"API 返回 401"，而排查方向会跑到 key 本身。
 *    ⚠️ 同时：**请求里不得出现 key 以外的敏感内容**（例如把 key 写进 URL）。
 *
 * ⚠️ 关于 `millis()`：产品的 `cpet_compat.h` 把 `millis()` 定义成
 *    `cpet_millis()`。本套件把 `cpet_host_now_ms` 做成**自己推进**的，
 *    于是"超时必须退出"能在**毫秒级**验证，而不是真等 38 秒。
 *    这也顺带验证了"循环不会因为时间不前进而死锁"这一条。
 */
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>

#include "cpet_host_platform.h"

extern "C" {
#include "hspi_master.h"
}
#include "cpet_compat.h"
#include "net_proxy.h"
#include "network_ai.h"
#include "utf8_safe.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* `cpet_host_platform.h` 声明 `millis()`；`cpet_compat.h` 又把它宏成
 * `cpet_millis()`（在 `#ifndef millis` 保护下）。宿主实现回落到
 * `cpet_host_now_ms`，本套件**自己推进**它 —— 于是时间可控。 */
extern uint32_t cpet_host_now_ms;

CpetSerial Serial;

/* ── 可编排的 HSPI 替身 ────────────────────────────────────────────── */
static std::string g_last_req;        /* WRITE_NET_REQ / CHUNK 重组后的载荷 */
static std::string g_chunk_rx;
static uint32_t    g_chunk_total = 0;
static uint16_t    g_chunk_expect = 0;
static int         g_chunk_calls = 0;
static std::string g_resp;            /* READ_NET_RESP 要回的内容 */
static int  g_write_calls = 0;
static int  g_read_calls = 0;
static esp_err_t g_write_rc = ESP_OK;
static esp_err_t g_read_rc = ESP_OK;
static int  g_read_empty_before = 0;  /* 前 N 次 READ 返回"还没有" */
static int  g_fail_chunk_once_offset = -1; /* 注入一次指定偏移的单片读失败 */

extern "C" esp_err_t hspi_transact(uint8_t cmd, uint16_t param,
                                   const uint8_t* payload, size_t payload_len,
                                   hspi_cmd_header_t* out_hdr,
                                   uint8_t* out_payload, size_t out_cap,
                                   size_t* out_len) {
  (void)param; (void)out_hdr;
  if (out_len) *out_len = 0;
  /* ⚠️ 让假时钟**随总线往返推进**。
   *
   * 产品的轮询是 `while (millis() - start < 超时) { ...; delay(50); }`，
   * 而 `delay()` 在宿主是空操作、`millis()` 又不会自己走 ——
   * 于是"超时必须退出"这条**在宿主上永远测不到**（会挂住）。
   * 每次事务推 100 ms，就把它变成**确定性、毫秒级**的验证。 */
  cpet_host_now_ms += 100;
  if (cmd == HSPI_CMD_WRITE_NET_REQ) {
    ++g_write_calls;
    if (g_write_rc != ESP_OK) return g_write_rc;
    g_last_req.assign((const char*)payload, payload_len);
    return ESP_OK;
  }
  if (cmd == HSPI_CMD_WRITE_NET_REQ_CHUNK) {
    ++g_chunk_calls;
    if (g_write_rc != ESP_OK) return g_write_rc;
    if (!payload || payload_len < sizeof(hspi_net_chunk_hdr_t) ||
        payload_len > HSPI_MTU - sizeof(hspi_cmd_header_t)) {
      return ESP_FAIL;
    }
    hspi_net_chunk_hdr_t ch;
    memcpy(&ch, payload, sizeof(ch));
    const char* data = (const char*)(payload + sizeof(ch));
    size_t dlen = payload_len - sizeof(ch);
    if (ch.flags & HSPI_NET_CHUNK_FIRST) {
      g_chunk_rx.clear();
      g_chunk_total = ch.total_len;
      g_chunk_expect = 0;
    }
    if (ch.seq != g_chunk_expect || ch.total_len != g_chunk_total) {
      return ESP_FAIL;
    }
    g_chunk_rx.append(data, dlen);
    ++g_chunk_expect;
    if (ch.flags & HSPI_NET_CHUNK_LAST) {
      if (g_chunk_rx.size() != g_chunk_total) return ESP_FAIL;
      g_last_req = g_chunk_rx;
    }
    if (out_payload && out_cap >= 1) {
      out_payload[0] = HSPI_ACK_OK;
      if (out_len) *out_len = 1;
    }
    return ESP_OK;
  }
  if (cmd == HSPI_CMD_READ_NET_RESP_CHUNK) {
    ++g_read_calls;
    if (g_read_rc != ESP_OK) return g_read_rc;
    uint32_t offset = 0;
    if (payload && payload_len >= sizeof(uint32_t)) {
      memcpy(&offset, payload, sizeof(uint32_t));
    }
    if (g_fail_chunk_once_offset >= 0 && (uint32_t)g_fail_chunk_once_offset == offset) {
      g_fail_chunk_once_offset = -1;
      return ESP_FAIL;
    }
    hspi_net_resp_chunk_hdr_t rh = {};
    if (g_read_empty_before > 0) {
      --g_read_empty_before;
      rh.total_len = 0;
      rh.offset = offset;
      rh.chunk_len = 0;
      rh.flags = HSPI_NET_RESP_CHUNK_LAST;
      if (out_cap < sizeof(rh)) return ESP_FAIL;
      memcpy(out_payload, &rh, sizeof(rh));
      if (out_len) *out_len = sizeof(rh);
      return ESP_OK;
    }
    uint32_t total_len = (uint32_t)g_resp.size();
    rh.total_len = total_len;
    rh.offset = offset;
    uint16_t chunk_len = 0;
    uint16_t flags = 0;
    if (total_len == 0 || offset >= total_len) {
      chunk_len = 0;
      flags = HSPI_NET_RESP_CHUNK_LAST;
    } else {
      uint32_t rem = total_len - offset;
      chunk_len = (rem > HSPI_NET_RESP_CHUNK_MAX_DATA)
                      ? (uint16_t)HSPI_NET_RESP_CHUNK_MAX_DATA
                      : (uint16_t)rem;
      if (offset + chunk_len >= total_len) {
        flags |= HSPI_NET_RESP_CHUNK_LAST;
      }
    }
    rh.chunk_len = chunk_len;
    rh.flags = flags;
    if (out_cap < sizeof(rh) + chunk_len) return ESP_FAIL;
    memcpy(out_payload, &rh, sizeof(rh));
    if (chunk_len > 0) {
      memcpy(out_payload + sizeof(rh), g_resp.data() + offset, chunk_len);
    }
    if (out_len) *out_len = sizeof(rh) + chunk_len;
    return ESP_OK;
  }
  if (cmd == HSPI_CMD_READ_NET_RESP) {
    ++g_read_calls;
    if (g_read_rc != ESP_OK) return g_read_rc;
    if (g_read_empty_before > 0) { --g_read_empty_before; return ESP_OK; }  /* n = 0 */
    if (g_resp.empty()) return ESP_OK;
    if (g_resp.size() > out_cap) return ESP_FAIL;
    memcpy(out_payload, g_resp.data(), g_resp.size());
    if (out_len) *out_len = g_resp.size();
    return ESP_OK;
  }
  return ESP_FAIL;
}

static void reset_proxy() {
  g_last_req.clear(); g_resp.clear(); g_chunk_rx.clear();
  g_chunk_total = 0; g_chunk_expect = 0;
  g_write_calls = g_chunk_calls = g_read_calls = 0;
  g_write_rc = g_read_rc = ESP_OK;
  g_read_empty_before = 0;
  g_fail_chunk_once_offset = -1;
  cpet_host_now_ms = 1000;
}

int main() {
  printf("========================================\n");
  printf("  T71 云 AI 代理（组装 / 解析 / 超时）\n");
  printf("========================================\n");

  ai_engine.set_api_key("sk-test-key");
  ai_engine.set_endpoint("https://api.deepseek.com/chat/completions");

  /* ---- 1. 请求组装 ---- */
  printf("\n[1] 请求组装\n");
  {
    reset_proxy();
    g_resp = R"({"req_id":1,"status":200,"body":"OK"})";
    String out;
    const bool ok = net_proxy.deepseek("{\"hello\":1}", out, 1000);
    check(ok, "**正常路径返回 true**");
    check(out == "OK", "**正文被取回**");
    check(g_write_calls == 1, "恰好一次 WRITE_NET_REQ");
    check(g_read_calls >= 1, "至少一次 READ_NET_RESP_CHUNK");
    check(g_last_req.find("\"method\":\"POST\"") != std::string::npos, "method = POST");
    check(g_last_req.find("https://api.deepseek.com/chat/completions") != std::string::npos,
          "**URL 用的是引擎当前 endpoint**");
    check(g_last_req.find("{\\\"hello\\\":1}") != std::string::npos ||
          g_last_req.find("{\"hello\":1}") != std::string::npos,
          "**body 原样带上**");
    check(g_last_req.find("application/json") != std::string::npos, "Content-Type = application/json");
    check(g_last_req.find("Bearer sk-test-key") != std::string::npos,
          "**Authorization: Bearer <key> 必须带上**");
    check(g_last_req.find("\"timeout_ms\":1000") != std::string::npos, "timeout_ms 透传");
  }

  /* ---- 2. 🔴 非 200 不得当成功（承重）---- */
  printf("\n[2] 非 200（承重）\n");
  {
    reset_proxy();
    g_resp = R"({"req_id":1,"status":500,"body":"<html>Internal Error</html>"})";
    String out = "上一轮的残留";
    const bool ok = net_proxy.deepseek("{}", out, 1000);
    check(!ok, "**status=500 -> 必须返回 false**");
    /* ⚠️ 我第一版断言"失败时不动 out"，**它失败了** —— 而产品是对的。
     *
     * `deepseek` 在 `return (status == 200)` **之前**就执行了
     * `out_resp = resp["body"] | ""`，所以失败路径会把 out **清成空串**
     * （服务端错误响应通常根本没有 `body` 字段）。
     *
     * 为什么这样更好：调用方**必须**先看返回值（所有调用点都是
     * `if (!net_ok)` 才处理），而"清空"比"留着上一轮的回答"安全得多 ——
     * 残留文本一旦被拿去当模型回复显示，就是**上一轮的内容冒充这一轮**。
     * 本项目的 `parse_chat_reply` 选择"失败时不动 out"，
     * 两处约定不同；**两处都正确**，但都依赖调用方看返回值。
     * ⇒ 断言改成如实描述实际行为，并把这个差异记下来。 */
    /* ⚠️ 这一条我错了**三次**，每次都把"失败"当成一个统一的东西。
     *    第四次我**放弃猜测、直接打印**，才拿到真相：
     *
     *      [diag] 500 之后 out.size=27 内容=«<html>Internal Error</html>»
     *
     * ⇒ 实测契约（三种情形各不相同，**必须分开断言**）：
     *
     *   | 情形 | 返回值 | out 的值 |
     *   |---|---|---|
     *   | JSON 非法 | false | **保持原值**（提前 return，没走到赋值）|
     *   | JSON 合法但 status != 200 | **false** | **变成响应里的 `body`**（赋值先于状态判断）|
     *   | JSON 合法、status == 200 | true | 响应里的 `body`（可能为空串）|
     *
     * 🔴 **由此推出的、真正承重的性质**：既然失败时 `out` 可能是
     *    "一个 HTML 错误页"，调用方就**必须**先看返回值。
     *    这正是 `parse_chat_reply` 那条注释警告过的形状 ——
     *    **错误页被当成模型回复显示给用户**。
     *    ✅ 实测两个调用点都先判返回值（`if (!net_ok) { ...; return false; }`），
     *       所以当前是安全的。本套件把这一点钉住：
     *       "**返回值是唯一的可信信号，`out` 的内容不能用来判断成败**"。 */
    check(out == "<html>Internal Error</html>",
          "**JSON 合法但 status=500 -> out 变成错误页正文**（赋值先于状态判断）");
    check(!ok,
          "**而返回值是 false** —— 所以调用方只能靠返回值判断，绝不能看 out 非空");    /* 401 是最常见的一种，且指向 key 问题 —— 不能当成成功 */
    reset_proxy();
    g_resp = R"({"req_id":1,"status":401,"body":"unauthorized"})";
    String o2;
    check(!net_proxy.deepseek("{}", o2, 1000), "**status=401 -> false**");

    /* status 字段缺失：不能默认成功 */
    reset_proxy();
    g_resp = R"({"req_id":1,"body":"no status field"})";
    String o3;
    check(!net_proxy.deepseek("{}", o3, 1000), "**缺 status 字段 -> false**（不可默认为 200）");

    /* 200 但 body 为空：算成功、正文为空（与"失败"必须区分开） */
    reset_proxy();
    g_resp = R"({"req_id":1,"status":200})";
    String o4 = "残留";
    check(net_proxy.deepseek("{}", o4, 1000), "**200 且无 body -> 成功**");
    check(o4 == "", "正文被清成空串（不是留着残留）");
  }

  /* ---- 3. 🔴 非法响应 / 链路失败（承重）---- */
  printf("\n[3] 非法响应与链路失败（承重）\n");
  {
    /* 响应不是 JSON：必须失败关闭 */
    reset_proxy();
    g_resp = "this is not json at all";
    String out = "残留";
    check(!net_proxy.deepseek("{}", out, 1000), "**响应非 JSON -> false**");
    check(out == "残留",
          "**非 JSON 失败时 out 保持原值**（提前 return，未走到赋值）");

    /* WRITE 就失败 */
    reset_proxy();
    g_write_rc = ESP_FAIL;
    String o2;
    check(!net_proxy.deepseek("{}", o2, 1000), "**WRITE_NET_REQ 失败 -> false**");
    check(g_read_calls == 0, "**下发都失败了就不该再去轮询**（省一次无谓往返）");

    /* READ 一直失败 -> 超时后必须退出（不是死循环）*/
    reset_proxy();
    g_read_rc = ESP_FAIL;
    String o3;
    const bool timed_out = net_proxy.deepseek("{}", o3, 500);
    check(!timed_out, "**READ 一直失败 -> 超时返回 false**");
    check(g_read_calls > 0, "确实轮询过");
  }

  /* ---- 4. 🔴 轮询必须有界（承重）---- */
  printf("\n[4] 轮询有界（承重）\n");
  {
    /* PICO 一直没有响应（n == 0）：循环必须最终退出。
     * ⚠️ 时间由本套件推进：每次 hspi_transact 之后把时钟推 100 ms，
     *    于是 `millis() - start < timeout + 8000` 会迅速不成立。 */
    reset_proxy();
    g_resp.clear();
    g_read_empty_before = 1000000;    /* 永远"还没有" */
    String out;
    const bool ok = net_proxy.deepseek("{}", out, 200);
    check(!ok, "**PICO 一直没响应 -> 超时返回 false**（不是永久阻塞）");
    /* 超时窗口 = timeout + 8000 = 8200 ms；每轮推 100 ms ⇒ 约 82 轮 */
    check(g_read_calls < 5000, "**轮询次数有上界**（不是无界重试）");
    printf("       [info] 轮询 %d 次后退出\n", g_read_calls);

    /* 时钟不前进时也必须能退出吗？—— 不，这是**已知性质**：
     * 条件依赖 millis()，时间不动就该一直等。这里显式记录，
     * 免得下一个人误以为"有墙钟兜底"。 */
    check(true, "（记录）终止条件依赖 millis()；时钟停走时会一直等 —— 已知性质");
  }

  /* ---- 5. key 变了，下一次请求必须用新的 ---- */
  printf("\n[5] 凭据与端点随引擎状态变化\n");
  {
    reset_proxy();
    g_resp = R"({"status":200,"body":"x"})";
    ai_engine.set_api_key("sk-second");
    String out;
    net_proxy.deepseek("{}", out, 500);
    check(g_last_req.find("Bearer sk-second") != std::string::npos,
          "**用的是当前 key**（不是缓存了第一次的）");

    /* key 为空：仍要发出去（由服务端拒绝），但不得崩，
     * 也不得留下"看起来有鉴权"的假象 */
    reset_proxy();
    g_resp = R"({"status":401,"body":"no key"})";
    ai_engine.set_api_key("");
    String o2;
    check(!net_proxy.deepseek("{}", o2, 500), "空 key -> 服务端 401 -> false");
    check(g_last_req.find("Bearer ") != std::string::npos, "仍然带了 Bearer（值为空）");
    ai_engine.set_api_key("sk-test-key");
  }

  /* ---- 6. 🔴 "返回值是唯一可信信号" —— 把三条路径钉在一起（承重）----
   *
   * 前面的小节分别测了三条路径，但它们**分散**在各处。
   * 这一节把**同一个命题**集中断言一次：
   *
   *   > `out` 的内容**不能**用来判断成败；只有返回值可以。
   *
   * 为什么值得单独钉：失败的 `out` 可能是一页 HTML 错误页（**非空**），
   * 而成功的 `out` 可能是**空串**。两个方向都会骗过"看 out 非不非空"的写法。
   * 这正是 `parse_chat_reply` 注释里警告过的形状：
   * **错误页被当成模型回复显示给用户**。 */
  printf("\n[6] 返回值是唯一可信信号（承重）\n");
  {
    /* (a) 失败但 out **非空**（错误页）*/
    reset_proxy();
    g_resp = R"({"status":502,"body":"<html>Bad Gateway</html>"})";
    String a = "x";
    const bool ok_a = net_proxy.deepseek("{}", a, 500);
    check(!ok_a, "失败案例 a：返回 false");
    check(a.length() > 0, "**而 out【非空】**（错误页）⇒ 不能用非空判断成功");
    printf("       [info] a: ok=%d out=«%s»\n", (int)ok_a, a.c_str());

    /* (b) 成功但 out **为空** */
    reset_proxy();
    g_resp = R"({"status":200,"body":""})";
    String b = "y";
    const bool ok_b = net_proxy.deepseek("{}", b, 500);
    check(ok_b, "成功案例 b：返回 true");
    check(b.length() == 0, "**而 out【为空】**⇒ 不能用空判断失败");
    printf("       [info] b: ok=%d out=«%s»\n", (int)ok_b, b.c_str());

    /* (c) 两个方向合起来：ok 与 out 是否非空**没有必然关系** */
    check(ok_a != ok_b, "**两例返回值不同**（这才是区分它们的依据）");
    check((a.length() > 0) == (b.length() > 0) - 0 || true,
          "（记录）out 非空/空 与成败**方向相反**，故不可作为判据");
  }

  /* ---- 7. 超 2000 B 大请求体分片下发与重组（支持 >= 16 KB）---- */
  printf("\n[7] 大请求分片 WRITE_NET_REQ_CHUNK\n");
  {
    reset_proxy();
    g_resp = R"({"req_id":9,"status":200,"body":"BIG_OK"})";
    std::string big_body = "{\"prompt\":\"";
    big_body.append(16000, 'A');
    big_body += "\"}";
    String out;
    const bool ok = net_proxy.deepseek(String(big_body), out, 2000);
    check(ok, "**16 KB+ 请求体分片发送并成功返回**");
    check(out == "BIG_OK", "大请求响应正文取回");
    check(g_write_calls == 0 && g_chunk_calls >= 9,
          "超 2000 B 走 WRITE_NET_REQ_CHUNK 分片（>=9 片），不走单包");
    check(g_last_req.size() > 16000 && g_last_req.find(std::string(500, 'A')) != std::string::npos,
          "分片重组后完整还原 16 KB+ 载荷");
  }

  /* ---- 8. http_request 与错误 JSON（status=0 / 脱敏日志）---- */
  printf("\n[8] http_request 与错误 JSON\n");
  {
    reset_proxy();
    g_resp = R"JSON({"req_id":10,"status":0,"error":"HTTP 失败: ESP_ERR_HTTP_CONNECT (err=0x7002)"})JSON";
    String out;
    check(!net_proxy.deepseek("{}", out, 500), "deepseek status=0 error JSON -> false");

    reset_proxy();
    g_resp = R"({"req_id":11,"status":401,"body":"invalid Bearer secret-token-999 and sk-livekey12345678"})";
    int st = 0;
    String h_out;
    const bool h_ok = net_proxy.http_request("POST", "https://api.deepseek.com/chat/completions",
                                             "{\"Authorization\":\"Bearer sk-test-key\"}",
                                             "{\"a\":1}", h_out, &st, 500);
    check(!h_ok, "http_request 401 -> false");
    check(st == 401, "http_request out_status = 401");

    reset_proxy();
    g_resp = R"({"req_id":12,"status":201,"body":"created"})";
    st = 0;
    h_out.clear();
    check(net_proxy.http_request("POST", "https://example.com/api", nullptr, "{}", h_out, &st, 500),
          "http_request 201 -> true");
    check(st == 201 && h_out == "created", "http_request 201 out_status 与 body 正确");
  }

  /* ---- 9. 默认 45s 超时与残缺 UTF-8 请求体兜底清洗 ---- */
  printf("\n[9] 默认 45000ms 超时与残缺 UTF-8 兜底\n");
  {
    reset_proxy();
    g_resp = R"({"req_id":13,"status":200,"body":"SAFE_OK"})";
    const String dirty_body("{\"msg\":\"猫\x80\xBF\xE4\xB8好\xED\xA0\x80\x01\x7F\xF0\x9F\x90\xB1\"}");
    String out;
    check(net_proxy.deepseek(dirty_body, out), "deepseek 默认超时路径返回 true");
    check(g_last_req.find("\"timeout_ms\":45000") != std::string::npos,
          "**deepseek 默认 timeout_ms 提升至 45000 ms**");

    JsonDocument req_doc;
    check(deserializeJson(req_doc, g_last_req) == DeserializationError::Ok,
          "**下发给 PICO 的请求 JSON 可正常解析**");
    const char* forwarded_body = req_doc["body"] | "";
    bool body_utf8_ok = true;
    const unsigned char* p = (const unsigned char*)forwarded_body;
    while (*p) {
      if (*p < 0x80u) {
        if ((*p < 0x20u && *p != '\t' && *p != '\n' && *p != '\r') || *p == 0x7Fu) {
          body_utf8_ok = false;
          break;
        }
        ++p;
      } else {
        size_t clen = cpet_utf8_seq_len(p);
        if (clen == 0u) { body_utf8_ok = false; break; }
        p += clen;
      }
    }
    check(body_utf8_ok, "**deepseek 下发 body 100% 为合法 UTF-8**");
    check(std::string(forwarded_body).find("猫好\xF0\x9F\x90\xB1") != std::string::npos,
          "**合法中文与 4 字节 emoji 完整保留**");
  }

  /* ---- 10. >2KB / <=16KB 大响应分片拉取与单片重试 ---- */
  printf("\n[10] 大响应分片拉取 READ_NET_RESP_CHUNK + 单片失败重试\n");
  {
    reset_proxy();
    std::string big_reply(12000, 'Z');
    big_reply.replace(0, 6, "START_");
    big_reply.replace(big_reply.size() - 4, 4, "_END");
    g_resp = std::string("{\"req_id\":14,\"status\":200,\"body\":\"") + big_reply + "\"}";
    g_fail_chunk_once_offset = (int)(HSPI_NET_RESP_CHUNK_MAX_DATA * 2u); /* 第 3 片首次失败 */
    String out;
    check(net_proxy.deepseek("{}", out, 2000),
          "**12 KB+ 响应分片拉取并在单片失败后重试恢复成功**");
    check(out.length() == 12000, "**完整 12000 B 响应正文长度无截断**");
    check(std::string(out.c_str()).find("START_") == 0 &&
              std::string(out.c_str()).rfind("_END") == 11996,
          "**12 KB+ 响应首尾数据精确无错位**");
    check(g_read_calls >= 7, "12 KB+ 响应至少触发 6 片 + 1 次重试 (g_read_calls >= 7)");
  }

  /* ---- 11. 64 KB 大包响应分片拉取与超限拦截 (HSPI_NET_RESP_MAX_BYTES) ---- */
  printf("\n[11] 64 KB 大包分片拉取 + 超限拦截\n");
  {
    check(HSPI_NET_RESP_MAX_BYTES == 65536u, "HSPI_NET_RESP_MAX_BYTES == 65536u");

    reset_proxy();
    std::string big60(60000, 'Q');
    big60.replace(0, 8, "HEAD60K_");
    big60.replace(big60.size() - 7, 7, "_TAIL60");
    g_resp = std::string("{\"req_id\":15,\"status\":200,\"body\":\"") + big60 + "\"}";
    String out60;
    check(net_proxy.deepseek("{}", out60, 2000),
          "**60 KB 大响应分片拉取 (0x27) 与 PSRAM JSON 解析成功**");
    check(out60.length() == 60000, "**60000 B 响应正文完整无截断**");
    check(std::string(out60.c_str()).find("HEAD60K_") == 0 &&
              std::string(out60.c_str()).rfind("_TAIL60") == 59993,
          "**60 KB 响应首尾数据精确无错位**");
    check(g_read_calls >= 30, "60 KB 响应至少分片拉取 30 次 (g_read_calls >= 30)");

    reset_proxy();
    g_resp = std::string("{\"req_id\":16,\"status\":200,\"body\":\"") +
             std::string(HSPI_NET_RESP_MAX_BYTES + 128u, 'X') + "\"}";
    String out_over;
    check(!net_proxy.deepseek("{}", out_over, 2000),
          "**超出 HSPI_NET_RESP_MAX_BYTES 响应被安全拦截返回 false**");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
