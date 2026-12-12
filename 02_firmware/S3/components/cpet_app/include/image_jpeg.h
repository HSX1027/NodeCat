#ifndef IMAGE_JPEG_H
#define IMAGE_JPEG_H

/**
 * @file image_jpeg.h
 * @brief **JPEG 头部解析**（纯逻辑）：字节流 → 尺寸 / 分量 / 采样因子 / 量化表。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么必须补上（这是"白名单撒谎"的一处）
 * ══════════════════════════════════════════════════════════════════════════
 * `media_download_core` 的图片白名单**现在**是 `.jpg/.jpeg/.png/.bmp`（v0.8.67 收窄到"真能解"的格式，v0.8.68 随 PNG 解码器落地把 `.png` 加回），
 * 而**解码器只支持 BMP**（v0.8.32 起）。
 * 也就是说：**设备允许你下载 JPEG，然后解不出来。**
 * 而用户真正会放进来的表情图**几乎全是 JPEG/PNG**（BMP 又大又罕见）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 本模块**只做头部**，不做像素解码 —— 为什么这是有意的
 * ══════════════════════════════════════════════════════════════════════════
 * 我这一轮先把整条链路（熵解码 + 反 DCT + 子采样）写了出来，
 * 然后发现一个硬问题：**我没有任何办法证明它解出来的像素是对的。**
 * 反 DCT 的定标错一个常数、zigzag 差一位、DC 预测没重置 ——
 * 这些都会产出一张**"能看但不对"**的图，而我没有基准可比。
 *
 * 而**解错一张图比不显示更糟**：用户会以为图坏了，其实是解码器装懂。
 * 这正是本项目一直在防的那类缺陷。
 *
 * ⇒ 本轮只交付**能被真图逐项验证**的部分：
 *    · 段结构（SOI/SOF/DQT/DHT/DRI/SOS）解析正确；
 *    · 尺寸、分量数、采样因子、量化表**与编码器写进去的一致**；
 *    · 不支持的形态（渐进式 / 算术编码 / CMYK / 12 位）**给出各自明确的错误码**，
 *      而不是"尽力解"。
 *
 * 验证方式很硬：测试用 **System.Drawing 在宿主上生成真 JPEG**，
 * 再用编码器自己给出的参数（尺寸、质量→量化表）**交叉核对**解析结果。
 * 这样"解析对不对"有客观依据，而不是我自己的实现自证。
 *
 * ✅ v0.8.55 起**像素解码已实现**，并且是**逐层验证**过的：
 *    · 反 DCT 单独成模块，用"只有 DC"的**闭式解**钉死（T43）；
 *    · 熵解码 + 反量化 + 上采样整体用**真图的不变量**验证（T42 §6）：
 *      —— 纯色图的每个像素都必须接近那个纯色；
 *      —— 灰度渐变图的每个像素都必须**中性**（R≈G≈B）且**单调**。
 *    这两条**不依赖任何参考实现**，所以它们不是自我印证。
 *
 * ⚠️ 仍然是**基线顺序**（SOF0）；渐进式/算术编码返回专属错误码。
 */

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 解析错误。**细分到"用户能采取行动"的程度** ——
 * 笼统的"解码失败"对排查毫无帮助（本项目为此付过代价）。 */
typedef enum {
  IMG_JPEG_OK = 0,
  IMG_JPEG_ERR_NULL,          /**< 参数为空 */
  IMG_JPEG_ERR_NOT_JPEG,      /**< 开头不是 SOI（FFD8）*/
  IMG_JPEG_ERR_TRUNCATED,     /**< 字节流不足 */
  IMG_JPEG_ERR_MARKER,        /**< 标记结构异常（段长非法等）*/
  IMG_JPEG_ERR_PROGRESSIVE,   /**< **渐进式（SOF2）不支持** */
  IMG_JPEG_ERR_UNSUPPORTED,   /**< 精度/分量数/量化表位宽等不支持 */
  IMG_JPEG_ERR_DIMENSIONS,    /**< 宽高非法（0 或过大）*/
  IMG_JPEG_ERR_NO_FRAME,      /**< 没有 SOF（不是完整图）*/
  IMG_JPEG_ERR_NO_SCAN,       /**< 没有 SOS */
  IMG_JPEG_ERR_BAD_HUFFMAN,   /**< 熵码流不合法（码字不在表里 / 位流提前结束）*/
  IMG_JPEG_ERR_OUT_TOO_SMALL, /**< 输出缓冲或 scratch 装不下 */
} img_jpeg_error_t;

/** 最大分量数（灰度 1、YCbCr 3）。CMYK 4 分量**不支持**（印刷用途，与屏幕无关）。*/
#define IMG_JPEG_MAX_COMPS 3
/** 尺寸上限。设上限的理由不是"放不下"，而是**防止损坏的头申请巨量内存**。*/
#define IMG_JPEG_MAX_DIM 4096

