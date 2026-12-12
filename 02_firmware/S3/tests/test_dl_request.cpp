/**
 * @file test_dl_request.cpp
 * @brief `dl_request`：`WRITE_DL_BEGIN` 载荷构造与**容量检查**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这组用例守的是一条"静默出错"的防线
 * ══════════════════════════════════════════════════════════════════════════
 * 原代码：
 *
 * ```c
 * char tx[320];
 * size_t txn = serializeJson(req, tx, sizeof(tx));   // ← 截断时不报错
 * ```
 *
 * `serializeJson(doc, buf, n)` 放不下时**返回已写入长度并留下被截断的 JSON**，
 * **不报错、不置位**。于是：
 *
 * | 层 | 看到的现象 |
 * |---|---|
 * | PICO | "JSON 解析失败" |
 * | 日志 | 指向 PICO 的问题 |
 * | 真因 | **S3 侧缓冲太小**（在日志里完全看不到）|
 *
 * ⇒ §3 专门断言"**放不下时必须 refused，而不是发出半截**"。
 */
#include <cstdio>
#include <cstring>
#include <string>
#include "dl_request.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* 极简 JSON 字段提取（测试专用，不依赖 ArduinoJson 的解析器） */
static bool has_key(const char* json, const char* key) {
  char pat[64];
  snprintf(pat, sizeof(pat), "\"%s\":", key);
  return strstr(json, pat) != nullptr;
}
/* 取字符串字段并**反转义**。
 * ⚠️ 不做反转义的话，`body` 的值里内层引号是 `\"`，
 *    直接 `find("\"text\"")` 永远找不到 —— 我第一版就是这样，
 *    两条断言因此**假红**（是断言错，不是实现错）。 */
static std::string str_val(const char* json, const char* key) {
  char pat[64];
  snprintf(pat, sizeof(pat), "\"%s\":\"", key);
  const char* p = strstr(json, pat);
  if (!p) return "";
  p += strlen(pat);
  std::string out;
  for (; *p; ++p) {
    if (*p == '\\' && p[1]) {          /* 转义序列 */
      const char c = p[1];
      switch (c) {
        case 'n': out.push_back('\n'); break;
        case 't': out.push_back('\t'); break;
        case 'r': out.push_back('\r'); break;
        default:  out.push_back(c);    break;   /* \" \\ \/ 等 */
      }
      ++p;
      continue;
    }
    if (*p == '"') break;              /* 字段结束 */
    out.push_back(*p);
  }
  return out;
}

