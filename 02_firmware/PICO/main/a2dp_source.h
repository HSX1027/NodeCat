#ifndef A2DP_SOURCE_H
#define A2DP_SOURCE_H

/**
 * @file a2dp_source.h
 * @brief PICO 网关 A2DP 音频源（蓝牙耳机扫描、指定连接、NVS 记忆与片上《欢乐颂》提示音）。
 *
 * 音频参数与 S3 端严格一致: 44.1kHz / 16bit / 立体声。
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define A2DP_SAMPLE_RATE 44100
#define A2DP_CHANNELS     2
#define A2DP_BITS         16
#define A2DP_RING_SIZE    16384   /* 16KB 环形缓冲 (2 的幂) */

bool a2dp_source_begin(void);

/** 耳机连接与流状态 */
bool    a2dp_source_connected(void);
bool    a2dp_source_streaming(void);
bool    a2dp_source_scanning(void);
uint8_t a2dp_source_state(void); /* 0=idle, 1=scanning, 2=connecting, 3=connected */

/** 扫描、指定连接、断开与连机提示音控制 */
bool   a2dp_source_start_scan(void);
bool   a2dp_source_connect_bda(const uint8_t bda[6], const char* opt_name);
bool   a2dp_source_disconnect(void);
void   a2dp_source_set_chime(bool en);
bool   a2dp_source_get_chime(void);
void   a2dp_source_trigger_chime(void);
void   a2dp_source_poll(void);
size_t a2dp_source_status_json(char* out, size_t cap);

/* HSPI 灌入 PCM (S3->PICO), 返回实际写入字节 */
size_t a2dp_source_write(const uint8_t* pcm, size_t len);

/* 缓冲水位 % (0-100), 供遥测 a2dp_buf_pct 上报 (流控) */
uint8_t a2dp_source_fill_pct(void);

/* 缓冲剩余空间 (字节) */
size_t a2dp_source_free(void);

#endif /* A2DP_SOURCE_H */
