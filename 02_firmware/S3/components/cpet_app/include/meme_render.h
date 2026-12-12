#ifndef MEME_RENDER_H
#define MEME_RENDER_H

/**
 * @file meme_render.h
 * @brief **把"库里有张图"变成"屏幕上真有张图"**：情绪 → 检索 → 取字节 → 解码 → 贴图。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么需要一个独立的粘合层
 * ══════════════════════════════════════════════════════════════════════════
 * 到 v0.8.33 为止，四个零件都独立测过了：
 *
 *   `meme_library`（检索）· `image_bmp`（解码）· `ui_render`（贴图）· `emotion_engine`（情绪）
 *
 * 但**没有任何东西把它们串起来** —— 这正是本项目反复栽的那个坑
 * （`架构与逻辑.md` §四之一："能力存在、已实现、能落盘，但**没有人调用**"，
 * 已累计 11 例）。零件各自绿，通路不存在。
 *
 * 所以本模块**每一个零件都很薄**，它的价值在于**它们之间的接口**：
 * 取字节失败怎么办 · 解码失败要不要换一张 · 图片比画布大怎么办 · 一张都放不下怎么办。
 * 这些缝隙**只有串起来才会暴露**，而它们可以在宿主机上端到端断言。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * ⚠️ 三条已知的取舍（写出来，而不是留给以后的人去发现）
 * ══════════════════════════════════════════════════════════════════════════
 * ① **中途失败要换一张，而不是整件事失败。**
 *    "想发张图"是用户能直接感觉到的意图。某一 *张* 图坏了不该让它落空 ——
 *    所以逐候选重试，并**如实报告跳过几张**（`skipped`），而不是静默换图。
 *
 * ② **解码缓冲按"目标区域"给，不是按"原图尺寸"给**（见 `MemeRenderBuf`）。
 *    因为本模块**不解码再缩放**，而是**按目标尺寸直接取样解码**：
 *    对一张 2000×2000 的图，后者内存小几个数量级。
 *    代价是：大图缩小时只用**最近邻**（与 `ui_render_bitmap` 的取样一致），
 *    且**图必须二进制上先解出"目的尺寸"这一步** —— 本模块用
 *    `img_bmp_decode_scale()` 做到这一点。
 *
 * ③ **本模块不做资源仲裁**。读 TF 卡属于被仲裁资源，但"取字节"由 `provider` 承担，
 *    仲裁由调用方（设备侧）在 provider 里做 —— 与 `app_invoke` 的分工一致：
 *    本层只算"要什么"，不决定"现在能不能"。
 */

#include <stdint.h>
#include <stddef.h>
#include "meme_library.h"
#include "ui_render.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 一段只读字节（图片文件内容）。 */
typedef struct {
  const uint8_t* data;
  size_t len;
} meme_blob_t;

/**
 * @brief 取字节的回调。**设备侧读 TF 卡，宿主用例读内存表。**
 *
 * @return 1 = 取到（`out->data`/`out->len` 有效）；0 = 取不到（不存在/读失败）
 *
 * ⚠️ 返回的指针必须在 `meme_render_show()` 返回前保持有效。
 */
typedef int (*meme_provider_fn)(const char* path, meme_blob_t* out, void* user);

/** 显示结果。**细分到"用户能理解"的程度** —— 笼统的"失败了"没法排查。 */
typedef enum {
  MEME_SHOW_OK = 0,
  MEME_SHOW_ERR_NO_CANDIDATE,   /**< 该情绪+标签下检索为空（库/标签问题） */
  MEME_SHOW_ERR_NO_PROVIDER,    /**< 没给取字节回调 */
  MEME_SHOW_ERR_ALL_UNREADABLE, /**< 候选都有，但**每一个都取不到字节** */
  MEME_SHOW_ERR_ALL_UNDECODABLE,/**< 字节取到了，但**每一个都解不开** */
  MEME_SHOW_ERR_NO_CANVAS       /**< 画布/缓冲为空 */
} meme_show_status_t;

const char* meme_show_status_name(meme_show_status_t s);

