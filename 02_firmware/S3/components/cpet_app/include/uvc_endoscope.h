/**
 * @file uvc_endoscope.h
 * @brief USB OTG UVC 内窥镜 / 摄像头视觉通道（v0.20.0）
 *
 * 硬件链路与安全仲裁（rev A3 铁律）：
 *   1. 供电与充电硬互斥：
 *      - 板载仅 1 个 USB Type-C 口（直连 ESP32-S3 GPIO19/GPIO20）。
 *      - 接入 USB UVC 内窥镜需由 PICO IO7 (`USB_HOST_MODE=1`) 开启 MT3608L 5V 升压供电，
 *        同时硬件电路通过 Q2 拉低 TP4056 CE 停止充电。
 *      - 因此 `uvc_endoscope_open()` 必须通过 `resource_arbiter` 申请 `RES_USB_HOST`；
 *        若检测到正在充电（`RES_CHARGING`），立即拒绝并返回原因。
 *   2. UVC (USB Video Class) 载荷重组（PSRAM 缓冲）：
 *      - 解析 UVC 1.1/1.5 标准 Payload Header（2..12 字节，`BFH` 含 `FID`、`EOF`、`ERR` 位）。
 *      - 在 PSRAM 中重组完整 MJPEG 帧（校验 `FFD8` SOI 与 `FFD9` EOI，单帧上限 64KB）。
 *   3. AMOLED 实时取景预览与多模态视觉上下文：
 *      - 调用 `img_jpeg_decode_scaled()` 将 MJPEG 帧解码缩放为 `160x120` RGB565 预览图，
 *        可直接贴到 `410x502` AMOLED 屏幕。
 *      - 生成多模态视觉状态摘要，供猫在对话中感知自己“正接上内窥镜看东西”。
 */

#ifndef UVC_ENDOSCOPE_H
#define UVC_ENDOSCOPE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "resource_arbiter.h"
#include "image_jpeg.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UVC_MAX_MJPEG_BYTES   65536u
#define UVC_PREVIEW_W         160
#define UVC_PREVIEW_H         120
#define UVC_PREVIEW_PIXELS    (UVC_PREVIEW_W * UVC_PREVIEW_H)

/* UVC Payload Header BFH (Bit Field Header) 标志位 */
#define UVC_BFH_FID           0x01u /**< Frame ID (每帧翻转) */
#define UVC_BFH_EOF           0x02u /**< End of Frame */
#define UVC_BFH_PTS           0x04u /**< Presentation Time Stamp */
#define UVC_BFH_SCR           0x08u /**< Source Clock Reference */
#define UVC_BFH_RES           0x10u /**< Reserved */
#define UVC_BFH_STI           0x20u /**< Still Image */
#define UVC_BFH_ERR           0x40u /**< Error Bit (该包数据损坏) */
#define UVC_BFH_EOH           0x80u /**< End of Header */

typedef enum {
    UVC_OK                     = 0,
    UVC_ERR_NULL               = -1,
    UVC_ERR_CHARGING_CONFLICT  = -2, /**< 正在充电或 RES_USB_HOST 被拒，禁止开启 MT3608L 5V 升压 */
    UVC_ERR_NOT_OPEN           = -3, /**< 通道未开启 */
    UVC_ERR_BAD_PACKET         = -4, /**< UVC 包头非法或带 UVC_BFH_ERR 错误标志 */
    UVC_ERR_FRAME_OVERFLOW     = -5, /**< MJPEG 帧超出 64KB 缓冲上限 */
    UVC_ERR_INVALID_JPEG       = -6, /**< 重组完成的帧缺少 SOI/EOI 或 JPEG 解码失败 */
} uvc_err_t;

typedef struct {
    bool               is_open;
    bool               otg_5v_boost_enabled; /**< 对应 PICO IO7 USB_HOST_MODE=1 */
    uint8_t            current_fid;          /**< 当前正在重组的 Frame ID (0 或 1) */
    bool               has_sync_fid;
    size_t             accum_len;            /**< 当前正在累积的 MJPEG 字节数 */
    size_t             last_frame_len;       /**< 最近一帧完整 MJPEG 的字节数 */
    uint32_t           frame_seq;            /**< 成功完整接收的 MJPEG 帧计数 */
    uint32_t           dropped_packets;      /**< 因 ERR 或溢出丢弃的包计数 */
    int                src_width;            /**< 最近一帧源图宽 */
    int                src_height;           /**< 最近一帧源图高 */
    uint8_t            avg_luma;             /**< 最近一帧预览图平均亮度 (0..255) */
    char               last_error_reason[128];
    uint8_t            mjpeg_buf[UVC_MAX_MJPEG_BYTES];      /**< 当前累积缓冲 (PSRAM) */
    uint8_t            last_mjpeg_frame[UVC_MAX_MJPEG_BYTES]; /**< 最近完整 MJPEG 帧 (PSRAM，供多模态上传) */
    uint16_t           preview_rgb565[UVC_PREVIEW_PIXELS];  /**< 160x120 RGB565 预览帧 (PSRAM) */
} uvc_endoscope_t;

/**
 * @brief 初始化 UVC 内窥镜状态结构。
 */
void uvc_endoscope_init(uvc_endoscope_t* ctx);

/**
 * @brief 申请 `RES_USB_HOST` 并开启 PICO IO7 5V OTG 升压，打开内窥镜通道。
 */
uvc_err_t uvc_endoscope_open(uvc_endoscope_t* ctx, resource_arbiter_t* arbiter);

/**
 * @brief 关闭内窥镜通道，关断 PICO IO7 5V OTG 升压并释放 `RES_USB_HOST`。
 */
void uvc_endoscope_close(uvc_endoscope_t* ctx, resource_arbiter_t* arbiter);

/**
 * @brief 喂入一个 UVC Isochronous/Bulk 原始数据包。
 *
 * @param ctx             内窥镜上下文
 * @param pkt             UVC 原始包（首字节为 Header Length，次字节为 BFH）
 * @param pkt_len         包总字节数
 * @param out_frame_ready 若本包触发了一帧完整 MJPEG 重组完成，置为 true
 */
uvc_err_t uvc_endoscope_feed_packet(uvc_endoscope_t* ctx,
                                    const uint8_t* pkt,
                                    size_t pkt_len,
                                    bool* out_frame_ready);

/**
 * @brief 将最近一帧完整 MJPEG 解码缩放至 `ctx->preview_rgb565` (160x120)，并计算源尺寸与平均亮度。
 */
uvc_err_t uvc_endoscope_decode_preview(uvc_endoscope_t* ctx,
                                       uint8_t* jpeg_scratch,
                                       size_t scratch_cap);

/**
 * @brief 生成供 AI 提示词与多模态请求注入的视觉通道描述。
 */
size_t uvc_endoscope_format_vision_context(const uvc_endoscope_t* ctx,
                                           char* out_buf,
                                           size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* UVC_ENDOSCOPE_H */
