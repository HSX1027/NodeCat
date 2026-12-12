/**
 * @file meme_render.cpp
 * @brief 情绪 → 检索 → 取字节 → 解码 → 贴图（粘合层）。取舍见头文件。
 */
#include "meme_render.h"
#include "image_bmp.h"
#include "image_jpeg.h"
#include "image_png.h"
#include "image_gif.h"
#include <string.h>
#include <stdio.h>

const char* meme_show_status_name(meme_show_status_t s) {
  switch (s) {
    case MEME_SHOW_OK:                  return "ok";
    case MEME_SHOW_ERR_NO_CANDIDATE:    return "no_candidate";
    case MEME_SHOW_ERR_NO_PROVIDER:     return "no_provider";
    case MEME_SHOW_ERR_ALL_UNREADABLE:  return "all_unreadable";
    case MEME_SHOW_ERR_ALL_UNDECODABLE: return "all_undecodable";
    case MEME_SHOW_ERR_NO_CANVAS:       return "no_canvas";
    default:                            return "?";
  }
}

/** 素材格式。**按魔数判**，不看扩展名 ——
 *  扩展名来自索引，而索引可能是人手写的；魔数来自字节，改不了。 */
typedef enum {
  MEME_FMT_UNKNOWN = 0,
  MEME_FMT_BMP,
  MEME_FMT_JPEG,
  MEME_FMT_PNG,
  MEME_FMT_GIF,
  /* 🔴 v0.8.91：**认得出但解不了**单独一档。
   *
   * ⚠️ 为什么值得单列：原来 WebP 落进 `MEME_FMT_UNKNOWN`，
   *    而"格式不认识"与"格式认识、但本固件没有它的解码器"
   *    是**两件不同的事**，给用户的提示也应当不同 ——
   *    前者让他怀疑文件坏了，后者让他知道该换格式。
   *    这正是本项目反复修的那类缺陷：**说不清就说不清**。 */
  MEME_FMT_WEBP
} meme_fmt_t;

static meme_fmt_t sniff_format(const uint8_t* d, size_t n) {
  if (!d || n < 8) return MEME_FMT_UNKNOWN;
  if (d[0] == 'B' && d[1] == 'M') return MEME_FMT_BMP;
  if (d[0] == 0xFF && d[1] == 0xD8) return MEME_FMT_JPEG;
  /* 🔴 PNG 的签名是 8 字节，**不是 2 字节** —— 只比前两字节会把
   *    "89 50" 开头的任意文件都当成 PNG。这 8 字节里包含 \r\n\x1a\n，
   *    正是为了探测"传输过程把行尾改掉了"。 */
  if (d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' && d[3] == 'G' &&
      d[4] == 0x0D && d[5] == 0x0A && d[6] == 0x1A && d[7] == 0x0A) return MEME_FMT_PNG;
  /* v0.8.78：GIF 的签名是 6 字节 ASCII（87a/89a）；**只看前 3 字节不够** ——
   * 「GIF」开头的普通文本会被当成图，然后解码失败。 */
  if (memcmp(d, "GIF87a", 6) == 0 || memcmp(d, "GIF89a", 6) == 0) return MEME_FMT_GIF;
  /* 🔴 v0.8.91：WebP = `RIFF` + size + `WEBP`。
   *
   * ⚠️ **必须同时比 `RIFF` 与 `WEBP`** —— 只比 `RIFF` 会把
   *    **每个 WAV** 都当成 WebP，而 WAV 正是 v0.8.90 刚支持的东西，
   *    两者会同时出现在素材库里。（WAV 与 WebP 的容器头**完全相同**，
   *    只有偏移 8 那 4 个字节不同。）
   *
   * ⚠️ 这一档的含义是"**认得出、但本固件解不了**"（详见枚举注释），
   *    不是"格式不认识"。它让上报能说清是哪种情况。
   *    真正的识别与变体/尺寸判断在 `img_webp_probe`（T60 有 26 项），
   *    这里只做"是不是它"这一层，**不重复解析**。 */
  if (n >= 12 && memcmp(d, "RIFF", 4) == 0 && memcmp(d + 8, "WEBP", 4) == 0) {
    return MEME_FMT_WEBP;
  }
  return MEME_FMT_UNKNOWN;
}

