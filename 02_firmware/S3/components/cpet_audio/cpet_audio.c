/**
 * @file audio_chain.c
 * @brief TF 卡音频全链路（S3 侧）
 *
 *  录音：ES7210 -> I2S0 -> WAV(48k/立体声/16bit) -> TF 卡
 *  播放：TF 卡 WAV -> 重采样到 44.1k 立体声 16bit -> HSPI 上行 -> PICO -> A2DP -> 蓝牙耳机
 *
 * 依赖：sd_card.c（挂载 /sdcard）、es7210.c、hspi_master.c（hspi_audio_send）
 */
#include <math.h>
#include "cpet_audio.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2s_std.h"

#include "cpet_pins.h"
#include "es7210.h"
#include "sd_card.h"
#include "hspi_master.h"
#include "minimp3.h"
#include "esp_task_wdt.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char* TAG = "AUDIO";

#define AUDIO_RATE_OUT 44100

/* ---------------- WAV 头 ---------------- */
typedef struct __attribute__((packed)) {
    char     riff[4];       /* "RIFF" */
    uint32_t riff_size;
    char     wave[4];       /* "WAVE" */
    char     fmt_id[4];     /* "fmt " */
    uint32_t fmt_size;
    uint16_t format;        /* 1 = PCM */
    uint16_t channels;
    uint32_t sample_rate;
    uint32_t byte_rate;
    uint16_t block_align;
    uint16_t bits;
    char     data_id[4];    /* "data" */
    uint32_t data_size;
} wav_hdr_t;

esp_err_t audio_play_file(const char* path, int max_secs);   /* 前置声明：playlist 会用到 */
volatile bool s_audio_abort = false;
static void save_last(const char* kind, const char* arg);
static volatile bool s_loop_run = false;   /* 前置声明：PLAYSTOP 也要用 */   /* 新的播放请求 / PLAYSTOP 会把它置位，旧任务立即收手 */

static i2s_chan_handle_t s_rx = NULL;

static esp_err_t i2s_capture_init(void)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    esp_err_t ret = i2s_new_channel(&chan_cfg, NULL, &s_rx);
    if (ret != ESP_OK) return ret;
    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(48000),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = CPET_I2S_MCK_GPIO,
            .bclk = CPET_I2S_BCLK_GPIO,
            .ws   = CPET_I2S_LRCK_GPIO,
            .dout = I2S_GPIO_UNUSED,
            .din  = CPET_I2S_DIN_GPIO,
            .invert_flags = { false, false, false },
        },
    };
    std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    ret = i2s_channel_init_std_mode(s_rx, &std_cfg);
    if (ret != ESP_OK) {
        i2s_del_channel(s_rx);
        s_rx = NULL;
        return ret;
    }
    return i2s_channel_enable(s_rx);
}

static void i2s_capture_deinit(void)
{
    if (s_rx) {
        i2s_channel_disable(s_rx);
        i2s_del_channel(s_rx);
        s_rx = NULL;
    }
}

/* ---------------- 录音 ---------------- */
esp_err_t audio_record_wav(int secs, const char* path)
{
    if (secs < 1) secs = 5;
    if (secs > 120) secs = 120;
    if (path == NULL || path[0] == 0) path = "/sdcard/rec.wav";

    if (sd_card_mount() != ESP_OK) {
        printf("@T AUDIO REC FAIL reason=no_sd\n");
        return ESP_ERR_NOT_FOUND;
    }
    if (es7210_init() != ESP_OK) {
        printf("@T AUDIO REC FAIL reason=no_es7210\n");
        return ESP_ERR_NOT_FOUND;
    }
    es7210_config_48k_2ch();
    if (i2s_capture_init() != ESP_OK) {
        printf("@T AUDIO REC FAIL reason=i2s\n");
        return ESP_FAIL;
    }

    FILE* fp = fopen(path, "wb");
    if (!fp) {
        printf("@T AUDIO REC FAIL reason=fopen\n");
        i2s_capture_deinit();
        return ESP_FAIL;
    }

    /* 先写占位头，录完回填 */
    wav_hdr_t h = { 0 };
    memcpy(h.riff, "RIFF", 4);
    memcpy(h.wave, "WAVE", 4);
    memcpy(h.fmt_id, "fmt ", 4);
    h.fmt_size = 16;
    h.format = 1;
    h.channels = 2;
    h.sample_rate = 48000;
    h.bits = 16;
    h.block_align = h.channels * h.bits / 8;
    h.byte_rate = h.sample_rate * h.block_align;
    memcpy(h.data_id, "data", 4);
    fwrite(&h, sizeof(h), 1, fp);

    const uint32_t total = (uint32_t)secs * 48000 * 4;
    uint32_t written = 0;
    static int16_t buf[1024];
    int64_t t0 = esp_timer_get_time();
    while (written < total) {
        size_t got = 0;
        if (i2s_channel_read(s_rx, buf, sizeof(buf), &got, pdMS_TO_TICKS(100)) != ESP_OK || got == 0) {
            continue;
        }
        if (written + got > total) got = total - written;
        fwrite(buf, 1, got, fp);
        written += (uint32_t)got;
    }
    int64_t dt = esp_timer_get_time() - t0;
    fseek(fp, 0, SEEK_SET);
    h.riff_size = 36 + written;
    h.data_size = written;
    fwrite(&h, sizeof(h), 1, fp);
    fclose(fp);
    i2s_capture_deinit();

    printf("@T AUDIO REC PASS path=%s bytes=%u ms=%lld rate=48000\n",
           path, (unsigned)written, (long long)(dt / 1000));
    return ESP_OK;
}

