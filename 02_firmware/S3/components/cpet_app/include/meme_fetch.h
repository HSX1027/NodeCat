/**
 * @file meme_fetch.h
 * @brief **把"下载一张热梗"接到索引上**：按情绪+标签选出一个**可下载**条目，
 *        从索引里取出它**该落到的路径**，再发起下载。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么需要这一层（本轮补的是哪条缝）
 * ══════════════════════════════════════════════════════════════════════════
 * 到 v0.8.69 为止，这条链路的每一段都在：
 *
 *   `download` 动词 → `OP_DOWNLOAD` → `hal.media_fetch()` → `media_downloader`
 *   → TF 卡；而 `meme_render` 会用 `provider(entry->file)` 去取卡上的字节。
 *
 * **而中间没有任何东西把它们连起来。** 索引里那三条热梗条目
 * （`media/image/100_trend1.jpg` 等，`builtin = 0`）**指向的文件名是固定的**，
 * 但**没有任何代码**规定"下载必须落到那个名字上" ——
 * 全仓库搜 `trend_hot` 只能搜到索引表自己。
 *
 * 后果很具体：AI 得**自己猜**出 `100_trend1.jpg` 这个内部命名，
 * 填进 `download` 的 `name` 参数，才可能让热梗真的显示出来。
 * 而提示词里并没有这个约定（也不该有 —— 内部编号不该成为 AI 的契约）。
 * ⇒ 结果是：**热梗永远显示不出来，且没有任何地方报错**。
 *
 * 本层就是把约定**变成代码**：路径**从索引取**，不由调用方拼。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * ⚠️ 三条刻意的取舍（写出来，而不是留给以后的人去发现）
 * ══════════════════════════════════════════════════════════════════════════
 * ① **只选 `builtin = 0` 的条目。** 内置素材（`builtin = 1`）随卡发布，
 *    被网络内容**覆盖掉**是不可逆的损失 —— 用户在没网时就再也拿不回那张图了。
 *    所以本函数对内置条目**一律拒绝**，而不是"允许覆盖"。
 *
 * ② **本层不碰 HTTP。** 它只决定"下什么、落到哪"，真正的传输交给
 *    `media_fetch` 回调。这样"选条目 / 取路径"是**纯逻辑**，
 *    可以在宿主机上逐项断言（本项目的惯例：能抽成纯函数的就不接 I/O）。
 *
 * ③ **不做资源仲裁。** 与 `meme_render` 同一分工：读卡属于被仲裁资源，
 *    但"取字节/写字节"由回调承担，仲裁由设备侧在回调里做。
 */
#ifndef MEME_FETCH_H
#define MEME_FETCH_H

#include <stdint.h>
#include <stddef.h>
#include "meme_library.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 发起下载的回调。**设备侧走 `media_downloader`，宿主用例走内存表。**
 *
 * @param path 卡片相对路径（**由索引给出**，不是调用方拼的）
 * @param type 0=image 1=music 2=text 3=voice（与 `media_store` 的编号一致）
 * @param url  HTTP(S) URL
 * @return 1 = 已受理，0 = 未受理
 *
 * ⚠️ 与 `meme_provider_fn` 同为**裸函数指针** —— 不引入 std::function，
 *    因为这条链路的两个回调都要在设备侧注册。
 */
typedef int (*meme_fetch_fn)(const char* path, uint8_t type, const char* url, void* user);

/** 结果状态。**细分到调用方能决定下一步做什么。** */
typedef enum {
  MEME_FETCH_OK = 0,
  MEME_FETCH_ERR_BAD_ARG,      /**< 参数为空 / 情绪越界 */
  MEME_FETCH_ERR_NO_ENTRY,     /**< 该情绪+标签下没有**可下载**的条目 */
  MEME_FETCH_ERR_NO_PATH,      /**< 条目存在但路径非法（索引坏了）*/
  MEME_FETCH_ERR_NOT_ALLOWED,  /**< 命中的是内置条目 —— **不允许被覆盖** */
  MEME_FETCH_ERR_REJECTED      /**< 回调拒绝受理（没网 / 卡不在 / 下载失败）*/
} meme_fetch_status_t;

const char* meme_fetch_status_name(meme_fetch_status_t s);

/** 选择结果详情。 */
typedef struct {
  meme_fetch_status_t status;
  const meme_entry_t* chosen;  /**< 选中的条目（失败时为 nullptr）*/
  char  path[96];              /**< **从索引取出的**卡片相对路径 */
  int   candidates;            /**< 该情绪+标签下有几个可下载条目（诊断用）*/
} meme_fetch_result_t;

/**
 * @brief **只做映射，不做下载**：按情绪+标签选出一个可下载条目，
 *        并从索引里取出它该落到的卡片路径。
 *
 * 这是本层真正的价值所在，也是**设备侧会调的那一个**：
 * `hal_bridge` 的 `media_fetch()` 在读到一个 `trend:<mood>:<tag>` 形式的
 * `name_hint` 时，用它把"AI 想下的是哪个热梗"翻译成**索引里那个文件名**。
 *
 * 与 `meme_fetch_url()` 分开导出，是因为**"决定下到哪"与"发起下载"
 * 是两件事**：前者是纯逻辑（可逐项断言），后者要网络。
 * 合成一个函数的话，设备侧就没法只借前者。
 *
 * @param out_path 输出：卡片相对路径（**来自索引**）
 * @param out_cap  `out_path` 的容量（含结尾 0）
 * @param out_entry 输出：选中的条目（可传 nullptr）
 * @return 状态；`MEME_FETCH_OK` 时 `out_path` 有效
 */
meme_fetch_status_t meme_fetch_resolve(meme_mood_t mood, uint16_t want_tags,
                                       uint32_t seed,
                                       char* out_path, size_t out_cap,
                                       const meme_entry_t** out_entry);

/**
 * @brief 按情绪 + 标签选一个可下载条目，取它的索引路径，发起下载。
 *
 * @param mood     想要的情绪
 * @param want_tags 标签掩码（0 = 不限）
 * @param url      HTTP(S) URL（必填）
 * @param fn       下载回调（必填）
 * @param user     回调透传
 * @param seed     选择种子：**同 seed 同结果**（与 `meme_render` 同一约定）
 * @param res      结果（可传 nullptr）
 * @return `res->status` 的同值
 *
 * 逐候选轮转重试，与 `meme_render` 同一规则：某个条目的下载被拒
 * （例如 URL 失配、网络失败）就换下一条，并**如实计数**。
 */
meme_fetch_status_t meme_fetch_url(meme_mood_t mood, uint16_t want_tags,
                                   const char* url,
                                   meme_fetch_fn fn, void* user,
                                   uint32_t seed,
                                   meme_fetch_result_t* res);

#ifdef __cplusplus
}
#endif

#endif /* MEME_FETCH_H */