/** 等比缩放到"装进 max_w x max_h"的目标尺寸（整数比较，不用浮点）。
 *
 * ⚠️ 这段判据与 `ui_render_bitmap_fit()` 内部的那段**是同一套规则**，
 *    而我**故意复制**而不是调用它：那里是"先解出整图再缩"，
 *    这里是"直接按目标尺寸解码"（内存差几个数量级），
 *    两者的**取样时机**不同，不能共用。
 *    代价是这条规则有两处实现 —— 所以 T27 与 T29 **都断言了同一个结论**
 *    （40x20 放进 60x60 得到 60x30），任一处写反都会被抓住。 */
static void fit_dims(int sw, int sh, int max_w, int max_h, int* dw, int* dh) {
  *dw = max_w; *dh = max_h;
  if (sw <= 0 || sh <= 0) return;
  if ((int64_t)sw * max_h >= (int64_t)sh * max_w) {
    *dw = max_w;
    *dh = (int)(((int64_t)sh * max_w) / sw);
  } else {
    *dh = max_h;
    *dw = (int)(((int64_t)sw * max_h) / sh);
  }
  if (*dw < 1) *dw = 1;
  if (*dh < 1) *dh = 1;
}

meme_show_status_t meme_render_show(ui_render_t* r, const meme_show_req_t* req,
                                    meme_show_result_t* res) {
  if (res) {
    res->status = MEME_SHOW_ERR_NO_CANDIDATE;
    res->shown = nullptr;
    res->attempts = 0; res->skipped = 0;
    res->placed_w = 0; res->placed_h = 0;
    res->out_of_canvas = 0;
  }
  if (!r || !r->canvas || !req) return MEME_SHOW_ERR_NO_CANVAS;
  if (!req->scratch || req->scratch_pixels == 0 ||
      req->max_w <= 0 || req->max_h <= 0) {
    if (res) res->status = MEME_SHOW_ERR_NO_CANVAS;
    return MEME_SHOW_ERR_NO_CANVAS;
  }
  if (!req->provider) {
    if (res) res->status = MEME_SHOW_ERR_NO_PROVIDER;
    return MEME_SHOW_ERR_NO_PROVIDER;
  }

  /* ① 检索。检索结果是**指针数组**，与解码缓冲不是一回事，所以另给固定上限
   *    （库本身只有几十条）。 */
  enum { MAX_CAND = 32 };
  const meme_entry_t* items[MAX_CAND];
  meme_candidates_t cand;
  cand.items = items; cand.cap = MAX_CAND; cand.count = 0;
  const int hits = meme_library_query(req->mood, req->want_tags,
                                      req->builtin_only, &cand);
  if (hits <= 0 || cand.count <= 0) {
    if (res) res->status = MEME_SHOW_ERR_NO_CANDIDATE;
    return MEME_SHOW_ERR_NO_CANDIDATE;
  }

  /* ② 从种子位置起**轮转**，逐张重试。
   *
   * 为什么轮转而不是"永远从第 0 张顺着试"：若第 0 张文件坏了，
   * 顺着试会让**每一帧都先失败一次**；轮转让坏的那张分散到不同起点，
   * 而同一个 seed 仍然完全可复现。 */
  const int start = (int)(req->seed % (uint32_t)cand.count);

  int saw_bytes = 0;       /* 有多少张**取到了**字节 */
  int attempts = 0, skipped = 0;

  for (int k = 0; k < cand.count; ++k) {
    const meme_entry_t* e = cand.items[(size_t)((start + k) % cand.count)];
    if (!e) continue;
    ++attempts;

    /* 取字节 */
    meme_blob_t blob = { nullptr, 0 };
    if (!req->provider(e->file, &blob, req->user) || !blob.data || blob.len == 0) {
      ++skipped;
      continue;                       /* 取不到 -> 换一张 */
    }
    ++saw_bytes;

    /* 先探源尺寸，再算**等比**目标尺寸。
     *
     * 🔴 这一步不能省。我第一版直接把 `req->max_w/max_h` 当目标尺寸喂给解码器，
     *    结果是**每张图都被拉成 max_w x max_h** —— 一张 40x20 的长图
     *    会被**拉伸变形**成正方形。而且当时的 `dw/dh` 还写成了
     *    `info.width > 0 ? req->max_w : req->max_w`（两个分支一样，恒真的哑三元），
     *    等于把"我以为是等比"这件事伪装成了代码。
     *    ⇒ 变形正是这样漏出去的：**缩放发生在了解码器里，而没人再检查比例**。 */
    /* 只**读头**拿源尺寸。
     *
     * 🔴 我第一版这里调的是 `img_bmp_decode()`（整解一遍）——
     *    那等于要求"为原图尺寸准备缓冲"，**把取舍②的意义整个抵消了**：
     *    400x200 的图在只有 4096 像素缓冲时直接失败。
     *    是 T29 的"大图缩到目标区域"那条用例把它抓出来的：
     *    `status=all_undecodable placed=0x0`。
     *    ⇒ 现在用 `img_bmp_peek_size()`，真的一个像素都不解。 */
    int src_w = 0, src_h = 0;
    const meme_fmt_t fmt = sniff_format(blob.data, blob.len);
    img_jpeg_info_t jinfo;
    memset(&jinfo, 0, sizeof(jinfo));

    if (fmt == MEME_FMT_BMP) {
      if (img_bmp_peek_size(blob.data, blob.len, &src_w, &src_h, nullptr) != IMG_BMP_OK) {
        ++skipped;
        continue;
      }
    } else if (fmt == MEME_FMT_JPEG) {
      /* 🔴 JPEG 必须**另走一条解码路径**：它要一块中间平面缓冲，见头文件的说明。
       *    没给缓冲就跳过 —— 明确跳过好过越界写。 */
      if (!req->jpeg_scratch || req->jpeg_scratch_bytes == 0) {
        ++skipped;
        continue;
      }
      if (img_jpeg_parse(blob.data, blob.len, &jinfo) != IMG_JPEG_OK) {
        ++skipped;
        continue;
      }
      src_w = jinfo.width; src_h = jinfo.height;
    } else if (fmt == MEME_FMT_PNG) {
      /* v0.8.68：PNG 也需要一块 scratch（解压后的扫描线 + 压缩的 IDAT），
       *    复用**同一块** `jpeg_scratch` —— 一次只解一张，两者不会同时用。
       *    ⚠️ PNG 的需求（约 3~4 字节/像素）通常**比 JPEG 更大**，
       *       所以调用方应按 PNG 的需要准备这块缓冲。 */
      if (!req->jpeg_scratch || req->jpeg_scratch_bytes == 0) {
        ++skipped;
        continue;
      }
      img_png_info_t pinfo;
      if (img_png_parse(blob.data, blob.len, &pinfo) != IMG_PNG_OK) {
        ++skipped;
        continue;
      }
      src_w = pinfo.width; src_h = pinfo.height;
    } else if (fmt == MEME_FMT_GIF) {
      /* v0.8.78：GIF 也需要 scratch（解压后的索引，每像素 1 字节）。
       *    与 PNG 共用同一块 —— 一次只解一张。 */
      if (!req->jpeg_scratch || req->jpeg_scratch_bytes == 0) {
        ++skipped;
        continue;
      }
      img_gif_info_t ginfo;
      if (img_gif_parse(blob.data, blob.len, &ginfo) != IMG_GIF_OK) {
        ++skipped;
        continue;
      }
      src_w = ginfo.width; src_h = ginfo.height;
      /* ⚠️ 只解第一帧，而且**明确说出来** —— 静默地只显示第一帧是最坏的做法，
       *    用户会以为解码坏了，而真相是"我们只解一帧"（见 image_gif.h）。 */
      if (ginfo.animated) {
        printf("[Meme] GIF 是多帧（%d 帧）-> **只显示第一帧**\\n", ginfo.frames_seen);
      }
    } else {
      /* 认不出的格式：与"解不开"同等对待，而不是猜一个解码器去试。 */
      ++skipped;
      continue;
    }

    int dw = 0, dh = 0;
    fit_dims(src_w, src_h, req->max_w, req->max_h, &dw, &dh);

    /* 按目标尺寸**重新解一遍**：这次才是真正要贴的像素。 */
    if (fmt == MEME_FMT_BMP) {
      img_bmp_info_t info;
      const img_bmp_error_t de = img_bmp_decode_scaled(
          blob.data, blob.len, dw, dh, req->scratch, req->scratch_pixels, &info);
      if (de != IMG_BMP_OK) {
        ++skipped;                      /* 解不开/缓冲不够 -> 换一张 */
        continue;
      }
    } else if (fmt == MEME_FMT_PNG) {
      /* PNG 的 scratch 是 `解压后扫描线 + 压缩的 IDAT`（见 `img_png_scratch_needed`）。 */
      const size_t need = img_png_scratch_needed(blob.data, blob.len);
      if (need == 0 || need > req->jpeg_scratch_bytes) {
        ++skipped;                      /* 中间缓冲不够 -> 换一张 */
        continue;
      }
      img_png_info_t dinfo;
      const img_png_error_t de = img_png_decode_scaled(
          blob.data, blob.len, dw, dh,
          req->jpeg_scratch, req->jpeg_scratch_bytes,
          req->scratch, req->scratch_pixels, &dinfo);
      if (de != IMG_PNG_OK) {
        ++skipped;
        continue;
      }
    } else if (fmt == MEME_FMT_GIF) {
      const size_t need = img_gif_scratch_needed(blob.data, blob.len);
      if (need == 0 || need > req->jpeg_scratch_bytes) {
        ++skipped;                      /* 中间缓冲不够 -> 换一张 */
        continue;
      }
      img_gif_info_t dinfo;
      const img_gif_error_t de = img_gif_decode_scaled(
          blob.data, blob.len, dw, dh,
          req->jpeg_scratch, req->jpeg_scratch_bytes,
          req->scratch, req->scratch_pixels, &dinfo);
      if (de != IMG_GIF_OK) {
        ++skipped;
        continue;
      }
    } else {
      /* 🔴 **缓冲够不够要先算，不能等解码器报错**。
       *    `img_jpeg_decode_scaled()` 也会拒绝，但先算一步能让"缓冲不够"
       *    与"文件坏了"在日志里分得开 —— 前者要调内存，后者要换文件。
       *
       * ⚠️ 需要的字节数按**源图的 MCU 补齐尺寸**算，与解码器同一套算法
       *    （`img_jpeg_scratch_needed`），所以这里不会低估。 */
      const size_t need = img_jpeg_scratch_needed(blob.data, blob.len);
      if (need == 0 || need > req->jpeg_scratch_bytes) {
        ++skipped;                      /* 中间缓冲不够 -> 换一张 */
        continue;
      }
      img_jpeg_info_t dinfo;
      const img_jpeg_error_t de = img_jpeg_decode_scaled(
          blob.data, blob.len, dw, dh,
          req->jpeg_scratch, req->jpeg_scratch_bytes,
          req->scratch, req->scratch_pixels, &dinfo);
      if (de != IMG_JPEG_OK) {
        ++skipped;
        continue;
      }
    }

    /* ③ 贴到画布：解码出来的**已经就是目的尺寸**，所以这里是一比一拷贝。
     *    居中放置（与 `ui_render_bitmap_fit` 的放置规则一致）。 */
    const int dst_x = (UI_W - dw) / 2;
    const int dst_y = (UI_H - dh) / 2;
    const int written = ui_render_bitmap(r, req->scratch, dw, dh, (size_t)dw,
                                         dst_x, dst_y, dw, dh, req->transparent);
    if (written < 0) { ++skipped; continue; }

    if (res) {
      res->status = MEME_SHOW_OK;
      res->shown = e;
      res->attempts = attempts;
      res->skipped = skipped;
      res->placed_w = dw;
      res->placed_h = dh;
      /* 画布外的部分**会被裁掉但不报错**（表情包允许被边缘裁一半），
       * 这里如实报告裁掉多少，而不是让调用方以为全都画上了。 */
      res->out_of_canvas = (dw > UI_W ? dw - UI_W : 0) + (dh > UI_H ? dh - UI_H : 0);
    }
    return MEME_SHOW_OK;
  }

  /* 全部试完都没成功。**区分"取不到"与"解不开"** ——
   * 前者是"文件没了"，后者是"文件坏了"，用户要采取的行动不同。 */
  const meme_show_status_t st = (saw_bytes == 0)
      ? MEME_SHOW_ERR_ALL_UNREADABLE
      : MEME_SHOW_ERR_ALL_UNDECODABLE;
  if (res) {
    res->status = st;
    res->attempts = attempts;
    res->skipped = skipped;
  }
  return st;
}
