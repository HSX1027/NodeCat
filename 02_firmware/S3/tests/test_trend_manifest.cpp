/**
 * @file test_trend_manifest.cpp
 * @brief 热梗清单（从网络来的一份 JSON）的解析与校验（T49）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么对这份数据的信任度**低于**用户自己的配置
 * ══════════════════════════════════════════════════════════════════════════
 * `net.json` 是**用户写的**，而清单是**从网上下载的**。
 * 用户写错只害自己；清单被污染（或被恶意上游控制）会：
 *   · 让设备去任意主机取数据（**外泄 / SSRF**）；
 *   · 往卡上写一个**索引不认识的路径**，成为永远显示不出来的垃圾；
 *   · **覆盖内置素材** —— 而那是**不可逆**的，用户在没网时再也拿不回来。
 *
 * ⇒ 三条安全性质，每一条都有专门的用例：
 * ① 只表达"路径 <- URL"，解析不出的**整条丢弃**，不猜；
 * ② **每个 URL 都过 `url_policy`**（挡在数据进入系统之前）；
 * ③ **只接受索引里存在且 `builtin = 0` 的路径**。
 *
 * ⚠️ 第 ③ 条不是"下完再检查"，而是**在解析阶段就对照索引筛掉** ——
 *    这样坏数据连一次下载都不会触发。
 */
#include <cstdio>
#include <cstring>
#include <string>

#include "trend_manifest.h"
#include "meme_library.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/** 🔴 **统一在这里算长度**，不再手写数字。
 *
 * 我在这组用例里连写错两个长度（`14` 与 `12`，都比实际多 1）——
 * 因为把 `strlen(s) + 1` 的直觉带进来了，而解析器要的是**不含结尾 0** 的长度。
 * 手写长度的用例一旦错，错的断言会以"实现有问题"的样子出现，
 * 于是人会去改**对的实现**。
 * ⇒ 一律走这个包装：**数字从字符串来，不从我的记忆来。** */
static trend_status_t parse_at(const char* json, trend_manifest_t* m,
                               const char* const* allow = nullptr, int n = 0) {
  return trend_manifest_parse(json, json ? strlen(json) : 0, allow, n, m);
}
static trend_manifest_t P(const char* json, const char* const* allow = nullptr, int n = 0) {
  trend_manifest_t m;
  const trend_status_t st = trend_manifest_parse(json, strlen(json), allow, n, &m);
  if (st != TREND_OK) printf("       [diag] parse -> %s\n", trend_status_name(st));
  return m;
}

/** 从索引里取第一条可下载条目的路径（用例要用真实路径）。 */
static const char* first_downloadable(void) {
  for (int i = 0; i < meme_library_count(); ++i) {
    const meme_entry_t* e = meme_library_at(i);
    if (e && !e->builtin && e->file) return e->file;
  }
  return nullptr;
}
/** 从索引里取第一条内置条目的路径。 */
static const char* first_builtin(void) {
  for (int i = 0; i < meme_library_count(); ++i) {
    const meme_entry_t* e = meme_library_at(i);
    if (e && e->builtin && e->file) return e->file;
  }
  return nullptr;
}

static std::string item(const char* path, const char* url) {
  std::string s = "{\"items\":[{\"path\":\"";
  s += path; s += "\",\"url\":\""; s += url; s += "\"}]}";
  return s;
}

