/**
 * @file audio_stream.cpp
 * @brief S3 音频流实现（生产者侧流控）—— ESP-IDF 版
 *
 * 迁移：旧 Arduino 版用 C++ 类 `HspiMaster hspi`；
 *       IDF 版 `hspi_master.h` 改为 C 接口（`hspi_transact()` 等）。
 */
#include "audio_stream.h"
#include "hspi_master.h"
#include "cpet_compat.h"
#include <string.h>

AudioStream audio_stream;

void AudioStream::begin() {
    remote_fill_ = 50;
}

uint8_t AudioStream::poll_remote_fill() {
    hspi_cmd_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.param = 0xFFFFu;   /* 哨兵：未回填或 >100 均忽略，兼容旧 PICO */
    if (hspi_transact(HSPI_CMD_WRITE_A2DP, 0, nullptr, 0,
                      &hdr, nullptr, 0, nullptr) == ESP_OK) {
        if (hdr.param <= 100u) {
            remote_fill_ = (uint8_t)hdr.param;
        }
    }
    return remote_fill_;
}

size_t AudioStream::write_some(const uint8_t* pcm, size_t len) {
    if (!pcm || len == 0) return 0;
    /* HSPI_MTU(2048) - sizeof(hspi_cmd_header_t)(16) = 2032 B（对齐 4B 立体声帧）*/
    const size_t CHUNK = 2032;
    size_t sent = 0;
    while (sent < len) {
        /* 流控：远端高水位 → 立即返回已发字节，绝不在主循环里 delay 死等 */
        if (remote_fill_ > 70) {
            break;
        }
        size_t n = len - sent;
        if (n > CHUNK) n = CHUNK;

        hspi_cmd_header_t hdr;
        memset(&hdr, 0, sizeof(hdr));
        hdr.param = 0xFFFFu;   /* 哨兵：未回填或 >100 均忽略，兼容旧 PICO/宿主机 mock */
        if (hspi_transact(HSPI_CMD_WRITE_A2DP, 0, pcm + sent, n,
                          &hdr, nullptr, 0, nullptr) != ESP_OK) {
            break;
        }
        if (hdr.param <= 100u) {
            remote_fill_ = (uint8_t)hdr.param;
        }
        sent += n;
    }
    return sent;
}

bool AudioStream::write(const uint8_t* pcm, size_t len) {
    if (len == 0) return true;
    return write_some(pcm, len) == len;
}
