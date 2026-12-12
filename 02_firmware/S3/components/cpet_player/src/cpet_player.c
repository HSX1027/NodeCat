/**
 * @file cpet_player.c
 * @brief 播放器核心：歌单推进 + 精确节拍 + 输出抽象调度
 *
 * 结构
 *   play_dir()/play_files()  →  构建歌单 → launch_at(0)
 *   play_at()/next()/prev()  →  保留歌单，只移动游标 → launch_at(index)
 *   player_task              →  从游标处逐曲：解码 → 组帧 → sink.write → 节拍
 *
 * 效率要点
 *   · 解码直接写进待发帧缓冲的尾部（int16 交错，与帧格式一致），热路径零额外拷贝
 *   · 动态分配只发生在建立歌单时，播放过程中不分配
 *
 * 健壮性要点
 *   · 任务全程挂看门狗，每帧喂一次（SD 慢读不会直接打死系统）
 *   · sink 连续失败 100 次自动 close/open 重建链路
 *   · 解码失败自动跳下一首，不会卡住歌单
 */
#include "cpet_player.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <strings.h>

#include "cpet_decoder.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char* TAG = "CPET_PLAYER";

#define PLAYER_MAX_TRACKS       32
#define PLAYER_MAX_CONSEC_FAIL  100
#define PLAYER_STOP_WAIT_MS     2000

typedef struct {
    cpet_player_cfg_t cfg;
    cpet_sink_t       sink;
    void*             sink_ctx;

    SemaphoreHandle_t lock;
    TaskHandle_t      task;
    volatile bool     stop_req;

    char* tracks[PLAYER_MAX_TRACKS];
    int   track_count;
    int   cursor;               /* 任务下次取曲目时用 */
    volatile int active_index;  /* 当前正在播的曲目下标，-1=无 */

    uint8_t* frame;             /* frame_bytes */

    volatile uint32_t state;
    cpet_player_stats_t stats;
} player_t;

struct cpet_player {
    player_t impl;
};

/* ── 小工具 ───────────────────────────────────────────── */

static void free_tracks(player_t* p)
{
    for (int i = 0; i < p->track_count; i++) {
        free(p->tracks[i]);
        p->tracks[i] = NULL;
    }
    p->track_count = 0;
    p->cursor = 0;
    p->active_index = -1;
}

static int add_track(player_t* p, const char* path)
{
    if (p->track_count >= PLAYER_MAX_TRACKS) return -1;
    char* s = strdup(path);
    if (!s) return -2;
    p->tracks[p->track_count++] = s;
    return 0;
}

static bool is_audio_file(const char* name)
{
    size_t n = strlen(name);
    if (n < 4) return false;
    const char* e = name + n - 4;
    return strcasecmp(e, ".mp3") == 0 || strcasecmp(e, ".wav") == 0;
}

/* ── 节拍 ─────────────────────────────────────────────── */

static inline void wait_until(int64_t t_target_us)
{
    for (;;) {
        int64_t left = t_target_us - esp_timer_get_time();
        if (left <= 0) return;
        if (left > 2000) {
            vTaskDelay(pdMS_TO_TICKS((uint32_t)((left - 1500) / 1000)));
        } else {
            while (esp_timer_get_time() < t_target_us) {
                /* 短暂忙等，保证帧间隔精确 */
            }
            return;
        }
    }
}

/* ── 单曲播放（内部阻塞，直到播完 / 被打断）───────────── */

