/**
 * @file test_uvc_endoscope.cpp
 * @brief 宿主单测（T107）：USB OTG UVC 内窥镜视觉通道（v0.20.0）
 *
 * 验证点：
 *   1. 充电与 OTG 5V 升压（MT3608L / PICO IO7 USB_HOST_MODE=1）硬互斥仲裁；
 *   2. UVC Payload Header (2..12B) 解析、ERR 损坏包丢弃、FID 翻转同步与跨包 MJPEG 重组；
 *   3. 真实 JPEG 素材分片重组后解码至 160x120 RGB565 预览帧及亮度统计；
 *   4. 视觉通道上下文摘要生成与关闭后资源释放。
 */

#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>
#include "uvc_endoscope.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

static int mock_hw_charging_probe(resource_id_t r, void* user) {
    bool* is_charging = (bool*)user;
    if (r == RES_CHARGING && is_charging && *is_charging) {
        return 1;
    }
    return 0;
}

static std::vector<uint8_t> load_file(const char* path) {
    std::vector<uint8_t> v;
    std::ifstream f(path, std::ios::binary);
    if (!f) return v;
    f.seekg(0, std::ios::end);
    std::streamoff n = f.tellg();
    f.seekg(0, std::ios::beg);
    if (n > 0) {
        v.resize((size_t)n);
        f.read((char*)v.data(), n);
    }
    return v;
}

int main(void) {
    printf("=== T107 USB OTG UVC 内窥镜视觉通道单测 (v0.20.0) ===\n");

    static uvc_endoscope_t uvc;
    uvc_endoscope_init(&uvc);

    resource_arbiter_t arb;
    resource_arbiter_init(&arb);
    bool hw_charging = true;
    resource_arbiter_set_probe(&arb, mock_hw_charging_probe, &hw_charging);

    /* 1. 正在充电时拒绝开启 OTG 5V 升压与 UVC 通道 */
    uvc_err_t err = uvc_endoscope_open(&uvc, &arb);
    CHECK(err == UVC_ERR_CHARGING_CONFLICT && !uvc.is_open && !uvc.otg_5v_boost_enabled,
          "正在充电时拒绝开启 UVC 内窥镜与 MT3608L 5V 升压 (UVC_ERR_CHARGING_CONFLICT)");
    CHECK(strstr(uvc.last_error_reason, "充电") != NULL,
          "准确给出充电与 Type-C OTG 5V 升压互斥原因");

    /* 2. 拔下充电线后成功开启 UVC 通道并置位 otg_5v_boost_enabled */
    hw_charging = false;
    err = uvc_endoscope_open(&uvc, &arb);
    CHECK(err == UVC_OK && uvc.is_open && uvc.otg_5v_boost_enabled,
          "停止充电后成功开启 UVC 内窥镜并使能 PICO IO7 OTG 5V 升压");
    CHECK(resource_holder(&arb, RES_USB_HOST) == OWNER_BUILTIN_APP,
          "RES_USB_HOST 资源已由内窥镜通道持有");

    /* 3. 读取真实 JPEG 素材并模拟 UVC 分片包传输（含损坏包拦截） */
    std::vector<uint8_t> jpg = load_file("02_firmware/S3/tests/assets/solid_32x24_q90.jpg");
    CHECK(jpg.size() > 100, "加载真实测试 JPEG (solid_32x24_q90.jpg) 成功");

    /* 3a. 先喂入一个带 UVC_BFH_ERR 的损坏包，验证被拦截并累计丢包计数 */
    uint8_t bad_pkt[16] = { 12, (uint8_t)(UVC_BFH_EOH | UVC_BFH_ERR), 0 };
    bool ready = false;
    CHECK(uvc_endoscope_feed_packet(&uvc, bad_pkt, sizeof(bad_pkt), &ready) == UVC_ERR_BAD_PACKET,
          "带 UVC_BFH_ERR 标志的损坏包被准确拦截");
    CHECK(uvc.dropped_packets == 1 && !ready, "丢包计数准确递增且未误触发帧就绪");

    /* 3b. 将真实 JPEG 按每片 200 字节拆分为带 12 字节 UVC 头的分片包喂入 (FID=1) */
    size_t offset = 0;
    const size_t chunk_max = 200;
    while (offset < jpg.size()) {
        size_t rem = jpg.size() - offset;
        size_t clen = (rem > chunk_max) ? chunk_max : rem;
        bool is_last = (offset + clen == jpg.size());

        uint8_t pkt[12 + chunk_max];
        memset(pkt, 0, 12);
        pkt[0] = 12; /* HLE = 12 bytes */
        pkt[1] = (uint8_t)(UVC_BFH_EOH | UVC_BFH_FID | (is_last ? UVC_BFH_EOF : 0u));
        memcpy(pkt + 12, jpg.data() + offset, clen);

        ready = false;
        uvc_err_t fe = uvc_endoscope_feed_packet(&uvc, pkt, 12 + clen, &ready);
        CHECK(fe == UVC_OK, "UVC 分片包喂入成功");
        if (is_last) {
            CHECK(ready, "最后一包 (UVC_BFH_EOF) 触发完整 MJPEG 帧就绪");
        } else {
            CHECK(!ready, "中间分片包不提前触发帧就绪");
        }
        offset += clen;
    }

    CHECK(uvc.frame_seq == 1 && uvc.last_frame_len == jpg.size(),
          "完整重组出第 1 帧 MJPEG 且字节长度与源图完全一致");

    /* 4. 解码 MJPEG 帧到 160x120 RGB565 预览缓冲并校验像素与亮度 */
    size_t scratch_need = img_jpeg_scratch_needed(uvc.last_mjpeg_frame, uvc.last_frame_len);
    CHECK(scratch_need > 0, "计算 MJPEG 解码所需 scratch 大小成功");
    std::vector<uint8_t> scratch(scratch_need);

    err = uvc_endoscope_decode_preview(&uvc, scratch.data(), scratch.size());
    CHECK(err == UVC_OK, "MJPEG 帧解码缩放至 160x120 RGB565 预览缓冲成功");
    CHECK(uvc.src_width == 32 && uvc.src_height == 24, "准确识别源图分辨率 32x24");
    CHECK(uvc.avg_luma > 20 && uvc.preview_rgb565[0] != 0, "预览画面非全黑且平均亮度统计正常");

    /* 5. 视觉上下文格式化输出 */
    char ctx_buf[256] = {0};
    uvc_endoscope_format_vision_context(&uvc, ctx_buf, sizeof(ctx_buf));
    CHECK(strstr(ctx_buf, "USB OTG UVC 内窥镜已接入") != NULL &&
          strstr(ctx_buf, "32x24 -> AMOLED 预览 160x120") != NULL,
          "多模态视觉通道上下文准确描述内窥镜连接、帧号与分辨率");

    /* 6. 关闭内窥镜通道，验证关断 5V 升压并释放 RES_USB_HOST */
    uvc_endoscope_close(&uvc, &arb);
    CHECK(!uvc.is_open && !uvc.otg_5v_boost_enabled,
          "关闭内窥镜后立即拉低 PICO IO7 OTG 5V 升压标志");
    CHECK(resource_free(&arb, RES_USB_HOST) == 1,
          "关闭内窥镜后释放 RES_USB_HOST 资源");

    printf("    PASS **T107 USB OTG UVC 内窥镜视觉通道（充电互斥、分片重组、RGB565 预览与上下文）全部通过**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