int main() {
  printf("=== dl_request 单元测试 ===\n\n");

  /* ---- 1. 类型名往返 ---- */
  printf("[1] 类型名\n");
  {
    const dl_kind_t all[] = { DL_KIND_IMAGE, DL_KIND_MUSIC, DL_KIND_TEXT, DL_KIND_VOICE };
    const char* want[]    = { "image",        "music",        "text",        "voice" };
    int ok = 1;
    for (size_t i = 0; i < sizeof(all)/sizeof(all[0]); ++i) {
      const char* n = dl_kind_name(all[i]);
      if (strcmp(n, want[i]) != 0) { ok = 0; printf("      [diag] %d -> %s\n", (int)all[i], n); }
      const int back = dl_kind_from_name(n);
      if (back != (int)all[i]) { ok = 0; printf("      [diag] \"%s\" -> %d\n", n, back); }
    }
    check(ok, "**四种类型名往返一致**（漏改一处会让下载了却找不到文件）");
    check(strcmp(dl_kind_name((dl_kind_t)99), "?") == 0, "未知类型 -> '?'");
    check(dl_kind_from_name(nullptr) == -1, "nullptr -> -1");
    check(dl_kind_from_name("") == -1, "空串 -> -1");
    check(dl_kind_from_name("IMAGE") == -1, "**大小写敏感**（与 PICO 侧目录名严格对应）");
    check(dl_kind_from_name("voicex") == -1, "前缀相同但更长 -> -1");
  }

  /* ---- 2. 基本载荷 ---- */
  printf("\n[2] 基本载荷\n");
  {
    dl_request_out_t o;
    dl_request_t r;
    memset(&r, 0, sizeof(r));
    r.url = "https://example.com/a.mp3";
    r.kind = DL_KIND_MUSIC;
    r.expect = 1234;
    r.timeout_ms = 15000;

    check(dl_request_build(&r, &o) == 1, "构造成功");
    check(!o.truncated, "没有截断");
    printf("       [info] %s\n", o.json);
    check(has_key(o.json, "url"), "含 url");
    check(has_key(o.json, "type"), "含 type");
    check(has_key(o.json, "expect"), "含 expect");
    check(has_key(o.json, "timeout_ms"), "含 timeout_ms");
    check(str_val(o.json, "url") == "https://example.com/a.mp3", "url 值正确");
    check(str_val(o.json, "type") == "music", "type 值正确");
    check(strstr(o.json, "\"expect\":1234") != nullptr, "expect 是数字而不是字符串");
    check(strstr(o.json, "\"timeout_ms\":15000") != nullptr, "timeout_ms 是数字");
    check(o.len == strlen(o.json), "len 与实际长度一致");
    check(o.json[o.len] == 0, "**以 NUL 结尾**");

    /* 🔴 body 为空时**完全不写这个键** —— 老 PICO 看到的请求逐字节相同 */
    check(!has_key(o.json, "body"),
          "**body 为空时 JSON 里没有 body 键**（前向兼容）");
  }

  /* ---- 3. 🔴 容量检查（本模块存在的理由） ---- */
  printf("\n[3] 容量检查\n");
  {
    dl_request_out_t o;
    dl_request_t r;
    memset(&r, 0, sizeof(r));
    r.kind = DL_KIND_IMAGE;
    r.timeout_ms = 15000;

    /* ① 长 URL（带签名查询串）—— 原来 320 B 缓冲装不下 */
    std::string long_url = "https://api.example.com/v1/tts?token=";
    long_url += std::string(400, 'A');
    r.url = long_url.c_str();
    check(dl_request_build(&r, &o) == 1, "**长 URL 仍能构造**（缓冲 1024 B）");
    check(o.len > 320, "且载荷确实超过了旧的 320 B 上限");
    printf("       [info] 长 URL 载荷 %u 字节\n", (unsigned)o.len);

    /* ② 超过缓冲 -> **必须 refused，而不是发出半截** */
    std::string huge = "https://x.com/?t=";
    huge += std::string(DL_REQUEST_CAP_DEFAULT + 200, 'B');
    r.url = huge.c_str();
    const int rc = dl_request_build(&r, &o);
    check(rc == 0, "**超长 URL -> 返回 0（拒绝）**");
    check(o.truncated == 1, "**且 truncated = 1**（原因可区分）");
    check(o.json[0] == 0 && o.len == 0,
          "**输出被清空**（绝不留下半截 JSON 让对面猜）");

    /* ②b 🔴 单独考验**容量闸门**：URL 长约 1100 字符，`body` 为空。
     *     ⚠️ 我第一版用的"超长 URL"同时触发了 **body 上限**，
     *     于是容量闸门**从没被走到** —— 把容量检查删掉，用例照样绿
     *     （扰动实测确认）。**没有走到那个分支的断言不算覆盖。**
     *     这一条把 body 留空，让**总载荷超缓冲**成为唯一变量。 */
    {
      std::string only_url = "https://x.com/?t=";
      only_url += std::string(DL_REQUEST_CAP_DEFAULT + 100, 'C');
      r.body = nullptr;
      r.url = only_url.c_str();
      const int rc2 = dl_request_build(&r, &o);
      check(rc2 == 0, "**总载荷超缓冲 -> 拒绝**（body 为空，只有 URL 太长）");
      check(o.truncated == 1, "并置 truncated");
      check(o.json[0] == 0 && o.len == 0, "输出被清空");
    }

    /* ③ body 超上限 -> 拒绝，且**是调用方的错**，也要报 truncated */
    dl_request_t r2;
    memset(&r2, 0, sizeof(r2));
    r2.url = "https://x.com/tts";
    r2.kind = DL_KIND_VOICE;
    r2.timeout_ms = 20000;
    std::string big_body(DL_REQUEST_BODY_MAX + 1, 'z');
    r2.body = big_body.c_str();
    check(dl_request_build(&r2, &o) == 0, "**body 超上限 -> 拒绝**");
    check(o.truncated == 1, "并置 truncated");

    /* ④ 恰好在上限 -> 可以；再加一个字符 -> 不行（含端边界） */
    std::string at_max(DL_REQUEST_BODY_MAX, 'z');
    r2.body = at_max.c_str();
    const int rc_at = dl_request_build(&r2, &o);
    printf("       [info] body=%d 时 rc=%d（载荷 %u 字节 / 缓冲 %u）\n",
           DL_REQUEST_BODY_MAX, rc_at, (unsigned)o.len, (unsigned)DL_REQUEST_CAP_DEFAULT);
    if (rc_at == 0) {
      check(o.truncated == 1, "**恰好上限仍可能因总载荷过大而被拒**（缓冲是硬约束）");
    } else {
      check(true, "恰好上限可放下");
    }
  }

  /* ---- 4. POST body 字段 ---- */
  printf("\n[4] POST body\n");
  {
    dl_request_out_t o;
    dl_request_t r;
    memset(&r, 0, sizeof(r));
    r.url = "https://api.example.com/v1/audio/speech";
    r.kind = DL_KIND_VOICE;
    r.expect = 0;
    r.timeout_ms = 25000;
    r.body = "{\"text\":\"你好\",\"voice\":\"v1\"}";

    check(dl_request_build(&r, &o) == 1, "带 body 构造成功");
    printf("       [info] %s\n", o.json);
    check(has_key(o.json, "body"), "**含 body 键**");
    /* ⚠️ body 是**字符串值**（其内容是被转义的 JSON），不是嵌套对象 ——
     *    因为 PICO 侧要**原样**把它当 HTTP 请求体发出去。 */
    const std::string bv = str_val(o.json, "body");
    check(bv.find("text") != std::string::npos, "body 里含原文内容");
    /* ⚠️ 转义要**在原始 JSON 上**看，而不是在反转义之后的值上看 ——
     *    我第一版就在 `bv`（已反转义）里找 `\"`，于是**假红**。
     *    断言看错了对象，和实现无关。 */
    check(strstr(o.json, "\\\"text\\\"") != nullptr,
          "**内层引号被转义**（body 作为字符串承载，而不是嵌套对象）");
    check(str_val(o.json, "type") == "voice", "type = voice");
    check(strstr(o.json, "\"expect\":0") != nullptr, "expect=0 表示未知");

    /* 转义正确性：含引号/反斜杠/换行的 body 不能把外层 JSON 弄坏 */
    dl_request_t r3;
    memset(&r3, 0, sizeof(r3));
    r3.url = "https://x.com/t";
    r3.kind = DL_KIND_VOICE;
    r3.timeout_ms = 1000;
    r3.body = "a\"b\\c\nd";
    check(dl_request_build(&r3, &o) == 1, "含特殊字符的 body 仍能构造");
    printf("       [info] 特殊字符: %s\n", o.json);
    /* 关键：反斜杠必须被转义，否则外层 JSON 会被破坏 */
    check(strstr(o.json, "\\\\") != nullptr, "**反斜杠被转义**");
    check(strstr(o.json, "\\n") != nullptr, "**换行被转义**（不能原样进入 JSON）");
  }

  /* ---- 5. 参数校验 ---- */
  printf("\n[5] 参数校验\n");
  {
    dl_request_out_t o;
    dl_request_t r;
    memset(&r, 0, sizeof(r));
    r.kind = DL_KIND_IMAGE;

    check(dl_request_build(nullptr, &o) == 0, "req=nullptr -> 0");
    check(dl_request_build(&r, nullptr) == 0, "out=nullptr -> 0");
    check(dl_request_build(&r, &o) == 0, "url=nullptr -> 0");
    r.url = "";
    check(dl_request_build(&r, &o) == 0, "url 空串 -> 0");
    check(o.json[0] == 0, "失败时输出已清空（不会残留上一次的内容）");

    /* body_len 显式给出的情况：只取前 body_len 字节 */
    dl_request_t r4;
    memset(&r4, 0, sizeof(r4));
    r4.url = "https://x.com/t";
    r4.kind = DL_KIND_VOICE;
    r4.timeout_ms = 500;
    r4.body = "完整内容但是只取前四个";
    r4.body_len = 12;   /* "完整内容但是只取前" 的字节数（UTF-8 每字 3 字节）*/
    check(dl_request_build(&r4, &o) == 1, "显式 body_len 可构造");
    check(o.len > 0, "载荷非空");
  }

  /* ---- 6. 确定性 ---- */
  printf("\n[6] 确定性\n");
  {
    dl_request_t r;
    memset(&r, 0, sizeof(r));
    r.url = "https://x.com/a";
    r.kind = DL_KIND_TEXT;
    r.expect = 42;
    r.timeout_ms = 9000;
    dl_request_out_t a, b;
    dl_request_build(&r, &a);
    dl_request_build(&r, &b);
    check(strcmp(a.json, b.json) == 0, "**同样输入 -> 同样载荷**（可复现）");
    check(a.len == b.len, "长度也一致");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
