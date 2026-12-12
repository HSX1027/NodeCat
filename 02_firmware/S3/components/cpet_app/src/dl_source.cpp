/**
 * @file dl_source.cpp
 * @brief "到底从哪个 URL 下"的决定逻辑。规则与理由见 dl_source.h。
 */
#include "dl_source.h"

#include <stdio.h>
#include <string.h>

/* 安全复制：总是以 NUL 结尾，且**不静默截断**（返回值告诉调用方是否被截断）。
 * 截断的 URL 比没有 URL 更糟 —— 它会指向一个**别的**主机。 */
static int copy_bounded(char* dst, size_t cap, const char* src) {
  if (!dst || cap == 0) return 0;
  dst[0] = '\0';
  if (!src) return 0;
  const size_t n = strlen(src);
  if (n >= cap) {
    /* 装不下：明确返回 0（被截断），并由调用方决定怎么办。
     * 这里**不**留下一个半截字符串 —— 那才是危险的形态。 */
    return 0;
  }
  memcpy(dst, src, n + 1);
  return 1;
}

int dl_source_resolve(const char* url,
                      const char* name_hint,
                      const char* manifest_url,
                      dl_source_t* out) {
  if (!out) return 0;
  memset(out, 0, sizeof(*out));

  const char* u = url ? url : "";

  /* ── 文件名建议 ───────────────────────────────────────────────────────
   * 规则与原来一致：name_hint 有值就用它，否则用 "fetch"。
   * ⚠️ `trend:` 选择器**本身不是文件名** —— 真正的名字由调用方解析后
   *    作为 name_hint 传进来（见 hal_bridge 的 resolve_trend_hint）。
   *    所以这里只做"有没有给"的判断。 */
  const char* nm = (name_hint && name_hint[0]) ? name_hint : "fetch";
  if (!copy_bounded(out->name, sizeof(out->name), nm)) {
    /* 名字装不下：退回一个安全的短名，而不是留半截。
     * 文件名会被 media_store 清洗，所以这里只要不截断就不会误指。 */
    copy_bounded(out->name, sizeof(out->name), "fetch");
  }
  out->is_trend = (name_hint && strncmp(name_hint, "trend:", 6) == 0) ? 1 : 0;

  /* ── ① 清单优先 ───────────────────────────────────────────────────────
   * 清单里有这一条 ⇒ **以清单为准**，并记下"调用方那条被遮蔽了"。
   * 这正是 v0.8.74 的实质：热梗这条路上的 URL 不再由 AI 决定。 */
  if (manifest_url && manifest_url[0]) {
    if (!copy_bounded(out->url, sizeof(out->url), manifest_url)) {
      /* 清单 URL 装不下 ⇒ 不能截断使用（会指向别的主机）。
       * 退回调用方给的 URL 是**更安全**的选择吗？
       * 不是 —— 清单存在的意义就是不信任调用方。
       * ⇒ 宁可**拒绝**（返回 0），也不退回一个我们本想覆盖掉的 URL。 */
      out->url[0] = '\0';
      out->from_manifest = 1;      /* 如实标注：我们**尝试**用清单 */
      out->caller_url_would_be_shadowed = (u[0] != '\0') ? 1 : 0;
      return 0;
    }
    out->from_manifest = 1;
    /* 调用方给的与清单不同 ⇒ 它**会被遮蔽**。
     * 若那条 URL 本身不合法，**不该**因此让下载失败 —— 见头文件规则②。 */
    if (u[0] && strcmp(u, manifest_url) != 0)
      out->caller_url_would_be_shadowed = 1;
    return 1;
  }

  /* ── ② 清单没有这一条 ⇒ 退回调用方给的 URL ────────────────────────────
   * ⚠️ 这是刻意的：清单是**增强**不是**前提**。
   *    变成硬前提会让"清单没下到"顺带把整条下载能力废掉。 */
  out->from_manifest = 0;
  if (!u[0]) {
    out->url[0] = '\0';
    return 0;                       /* 两边都没有 ⇒ 没有可用 URL */
  }
  if (!copy_bounded(out->url, sizeof(out->url), u)) {
    out->url[0] = '\0';             /* 装不下 ⇒ 拒绝，不截断 */
    return 0;
  }
  return 1;
}
