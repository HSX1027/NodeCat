#ifndef MEDIA_PATH_H
#define MEDIA_PATH_H

/**
 * @file media_path.h
 * @brief **相对媒体路径 → `(类型, 文件名)`** 的纯逻辑解析。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么需要它（具体缺口）
 * ══════════════════════════════════════════════════════════════════════════
 * `media_store_read()` 的签名是 `(media_type_t type, const char* name, ...)`，
 * 而 `meme_library` 的索引里存的是**相对路径**（`"media/image/001_cheer.bmp"`）。
 * 两者对不上 ⇒ 设备侧无法按索引取到图片字节。
 * 这正是 v0.8.35/36 记下的**最后一条阻塞**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么单独成一个模块，而不是写进 `media_store.cpp`
 * ══════════════════════════════════════════════════════════════════════════
 * `media_store.cpp` 依赖 ESP-IDF 的 VFS/FAT（`fopen`/`esp_vfs_fat_info`），
 * **在宿主机上编不过**，所以它**至今没有任何宿主用例**。
 *
 * 而"把路径拆成类型与文件名"是**纯字符串逻辑** —— 拆出来之后，
 * 它就能在宿主机上被逐条断言，**包括那些最该被断言的安全规则**：
 *   · 绝对路径、`..`、多余斜杠、未知目录、空文件名 —— 必须**全部拒绝**。
 *
 * ⚠️ 判据只认**精确前缀**，不做"包含 `..` 就拒绝"这种粗糙检查 ——
 *    后者会同时拒掉合法名字（如 `a..b.bmp`），而前者才是真正的语义。
 */

#include <stddef.h>
#include "media_store.h"   /* media_type_t：解析结果要与它对齐 */

#ifdef __cplusplus
extern "C" {
#endif

/** 解析结果。 */
typedef struct {
  media_type_t type;      /**< 由目录决定 */
  char name[128];         /**< 纯文件名（不含任何目录分隔符） */
} media_path_t;

/** 目录前缀，与 `media_store.cpp` 的 `kDirRel` **必须一致**
 * （由 T31 交叉断言，而不是靠人记得同步）。 */
const char* media_path_dir(media_type_t t);

/**
 * @brief 把 `"media/image/001_cheer.bmp"` 解析成 `(MEDIA_TYPE_IMAGE, "001_cheer.bmp")`。
 *
 * @param rel  相对路径（**必须以 `media/<type>/` 开头**）
 * @param out  结果
 * @return 1 = 成功；0 = 拒绝（`out` 未被改动）
 *
 * 拒绝规则（每一条都对应一类真实事故）：
 *   · `nullptr` / 空串
 *   · **不以 `media/` 开头** ⇒ 不是媒体路径
 *   · 目录不是 `image`/`music`/`text` 之一 ⇒ 未知类型
 *   · 文件名**为空**（路径以 `/` 结尾）
 *   · 文件名里还有 `/` 或 `\` ⇒ 企图再下钻一层
 *   · 文件名是 `.` 或 `..`，或**含 `..` 段** ⇒ 目录穿越
 *   · 结果超出 `out->name` 容量
 */
int media_path_parse(const char* rel, media_path_t* out);

#ifdef __cplusplus
}
#endif

#endif /* MEDIA_PATH_H */
