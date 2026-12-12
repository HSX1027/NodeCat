/**
 * @file uvc_endoscope.cpp
 * @brief USB OTG UVC 内窥镜 / 摄像头视觉通道实现（v0.20.0）
 */

#include "uvc_endoscope.h"
#include <stdio.h>
#include <string.h>

void uvc_endoscope_init(uvc_endoscope_t* ctx) {
    if (!ctx) return;
    memset(ctx, 0, sizeof(*ctx));
}

uvc_err_t uvc_endoscope_open(uvc_endoscope_t* ctx, resource_arbiter_t* arbiter) {
    if (!ctx || !arbiter) return UVC_ERR_NULL;

    /* 检查硬件探测或软件持有是否正在充电（RES_CHARGING 与 RES_USB_HOST 硬互斥） */
    if (resource_hw_held(arbiter, RES_CHARGING) ||
        resource_holder(arbiter, RES_CHARGING) == OWNER_BASE) {
        snprintf(ctx->last_error_reason, sizeof(ctx->last_error_reason),
                 "当前正在充电，Type-C 口与 MT3608L 5V 升压硬互斥，请先拔下充电线再接入内窥镜");
        ctx->is_open = false;
        ctx->otg_5v_boost_enabled = false;
        return UVC_ERR_CHARGING_CONFLICT;
    }

    resource_decision_t dec;
    memset(&dec, 0, sizeof(dec));
    if (!resource_acquire(arbiter, RES_USB_HOST, OWNER_BUILTIN_APP, &dec)) {
        snprintf(ctx->last_error_reason, sizeof(ctx->last_error_reason),
                 "无法占用 USB 主机通道: %s", dec.reason ? dec.reason : "资源冲突");
        ctx->is_open = false;
        ctx->otg_5v_boost_enabled = false;
        return UVC_ERR_CHARGING_CONFLICT;
    }

    ctx->is_open = true;
    ctx->otg_5v_boost_enabled = true; /* 通知 PICO IO7 拉高 USB_HOST_MODE=1，开启 MT3608L 5V 升压 */
    ctx->accum_len = 0;
    ctx->has_sync_fid = false;
    ctx->last_error_reason[0] = '\0';
    return UVC_OK;
}

void uvc_endoscope_close(uvc_endoscope_t* ctx, resource_arbiter_t* arbiter) {
    if (!ctx) return;
    ctx->otg_5v_boost_enabled = false;
    ctx->is_open = false;
    ctx->accum_len = 0;
    ctx->has_sync_fid = false;
    if (arbiter) {
        resource_release(arbiter, RES_USB_HOST, OWNER_BUILTIN_APP);
    }
}

static bool verify_mjpeg_markers(const uint8_t* buf, size_t len) {
    if (!buf || len < 4) return false;
    /* 必须以 JPEG SOI (0xFF 0xD8) 开头，且包含 EOI (0xFF 0xD9) */
    if (buf[0] != 0xFFu || buf[1] != 0xD8u) return false;
    for (size_t i = len - 2; i >= 2; i--) {
        if (buf[i] == 0xFFu && buf[i + 1] == 0xD9u) {
            return true;
        }
        if (i == 2) break;
    }
    return false;
}

uvc_err_t uvc_endoscope_feed_packet(uvc_endoscope_t* ctx,
                                    const uint8_t* pkt,
                                    size_t pkt_len,
                                    bool* out_frame_ready) {
    if (out_frame_ready) *out_frame_ready = false;
    if (!ctx || !pkt) return UVC_ERR_NULL;
    if (!ctx->is_open || !ctx->otg_5v_boost_enabled) return UVC_ERR_NOT_OPEN;

    /* UVC Payload Header 至少 2 字节：[0]=HLE (2..12), [1]=BFH */
    if (pkt_len < 2) {
        ctx->dropped_packets++;
        return UVC_ERR_BAD_PACKET;
    }

    uint8_t hle = pkt[0];
    uint8_t bfh = pkt[1];
    if (hle < 2 || hle > 12 || (size_t)hle > pkt_len) {
        ctx->dropped_packets++;
        return UVC_ERR_BAD_PACKET;
    }

    /* 若 UVC 硬件置位了 ERR 位，丢弃该包并重置当前帧累积 */
    if ((bfh & UVC_BFH_ERR) != 0) {
        ctx->dropped_packets++;
        ctx->accum_len = 0;
        return UVC_ERR_BAD_PACKET;
    }

    uint8_t fid = (uint8_t)(bfh & UVC_BFH_FID);
    if (!ctx->has_sync_fid) {
        ctx->current_fid = fid;
        ctx->has_sync_fid = true;
        ctx->accum_len = 0;
    } else if (fid != ctx->current_fid) {
        /* FID 翻转代表新的一帧开始；若上一帧未收到 EOF 则重置累积重新同步 */
        ctx->current_fid = fid;
        ctx->accum_len = 0;
    }

    const uint8_t* payload = pkt + hle;
    size_t payload_len = pkt_len - hle;

    if (payload_len > 0) {
        if (ctx->accum_len + payload_len > UVC_MAX_MJPEG_BYTES) {
            ctx->dropped_packets++;
            ctx->accum_len = 0;
            return UVC_ERR_FRAME_OVERFLOW;
        }
        memcpy(ctx->mjpeg_buf + ctx->accum_len, payload, payload_len);
        ctx->accum_len += payload_len;
    }

    /* 检查 EOF (End of Frame) 标志位 */
    if ((bfh & UVC_BFH_EOF) != 0) {
        if (!verify_mjpeg_markers(ctx->mjpeg_buf, ctx->accum_len)) {
            ctx->accum_len = 0;
            return UVC_ERR_INVALID_JPEG;
        }
        memcpy(ctx->last_mjpeg_frame, ctx->mjpeg_buf, ctx->accum_len);
        ctx->last_frame_len = ctx->accum_len;
        ctx->accum_len = 0;
        ctx->frame_seq++;
        if (out_frame_ready) *out_frame_ready = true;
    }

    return UVC_OK;
}

