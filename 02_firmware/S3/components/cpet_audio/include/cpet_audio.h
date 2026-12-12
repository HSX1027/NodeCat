/**
 * @file cpet_audio.h
 * @brief CyberPet 音频播放/录制（TF 卡 -> HSPI -> PICO -> A2DP）
 *
 * 设计约定：
 *  - 播放接口均为异步（内部起任务），调用方立即返回；
 *  - 任意时刻只允许一路播放：新的播放请求会先中止上一路；
 *  - 最近一次播放请求写入 NVS，上电后由 audio_resume_task() 恢复；
 *  - 统一 44.1kHz 立体声 16bit，MP3 由 minimp3 解码，不重采样。
 *
 * 命名：历史接口保留 audio_ 前缀（兼容 bringup CLI），
 *       新代码请使用头文件底部的 cpet_audio_ 别名。
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 播放统计（诊断用） */
typedef struct {
    uint32_t tx_ok;      /**< 成功发出的音频帧数 */
    uint32_t tx_fail;    /**< 握手超时/发送失败的帧数 */
} cpet_audio_stats_t;

/* ---------- 同步（阻塞到放完；调用任务栈需 >= 40KB） ---------- */
esp_err_t audio_play_wav(const char* path, int max_secs);
esp_err_t audio_play_file(const char* path, int max_secs);    /**< 按扩展名分发 wav/mp3 */
esp_err_t audio_record_wav(int secs, const char* path);
esp_err_t audio_gen_tone_wav(int secs, const char* path);
esp_err_t audio_play_synthetic(int secs);

/* ---------- 异步（推荐） ---------- */
void audio_play_wav_async(const char* path, int max_secs);
void audio_play_file_async(const char* path, int max_secs);
void audio_record_wav_async(int secs, const char* path);
void audio_gen_tone_async(int secs, const char* path);
void audio_play_synthetic_async(int secs);

/* ---------- 循环 / 歌单 ---------- */
void audio_loop_start(const char* path);      /**< 单曲循环 */
void audio_loop_stop(void);
void audio_playlist_start(const char* list);  /**< ';' 分隔的路径列表轮播 */
void audio_playlist_dir(const char* dir);     /**< 目录内 mp3/wav 轮播 */
void audio_playlist_stop(void);               /**< 停止循环/歌单并中止当前曲目 */

/* ---------- 断点续播 ---------- */
void audio_resume_last(void);        /**< 读 NVS 并恢复上次播放 */
void audio_resume_task(void* arg);   /**< FreeRTOS 任务体：延时后自动恢复 */

/* ---------- 诊断 ---------- */
void hspi_audio_stats(uint32_t* ok, uint32_t* fail);

/* ---------- 推荐别名（新代码用这套） ---------- */
#define cpet_audio_play_file          audio_play_file
#define cpet_audio_play_file_async    audio_play_file_async
#define cpet_audio_record_wav         audio_record_wav
#define cpet_audio_record_async       audio_record_wav_async
#define cpet_audio_gen_tone           audio_gen_tone_wav
#define cpet_audio_gen_tone_async     audio_gen_tone_async
#define cpet_audio_loop_start         audio_loop_start
#define cpet_audio_loop_stop          audio_loop_stop
#define cpet_audio_playlist_start     audio_playlist_start
#define cpet_audio_playlist_dir       audio_playlist_dir
#define cpet_audio_playlist_stop      audio_playlist_stop
#define cpet_audio_resume_task        audio_resume_task
#define cpet_audio_resume_last        audio_resume_last
#define cpet_audio_stats              hspi_audio_stats

#ifdef __cplusplus
}
#endif
