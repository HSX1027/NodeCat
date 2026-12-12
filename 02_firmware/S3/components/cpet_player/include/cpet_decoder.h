/**
 * @file cpet_decoder.h
 * @brief 内部解码器接口（不属于公共 API，仅供 cpet_player 使用）
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct cpet_decoder cpet_decoder_t;

/** 打开音频文件。返回 0 成功；负数为错误码。 */
int  cpet_decoder_open(cpet_decoder_t** out, const char* path);

/** 读取最多 max_frames 个「采样帧」，写入交错立体声 int16。
 *  返回实际写入的采样帧数；0 表示文件结束；负数为错误。 */
int  cpet_decoder_read(cpet_decoder_t* d, int16_t* pcm, int max_frames);

/** 取格式信息（解码成功后有效）。任意参数可为 NULL。 */
void cpet_decoder_info(const cpet_decoder_t* d, uint32_t* sample_rate,
                       uint8_t* channels, uint8_t* bitrate_kbps, const char** format);

void cpet_decoder_close(cpet_decoder_t* d);

#ifdef __cplusplus
}
#endif