/**
 * @brief 一次"显示"的全部输入。
 *
 * `scratch` 是**解码缓冲**（RGB565）。它按**目标区域**给即可：
 * 本模块按 `max_w`/`max_h` 直接解出目的尺寸，所以
 * `max_w * max_h` 个像素通常就够（再宽一点更安全）。
 */
typedef struct {
  meme_mood_t  mood;
  uint16_t     want_tags;      /**< 0 = 不限标签 */
  int          builtin_only;   /**< 1 = 没网时只要内置 */
  uint32_t     seed;           /**< 选择种子（设备侧传 tick）；同 seed 同结果 */
  meme_provider_fn provider;
  void*        user;
  uint16_t*    scratch;        /**< 解码缓冲（RGB565，**输出**用） */
  size_t       scratch_pixels;
  int          max_w;          /**< 目标区域（通常 = UI_W 或更小的展示框） */
  int          max_h;
  uint32_t     transparent;    /**< 透明键，或 `UI_TRANSPARENT_NONE` */

  /**
   * @brief **JPEG 专用的中间缓冲**（各分量平面），字节数。
   *
   * ══════════════════════════════════════════════════════════════════════════
   * 🔴 为什么 JPEG 比 BMP 多要一块内存（v0.8.60 新增）
   * ══════════════════════════════════════════════════════════════════════════
   * BMP 是**逐行**的，可以"按目标尺寸直接取样"，所以 `scratch` 一块就够。
   *
   * JPEG 不行：熵编码是**块间差分**的（DC 预测跨块累加），
   * 要拿到任意一个像素都必须**从扫描头顺序解到那里**。
   * 所以整张图的各分量平面必须**先全部解出来落在内存里**，
   * 之后才能按目标尺寸取样 —— 这就是 `jpeg_scratch` 的用途。
   *
   * 尺寸按 `img_jpeg_scratch_needed()` 算；`meme_render` 会先读头拿到源尺寸，
   * 算出需要多少，**不够就跳过这张**（与"解不开"同等对待，如实计入 `skipped`），
   * 而不是越界写。
   *
   * ⚠️ 代价如实记账：4:2:0 的图需要约 **1.5 倍像素数**的字节
   *    （Y 占 1 份，Cb/Cr 各占 1/4）。200x200 的展示目标约需 234 KB。
   *    所以设备侧应把它放在 PSRAM，并与 `scratch` 分开两块。
   *
   * 传 `nullptr`/0 表示**不解 JPEG**：那时 JPEG 候选会被跳过，BMP 照常工作。
   * ══════════════════════════════════════════════════════════════════════════
   */
  uint8_t*     jpeg_scratch;
  size_t       jpeg_scratch_bytes;
} meme_show_req_t;

/** 显示结果详情。 */
typedef struct {
  meme_show_status_t status;
  const meme_entry_t* shown;   /**< 实际显示的条目（失败时为 nullptr） */
  int attempts;                /**< 试了几张 */
  int skipped;                 /**< **跳过几张** —— 为什么不静默：见头文件取舍① */
  int placed_w, placed_h;      /**< 贴到画布上的目标尺寸 */
  int out_of_canvas;           /**< 目标矩形是否超出画布（>0 表示被裁） */
} meme_show_result_t;

/**
 * @brief 串起整条通路并真的画到画布上。
 *
 * @param r    渲染器（画布已绑定）
 * @param req  输入
 * @param res  结果（可传 nullptr）
 * @return `res->status` 的同值（方便直接用）
 *
 * 逐候选重试的规则：
 *   · 取不到字节 ⇒ 试下一张（记一次 `skipped`）
 *   · 解不开 ⇒ 试下一张（记一次 `skipped`）
 *   · 解开了但**尺寸/缓冲不足** ⇒ 试下一张（同上）
 *   · 全部候选都失败 ⇒ 报"全部不可读"或"全部解不开"，**区分开**：
 *     前者是"文件没了"，后者是"文件坏了"，用户要采取的行动不同。
 */
meme_show_status_t meme_render_show(ui_render_t* r, const meme_show_req_t* req,
                                    meme_show_result_t* res);

#ifdef __cplusplus
}
#endif

#endif /* MEME_RENDER_H */