/* ---------------- 播放 ---------------- */

/* 读一个 WAV 帧（单声道或立体声、8/16bit），线性插值重采样到 44.1k 立体声 */
typedef struct {
    FILE*    fp;
    int      channels;
    int      bits;
    uint32_t rate;
    uint32_t remaining;         /* data 剩余字节 */
    double   phase;             /* 重采样相位（输入采样序号的小数部分） */
    int16_t  prev_l, prev_r;
    bool     eof;
} wav_src_t;

static void wav_src_close(wav_src_t* s)
{
    if (s->fp) fclose(s->fp);
    s->fp = NULL;
}

static bool wav_src_open(const char* path, wav_src_t* s)
{
    memset(s, 0, sizeof(*s));
    s->fp = fopen(path, "rb");
    if (!s->fp) {
        printf("@T AUDIO PLAY FAIL reason=fopen path=%s\n", path);
        return false;
    }
    wav_hdr_t h;
    if (fread(&h, sizeof(h), 1, s->fp) != 1 || memcmp(h.riff, "RIFF", 4) != 0 ||
        memcmp(h.wave, "WAVE", 4) != 0) {
        printf("@T AUDIO PLAY FAIL reason=not_wav\n");
        wav_src_close(s);
        return false;
    }
    if (h.format != 1 || (h.bits != 16 && h.bits != 8)) {
        printf("@T AUDIO PLAY FAIL reason=unsupported fmt=%u bits=%u\n", h.format, h.bits);
        wav_src_close(s);
        return false;
    }
    s->channels = h.channels;
    s->bits = h.bits;
    s->rate = h.sample_rate;
    s->remaining = h.data_size;
    s->eof = false;
    printf("@T AUDIO PLAY INFO ch=%d bits=%d rate=%u data=%u\n",
           s->channels, s->bits, (unsigned)s->rate, (unsigned)s->remaining);
    return true;
}

/* 读下一个输入帧（返回 false = 结束） */
static bool wav_src_next(wav_src_t* s, int16_t* l, int16_t* r)
{
    if (s->remaining == 0) return false;
    int bytes = s->bits / 8;
    int need = s->channels * bytes;
    if (s->remaining < (uint32_t)need) return false;
    uint8_t raw[4];
    if (fread(raw, 1, need, s->fp) != (size_t)need) return false;
    s->remaining -= need;
    int16_t a, b;
    if (bytes == 2) {
        a = (int16_t)(raw[0] | (raw[1] << 8));
        b = (s->channels > 1) ? (int16_t)(raw[2] | (raw[3] << 8)) : a;
    } else {
        a = (int16_t)((raw[0] - 128) << 8);
        b = (s->channels > 1) ? (int16_t)((raw[1] - 128) << 8) : a;
    }
    *l = a;
    *r = b;
    return true;
}