int main() {
  printf("=== 热梗清单（来自网络的数据，信任度低于用户配置）===\n\n");

  const char* dl = first_downloadable();
  const char* bi = first_builtin();
  printf("       [info] 索引里第一条可下载路径 = %s\n", dl ? dl : "(无)");
  printf("       [info] 索引里第一条内置路径   = %s\n", bi ? bi : "(无)");
  check(dl != nullptr && bi != nullptr, "索引里同时存在可下载与内置条目（后两组断言的前提）");
  if (!dl || !bi) { printf("\n前提不满足，无法继续\n"); return 1; }

  /* ---- 1. 正常清单 ---- */
  printf("\n[1] 正常清单\n");
  {
    const std::string j = item(dl, "https://cdn.images.io/a.jpg");
    trend_manifest_t m = P(j.c_str());
    check(m.count == 1, "**一条合法绑定被接受**");
    check(m.rejects_seen == 0, "没有丢弃");
    check(strcmp(m.items[0].path, dl) == 0, "路径保真");
    check(strcmp(m.items[0].url, "https://cdn.images.io/a.jpg") == 0, "URL 保真");
    check(trend_manifest_lookup(&m, dl) != nullptr, "**lookup 能按路径找到 URL**");
    check(trend_manifest_lookup(&m, "media/image/nope.jpg") == nullptr, "未知路径返回 nullptr");
    check(trend_manifest_lookup(nullptr, dl) == nullptr, "m=nullptr 安全");
    check(trend_manifest_lookup(&m, nullptr) == nullptr, "path=nullptr 安全");
  }

  /* ---- 2. 🔴 内置素材绝不允许被覆盖 ---- */
  printf("\n[2] 内置素材不可覆盖\n");
  {
    const std::string j = item(bi, "https://cdn.images.io/a.jpg");
    trend_manifest_t m = P(j.c_str());
    printf("       [info] count=%d rejects=%d reason=%u\n",
           m.count, m.rejects_seen, m.rejects_recorded ? m.rejects[0].reason : 0);
    /* 🔴 这是本组最重要的一条：覆盖内置素材**不可逆** ——
     *    用户在没网时就再也拿不回那张图了。 */
    check(m.count == 0, "**内置路径被拒（count = 0）**");
    check(m.rejects_seen == 1, "记为一条丢弃（用户能看出清单有问题）");
    check(m.rejects_recorded == 1 && m.rejects[0].reason == TREND_REJECT_BUILTIN,
          "**原因明确是 BUILTIN**（与\"路径不存在\"区分开）");
    check(trend_manifest_lookup(&m, bi) == nullptr, "lookup 也取不到它");
  }

  /* ---- 3. 🔴 索引里不存在 / 路径穿越 ---- */
  printf("\n[3] 未知路径\n");
  {
    trend_manifest_t a = P(item("media/image/999_made_up.jpg", "https://cdn.images.io/a.jpg").c_str());
    check(a.count == 0 && a.rejects_seen == 1, "**索引没有的路径被拒**（否则是卡上的垃圾）");
    check(a.rejects[0].reason == TREND_REJECT_UNKNOWN_PATH, "原因是 UNKNOWN_PATH");

    /* 路径穿越：即使它"看起来像"合法路径也必须拒 —— 因为索引里没有 */
    trend_manifest_t b = P(item("../../etc/passwd", "https://cdn.images.io/a.jpg").c_str());
    check(b.count == 0, "**穿越路径被拒**（索引里不存在）");
    trend_manifest_t c = P(item("media/image/../image/100_trend1.jpg", "https://cdn.images.io/a.jpg").c_str());
    check(c.count == 0, "**含 `..` 的路径被拒**（不与索引字面相等）");
    /* 绝对路径同样拒 */
    trend_manifest_t d = P(item("/sdcard/media/image/100_trend1.jpg", "https://cdn.images.io/a.jpg").c_str());
    check(d.count == 0, "**绝对路径被拒**");
  }

  /* ---- 4. 🔴 每个 URL 都过 url_policy ---- */
  printf("\n[4] URL 策略\n");
  {
    struct T { const char* url; bool ok; const char* why; };
    const T ts[] = {
      { "https://cdn.images.io/a.jpg",      true,  "合法 HTTPS" },
      { "http://cdn.images.io/a.jpg",       false, "**明文 HTTP**" },
      { "https://192.168.1.1/a.jpg",        false, "**内网 IP**" },
      { "https://router.local/a.jpg",       false, "**mDNS 内网名字**" },
      { "https://good.com@evil.io/a.jpg",   false, "**userinfo 欺骗形态**" },
      { "https://cdn.images.io/a.jpg#frag", false, "片段" },
      { "ftp://cdn.images.io/a.jpg",        false, "非 HTTPS" },
      { "file:///etc/passwd",               false, "**本地文件协议**" },
    };
    for (size_t i = 0; i < sizeof(ts)/sizeof(ts[0]); ++i) {
      trend_manifest_t m = P(item(dl, ts[i].url).c_str());
      const bool got = (m.count == 1);
      if (got == ts[i].ok) {
        ++g_pass;
        printf("  PASS %s %s\n", ts[i].ok ? "接受" : "拒绝", ts[i].why);
      } else {
        ++g_fail;
        printf("  FAIL 期望%s 实得%s —— %s\n", ts[i].ok ? "接受" : "拒绝",
               got ? "接受" : "拒绝", ts[i].why);
      }
      if (!ts[i].ok) {
        check(m.rejects_seen == 1 && m.rejects[0].reason == TREND_REJECT_URL,
              "  原因记为 URL（与路径问题区分）");
      }
    }
  }

  /* ---- 5. 白名单在这一层也生效 ---- */
  printf("\n[5] 白名单\n");
  {
    const char* wl[] = { "cdn.images.io" };
    trend_manifest_t a = P(item(dl, "https://cdn.images.io/a.jpg").c_str(), wl, 1);
    check(a.count == 1, "**命中白名单 -> 接受**");
    trend_manifest_t b = P(item(dl, "https://other.io/a.jpg").c_str(), wl, 1);
    check(b.count == 0 && b.rejects[0].reason == TREND_REJECT_URL,
          "**白名单外 -> 拒绝**（清单绕不过用户设的边界）");
    /* 后缀绕过 */
    trend_manifest_t c = P(item(dl, "https://cdn.images.io.evil.io/a.jpg").c_str(), wl, 1);
    check(c.count == 0, "**后缀包含不被当成命中**（承接 T47/T48）");
  }

  /* ---- 6. 条目级失败不牵连整体 ---- */
  printf("\n[6] 逐条丢弃\n");
  {
    std::string j = "{\"items\":["
                    "{\"path\":\"" + std::string(dl) + "\",\"url\":\"https://cdn.images.io/ok.jpg\"},"
                    "{\"path\":\"media/image/nope.jpg\",\"url\":\"https://cdn.images.io/a.jpg\"},"
                    "{\"path\":\"" + std::string(bi) + "\",\"url\":\"https://cdn.images.io/b.jpg\"},"
                    "{\"path\":\"" + std::string(dl) + "\",\"url\":\"http://plain.io/c.jpg\"}"
                    "]}";
    trend_manifest_t m = P(j.c_str());
    printf("       [info] count=%d rejects=%d\n", m.count, m.rejects_seen);
    check(m.count == 1, "**只有那一条合法的被接受**");
    check(m.rejects_seen == 3, "**三条坏的各记一次**");
    check(strcmp(m.items[0].url, "https://cdn.images.io/ok.jpg") == 0, "接受的是第一条");
  }

  /* ---- 7. 重复路径：保留先出现的 ---- */
  printf("\n[7] 重复路径\n");
  {
    std::string j = "{\"items\":["
                    "{\"path\":\"" + std::string(dl) + "\",\"url\":\"https://cdn.images.io/first.jpg\"},"
                    "{\"path\":\"" + std::string(dl) + "\",\"url\":\"https://cdn.images.io/second.jpg\"}"
                    "]}";
    trend_manifest_t m = P(j.c_str());
    check(m.count == 1, "同一路径只保留一条");
    check(strcmp(m.items[0].url, "https://cdn.images.io/first.jpg") == 0,
          "**保留先出现的那条**（后写的不能悄悄覆盖前写的）");
    check(m.rejects_seen == 1 && m.rejects[0].reason == TREND_REJECT_DUP,
          "重复项被记为 DUP");
  }

  /* ---- 8. 坏 JSON 必须报错 ---- */
  printf("\n[8] 坏 JSON\n");
  {
    {
      trend_manifest_t m;
      check(parse_at("not json", &m) == TREND_ERR_NOT_JSON,
            "非 JSON -> NOT_JSON");
      check(parse_at("{\"items\":[]", &m) == TREND_ERR_NOT_JSON,
            "**截断（括号不配平）-> NOT_JSON**");
      check(parse_at("{\"items\":", &m) == TREND_ERR_NOT_JSON,
            "截断 -> NOT_JSON");
      check(parse_at("{}", &m) == TREND_ERR_NO_ITEMS,
            "没有 items -> NO_ITEMS");
      /* ⚠️ 这里我一开始把断言写反了：我期望 NO_ITEMS，而实现返回 **BAD_ITEM** ——
            *    而**实现是对的**：`items` 键在、类型不对，与"根本没有这个键"
            *    是两类问题（要被改的东西不同）。测试跟着实现改，
            *    并把这条区分写在这里。 */
            check(parse_at("{\"items\":\"x\"}", &m) == TREND_ERR_BAD_ITEM,
            "**items 键在但类型不对 -> BAD_ITEM**（与\"没有 items\"区分）");
      check(parse_at("[1,2]", &m) == TREND_ERR_NOT_JSON,
            "顶层是数组 -> NOT_JSON");
      check(parse_at("", &m) == TREND_ERR_EMPTY, "空 -> EMPTY");
      check(trend_manifest_parse(nullptr, 0, nullptr, 0, &m) == TREND_ERR_NULL, "nullptr -> NULL");
      check(trend_manifest_parse("{}", 2, nullptr, 0, nullptr) == TREND_ERR_NULL, "out=nullptr -> NULL");
      /* 条目不是对象 */
      check(parse_at("{\"items\":[1]}", &m) == TREND_ERR_BAD_ITEM,
            "条目不是对象 -> BAD_ITEM");
    }
    /* 空清单是合法的（上游这阵子没有热梗）—— 与"坏清单"不同 */
    {
      trend_manifest_t m = P("{\"items\":[]}");
      check(m.count == 0 && m.rejects_seen == 0,
            "**空清单合法**（count=0 且 rejects=0，与清单一堆坏条目不同）");
    }
  }

  /* ---- 9. 前向兼容：不认识的字段与缺失的字段 ---- */
  printf("\n[9] 前向兼容\n");
  {
    /* 多一个不认识的字段：不该让整条作废 */
    std::string j = "{\"items\":[{\"path\":\"" + std::string(dl) +
                    "\",\"mood\":\"excited\",\"url\":\"https://cdn.images.io/a.jpg\","
                    "\"expires\":12345}]}";
    trend_manifest_t m = P(j.c_str());
    check(m.count == 1, "**不认识的字段被忽略，不影响该条**（上游可加字段）");
    /* 缺 url */
    std::string j2 = "{\"items\":[{\"path\":\"" + std::string(dl) + "\"}]}";
    trend_manifest_t m2 = P(j2.c_str());
    check(m2.count == 0 && m2.rejects[0].reason == TREND_REJECT_NO_PATH,
          "缺 url -> NO_PATH（丢弃该条）");
    /* 缺 path */
    trend_manifest_t m3 = P("{\"items\":[{\"url\":\"https://cdn.images.io/a.jpg\"}]}");
    check(m3.count == 0 && m3.rejects[0].reason == TREND_REJECT_NO_PATH, "缺 path -> NO_PATH");
    /* 顶层键顺序不影响 */
    std::string j4 = "{\"version\":1,\"items\":[{\"path\":\"" + std::string(dl) +
                     "\",\"url\":\"https://cdn.images.io/a.jpg\"}],\"generated\":\"x\"}";
    trend_manifest_t m4 = P(j4.c_str());
    check(m4.count == 1, "**items 不在第一个键也能找到**");
  }

  /* ---- 10. 超量 ---- */
  printf("\n[10] 超量\n");
  {
    std::string j = "{\"items\":[";
    for (int i = 0; i < TREND_MAX_ITEMS + 3; ++i) {
      if (i) j += ",";
      j += "{\"path\":\"" + std::string(dl) + "\",\"url\":\"https://cdn.images.io/a.jpg\"}";
    }
    j += "]}";
    trend_manifest_t m;
    const trend_status_t st = trend_manifest_parse(j.c_str(), j.size(), nullptr, 0, &m);
    printf("       [info] 超量 -> %s count=%d rejects=%d\n",
           trend_status_name(st), m.count, m.rejects_seen);
    /* 重复路径会先被 DUP 丢掉，所以 count 停在 1；关键是**不越界** */
    check(m.count <= TREND_MAX_ITEMS, "**count 不超上限**（不越界写 items）");
    check(st == TREND_OK || st == TREND_ERR_TOO_MANY, "要么明确 TOO_MANY 要么正常结束");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
