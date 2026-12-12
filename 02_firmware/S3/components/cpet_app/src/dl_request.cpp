/**
 * @file dl_request.cpp
 * @brief `WRITE_DL_BEGIN` 载荷构造。为什么需要容量检查见头文件。
 *
 * ⚠️ 这里用 ArduinoJson 而不是手写 JSON：**转义正确性**（引号/反斜杠/控制字符）
 *    是那种"自己写也能过测试、但真机上遇到某个 URL 就崩"的东西。
 *    工程里其他载荷也都是 ArduinoJson 序列化的，保持一致。
 */
#include "dl_request.h"
#include <string.h>
#include "ArduinoJson.h"

const char* dl_kind_name(dl_kind_t k) {
  switch (k) {
    case DL_KIND_IMAGE: return "image";
    case DL_KIND_MUSIC: return "music";
    case DL_KIND_TEXT:  return "text";
    case DL_KIND_VOICE: return "voice";
  }
  return "?";
}

int dl_kind_from_name(const char* name) {
  if (!name) return -1;
  if (strcmp(name, "image") == 0) return (int)DL_KIND_IMAGE;
  if (strcmp(name, "music") == 0) return (int)DL_KIND_MUSIC;
  if (strcmp(name, "text")  == 0) return (int)DL_KIND_TEXT;
  if (strcmp(name, "voice") == 0) return (int)DL_KIND_VOICE;
  return -1;
}

int dl_request_build(const dl_request_t* req, dl_request_out_t* out) {
  if (!out) return 0;
  out->json[0] = 0;
  out->len = 0;
  out->truncated = 0;
  if (!req || !req->url || !req->url[0]) return 0;

  JsonDocument doc;
  doc["url"]        = req->url;
  doc["type"]       = dl_kind_name(req->kind);
  doc["expect"]     = req->expect;
  doc["timeout_ms"] = req->timeout_ms;

  /* 🔴 body 只在**非空**时写入。
   *    老 PICO 固件看到的请求因此与以前**逐字节相同** ——
   *    "完全不加这个键"比"指望对面忽略未知键"更可靠。 */
  if (req->body && req->body[0]) {
    size_t blen = req->body_len ? req->body_len : strlen(req->body);
    if (blen > DL_REQUEST_BODY_MAX) {
      out->truncated = 1;      /* body 太长，属于调用方的错，不是缓冲的错 */
      return 0;
    }
    doc["body"] = req->body;
  }

  /* 🔴 **先量再写**。原来直接 `serializeJson(doc, tx, sizeof(tx))`：
   *    放不下时它返回"已写入长度"并留下一个**被截断的 JSON**，
   *    **不报错、不置位**。PICO 侧于是报"JSON 解析失败"，
   *    而真正的原因（S3 侧缓冲太小）在日志里完全看不到。 */
  const size_t need = measureJson(doc);
  if (need + 1 > sizeof(out->json)) {
    out->truncated = 1;
    return 0;
  }

  const size_t n = serializeJson(doc, out->json, sizeof(out->json));
  /* 二次确认：即使 measureJson 与实际序列化长度不一致（例如库版本差异），
   * 也必须在这里发现，而不是把半截载荷发出去。
   *
   * ⚠️ **实测记录（不要误读为"两条都被覆盖了"）**：
   *    只删掉上面那道容量闸门时，**用例仍然全绿** ——
   *    因为这一道会接住。反过来只删这一道也一样。
   *    也就是说它们**互为冗余**：任一道单独存在就足以拦住截断，
   *    而 T41 只证明了"**两道都删才会红**"。
   *    这是**有意的纵深防御**（一道用"先量"、一道用"实际写入量"，
   *    两者失效的原因不同：库的 measure 与实际序列化不一致时，
   *    只有后一道能发现），但**不能声称每道都有独立用例覆盖**。 */
  if (n != need) {
    out->json[0] = 0;
    out->len = 0;
    out->truncated = 1;
    return 0;
  }
  out->len = n;
  return 1;
}
