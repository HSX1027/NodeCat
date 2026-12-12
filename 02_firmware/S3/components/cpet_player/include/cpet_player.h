/**
 * @file cpet_player.h
 * @brief CyberPet 可复用音频播放器 —— 公共 API
 *
 * 设计目标
 *   · 封装良好：对外只暴露一组明确函数 + 1 个输出抽象，内部实现全部隐藏
 *   · 高效精简：解码直接写入待发帧缓冲（无中间拷贝），热路径无动态分配
 *   · 可复用：通过 cpet_sink_t 抽象输出端，HSPI / I2S / 文件 / 空设备都可接
 *   · 面向 GUI：可直接枚举歌单、按索引播放、上一首/下一首，无需解析字符串
 *
 * 职责边界
 *   · 播放器负责：文件解码、歌单推进、节拍控制、统计
 *   · 播放器不负责：SD 卡挂载（调用方保证已挂载）、具体传输方式（sink 负责）
 *
 * 典型用法
 *
 *   cpet_player_t* p = NULL;
 *   const cpet_player_cfg_t cfg = CPET_PLAYER_CFG_DEFAULT();
 *   cpet_player_init(&p, &cfg, &my_sink);
 *
 *   cpet_player_play_dir(p, "/sdcard/音乐");     // 整个目录
 *   cpet_player_play_file(p, "/sdcard/a.mp3");   // 指定单曲
 *   cpet_player_play_at(p, 3);                   // 歌单第 4 首（GUI 点选）
 *   cpet_player_next(p);                         // 下一首
 *   cpet_player_prev(p);                         // 上一首
 *   cpet_player_stop(p);
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct cpet_player cpet_player_t;

/* ── 输出端抽象 ───────────────────────────────────────────────────
 * 播放器只产生「交错立体声 16bit」PCM，具体送到哪里由 sink 决定。
 * write() 返回 0 表示成功，非 0 表示失败（播放器会计数并继续）。 */
typedef struct {
    int  (*open)(void* ctx, uint32_t sample_rate, uint8_t channels);
    int  (*write)(void* ctx, const void* pcm, uint32_t bytes);
    void (*close)(void* ctx);
} cpet_sink_t;

/* ── 配置 ─────────────────────────────────────────────────────────
 * 全部字段填 0 时自动取默认值，也可以用 CPET_PLAYER_CFG_DEFAULT()。 */
typedef struct {
    uint32_t frame_bytes;     /* 每次 write 的字节数      默认 2032 */
    uint32_t prefill_bytes;   /* 起播前预灌字节数         默认 14336 */
    uint32_t task_stack;      /* 任务栈字节数             默认 40960（minimp3 实测需求）*/
    uint8_t  task_priority;   /* 任务优先级               默认 5 */
    uint8_t  max_tracks;      /* 歌单最大曲目数           默认 32 */
} cpet_player_cfg_t;

#define CPET_PLAYER_CFG_DEFAULT()                        \
    (cpet_player_cfg_t) {                                \
        .frame_bytes   = 2032,                           \
        .prefill_bytes = 14336,                          \
        .task_stack    = 40960,                          \
        .task_priority = 5,                              \
        .max_tracks    = 32,                             \
    }

/* ── 运行统计 ─────────────────────────────────────────────────── */
typedef struct {
    uint32_t state;           /* 0=空闲 1=播放中 */
    int      current_index;   /* 当前曲目在歌单中的下标，-1 表示无 */
    uint32_t frames_sent;     /* 成功送入 sink 的帧数 */
    uint32_t frames_failed;   /* sink 拒绝的帧数 */
    uint64_t bytes_sent;      /* 累计送出字节 */
    uint32_t tracks_played;   /* 已完整播放的曲目数 */
    uint32_t tracks_failed;   /* 打不开/解码失败的曲目数 */
    uint32_t underruns;       /* 供给不足 / 链路重建次数 */
    uint64_t t_decode_us;     /* 累计解码耗时（性能诊断） */
    uint64_t t_sink_us;       /* 累计发送耗时（性能诊断） */
    uint32_t loops;           /* 主循环迭代次数（性能诊断） */
    char     current[160];    /* 当前曲目路径 */
} cpet_player_stats_t;

/* ── 生命周期 ─────────────────────────────────────────────────── */
esp_err_t cpet_player_init(cpet_player_t** out, const cpet_player_cfg_t* cfg,
                           const cpet_sink_t* sink, void* sink_ctx);
void      cpet_player_deinit(cpet_player_t* p);

/* ── 建立歌单（异步播放）───────────────────────────────────────── */
/** 播放整个目录下的 .mp3/.wav（从第 0 首开始） */
esp_err_t cpet_player_play_dir(cpet_player_t* p, const char* dir);
/** 用一组完整路径建立歌单（从第 0 首开始） */
esp_err_t cpet_player_play_files(cpet_player_t* p, const char* const* paths, int count);
/** 播放单个指定文件（会重建歌单，仅含这一首） */
esp_err_t cpet_player_play_file(cpet_player_t* p, const char* path);

/**
 * @brief 解码校验：把整个文件解码一遍（不送 sink），逐秒统计 RMS 电平。
 *
 * 用途：证明"SD 卡 MP3 → 解码 PCM"这一段音频内容正确（可与 PC 端 ffmpeg
 * 解码同一文件后逐秒 RMS 对比，跨解码器仍高度一致）。
 *
 * @param p         播放器实例
 * @param path      MP3 路径
 * @param rms_out   输出缓冲（每秒一个值，Q15 定点：满幅 32767）
 * @param max_sec   rms_out 容量（秒）
 * @param out_sec   实际写入的秒数
 * @param out_frames 解出的总帧数（每帧 = cfg.frame_bytes）
 */
esp_err_t cpet_player_check(cpet_player_t* p, const char* path,
                            uint16_t* rms_out, int max_sec, int* out_sec,
                            uint32_t* out_frames);

/* ── 歌单浏览（GUI 列表用）────────────────────────────────────── */
/** 当前歌单曲目数 */
int  cpet_player_track_count(cpet_player_t* p);
/** 取第 index 首的路径，写入 out；返回 ESP_OK / ESP_ERR_INVALID_ARG */
esp_err_t cpet_player_track_path(cpet_player_t* p, int index, char* out, size_t cap);
/** 当前正在播放的索引，-1 表示无 */
int  cpet_player_current_index(cpet_player_t* p);

/* ── 指定播放 / 切歌（GUI 控制用）────────────────────────────── */
/** 跳到歌单中的第 index 首（越界自动回绕）*/
esp_err_t cpet_player_play_at(cpet_player_t* p, int index);
/** 下一首 */
esp_err_t cpet_player_next(cpet_player_t* p);
/** 上一首 */
esp_err_t cpet_player_prev(cpet_player_t* p);
/** 停止播放（阻塞直到任务退出，最长约 2 秒） */
void      cpet_player_stop(cpet_player_t* p);

/* ── 状态 ─────────────────────────────────────────────────────── */
void cpet_player_stats(cpet_player_t* p, cpet_player_stats_t* st);

#ifdef __cplusplus
}
#endif