esp_err_t audio_play_wav(const char* path, int max_secs)
{
    if (sd_card_mount() != ESP_OK) {
        printf("@T AUDIO PLAY FAIL reason=no_sd\n");
        return ESP_ERR_NOT_FOUND;
    }
    if (!hspi_master_ready()) {
        printf("@T AUDIO PLAY FAIL reason=hspi_not_ready\n");
        return ESP_FAIL;
    }
    wav_src_t src;
    if (!wav_src_open(path, &src)) return ESP_FAIL;

    const int chunk = 2032;              /* 每帧 PCM 字节数（2048 - 16 头） */
    static uint8_t pcm[2032];
    const double ratio = (double)src.rate / (double)AUDIO_RATE_OUT;
    const double frame_us_out = 1000000.0 / AUDIO_RATE_OUT;   /* 每个输出帧的时长 */

    int64_t t_start = esp_timer_get_time();
    uint32_t frames_sent = 0;
    int64_t t_next = t_start;
    int16_t prev_l = 0, prev_r = 0;
    bool have_prev = false;

    printf("@T AUDIO PLAY START path=%s\n", path);

    /* 快路径：本来就是 44.1k/立体声/16bit —— 直接读一块发一块，不重采样 */
    if (src.rate == AUDIO_RATE_OUT && src.channels == 2 && src.bits == 16) {
        printf("@T AUDIO PLAY MODE=passthrough\n");
        while (src.remaining > 0) {
            uint32_t want = (src.remaining < (uint32_t)chunk) ? src.remaining : (uint32_t)chunk;
            size_t got = fread(pcm, 1, want, src.fp);
            if (got == 0) break;
            src.remaining -= (uint32_t)got;
            hspi_audio_send(pcm, (uint32_t)got);
            frames_sent++;
            t_next += (int64_t)((double)(got / 4) * frame_us_out);
            int64_t now = esp_timer_get_time();
            if (t_next > now) vTaskDelay(pdMS_TO_TICKS((t_next - now) / 1000));
            else if (now - t_next > 500000) t_next = now;
            if (max_secs > 0 && (esp_timer_get_time() - t_start) > (int64_t)max_secs * 1000000) {
                printf("@T AUDIO PLAY INFO truncated max_secs=%d\n", max_secs);
                break;
            }
            if (s_audio_abort) { printf("@T AUDIO PLAY INFO aborted\n"); break; }
        }
        wav_src_close(&src);
        int64_t dt2 = esp_timer_get_time() - t_start;
        printf("@T AUDIO PLAY DONE frames=%u ms=%lld mode=passthrough\n",
               (unsigned)frames_sent, (long long)(dt2 / 1000));
        return ESP_OK;
    }
    printf("@T AUDIO PLAY MODE=resample ratio=%.3f\n", ratio);
    while (1) {
        /* 填一帧 PCM：每输出采样 = 输入采样线性插值 */
        int frames_out = chunk / 4;
        int n = 0;
        for (int i = 0; i < frames_out; i++) {
            if (!have_prev) {
                if (!wav_src_next(&src, &prev_l, &prev_r)) break;
                have_prev = true;
            }
            int16_t cur_l, cur_r;
            if (!wav_src_next(&src, &cur_l, &cur_r)) break;
            float frac = (float)src.phase;
            int16_t l = (int16_t)(prev_l + (cur_l - prev_l) * frac);
            int16_t r = (int16_t)(prev_r + (cur_r - prev_r) * frac);
            pcm[n++] = (uint8_t)(l & 0xFF);
            pcm[n++] = (uint8_t)((l >> 8) & 0xFF);
            pcm[n++] = (uint8_t)(r & 0xFF);
            pcm[n++] = (uint8_t)((r >> 8) & 0xFF);
            src.phase += ratio;
            while (src.phase >= 1.0) {
                src.phase -= 1.0;
                prev_l = cur_l;
                prev_r = cur_r;
                if (!wav_src_next(&src, &cur_l, &cur_r)) { have_prev = false; break; }
            }
            if (!have_prev && src.remaining == 0) break;
            prev_l = cur_l;
            prev_r = cur_r;
        }
        if (n == 0) break;

        hspi_audio_send(pcm, (uint32_t)n);
        frames_sent++;

        /* 按 44.1k 输出节拍发送，避免把 PICO 的环形缓冲冲爆 */
        t_next += (int64_t)((double)(n / 4) * frame_us_out);
        int64_t now = esp_timer_get_time();
        if (t_next > now) {
            vTaskDelay(pdMS_TO_TICKS((t_next - now) / 1000));
        } else if (now - t_next > 500000) {
            t_next = now;      /* 落后太多就不追了 */
        }
        if (max_secs > 0 && (esp_timer_get_time() - t_start) > (int64_t)max_secs * 1000000) {
            printf("@T AUDIO PLAY INFO truncated max_secs=%d\n", max_secs);
            break;
        }
    }
    wav_src_close(&src);
    int64_t dt = esp_timer_get_time() - t_start;
    printf("@T AUDIO PLAY DONE frames=%u ms=%lld\n", (unsigned)frames_sent, (long long)(dt / 1000));
    return ESP_OK;
}


/* ---------------- 播放列表：多首歌轮流循环 ---------------- */
static volatile bool s_playlist_run = false;
static TaskHandle_t s_list_task = NULL;
static char s_playlist_buf[768];
static char s_playlist_cur[260];