static esp_err_t play_one(player_t* p, const char* path)
{
    cpet_decoder_t* dec = NULL;
    int rc = cpet_decoder_open(&dec, path);
    if (rc != 0) {
        ESP_LOGW(TAG, "open fail rc=%d path=%s", rc, path);
        return ESP_FAIL;
    }

    uint32_t rate = 44100;
    uint8_t  ch = 2, kbps = 0;
    const char* fmt = "?";
    cpet_decoder_info(dec, &rate, &ch, &kbps, &fmt);
    if (rate == 0) rate = 44100;
    if (ch == 0)   ch = 2;

    ESP_LOGI(TAG, "track start [%d] %s (%s %uHz %uch %ukbps)",
             p->active_index, path, fmt, (unsigned)rate, (unsigned)ch, (unsigned)kbps);

    snprintf(p->stats.current, sizeof(p->stats.current), "%.*s",
             (int)sizeof(p->stats.current) - 1, path);

    if (p->sink.open) p->sink.open(p->sink_ctx, rate, ch);

    const uint32_t frame_bytes = p->cfg.frame_bytes;
    const int64_t  interval_us = (int64_t)frame_bytes * 1000000LL /
                                 ((int64_t)rate * ch * 2);

    uint32_t  out_bytes   = 0;
    uint32_t  prefill     = 0;
    int64_t   t_next      = esp_timer_get_time();
    int       consec_fail = 0;
    esp_err_t result      = ESP_OK;

    for (;;) {
        if (p->stop_req) { result = ESP_ERR_INVALID_STATE; break; }

        /* 解码直接写进帧缓冲剩余空间，省掉一次拷贝 */
        int room_bytes = (int)(frame_bytes - out_bytes);
        int want = room_bytes / (2 * ch);
        if (want <= 0) break;           /* 帧已满（理论上不会走到），防御性退出 */

        int64_t t_dec0 = esp_timer_get_time();
        int got = cpet_decoder_read(dec, (int16_t*)(p->frame + out_bytes), want);
        p->stats.t_decode_us += (uint64_t)(esp_timer_get_time() - t_dec0);
        p->stats.loops++;
        if (got <= 0) {
            /* got<0：解码器报错；got==0：文件结束。
             * 若此时送出的帧数极少，更像是 SD 读失败而不是真的放完。 */
            if (p->stats.frames_sent < 200) {
                ESP_LOGW(TAG, "short track? frames_sent=%u got=%d (疑似 SD 读失败)",
                         (unsigned)p->stats.frames_sent, got);
            }
            break;
        }

        out_bytes += (uint32_t)got * 2 * ch;
        if (out_bytes < frame_bytes) continue;  /* 帧还没填满 */

        int64_t t_sink0 = esp_timer_get_time();
        int wr = p->sink.write ? p->sink.write(p->sink_ctx, p->frame, frame_bytes) : 0;
        p->stats.t_sink_us += (uint64_t)(esp_timer_get_time() - t_sink0);
        if (wr == 0) {
            p->stats.frames_sent++;
            p->stats.bytes_sent += frame_bytes;
            consec_fail = 0;
        } else {
            p->stats.frames_failed++;
            if (++consec_fail >= PLAYER_MAX_CONSEC_FAIL) {
                ESP_LOGW(TAG, "sink failing, reopen");
                if (p->sink.close) p->sink.close(p->sink_ctx);
                if (p->sink.open)  p->sink.open(p->sink_ctx, rate, ch);
                p->stats.underruns++;
                consec_fail = 0;
            }
        }
        out_bytes = 0;

        if (prefill < p->cfg.prefill_bytes) {
            prefill += frame_bytes;             /* 预灌阶段不等待 */
            t_next = esp_timer_get_time();
        } else {
            t_next += interval_us;
            int64_t behind = esp_timer_get_time() - t_next;
            if (behind > interval_us * 2) {
                /* 落后超过 2 帧（链路/接收端拥塞）：重新对齐到当前时刻，
                 * 宁可丢弃积压也不要“慢放”。这一步是音画连续性的关键：
                 * 不重置会以实际吞吐速度播放（实测只有 4.8 帧/秒）。 */
                t_next = esp_timer_get_time();
                p->stats.underruns++;
            } else {
                wait_until(t_next);
            }
        }
        esp_task_wdt_reset();
    }

    if (p->sink.close) p->sink.close(p->sink_ctx);
    cpet_decoder_close(dec);

    ESP_LOGI(TAG, "track end [%d] %s sent=%u failed=%u",
             p->active_index, path,
             (unsigned)p->stats.frames_sent, (unsigned)p->stats.frames_failed);
    return result;
}

/* ── 播放任务 ─────────────────────────────────────────── */

static void player_task(void* arg)
{
    player_t* p = (player_t*)arg;
    esp_task_wdt_add(NULL);
    p->state = 1;

    while (!p->stop_req) {
        char* path = NULL;
        int   idx  = -1;

        xSemaphoreTake(p->lock, portMAX_DELAY);
        if (p->cursor >= 0 && p->cursor < p->track_count) {
            idx  = p->cursor;
            path = strdup(p->tracks[idx]);
        }
        xSemaphoreGive(p->lock);

        if (!path) break;                       /* 歌单播完 */

        p->active_index = idx;

        esp_err_t e = play_one(p, path);
        free(path);

        if (e == ESP_OK)        p->stats.tracks_played++;
        else if (e == ESP_FAIL) p->stats.tracks_failed++;

        xSemaphoreTake(p->lock, portMAX_DELAY);
        p->cursor++;
        xSemaphoreGive(p->lock);

        esp_task_wdt_reset();
    }

    p->active_index = -1;
    p->state = 0;
    esp_task_wdt_delete(NULL);
    p->task = NULL;
    vTaskDelete(NULL);
}

/* ── 启动 / 停止 ─────────────────────────────────────── */