/** 一个分量的信息。 */
typedef struct {
  uint8_t id;      /**< 分量标识（通常 1/2/3）*/
  uint8_t hs;      /**< 水平采样因子 1..4 */
  uint8_t vs;      /**< 垂直采样因子 1..4 */
  uint8_t tq;      /**< 量化表编号 0..3 */
} img_jpeg_comp_t;

/** 解析结果。 */
typedef struct {
  int width;                       /**< 像素宽（正）*/
  int height;                      /**< 像素高（正）*/
  int components;                  /**< 1 = 灰度；3 = YCbCr */
  uint8_t precision;               /**< 位精度（本模块只接受 8）*/
  img_jpeg_comp_t comp[IMG_JPEG_MAX_COMPS];
  int hmax;                        /**< 最大水平采样因子（子采样判据）*/
  int vmax;                        /**< 最大垂直采样因子 */
  int restart_interval;            /**< DRI 值；0 = 无 */
  /**
   * 量化表是否真的出现在文件里。
   * ⚠️ 这一项是**必须暴露**的：不少编码器**省略 DQT**（用标准表）。
   *    解码方若不区分"文件给了表"与"要用标准表"，
   *    就会把量化表当成全 0 去反量化 ⇒ **整张图变成一片灰**，
   *    而代码里看不出哪里错。
   */
  uint8_t quant_present[4];
  /** 量化表原样（**zigzag 序**，与文件里一致；转自然序是解码方的事）*/
  uint16_t quant[4][64];
} img_jpeg_info_t;

const char* img_jpeg_error_name(img_jpeg_error_t e);

/**
 * @brief 解析 JPEG 头部。
 *
 * ⚠️ 只读到 **SOS 之前**（含 SOS 头），因此对"头正常但扫描数据被截断"的图
 *    会**返回成功** —— 那是**有意的**：头部解析的职责就是读头。
 *
 * @param out 结果（成功时被填满）
 */
img_jpeg_error_t img_jpeg_parse(const uint8_t* data, size_t len, img_jpeg_info_t* out);

/**
 * @brief 解一张 JPEG 到 **RGB565** 画布（可同时缩放到目的尺寸，最近邻）。
 *
 * @param dst_w,dst_h 目的尺寸（必须 > 0）
 * @param out         输出像素缓冲（RGB565，行优先，**自上而下**）
 * @param out_cap     输出**像素**容量
 * @param info        结论（`width`/`height` 是**源图**尺寸）
 * @return `IMG_JPEG_OK` 或具体错误
 *
 * 输出行序与 `img_bmp_decode_scaled` **完全一致** —— 下游一行都不用改。
 *
 * ⚠️ **按目的尺寸直接取样**（与 BMP 那条路一致）：不先整解再缩，
 *    所以缓冲只需要 `dst_w*dst_h`，大图不会把内存撑爆。
 *
 * ⚠️ 本函数**不做内存分配**：中间的分量平面由调用方通过
 *    `scratch`/`scratch_cap` 提供（尺寸需求见返回值说明）。
 *    与 `image_bmp` 同一条纪律 —— 没有"分配失败"这条路径。
 */
img_jpeg_error_t img_jpeg_decode_scaled(const uint8_t* data, size_t len,
                                        int dst_w, int dst_h,
                                        uint8_t* scratch, size_t scratch_cap,
                                        uint16_t* out, size_t out_cap,
                                        img_jpeg_info_t* info);

/**
 * @brief 解码所需的 scratch 字节数（分量平面之和，**上界**）。
 *
 * 调用方要先知道要准备多大缓冲。返回的是按该图**实际**采样因子算出的需求，
 * 而不是一个拍脑袋的常数 —— 否则 4:4:4 的图会被低估。
 *
 * @return 需要的字节数；参数非法或头解析失败返回 0
 */
size_t img_jpeg_scratch_needed(const uint8_t* data, size_t len);

/** YCbCr -> RGB565。导出以便单独断言（这是"颜色对不对"的核心）。
 *  与 `img_bmp_rgb565` 同样的量化（四舍五入），所以两条解码路径的画质特性一致。 */
uint16_t img_jpeg_ycbcr565(int y, int cb, int cr);

/**
 * @brief 从采样因子判断子采样形态。
 * @return 0 = 4:4:4（无子采样）、1 = 4:2:2、2 = 4:2:0、-1 = 其它/未知
 *
 * 单独导出是为了能**单独断言** —— 子采样判据错会让色度错位，
 * 而"错位"在缩略图上几乎看不出来。
 */
int img_jpeg_subsampling(const img_jpeg_info_t* info);

#ifdef __cplusplus
}
#endif

#endif /* IMAGE_JPEG_H */