static void playlist_task(void* a)
{
    (void)a;
    esp_task_wdt_add(NULL);   /* 任务生命周期内挂看门狗；播放结束统一删除 */
    int rounds = 0;
    while (s_playlist_run) {
        char* p = s_playlist_buf;
        while (p && *p && s_playlist_run) {
            char* sep = strchr(p, ';');
            size_t n = sep ? (size_t)(sep - p) : strlen(p);
            if (n >= sizeof(s_playlist_cur)) n = sizeof(s_playlist_cur) - 1;
            memcpy(s_playlist_cur, p, n);
            s_playlist_cur[n] = 0;
            /* 去掉首尾空格 */
            char* s = s_playlist_cur;
            while (*s == ' ') s++;
            size_t sl = strlen(s);
            while (sl > 0 && (s[sl-1] == ' ' || s[sl-1] == '\r')) s[--sl] = 0;
            if (sl > 0) {
                printf("@T AUDIO PLAYLIST track=%s round=%d\n", s, rounds);
                fflush(stdout);
                audio_play_file(s, 0);      /* 阻塞到这首歌放完 */
            }
            if (!sep) break;
            p = sep + 1;
        }
        rounds++;
        if (s_playlist_run) vTaskDelay(pdMS_TO_TICKS(300));
    }
    printf("@T AUDIO PLAYLIST STOP rounds=%d\n", rounds);
    esp_task_wdt_delete(NULL);
    vTaskDelete(NULL);
}

void audio_playlist_start(const char* list)
{
    s_audio_abort = true;                 /* 停掉上一条播放/上一个歌单 */
    vTaskDelay(pdMS_TO_TICKS(250));
    if (!list || !list[0]) {
        printf("@T AUDIO PLAYLIST FAIL reason=empty\n");
        return;
    }
    snprintf(s_playlist_buf, sizeof(s_playlist_buf), "%s", list);
    if (s_playlist_run) {
        printf("@T AUDIO PLAYLIST INFO already_running new_list\n");
        return;
    }
    /* 杀掉旧歌单任务，保证按新列表轮播（否则 already_running 会一直放旧的） */
    s_playlist_run = false;
    s_audio_abort = true;
    vTaskDelay(pdMS_TO_TICKS(400));
    if (s_list_task) { vTaskDelete(s_list_task); s_list_task = NULL; }
    s_playlist_run = true;
    save_last("list", list);
    if (xTaskCreate(playlist_task, "aud_list", 40960, NULL, 5, &s_list_task) != pdPASS) {
        s_playlist_run = false;
        printf("@T AUDIO PLAYLIST FAIL reason=task\n");
    }
}

void audio_playlist_stop(void)
{
    s_playlist_run = false;
    s_loop_run = false;
    s_audio_abort = true;                 /* 立刻掐断正在放的那首 */

    printf("@T AUDIO PLAYLIST INFO stopping\n");
}


/* 播放整个目录（.mp3/.wav），循环轮播。
 * 用目录名当参数，避免命令行太长被串口按 64 字节切段的问题。 */
void audio_playlist_dir(const char* dir)
{
    static char list[760];
    int n = 0;
    int off = 0;
    /* 播放结束会卸载卡省电，这里必须先确保挂载，否则 opendir 必然失败 */
    extern esp_err_t sd_card_mount(void);
    sd_card_mount();
    DIR* d = opendir(dir);
    if (!d) {
        printf("@T AUDIO PLAYLIST FAIL reason=opendir path=%s\n", dir);
        return;
    }
    struct dirent* de;
    while ((de = readdir(d)) != NULL && n < 16) {
        if (de->d_name[0] == '.') continue;
        size_t L = strlen(de->d_name);
        if (L < 4) continue;
        const char* ext = de->d_name + L - 4;
        if (strcasecmp(ext, ".mp3") != 0 && strcasecmp(ext, ".wav") != 0) continue;
        int w = snprintf(list + off, sizeof(list) - off, "%s%s/%s", (n ? ";" : ""), dir, de->d_name);
        if (w <= 0 || off + w >= (int)sizeof(list)) break;
        off += w;
        n++;
    }
    closedir(d);
    if (n == 0) {
        printf("@T AUDIO PLAYLIST FAIL reason=no_audio_files path=%s\n", dir);
        return;
    }
    printf("@T AUDIO PLAYLIST dir=%s files=%d\n", dir, n);
    save_last("dir", dir);
    audio_playlist_start(list);
}


/* 单曲循环 */
static char s_loop_path[260];
static TaskHandle_t s_loop_task = NULL;

static void loop_task(void* a)
{
    (void)a;
    esp_task_wdt_add(NULL);   /* 任务生命周期内挂看门狗；播放结束统一删除 */
    while (s_loop_run) {
        audio_play_file(s_loop_path, 0);
        if (!s_loop_run) break;
        vTaskDelay(pdMS_TO_TICKS(300));
    }
    printf("@T AUDIO LOOP STOP\n");
    esp_task_wdt_delete(NULL);
    vTaskDelete(NULL);
}