static void stop_and_wait(player_t* p)
{
    if (!p->task) { p->stop_req = false; return; }

    p->stop_req = true;
    for (int i = 0; i < PLAYER_STOP_WAIT_MS / 10 && p->task; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    p->stop_req = false;
}

static esp_err_t launch_at(player_t* p, int index)
{
    if (p->track_count <= 0) return ESP_ERR_INVALID_STATE;

    /* 越界回绕，GUI 传 -1 / 超大值都不会崩 */
    if (index < 0) index = p->track_count - 1;
    if (index >= p->track_count) index = 0;

    p->cursor = index;
    p->stop_req = false;

    BaseType_t ok = xTaskCreate(player_task, "cpet_play",
                               (uint32_t)p->cfg.task_stack, p, p->cfg.task_priority,
                               &p->task);
    if (ok != pdPASS) {
        p->task = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

/* ── 公共 API ─────────────────────────────────────────── */

esp_err_t cpet_player_init(cpet_player_t** out, const cpet_player_cfg_t* cfg,
                           const cpet_sink_t* sink, void* sink_ctx)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    *out = NULL;

    cpet_player_t* h = (cpet_player_t*)calloc(1, sizeof(*h));
    if (!h) return ESP_ERR_NO_MEM;

    player_t* p = &h->impl;
    p->cfg = cfg ? *cfg : CPET_PLAYER_CFG_DEFAULT();

    if (p->cfg.frame_bytes == 0)   p->cfg.frame_bytes = 2032;
    if (p->cfg.prefill_bytes == 0) p->cfg.prefill_bytes = 14336;
    if (p->cfg.task_stack == 0)    p->cfg.task_stack = 40960;
    if (p->cfg.task_priority == 0) p->cfg.task_priority = 5;
    p->cfg.frame_bytes &= ~3u;      /* 4 字节对齐，保证整帧 16bit 立体声 */

    if (sink) p->sink = *sink;
    p->sink_ctx = sink_ctx;          /* 必须保存，否则适配器拿到 NULL 会写飞 */

    p->frame = (uint8_t*)malloc(p->cfg.frame_bytes);
    p->lock  = xSemaphoreCreateMutex();
    p->active_index = -1;
    if (!p->frame || !p->lock) {
        free(p->frame);
        if (p->lock) vSemaphoreDelete(p->lock);
        free(h);
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "init ok frame=%u prefill=%u stack=%u",
             (unsigned)p->cfg.frame_bytes, (unsigned)p->cfg.prefill_bytes,
             (unsigned)p->cfg.task_stack);

    *out = h;
    return ESP_OK;
}

void cpet_player_stop(cpet_player_t* h)
{
    if (!h) return;
    stop_and_wait(&h->impl);
    h->impl.state = 0;
}

esp_err_t cpet_player_play_file(cpet_player_t* h, const char* path)
{
    if (!h || !path) return ESP_ERR_INVALID_ARG;
    return cpet_player_play_files(h, &path, 1);
}

esp_err_t cpet_player_play_files(cpet_player_t* h, const char* const* paths, int count)
{
    if (!h || !paths || count <= 0) return ESP_ERR_INVALID_ARG;
    player_t* p = &h->impl;

    stop_and_wait(p);

    xSemaphoreTake(p->lock, portMAX_DELAY);
    free_tracks(p);
    for (int i = 0; i < count && i < PLAYER_MAX_TRACKS; i++) add_track(p, paths[i]);
    xSemaphoreGive(p->lock);

    return launch_at(p, 0);
}

esp_err_t cpet_player_play_dir(cpet_player_t* h, const char* dir)
{
    if (!h || !dir) return ESP_ERR_INVALID_ARG;
    player_t* p = &h->impl;

    stop_and_wait(p);

    DIR* d = opendir(dir);
    if (!d) {
        ESP_LOGW(TAG, "opendir fail %s", dir);
        return ESP_ERR_NOT_FOUND;
    }

    char full[320];
    xSemaphoreTake(p->lock, portMAX_DELAY);
    free_tracks(p);

    struct dirent* de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        if (!is_audio_file(de->d_name)) continue;
        snprintf(full, sizeof(full), "%.*s/%.*s",
                 (int)sizeof(full) / 2 - 2, dir,
                 (int)sizeof(full) / 2 - 2, de->d_name);
        if (add_track(p, full) != 0) break;
    }
    xSemaphoreGive(p->lock);
    closedir(d);

    ESP_LOGI(TAG, "playlist %s tracks=%d", dir, p->track_count);
    if (p->track_count == 0) return ESP_ERR_NOT_FOUND;

    return launch_at(p, 0);
}

/* ── 歌单浏览 ─────────────────────────────────────────── */

int cpet_player_track_count(cpet_player_t* h)
{
    if (!h) return 0;
    return h->impl.track_count;
}

esp_err_t cpet_player_track_path(cpet_player_t* h, int index, char* out, size_t cap)
{
    if (!h || !out || cap == 0) return ESP_ERR_INVALID_ARG;
    player_t* p = &h->impl;
    if (index < 0 || index >= p->track_count) return ESP_ERR_INVALID_ARG;

    snprintf(out, cap, "%.*s", (int)cap - 1, p->tracks[index]);
    return ESP_OK;
}

int cpet_player_current_index(cpet_player_t* h)
{
    if (!h) return -1;
    return h->impl.active_index;
}

/* ── 指定播放 / 切歌 ─────────────────────────────────── */

esp_err_t cpet_player_play_at(cpet_player_t* h, int index)
{
    if (!h) return ESP_ERR_INVALID_ARG;
    player_t* p = &h->impl;

    if (p->track_count <= 0) return ESP_ERR_INVALID_STATE;

    stop_and_wait(p);
    return launch_at(p, index);      /* 歌单保留，只移动游标 */
}

esp_err_t cpet_player_next(cpet_player_t* h)
{
    if (!h) return ESP_ERR_INVALID_ARG;
    int cur = h->impl.active_index;
    return cpet_player_play_at(h, cur < 0 ? 0 : cur + 1);
}

esp_err_t cpet_player_prev(cpet_player_t* h)
{
    if (!h) return ESP_ERR_INVALID_ARG;
    int cur = h->impl.active_index;
    return cpet_player_play_at(h, cur < 0 ? 0 : cur - 1);
}

/* ── 状态 ─────────────────────────────────────────────── */

void cpet_player_stats(cpet_player_t* h, cpet_player_stats_t* st)
{
    if (!h || !st) return;
    player_t* p = &h->impl;

    xSemaphoreTake(p->lock, portMAX_DELAY);
    p->stats.state = p->state;
    p->stats.current_index = p->active_index;
    *st = p->stats;
    xSemaphoreGive(p->lock);
}

void cpet_player_deinit(cpet_player_t* h)
{
    if (!h) return;
    player_t* p = &h->impl;

    stop_and_wait(p);

    xSemaphoreTake(p->lock, portMAX_DELAY);
    free_tracks(p);
    xSemaphoreGive(p->lock);

    if (p->lock) vSemaphoreDelete(p->lock);
    free(p->frame);
    free(h);
}

/* ── 解码校验：全速解码整个文件，逐秒统计 RMS（不送 sink）──────────────
 * 判据：与 PC 端 ffmpeg 解码同一 MP3 得到的逐秒 RMS 序列高度相关（>0.98），
 *       即证明 "SD 卡 MP3 → 解码 PCM" 这一段音频内容正确、完整。 */
esp_err_t cpet_player_check(cpet_player_t* p, const char* path,
                            uint16_t* rms_out, int max_sec, int* out_sec,
                            uint32_t* out_frames)
{
    (void)p;
    if (!path || !rms_out || max_sec <= 0) return ESP_ERR_INVALID_ARG;

    cpet_decoder_t* d = NULL;
    if (cpet_decoder_open(&d, path) != 0 || !d) return ESP_ERR_NOT_FOUND;

    const int kSamplesPerSec = 44100 * 2;   /* 立体声交织样本数/秒 */
    int16_t* pcm = (int16_t*)malloc(1152 * 2 * sizeof(int16_t));
    if (!pcm) { cpet_decoder_close(d); return ESP_ERR_NO_MEM; }

    double acc = 0.0;
    int64_t acc_n = 0;
    int sec = 0;
    uint32_t frames = 0;

    while (sec < max_sec) {
        int got = cpet_decoder_read(d, pcm, 1152);
        if (got <= 0) break;
        /* cpet_decoder_read 返回的是"每声道帧数"，PCM 是交织的 => 实际样本 2*got */
        int nsamp = got * 2;
        for (int i = 0; i < nsamp; i++) {
            double v = (double)pcm[i];
            acc += v * v;
        }
        acc_n += nsamp;
        frames++;
        while (acc_n >= kSamplesPerSec && sec < max_sec) {
            double m = sqrt(acc / (double)acc_n);
            if (m > 32767.0) m = 32767.0;
            rms_out[sec++] = (uint16_t)(m + 0.5);
            acc = 0.0;
            acc_n = 0;
        }
        esp_task_wdt_reset();
    }
    if (acc_n > 0 && sec < max_sec) {
        double m = sqrt(acc / (double)acc_n);
        if (m > 32767.0) m = 32767.0;
        rms_out[sec++] = (uint16_t)(m + 0.5);
    }

    free(pcm);
    cpet_decoder_close(d);
    if (out_sec) *out_sec = sec;
    if (out_frames) *out_frames = frames;
    return ESP_OK;
}
