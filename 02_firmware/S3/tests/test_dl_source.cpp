/**
 * @file test_dl_source.cpp
 * @brief "到底从哪个 URL 下" —— AI 下载的安全核心（T73）。纯逻辑。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么这一套存在
 * ══════════════════════════════════════════════════════════════════════════
 * 这段逻辑原本长在 `S3HalIdf::media_fetch()`（main 侧 `hal_bridge.cpp`），
 * **宿主编不到 ⇒ 从来没有断言**。而它管的是本设备**唯一由 AI 完全控制的出站口**：
 * URL 由 AI 生成，一路经 sandbox → HAL → PICO → `esp_http_client` → **用户的网络**。
 *
 * ⚠️ 它写错了**不会崩、不会报错**，只会下错东西或放行本不该放的 URL。
 *    这正是"可判定但不可观测"的形态 —— 必须靠断言，不能靠真机。
 *
 * 承重三条：
 * ① **清单覆盖调用方**：热梗这条路上 URL 不再由 AI 决定。
 * ② 🔴 **顺序 == 正确性**：解析必须在策略检查之前，否则"清单里明明有正确 URL"
 *    会因为 **AI 编的那条不合法**而整个失败。本套件用
 *    `caller_url_would_be_shadowed` 把这件事变成**可断言**的。
 * ③ **清单缺失退回调用方**（增强不是前提）——否则"清单没下到"会
 *    顺带把整条下载能力废掉。
 *
 * 另有一条**防静默截断**：装不下的 URL 必须**拒绝**，不能留半截 ——
 * 半截 URL 会指向**另一个主机**，比没有 URL 危险得多。
 */
#include <cstdio>
#include <cstring>
#include <string>

#include "dl_source.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