uvc_err_t uvc_endoscope_decode_preview(uvc_endoscope_t* ctx,
                                       uint8_t* jpeg_scratch,
                                       size_t scratch_cap) {
    if (!ctx || !jpeg_scratch) return UVC_ERR_NULL;
    if (ctx->last_frame_len == 0) return UVC_ERR_INVALID_JPEG;

    img_jpeg_info_t info;
    memset(&info, 0, sizeof(info));
    img_jpeg_error_t jerr = img_jpeg_decode_scaled(
        ctx->last_mjpeg_frame, ctx->last_frame_len,
        UVC_PREVIEW_W, UVC_PREVIEW_H,
        jpeg_scratch, scratch_cap,
        ctx->preview_rgb565, UVC_PREVIEW_PIXELS,
        &info);

    if (jerr != IMG_JPEG_OK) {
        snprintf(ctx->last_error_reason, sizeof(ctx->last_error_reason),
                 "MJPEG 预览解码失败: %s", img_jpeg_error_name(jerr));
        return UVC_ERR_INVALID_JPEG;
    }

    ctx->src_width  = info.width;
    ctx->src_height = info.height;

    /* 统计 160x120 RGB565 预览图的平均亮度 (0..255) */
    uint64_t luma_sum = 0;
    for (size_t i = 0; i < UVC_PREVIEW_PIXELS; i++) {
        uint16_t px = ctx->preview_rgb565[i];
        uint32_t r5 = (px >> 11) & 0x1Fu;
        uint32_t g6 = (px >> 5)  & 0x3Fu;
        uint32_t b5 = px & 0x1Fu;
        uint32_t r8 = (r5 * 255u) / 31u;
        uint32_t g8 = (g6 * 255u) / 63u;
        uint32_t b8 = (b5 * 255u) / 31u;
        luma_sum += (r8 * 77u + g8 * 150u + b8 * 29u) >> 8;
    }
    ctx->avg_luma = (uint8_t)(luma_sum / UVC_PREVIEW_PIXELS);
    return UVC_OK;
}

size_t uvc_endoscope_format_vision_context(const uvc_endoscope_t* ctx,
                                           char* out_buf,
                                           size_t cap) {
    if (!ctx || !out_buf || cap == 0) return 0;
    if (!ctx->is_open) {
        int n = snprintf(out_buf, cap,
                         "[外接视觉通道: 未接入 USB UVC 内窥镜（当前无内置摄像头）]");
        return (n > 0) ? (size_t)((size_t)n < cap ? n : cap - 1) : 0;
    }
    int n = snprintf(out_buf, cap,
                     "[外接视觉通道: USB OTG UVC 内窥镜已接入 (MT3608L 5V 升压开启, 充电已硬件互斥关断) | "
                     "已捕获帧 #%u (%dx%d -> AMOLED 预览 %dx%d, 载荷 %u B, 画面平均亮度 %u/255)]",
                     (unsigned)ctx->frame_seq,
                     ctx->src_width, ctx->src_height,
                     UVC_PREVIEW_W, UVC_PREVIEW_H,
                     (unsigned)ctx->last_frame_len,
                     (unsigned)ctx->avg_luma);
    return (n > 0) ? (size_t)((size_t)n < cap ? n : cap - 1) : 0;
}