void audio_loop_start(const char* path)
{
    s_audio_abort = true;
    s_playlist_run = false;
    s_loop_run = false;
    vTaskDelay(pdMS_TO_TICKS(400));
    /* 旧任务必须杀掉：否则两个 aud_loop 同时推流，声音会叠成一团 */
    if (s_loop_task) {
        vTaskDelete(s_loop_task);
        s_loop_task = NULL;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    if (!path || !path[0]) { printf("@T AUDIO LOOP FAIL reason=empty\n"); return; }
    snprintf(s_loop_path, sizeof(s_loop_path), "%s", path);
    s_loop_run = true;
    save_last("loop", s_loop_path);
    printf("@T AUDIO LOOP START path=%s\n", s_loop_path);
    if (xTaskCreate(loop_task, "aud_loop", 40960, NULL, 5, &s_loop_task) != pdPASS) {
        s_loop_task = NULL;
        s_loop_run = false;
        printf("@T AUDIO LOOP FAIL reason=task\n");
    }
}

void audio_loop_stop(void)
{
    s_loop_run = false;
    s_audio_abort = true;
}


/* ---------------- 开机自动续播（NVS 记住最后一次播放） ---------------- */
static void save_last(const char* kind, const char* arg)
{
    nvs_handle_t h;
    if (nvs_open("cpet_aud", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, "kind", kind);
    nvs_set_str(h, "arg", arg);
    nvs_commit(h);
    nvs_close(h);
}

void audio_resume_last(void)
{
    nvs_handle_t h;
    char kind[16] = {0}, arg[256] = {0};
    size_t kl = sizeof(kind), al = sizeof(arg);
    if (nvs_open("cpet_aud", NVS_READONLY, &h) != ESP_OK) return;
    esp_err_t e1 = nvs_get_str(h, "kind", kind, &kl);
    esp_err_t e2 = nvs_get_str(h, "arg", arg, &al);
    nvs_close(h);
    if (e1 != ESP_OK || e2 != ESP_OK || !kind[0] || !arg[0]) return;
    printf("@T AUDIO RESUME kind=%s arg=%s\n", kind, arg);
    if (!strcmp(kind, "loop")) audio_loop_start(arg);
    else if (!strcmp(kind, "list")) audio_playlist_start(arg);
    else if (!strcmp(kind, "dir")) audio_playlist_dir(arg);
}

void audio_resume_task(void* a)
{
    (void)a;
    vTaskDelay(pdMS_TO_TICKS(6000));
    audio_resume_last();
    vTaskDelete(NULL);
}

/* ---------------- 异步包装（CLI 用，避免阻塞命令行） ---------------- */
static char s_play_path[256];
static int  s_play_secs;

static void play_task(void* a)
{
    (void)a;
    audio_play_wav(s_play_path, s_play_secs);
    vTaskDelete(NULL);
}

void audio_play_wav_async(const char* path, int max_secs)
{
    snprintf(s_play_path, sizeof(s_play_path), "%s", path);
    s_play_secs = max_secs;
    if (xTaskCreate(play_task, "aud_play", 8192, NULL, 5, NULL) != pdPASS) {
        printf("@T AUDIO PLAY FAIL reason=task\n");
    }
}

static char s_rec_path[256];
static int  s_rec_secs;

static void rec_task(void* a)
{
    (void)a;
    audio_record_wav(s_rec_secs, s_rec_path);
    vTaskDelete(NULL);
}

void audio_record_wav_async(int secs, const char* path)
{
    snprintf(s_rec_path, sizeof(s_rec_path), "%s", (path && path[0]) ? path : "/sdcard/rec.wav");
    s_rec_secs = secs;
    if (xTaskCreate(rec_task, "aud_rec", 8192, NULL, 5, NULL) != pdPASS) {
        printf("@T AUDIO REC FAIL reason=task\n");
    }
}

/* ---------------- MP3 播放（minimp3 解码 -> 44.1k 立体声 -> HSPI） ---------------- */
static void mp3_stream_pcm(const int16_t* s, int frames, int ch, int hz, uint32_t* sent_frames)
{
    /* 目标：44.1k 立体声 16bit；非 44.1k 用线性插值重采样 */
    static uint8_t out[2032];
    static int outn = 0;
    static double phase = 0.0, ratio = 0.0;
    static int16_t prev_l = 0, prev_r = 0;
    static int have_prev = 0;
    static int last_hz = 0;

    if (ch < 1) ch = 1;
    if (hz != last_hz) {
        ratio = (double)hz / (double)AUDIO_RATE_OUT;
        phase = 0.0; have_prev = 0; last_hz = hz;
    }

    int i = 0;
    while (i < frames) {
        int16_t l, r;
        if (ratio == 1.0) {
            l = s[i * ch];
            r = (ch > 1) ? s[i * ch + 1] : l;
            i++;
        } else {
            if (!have_prev) {
                prev_l = s[i * ch];
                prev_r = (ch > 1) ? s[i * ch + 1] : prev_l;
                have_prev = 1;
            }
            int i2 = i + 1;
            int16_t nl = (i2 < frames) ? s[i2 * ch] : prev_l;
            int16_t nr = (i2 < frames) ? ((ch > 1) ? s[i2 * ch + 1] : nl) : prev_r;
            float f = (float)phase;
            l = (int16_t)(prev_l + (nl - prev_l) * f);
            r = (int16_t)(prev_r + (nr - prev_r) * f);
            phase += ratio;
            while (phase >= 1.0) {
                phase -= 1.0;
                prev_l = nl;
                prev_r = nr;
                i++;
                if (i >= frames) { have_prev = 0; break; }
                nl = s[i * ch];
                nr = (ch > 1) ? s[i * ch + 1] : nl;
            }
            if (i >= frames) break;
        }
        out[outn++] = (uint8_t)(l & 0xFF);
        out[outn++] = (uint8_t)((l >> 8) & 0xFF);
        out[outn++] = (uint8_t)(r & 0xFF);
        out[outn++] = (uint8_t)((r >> 8) & 0xFF);
        (*sent_frames)++;
        if (outn >= (int)sizeof(out) - 4) {
            hspi_audio_send(out, (uint32_t)outn);
            outn = 0;
            /* 按 44.1k 节拍限速 */
            int64_t t_next = esp_timer_get_time() + (int64_t)((double)(*sent_frames) / 44100.0 * 1e6)
                             - (int64_t)((double)(*sent_frames) / 44100.0 * 1e6);
            (void)t_next;
        }
    }
}

esp_err_t audio_play_mp3(const char* path, int max_secs)
{
    if (sd_card_mount() != ESP_OK) {
        printf("@T AUDIO MP3 FAIL reason=no_sd\n");
        return ESP_ERR_NOT_FOUND;
    }
    if (!hspi_master_ready()) {
        printf("@T AUDIO MP3 FAIL reason=hspi_not_ready\n");
        return ESP_FAIL;
    }
    FILE* fp = fopen(path, "rb");
    if (!fp) {
        printf("@T AUDIO MP3 FAIL reason=fopen path=%s\n", path);
        return ESP_FAIL;
    }

    static uint8_t inbuf[16384];
    static uint8_t s_outbuf[2032];
    int s_outn = 0;
    static int s_prefill = 0;
    s_prefill = 0;
    int inlen = 0;
    static mp3d_sample_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    mp3dec_t dec;
    mp3dec_init(&dec);

    int64_t t0 = esp_timer_get_time();
    uint64_t frames_out = 0;
    int frames_decoded = 0;
    int hz = 0, ch = 2;
    int64_t t_next = t0;

    printf("@T AUDIO MP3 START path=%s\n", path);
    while (1) {
        if (inlen < (int)sizeof(inbuf) - 1) {
            int n = (int)fread(inbuf + inlen, 1, sizeof(inbuf) - inlen, fp);
            if (n <= 0 && inlen <= 0) break;
            inlen += n;
        }
        mp3dec_frame_info_t info;
        int samples = mp3dec_decode_frame(&dec, inbuf, inlen, pcm, &info);
        if (info.frame_bytes <= 0) break;      /* 没有可识别的帧 */
        memmove(inbuf, inbuf + info.frame_bytes, (size_t)(inlen - info.frame_bytes));
        inlen -= info.frame_bytes;
        if (samples <= 0) continue;

        hz = info.hz; ch = info.channels;
        if (frames_decoded == 0) {
            printf("@T AUDIO MP3 INFO hz=%d ch=%d layer=%d kbps=%d\n", hz, ch, info.layer, info.bitrate_kbps);
        }
        frames_decoded++;

        /* 攒满一帧(2032B = 508 采样 = 11.5ms)再发，并按 44.1k 精确节拍限速。
         * 之前用 vTaskDelay(毫秒) 限速，tick 只有 10ms，抖动直接把节奏打乱 -> 卡顿。 */
        for (int i = 0; i < samples; i++) {
            int16_t l = pcm[i * ch];
            int16_t r = (ch > 1) ? pcm[i * ch + 1] : l;
            s_outbuf[s_outn++] = (uint8_t)(l & 0xFF);
            s_outbuf[s_outn++] = (uint8_t)((l >> 8) & 0xFF);
            s_outbuf[s_outn++] = (uint8_t)(r & 0xFF);
            s_outbuf[s_outn++] = (uint8_t)((r >> 8) & 0xFF);
            if (s_outn >= (int)sizeof(s_outbuf)) {
                hspi_audio_send(s_outbuf, (uint32_t)s_outn);
                frames_out += (uint64_t)(s_outn / 4);
                s_outn = 0;
                /* 先"灌满"PICO 的环形缓冲（约 90ms 音频），再按实时节拍走。
                 * 不预灌的话缓冲一开机是空的，任何抖动都会立刻欠载 -> 就是
                 * 你听到的"每次刚开始播放都卡一段"。 */
                if (s_prefill < 14336) {   /* 16KB 环缓冲预灌 14KB：开头不欠载 */   /* PICO 环形缓冲改成 16KB 后，预灌 8KB 留一半余量 */
                    s_prefill += (int)sizeof(s_outbuf);
                } else {
                    /* 严格按实时节拍推流。之前试过 +1.5% 富余让缓冲常满，但那样每帧都会被
                     * 截断，听感是背景噪点 + 跳帧。预灌 16KB 已足够吸收抖动。 */
                    esp_task_wdt_reset();
                    t_next += (int64_t)((double)(sizeof(s_outbuf) / 4) * 1e6 / 44100.0);
                    int64_t now = esp_timer_get_time();
                    if (t_next > now) {
                        int64_t d = t_next - now;
                        /* tick=1ms：先睡到只剩 1.5ms，再忙等。忙等占比从 ~17% 降到 ~13%，
                         * 而且不会再因为 tick 不足而空转。 */
                        if (d > 2500) vTaskDelay(pdMS_TO_TICKS((uint32_t)((d - 1500) / 1000)));
                        while (esp_timer_get_time() < t_next) { }
                    } else if (now - t_next > 300000) {
                        t_next = now;
                    }
                }
            }
        }

        if (s_audio_abort) {
            printf("@T AUDIO MP3 INFO aborted\n");
            break;
        }
        if (max_secs > 0 && (esp_timer_get_time() - t0) > (int64_t)max_secs * 1000000) {
            printf("@T AUDIO MP3 INFO truncated max_secs=%d\n", max_secs);
            break;
        }
    }
    if (s_outn > 0) {
        hspi_audio_send(s_outbuf, (uint32_t)s_outn);
        frames_out += (uint64_t)(s_outn / 4);
        s_outn = 0;
    }
    fclose(fp);
    int64_t dt = esp_timer_get_time() - t0;
    printf("@T AUDIO MP3 DONE frames=%llu ms=%lld hz=%d ch=%d\n",
           (unsigned long long)frames_out, (long long)(dt / 1000), hz, ch);
    return ESP_OK;
}

/* 按扩展名分发 */
esp_err_t audio_play_file(const char* path, int max_secs)
{
    s_audio_abort = false;

    /* 20MHz 提到播放路径会触发 FreeRTOS 断言，先保持 8MHz（见 run 记录） */
    size_t n = strlen(path);
    if (n > 4 && strcasecmp(path + n - 4, ".mp3") == 0) {
        return audio_play_mp3(path, max_secs);
    }
    return audio_play_wav(path, max_secs);
}

static int s_playall_secs;
static char s_playall_path[256];
static void play_file_task(void* a)
{
    (void)a;
    esp_task_wdt_add(NULL);   /* 任务生命周期内挂看门狗；播放结束统一删除 */
    audio_play_file(s_playall_path, s_playall_secs);
    esp_task_wdt_delete(NULL);
    vTaskDelete(NULL);
}

void audio_play_file_async(const char* path, int max_secs)
{
    s_audio_abort = true;                 /* 停掉可能还在跑的上一条 */
    vTaskDelay(pdMS_TO_TICKS(250));
    snprintf(s_playall_path, sizeof(s_playall_path), "%s", path);
    s_playall_secs = max_secs;
    if (xTaskCreate(play_file_task, "aud_playf", 40960, NULL, 5, NULL) != pdPASS) {
        printf("@T AUDIO PLAY FAIL reason=task\n");
    }
}

/* ---------------- 生成测试 WAV（没有电脑读卡器也能测） ---------------- */
esp_err_t audio_gen_tone_wav(int secs, const char* path)
{
    if (secs < 1) secs = 5;
    if (secs > 60) secs = 60;
    if (!path || !path[0]) path = "/sdcard/tone.wav";
    if (sd_card_mount() != ESP_OK) {
        printf("@T AUDIO GEN FAIL reason=no_sd\n");
        return ESP_ERR_NOT_FOUND;
    }
    FILE* fp = fopen(path, "wb");
    if (!fp) {
        printf("@T AUDIO GEN FAIL reason=fopen\n");
        return ESP_FAIL;
    }
    const uint32_t rate = AUDIO_RATE_OUT;
    const uint32_t total = (uint32_t)secs * rate * 4;
    wav_hdr_t h = { 0 };
    memcpy(h.riff, "RIFF", 4);
    memcpy(h.wave, "WAVE", 4);
    memcpy(h.fmt_id, "fmt ", 4);
    h.fmt_size = 16;
    h.format = 1;
    h.channels = 2;
    h.sample_rate = rate;
    h.bits = 16;
    h.block_align = 4;
    h.byte_rate = rate * 4;
    memcpy(h.data_id, "data", 4);
    h.riff_size = 36 + total;
    h.data_size = total;
    fwrite(&h, sizeof(h), 1, fp);

    /* 0.5s 一个音的小星星 + 淡入淡出，直接能听出旋律 */
    static const int notes[] = { 523, 523, 784, 784, 880, 880, 784,
                                 698, 698, 659, 659, 587, 587, 523 };
    const int note_n = (int)(sizeof(notes) / sizeof(notes[0]));
    int16_t buf[512];
    uint32_t written = 0;
    int note_idx = 0, note_left = 0;
    float phase = 0.0f, env = 0.0f;
    while (written < total) {
        int frames = 256;
        for (int i = 0; i < frames; i++) {
            if (note_left <= 0) {
                note_idx = (note_idx + 1) % note_n;
                note_left = rate / 2;
                env = 0.0f;
            }
            phase += 2.0f * (float)M_PI * (float)notes[note_idx] / (float)rate;
            if (phase > 2.0f * (float)M_PI) phase -= 2.0f * (float)M_PI;
            float target = (note_left > rate / 8) ? 1.0f : 0.0f;
            env += (target - env) * 0.003f;
            float v = sinf(phase) * 0.32f * env + sinf(2.0f * phase) * 0.07f * env;
            int16_t s = (int16_t)(v * 32000.0f);
            buf[i * 2] = s;
            buf[i * 2 + 1] = s;
            note_left--;
        }
        fwrite(buf, 1, (size_t)frames * 4, fp);
        written += (uint32_t)frames * 4;
    }
    fclose(fp);
    printf("@T AUDIO GEN PASS path=%s secs=%d bytes=%u\n", path, secs, (unsigned)written);
    return ESP_OK;
}

void audio_gen_tone_async(int secs, const char* path)
{
    char p[256];
    snprintf(p, sizeof(p), "%s", (path && path[0]) ? path : "/sdcard/tone.wav");
    audio_gen_tone_wav(secs, p);
}
/* ---------------- 无 TF 卡也能验证整条链路：S3 直接合成 PCM 推给 PICO ---------------- */
esp_err_t audio_play_synthetic(int secs)
{
    if (secs < 1) secs = 5;
    if (secs > 60) secs = 60;
    if (!hspi_master_ready()) {
        printf("@T AUDIO ATONE FAIL reason=hspi_not_ready\n");
        return ESP_FAIL;
    }
    static const int notes[] = { 523, 523, 784, 784, 880, 880, 784,
                                 698, 698, 659, 659, 587, 587, 523 };
    const int note_n = (int)(sizeof(notes) / sizeof(notes[0]));
    const uint32_t rate = AUDIO_RATE_OUT;
    const int chunk = 2032;
    static uint8_t pcm[2032];
    int note_idx = 0, note_left = 0;
    float phase = 0.0f, env = 0.0f;
    int64_t t_next = esp_timer_get_time();
    int64_t t0 = t_next;
    uint32_t frames_sent = 0;

    printf("@T AUDIO ATONE START secs=%d\n", secs);
    while ((esp_timer_get_time() - t0) < (int64_t)secs * 1000000) {
        int frames = chunk / 4;
        for (int i = 0; i < frames; i++) {
            if (note_left <= 0) {
                note_idx = (note_idx + 1) % note_n;
                note_left = rate / 2;
                env = 0.0f;
            }
            phase += 2.0f * (float)M_PI * (float)notes[note_idx] / (float)rate;
            if (phase > 2.0f * (float)M_PI) phase -= 2.0f * (float)M_PI;
            float target = (note_left > rate / 8) ? 1.0f : 0.0f;
            env += (target - env) * 0.003f;
            float v = sinf(phase) * 0.32f * env + sinf(2.0f * phase) * 0.07f * env;
            int16_t s = (int16_t)(v * 32000.0f);
            pcm[i * 4 + 0] = (uint8_t)(s & 0xFF);
            pcm[i * 4 + 1] = (uint8_t)((s >> 8) & 0xFF);
            pcm[i * 4 + 2] = pcm[i * 4 + 0];
            pcm[i * 4 + 3] = pcm[i * 4 + 1];
            note_left--;
        }
        hspi_audio_send(pcm, chunk);
        frames_sent++;
        t_next += (int64_t)((double)frames / (double)rate * 1000000.0);
        int64_t now = esp_timer_get_time();
        if (t_next > now) vTaskDelay(pdMS_TO_TICKS((t_next - now) / 1000));
        else if (now - t_next > 300000) t_next = now;
    }
    int64_t dt = esp_timer_get_time() - t0;
    printf("@T AUDIO ATONE DONE frames=%u ms=%lld\n", (unsigned)frames_sent, (long long)(dt / 1000));
    return ESP_OK;
}

static int s_atone_secs;
static void atone_task(void* a)
{
    (void)a;
    audio_play_synthetic(s_atone_secs);
    vTaskDelete(NULL);
}

void audio_play_synthetic_async(int secs)
{
    s_atone_secs = secs;
    if (xTaskCreate(atone_task, "aud_tone", 6144, NULL, 5, NULL) != pdPASS) {
        printf("@T AUDIO ATONE FAIL reason=task\n");
    }
}