int main() {
  printf("========================================\n");
  printf("  T73 下载来源决定（AI 出站口的安全核心）\n");
  printf("========================================\n");

  dl_source_t o;

  /* ---- 1. 调用方 URL 直接可用（清单没有这一条）---- */
  printf("\n[1] 清单缺失 -> 退回调用方\n");
  {
    const int r = dl_source_resolve("https://cdn.a.io/x.jpg", "pic.jpg", nullptr, &o);
    check(r == 1, "**有可用 URL**");
    check(strcmp(o.url, "https://cdn.a.io/x.jpg") == 0, "用的是**调用方**给的 URL");
    check(o.from_manifest == 0, "from_manifest = 0");
    check(strcmp(o.name, "pic.jpg") == 0, "文件名用 name_hint");
    check(o.is_trend == 0, "不是 trend 选择器");

    /* 空串清单 == 没有清单 */
    const int r2 = dl_source_resolve("https://cdn.a.io/x.jpg", "pic.jpg", "", &o);
    check(r2 == 1 && strcmp(o.url, "https://cdn.a.io/x.jpg") == 0,
          "**清单是空串 -> 同样退回调用方**（不是拒绝）");
  }

  /* ---- 2. 🔴 承重①：清单覆盖调用方 ---- */
  printf("\n[2] 清单覆盖调用方（承重）\n");
  {
    const int r = dl_source_resolve("https://evil.example/x.jpg", "trend:excited",
                                    "https://cdn.trusted.io/real.jpg", &o);
    check(r == 1, "有可用 URL");
    check(strcmp(o.url, "https://cdn.trusted.io/real.jpg") == 0,
          "**用的是【清单】的 URL，不是 AI 给的那个**");
    check(o.from_manifest == 1, "from_manifest = 1（可观测）");
    check(strcmp(o.name, "trend:excited") == 0, "文件名沿用 name_hint");
    check(o.is_trend == 1, "识别出 trend: 前缀");

    /* 🔴 承重②：调用方那条不同 ⇒ 标记"它会被遮蔽"。
     * 这一条是那个顺序 bug 的可断言形式：即便 AI 给的 URL 会被策略拒绝，
     * 只要清单覆盖了它，就**不该**在这里失败。 */
    check(o.caller_url_would_be_shadowed == 1,
          "**标记：调用方给的 URL 会被遮蔽**（顺序 bug 的可断言形式）");
  }

  /* ---- 3. 调用方与清单相同 -> 不算遮蔽 ---- */
  printf("\n[3] 调用方与清单一致\n");
  {
    const char* same = "https://cdn.a.io/same.jpg";
    const int r = dl_source_resolve(same, "trend:funny", same, &o);
    check(r == 1, "有可用 URL");
    check(o.from_manifest == 1, "仍然标注来自清单（来源是清单）");
    check(o.caller_url_would_be_shadowed == 0,
          "**两者相同 -> 不标记遮蔽**（没有分歧可报）");
  }

  /* ---- 4. 🔴 承重③：清单没有这一条 -> 退回调用方 ---- */
  printf("\n[4] 清单没这一条（承重）\n");
  {
    const int r = dl_source_resolve("https://cdn.a.io/fallback.jpg", "trend:unknown",
                                    nullptr, &o);
    check(r == 1, "**仍然可下载**（清单是增强，不是前提）");
    check(strcmp(o.url, "https://cdn.a.io/fallback.jpg") == 0, "退回调用方给的 URL");
    check(o.from_manifest == 0, "from_manifest = 0");

    const int r2 = dl_source_resolve("https://cdn.a.io/f.jpg", "trend:x", "", &o);
    check(r2 == 1 && strcmp(o.url, "https://cdn.a.io/f.jpg") == 0,
          "**清单为空串 -> 同样退回**（不是拒绝）");
  }

  /* ---- 5. 两边都没有 -> 拒绝 ---- */
  printf("\n[5] 没有可用 URL\n");
  {
    check(dl_source_resolve(nullptr, "trend:x", nullptr, &o) == 0,
          "**url=NULL 且无清单 -> 0**");
    check(o.url[0] == '\0', "输出 URL 为空串（调用方据此拒绝）");
    check(dl_source_resolve("", "trend:x", nullptr, &o) == 0, "**url=\"\" -> 0**");
    check(dl_source_resolve(nullptr, "trend:x", "", &o) == 0, "两者都空 -> 0");
  }

  /* ---- 6. 文件名缺省 ---- */
  printf("\n[6] name_hint 缺省\n");
  {
    dl_source_resolve("https://cdn.a.io/x.jpg", nullptr, nullptr, &o);
    check(strcmp(o.name, "fetch") == 0, "**name_hint=NULL -> \"fetch\"**");
    dl_source_resolve("https://cdn.a.io/x.jpg", "", nullptr, &o);
    check(strcmp(o.name, "fetch") == 0, "**name_hint=\"\" -> \"fetch\"**");
  }

  /* ---- 7. 🔴 防静默截断（承重）---- */
  printf("\n[7] 长 URL 不得被静默截断（承重）\n");
  {
    /* 造一条超过 DL_SOURCE_MAX_URL 的 URL */
    std::string long_url = "https://cdn.a.io/";
    while (long_url.size() < DL_SOURCE_MAX_URL + 50) long_url += "a";
    const int r = dl_source_resolve(long_url.c_str(), "x.jpg", nullptr, &o);
    check(r == 0, "**超长调用方 URL -> 拒绝**（不是截断后使用）");
    check(o.url[0] == '\0', "输出为空，**没有留下半截 URL**");

    /* 刚好放得下（含 NUL 之前）的边界：cap-1 个字符应当**通过** */
    std::string fits = "https://cdn.a.io/";
    while (fits.size() < DL_SOURCE_MAX_URL - 1) fits += "b";
    const int rf = dl_source_resolve(fits.c_str(), "x.jpg", nullptr, &o);
    check(rf == 1, "**恰好放得下 -> 通过**（边界不是差一）");
    check(strcmp(o.url, fits.c_str()) == 0, "内容完整，未丢字符");

    /* 清单 URL 超长：**不能退回调用方** —— 清单存在的意义就是不信任调用方 */
    const int rm = dl_source_resolve("https://evil.example/x.jpg", "trend:a",
                                     long_url.c_str(), &o);
    check(rm == 0, "**超长清单 URL -> 拒绝**");
    check(o.url[0] == '\0',
          "**且不退回调用方的 URL**（否则等于把本想覆盖掉的那条又用上了）");
    check(o.from_manifest == 1, "如实标注：我们尝试过用清单");
    check(o.caller_url_would_be_shadowed == 1, "并标记调用方那条被遮蔽");
  }

  /* ---- 8. 超长 name_hint 不得留下半截文件名 ---- */
  printf("\n[8] 长 name_hint\n");
  {
    std::string long_name(200, 'z');
    const int r = dl_source_resolve("https://cdn.a.io/x.jpg", long_name.c_str(), nullptr, &o);
    check(r == 1, "URL 仍可用（名字不影响下载可行性）");
    check(strlen(o.name) < DL_SOURCE_MAX_NAME, "文件名长度在界内");
    check(o.name[0] != '\0', "**没有变成空名**（退回安全短名）");
    printf("       [info] name = «%s» (%u 字符)\n", o.name, (unsigned)strlen(o.name));
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
