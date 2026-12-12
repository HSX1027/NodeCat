#pragma once
/**
 * @file pico_asr.h
 * @brief PICO 网关实时流式语音识别客户端 (ByteDance Seed-ASR Realtime 2.0 over RFC6455 WSS)
 *
 * 架构边界：
 *   - S3 采集 48k->16k 单声道 PCM，每 40ms (1280B) 经 HSPI_CMD_ASR_PCM 推入本模块 PSRAM 环形队列。
 *   - 队列入队仅做内存拷贝，绝不在 task_hspi_slave 内阻塞任何网络 I/O。
 *   - 独立后台任务负责 TLS + RFC6455 WSS 握手、Base64 分帧发送与实时接收 partial/completed 字幕。
 *   - 不硬编码任何 Key；每次启动从 NVS/内存缓存回调读取 X-Api-Key。
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef bool (*pico_asr_key_fn)(char* out, size_t cap);

void    pico_asr_init(pico_asr_key_fn key_fn);
void    pico_asr_ctrl(uint16_t op, uint8_t* out_json, size_t* out_len, size_t out_cap);
uint8_t pico_asr_push_pcm(const uint8_t* pcm, size_t len, uint16_t* out_free_slots);
bool    pico_asr_is_busy(void);

#ifdef __cplusplus
}
#endif
