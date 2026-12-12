/**
 * @file cpet_app_glue.cpp
 * @brief 业务层装配（C 接口，供 main.c 调用）
 *
 * 把 `cpet_app` 的各模块组装起来：
 *   · 把 `HardwareHal` 实现绑给规则引擎与沙箱
 *   · 初始化 UI / 生命系统 / 音频流
 *   · 提供周期 tick
 *
 * 单独成文件的原因：`main.c` 是纯 C，而业务层是 C++；
 * 由本文件承担 C↔C++ 的边界，避免在 main.c 里混入 C++ 语法。
 */

#include "hardware_hal.h"
#include <atomic>
#ifdef ESP_PLATFORM
#include "esp_attr.h"          /* v0.10.47：EXT_RAM_BSS_ATTR（Result 放 PSRAM） */
#define CPET_EXT_BSS EXT_RAM_BSS_ATTR
#else
#define CPET_EXT_BSS
#endif
#include "io_engine.h"
#include "sandbox_vm.h"
#include "ui_core.h"
#include "life_system.h"
#include "audio_stream.h"
#include "audio_output.h"       /* MIG(ML-0240): 播放器 + MP3 解码 + PCM 下行 */
#include "program_store.h"
#include "boot_select_core.h"   /* MIG(ML-0102): 开机自启选择策略 */
#include "app_session.h"
#include "network_ai.h"
#include "net_proxy.h"
#include "utf8_safe.h"
#include "ai_selftest.h"        /* MIG(ML-0279): AI 自编程链路自检 */
#include "build_payload.h"      /* MIG(ML-0279): 入口校验（自检的 validate 钩子） */
#include "resource_arbiter.h"    /* MIG(ML-0300): 资源仲裁器接入（此前设备侧从未实例化） */
#include "proactive_runtime.h"
#include "audio_capture_pipeline.h"
#include "app_invoke.h"               /* v0.8.83: app_invoke 的执行汇点 */

#include "presence.h"           /* MIG(ML-0302): 在场与对话状态（此前是两个常量） */
#include "initiative.h"         /* MIG(ML-0304): 提案 -> AI 请求 */
#include "proactive_mailbox.h"   /* MIG(ML-0305): 提案投递箱（单槽覆盖）*/
#include "chat_expression.h"     /* MIG(ML-0306): 回答带表情 */
#include "first_run.h"           /* v0.10.42: 首用引导接到屏上（MIG(ML-0311)） */
#include "config_store.h"        /* v0.12.0: 系统配置存储（与 ProgramStore 物理隔离） */
#include "pet_identity.h"        /* v0.12.0: 宠物唯一身份（CP-XXXX-XXXX-XXXX + 6位PIN备份） */
#include "boot_phase.h"          /* v0.12.0: 试用版开机与首次引导状态机 */
#include "chat_envelope.h"       /* v0.14.0: 结构化对话 JSON 信封解析 */
#include "memory_store.h"        /* v0.14.0: 三层记忆引擎（core.json + 情景日记 + 近期6轮） */
#include "daydream.h"            /* v0.14.0: 后台白日梦反刍与主动搭话队列 */
#include "first_meet.h"          /* v0.14.0: 首次相识三步向导（猫/人称呼 + 破冰 + 自编程引导） */
#include "app_scheduler.h"       /* v0.15.0: 1前台+3后台多槽调度与系统保留按键保护 */
#include "mcp_tool_policy.h"     /* AI 3 档权限模式与工具鉴权 */
#include "kb_store.h"            /* v0.15.0: 本地 BM25 沙箱知识库与错题本 */
#include "build_pipeline.h"      /* v0.15.0: 3轮自动修复自编程闭环与 .cpskill 签名包 */
#include "ui_pages.h"            /* v0.13.0/v0.17.0: 5页桌面体系接入 */
#include "kbd_t9.h"              /* v0.13.0/v0.17.0: T9/QWERTY/PIN6 软键盘接入 */
#include "voice_input.h"         /* v0.13.0/v0.17.0: KEY2 按住说话与 A2DP 语音闸门接入 */
#include "web_tool.h"            /* v0.16.0/v0.17.0: 在线工具注册表与凭据保险箱接入 */
#include "ai_painter.h"          /* v0.16.0/v0.17.0: 云端 AI 画师接入 */
#include "hw_self_awareness.h"   /* v0.18.0: 真实硬件自我认知与实时体感快照 */
#include "cpet_elf_loader.h"     /* v0.19.0: PSRAM 可重定位 ELF32 原生插件加载器 */
#include "cpet_ota_guest.h"      /* v0.19.0: TF 卡 / ailib 动态客体固件槽 (ota_1 .cpfw) */
#include "uvc_endoscope.h"       /* v0.20.0: USB OTG UVC 内窥镜视觉通道 */
#include "ui_shell.h"            /* v0.21.0: 界面交互层（主题/像素猫/导航/键盘），与 PC 仿真器共用 */
#include "pin_lock.h"            /* 4-6 位数字 PIN 鉴权（仅存 NVS pin_auth blob，绝不进 JSON/沙盒） */
#include "wallpaper.h"           /* 动态壁纸引擎（4 套内置 + TF 卡 .cwp PSRAM 加载） */
#include "wallpaper_image.h"     /* JPG / BMP 自定义壁纸解码与双目标应用 */
#include "shared_memory_bus.h"   /* 全 AI 统一共享记忆总线（陪伴对话 <-> VibeCoding IDE） */
#include "lock_screen.h"         /* 手机级四态锁屏状态机 */
#include "loc_share.h"           /* 寻伴雷达与校园好友位置共享引擎 */
#include "campus_map.h"          /* 示例校园电子围栏与气压计楼层 */
#include "font_cjk.h"            /* v0.21.0: 挂载 font 分区字库 */
#include "cpet_font_pack.h"      /* CPFN 零拷贝 LVGL 字库挂载 */
#include "pinyin_engine.h"       /* 挂载 dict 分区 (CPPY) 扩展拼音词库 */
#include "media_store.h"
#include "music_playlist.h"
#include "lrc_parser.h"
#include "media_downloader.h"
#include "cpet_net_status.h"
#include "app_key_gesture.h"
#include "app_touch_gesture.h"
#include "vocalize.h"            /* MIG(ML-0307): 该不该出声 */
#include "expression_act.h"      /* v0.8.76: 表情 -> 身体动作 */
#include "tts_cache.h"           /* MIG(ML-0308): 同一句不重复合成 */

extern "C" {
#include "freertos/FreeRTOS.h"   /* MIG(ML-0305): 主动性独立任务 */
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_heap_caps.h"
#include "amoled_co5300.h"
#include "nvs.h"
#include <dirent.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "hspi_master.h"
#include "power_mgr.h"
#include "i2s_in.h"
#include "sd_card.h"             /* sd_card_mounted()：TF 卡真实挂载状态 */
#include "usb_msc.h"             /* USB Mass Storage 安全按需控制器 */
#include "cpet_version.h"        /* 产品版本单一真源 */
#include "ui_lvgl_port.h"        /* LVGL 8.4 显示与触摸移植层 */
#include "lvgl.h"
#include "ui_lvgl/ui_lvgl_app.h" /* LVGL 8.4 统一产品 UI */
#include "esp_partition.h"       /* v0.21.0: font 分区 mmap */
#include "freertos/portmacro.h"
#include "freertos/semphr.h"
#include "cpet_pins_revA3.h"
#include "cpet_i2c.h"
#include "pmic_tg28.h"
#include "esp_pm.h"
#include "driver/usb_serial_jtag.h"
#include "soc/soc.h"
#include "soc/usb_serial_jtag_reg.h"

void cpet_log_guard_set_suspend(bool suspend);
void cpet_gateway_poll(void);

/** 由 `hal_bridge.cpp` 提供 */
HardwareHal* cpet_hal(void);
void         cpet_hal_poll(uint32_t now_ms);
void         cpet_hal_poll_touch(void);
}

/** 软件生命周期入口（定义见下方，装配阶段调用）MIG(ML-0102) */
extern "C" void cpet_boot_run_active(void);
/* MIG(ML-0300)：资源仲裁器（实现在 hal_bridge.cpp）。 */
extern "C" resource_arbiter_t* cpet_arbiter(void);
extern "C" void cpet_arbiter_begin(void);

/* MIG(ML-0305)：主动性的对话请求入口（实现在 serial_repl.cpp）。
 * 🔴 **必须在自己的任务里调用** —— 它内部是同步 HTTP。 */
extern "C" int cpet_proactive_chat(const char* message, char* out_reason, size_t reason_cap);
extern "C" bool cpet_mount_ailib(size_t* out_total_kb, size_t* out_used_kb);

/* ── v0.17.0：全链路设备接线状态（全部置于 8MB Octal PSRAM，零占内部 DRAM）── */
static EXT_RAM_BSS_ATTR boot_phase_input_t   s_boot_in;
static EXT_RAM_BSS_ATTR boot_phase_view_t    s_boot_view;
static EXT_RAM_BSS_ATTR memory_store_t       s_memory_store;
static EXT_RAM_BSS_ATTR daydream_state_t     s_daydream;
static EXT_RAM_BSS_ATTR first_meet_ctx_t     s_first_meet;
static EXT_RAM_BSS_ATTR kb_store_t           s_kb_store;
static EXT_RAM_BSS_ATTR build_pipeline_ctx_t s_bpipe;
static EXT_RAM_BSS_ATTR web_tool_registry_t  s_web_reg;
static EXT_RAM_BSS_ATTR web_cred_vault_t     s_web_vault;
static EXT_RAM_BSS_ATTR ui_pages_model_t     s_ui_pages_model;
static EXT_RAM_BSS_ATTR kbd_state_t          s_kbd;
static EXT_RAM_BSS_ATTR voice_input_ctx_t    s_voice;
static EXT_RAM_BSS_ATTR app_scheduler_t      s_sched;
static EXT_RAM_BSS_ATTR cpelf_module_t       s_elf_mod;
static EXT_RAM_BSS_ATTR cpet_ota_guest_mgr_t s_ota_guest_mgr;
static EXT_RAM_BSS_ATTR uvc_endoscope_t      s_uvc_endoscope;
/* v0.21.0：页面、键盘、主题、像素猫统一由 ui_shell 管（原 s_cur_page 并入 s_shell.page）。
 * 只允许主循环调用 ui_shell_*；对话回复里的界面修改先放进 s_ui_pending，再由主循环应用。
 * 原因：cpet_chat_turn 也会从主动性任务里被调用，而 ui_shell 没有锁。 */
static EXT_RAM_BSS_ATTR ui_shell_t           s_shell;
typedef struct {
    bool    pending;
    bool    has_face;
    uint8_t face;
    char    ui[CHAT_ENVELOPE_UI_LEN];
} ui_reply_slot_t;
static EXT_RAM_BSS_ATTR ui_reply_slot_t      s_ui_pending;
static portMUX_TYPE                          s_ui_pending_mux = portMUX_INITIALIZER_UNLOCKED;
static const char* TAG = "APP";
static bool                                  s_shell_ready = false;
static cwp_anim_t                            s_custom_wp = {};
static uint16_t*                             s_custom_wp_buf = nullptr;
static size_t                                s_custom_wp_cap = 0;
static char                                  s_custom_wp_loaded_path[CPET_WALLPAPER_PATH_MAX] = {0};
static lock_panel_mode_t                     s_last_panel_mode = LOCK_PANEL_ON;

/* ── LVGL 8.4 统一产品 UI 同步状态（大快照全部放 PSRAM，零占内部 DRAM） ── */
static EXT_RAM_BSS_ATTR cpet_ui_model_t      s_lvgl_model;
static EXT_RAM_BSS_ATTR cpet_ui_model_t      s_lvgl_model_prev;
static EXT_RAM_BSS_ATTR cpet_ai_skill_t      s_lvgl_cached_skills[CPET_AI_MAX_SKILLS];
static uint8_t                               s_lvgl_cached_skill_count = 0;
static volatile bool                         s_lvgl_skills_dirty       = true;
static bool                                  s_lvgl_ready              = false;
static bool                                  s_lvgl_dirty              = true;
static bool                                  s_welcome_dismissed       = false;
static int8_t                                s_lvgl_pending_page       = -1;
static uint32_t                              s_lvgl_last_tick_ms       = 0;
static uint8_t                               s_pin_target_len          = PIN_LOCK_MAX_LEN;
static bool                                  s_oobe_pin_pending        = false;
static bool                                  s_oobe_pin_campus         = false;
static uint32_t                              s_tf_cache_ms             = 0;
static bool                                  s_tf_cache_mounted        = false;
static uint32_t                              s_tf_cache_free_mb        = 0;
static uint32_t                              s_tf_cache_total_mb       = 0;
static char                                  s_oobe_wifi_ssid[32]      = "";
static bool                                  s_oobe_wifi_default       = false;
static bool                                  s_oobe_prov_active        = false;
static uint32_t                              s_oobe_creds_ms           = 0;
static bool                                  s_time_req_sent           = false;
static bool                                  s_time_req_retried        = false;
static uint32_t                              s_time_req_first_ms       = 0;
static bool                                  s_key1_down               = false;
static uint32_t                              s_key1_down_ms            = 0;
static bool                                  s_key1_shutdown_fired     = false;

/* ── 设置页 Wi-Fi 扫描与配网缓存（PSRAM） ── */
static uint8_t                               s_wifi_scan_count         = 0;
static CPET_EXT_BSS cpet_wifi_ap_t           s_wifi_scan_list[CPET_WIFI_MAX_APS];
static volatile bool                         s_wifi_scanning           = false;
static char                                  s_wifi_status_text[48]    = {0};
static CPET_EXT_BSS char                     s_wifi_scan_json[2048];

/* ── 蓝牙 A2DP 耳机状态缓存（PSRAM 大缓冲 + 周期同步） ── */
static uint8_t                               s_bt_state                = 0; /* 0=未连 1=扫描中 2=连接中 3=已连 */
static bool                                  s_bt_chime_synced         = false;
static char                                  s_bt_dev_name[32]         = {0};
static char                                  s_bt_dev_mac[18]          = {0};
static char                                  s_bt_saved_name[32]       = {0};
static char                                  s_bt_saved_mac[18]        = {0};
static volatile bool                         s_bt_force_poll           = false;
static char                                  s_bt_status_text[48]      = {0};
static uint8_t                               s_bt_scan_count           = 0;
static CPET_EXT_BSS cpet_bt_dev_t            s_bt_scan_list[CPET_BT_MAX_DEVS];
static uint32_t                              s_bt_poll_ms              = 0;
static CPET_EXT_BSS char                     s_bt_json_buf[1536];

/* ── OS 2.0 共享记忆总线 / 壁纸双目标 / 语音按住 / IDE 会话状态（大缓冲全放 PSRAM） ── */
static wallpaper_prefs_t                     s_wp_prefs;
static uint16_t*                             s_wp_custom_psram         = nullptr;
static bool                                  s_ui_voice_hold           = false;
static volatile bool                         s_voice_hold_is_ide       = false;
static bool                                  s_asr_for_ide             = false;
static volatile bool                         s_repl_voice_hold         = false;
static volatile uint32_t                     s_repl_voice_until_ms     = 0;
static volatile bool                         s_asr_capture_active      = false;
static volatile bool                         s_asr_hold_active         = false;
static volatile bool                         s_asr_session_abort       = false;
static volatile bool                         s_pico_prog_active        = false;
static volatile bool                         s_voice_skip_user_push    = false;
static bool                                  s_voice_ai_off_shown      = false;
static uint32_t                              s_voice_subtitle_clear_ms = 0;
static TaskHandle_t                          s_asr_task_handle         = nullptr;
static TaskHandle_t                          s_proactive_task_handle   = nullptr;
static portMUX_TYPE                          s_voice_ui_mux            = portMUX_INITIALIZER_UNLOCKED;
static portMUX_TYPE                          s_asr_ring_mux            = portMUX_INITIALIZER_UNLOCKED;
static portMUX_TYPE                          s_voice_chat_mux          = portMUX_INITIALIZER_UNLOCKED;
static char                                  s_voice_subtitle[96]      = {0};

static constexpr size_t ASR_PCM_RING_SAMPLES = 16384; /* ~1.02s @ 16kHz mono (32KB PSRAM) */
static CPET_EXT_BSS int16_t                  s_asr_pcm_ring[ASR_PCM_RING_SAMPLES];
static volatile uint32_t                     s_asr_ring_w              = 0;
static volatile uint32_t                     s_asr_ring_r              = 0;
static CPET_EXT_BSS int16_t                  s_tap_48k_stereo[512];
static CPET_EXT_BSS int16_t                  s_tap_16k_mono[100];
static size_t                                s_tap_48k_carry_frames    = 0;
static volatile uint32_t                     s_voice_pcm_frames        = 0;
static volatile int32_t                      s_voice_pcm_peak          = 0;
static volatile uint64_t                     s_voice_pcm_sum_sq        = 0;

typedef struct {
    bool pending;
    char text[VOICE_TEXT_MAX];
} voice_chat_req_t;
static CPET_EXT_BSS voice_chat_req_t         s_voice_chat_req;
static portMUX_TYPE                          s_kbd_chat_mux            = portMUX_INITIALIZER_UNLOCKED;
static portMUX_TYPE                          s_chat_model_mux          = portMUX_INITIALIZER_UNLOCKED;
static CPET_EXT_BSS voice_chat_req_t         s_kbd_chat_req;
static portMUX_TYPE                          s_pet_ai_mux              = portMUX_INITIALIZER_UNLOCKED;
static CPET_EXT_BSS voice_chat_req_t         s_pet_ai_req;
typedef struct {
    bool    pending;
    bool    is_new;
    uint8_t target_idx;
    char    app_id[24];
    char    spec[VOICE_TEXT_MAX];
} ide_build_req_t;
static portMUX_TYPE                          s_ide_req_mux             = portMUX_INITIALIZER_UNLOCKED;
static CPET_EXT_BSS ide_build_req_t          s_ide_req;
static volatile bool                         s_ide_busy                = false;
#define IDE_MSG_SLOTS (CPET_AI_MAX_SKILLS + 1)
typedef struct {
    char            app_id[32];
    uint8_t         count;
    uint32_t        seq;
    cpet_chat_msg_t msgs[CPET_IDE_MAX_TURNS];
} ide_msg_chan_t;
static portMUX_TYPE                          s_ide_mux                 = portMUX_INITIALIZER_UNLOCKED;
static CPET_EXT_BSS ide_msg_chan_t           s_ide_chans[IDE_MSG_SLOTS];
static uint32_t                              s_pet_ai_last_ms          = 0;
static TaskHandle_t                          s_audio_task              = nullptr;
static void utf8_safe_copy(char* dst, size_t cap, const char* src);
static void ide_enqueue_build_req(const char* spec);
static void ide_chan_push(const char* app_id, bool is_user, const char* text);
static void ide_active_chan_id(char* out, size_t cap);
static void ide_set_build_status(const char* text);

static inline void ide_mark_skills_dirty(void) {
    portENTER_CRITICAL(&s_ide_mux);
    s_lvgl_skills_dirty = true;
    portEXIT_CRITICAL(&s_ide_mux);
}

static const char* find_ascii_ci(const char* hay, const char* needle) {
    if (!hay || !needle || !needle[0]) return nullptr;
    const size_t nlen = strlen(needle);
    for (const char* p = hay; *p; ++p) {
        if (strncasecmp(p, needle, nlen) == 0) return p;
    }
    return nullptr;
}

static void sanitize_user_chat_text(const char* src, char* dst, size_t cap) {
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (!src || !src[0]) return;

    const char* p_add = strstr(src, "/wifi_add");
    if (p_add) {
        const char* p_pass = find_ascii_ci(p_add, "pass=");
        if (p_pass) {
            const char* val = p_pass + 5;
            size_t prefix_len = (size_t)(val - src);
            if (prefix_len >= cap) prefix_len = cap - 1u;
            memcpy(dst, src, prefix_len);
            size_t w = prefix_len;
            const char* end = val;
            while (*end && *end != ' ' && *end != '\t' && *end != '&' &&
                   *end != '\r' && *end != '\n') {
                ++end;
            }
            static const char kMask[] = "******";
            if (w + 6u < cap) {
                memcpy(dst + w, kMask, 6u);
                w += 6u;
            }
            if (w < cap - 1u && *end) {
                utf8_safe_copy(dst + w, cap - w, end);
            } else {
                dst[w] = '\0';
            }
            return;
        }
    }

    const bool has_wifi_kw = (find_ascii_ci(src, "wifi") != nullptr) ||
                             (find_ascii_ci(src, "wi-fi") != nullptr) ||
                             (find_ascii_ci(src, "ssid") != nullptr) ||
                             (strstr(src, "无线") != nullptr);
    if (has_wifi_kw) {
        const char* p_pw = strstr(src, "密码");
        if (p_pw) {
            const char* val = p_pw + strlen("密码");
            while (*val == ' ' || *val == '\t' || *val == ':') ++val;
            if (strncmp(val, "：", 3) == 0) val += 3;
            while (*val == ' ' || *val == '\t') ++val;
            size_t prefix_len = (size_t)(val - src);
            if (prefix_len >= cap) prefix_len = cap - 1u;
            memcpy(dst, src, prefix_len);
            size_t w = prefix_len;
            static const char kMask[] = "******";
            if (w + 6u < cap) {
                memcpy(dst + w, kMask, 6u);
                w += 6u;
            }
            dst[w] = '\0';
            return;
        }
    }

    utf8_safe_copy(dst, cap, src);
}

static void chat_model_push(bool is_user, const char* text) {
    if (!text || !text[0]) return;
    char masked[160];
    const char* push_text = text;
    if (is_user) {
        sanitize_user_chat_text(text, masked, sizeof(masked));
        push_text = masked;
    }
    portENTER_CRITICAL(&s_chat_model_mux);
    ui_pages_push_chat(&s_ui_pages_model, is_user, push_text);
    portEXIT_CRITICAL(&s_chat_model_mux);
}

static void voice_set_subtitle(const char* text) {
    portENTER_CRITICAL(&s_voice_ui_mux);
    utf8_safe_copy(s_voice_subtitle, sizeof(s_voice_subtitle), text ? text : "");
    portEXIT_CRITICAL(&s_voice_ui_mux);
    s_lvgl_dirty = true;
}

static void voice_get_subtitle(char* out, size_t cap) {
    if (!out || cap == 0) return;
    portENTER_CRITICAL(&s_voice_ui_mux);
    utf8_safe_copy(out, cap, s_voice_subtitle);
    portEXIT_CRITICAL(&s_voice_ui_mux);
}

static inline int16_t voice_clamp16(int32_t v) {
    if (v > 32767) return 32767;
    if (v < -32768) return -32768;
    return (int16_t)v;
}

static size_t voice_ring_available(void) {
    portENTER_CRITICAL(&s_asr_ring_mux);
    const uint32_t av = s_asr_ring_w - s_asr_ring_r;
    portEXIT_CRITICAL(&s_asr_ring_mux);
    return (size_t)av;
}

static void voice_ring_push(const int16_t* samples, size_t n) {
    if (!samples || n == 0) return;
    portENTER_CRITICAL(&s_asr_ring_mux);
    uint32_t w = s_asr_ring_w;
    uint32_t r = s_asr_ring_r;
    const uint32_t cap = (uint32_t)ASR_PCM_RING_SAMPLES;
    if (n >= cap) {
        samples += (n - cap);
        n = cap;
        r = w;
    } else if ((w - r) + (uint32_t)n > cap) {
        r = w + (uint32_t)n - cap;
    }
    for (size_t i = 0; i < n; ++i) {
        s_asr_pcm_ring[(w++) % cap] = samples[i];
    }
    s_asr_ring_w = w;
    s_asr_ring_r = r;
    portEXIT_CRITICAL(&s_asr_ring_mux);
}

static size_t voice_ring_pop(int16_t* out, size_t max_n) {
    if (!out || max_n == 0) return 0;
    portENTER_CRITICAL(&s_asr_ring_mux);
    uint32_t w = s_asr_ring_w;
    uint32_t r = s_asr_ring_r;
    uint32_t av = w - r;
    size_t take = (av < (uint32_t)max_n) ? (size_t)av : max_n;
    const uint32_t cap = (uint32_t)ASR_PCM_RING_SAMPLES;
    for (size_t i = 0; i < take; ++i) {
        out[i] = s_asr_pcm_ring[(r++) % cap];
    }
    s_asr_ring_r = r;
    portEXIT_CRITICAL(&s_asr_ring_mux);
    return take;
}

static void voice_i2s_raw_tap(const uint8_t* bytes, size_t len, void* user_ctx) {
    (void)user_ctx;
    if (!s_asr_capture_active || !bytes || len < 8) return;
    const int32_t* w = (const int32_t*)bytes;
    size_t frames_in = len / 8;
    size_t pos = 0;
    while (pos < frames_in) {
        size_t space = 252 - s_tap_48k_carry_frames;
        size_t take = frames_in - pos;
        if (take > space) take = space;
        for (size_t i = 0; i < take; ++i) {
            const size_t dst = s_tap_48k_carry_frames + i;
            /* ES7210 配为 16-bit Philips I2S 装在 32-bit 槽高 16 位，右移 16 位还原有符号 PCM */
            s_tap_48k_stereo[dst * 2 + 0] = voice_clamp16(w[(pos + i) * 2 + 0] >> 16);
            s_tap_48k_stereo[dst * 2 + 1] = voice_clamp16(w[(pos + i) * 2 + 1] >> 16);
        }
        pos += take;
        const size_t total = s_tap_48k_carry_frames + take;
        const size_t usable = (total / 3) * 3;
        if (usable > 0) {
            const size_t out_n = voice_input_downsample_48k_to_16k(
                s_tap_48k_stereo, usable, s_tap_16k_mono, 100, nullptr);
            if (out_n > 0) {
                int32_t pk = s_voice_pcm_peak;
                uint64_t sq = 0;
                for (size_t k = 0; k < out_n; ++k) {
                    const int32_t v = (int32_t)s_tap_16k_mono[k];
                    const int32_t av = (v < 0) ? -v : v;
                    if (av > pk) pk = av;
                    sq += (uint64_t)((int64_t)v * (int64_t)v);
                }
                s_voice_pcm_peak = pk;
                s_voice_pcm_sum_sq += sq;
                s_voice_pcm_frames += (uint32_t)out_n;
                voice_ring_push(s_tap_16k_mono, out_n);
            }
        }
        const size_t rem = total - usable;
        for (size_t i = 0; i < rem; ++i) {
            s_tap_48k_stereo[i * 2 + 0] = s_tap_48k_stereo[(usable + i) * 2 + 0];
            s_tap_48k_stereo[i * 2 + 1] = s_tap_48k_stereo[(usable + i) * 2 + 1];
        }
        s_tap_48k_carry_frames = rem;
    }
}

static bool asr_parse_ctrl_json(const char* json, int* out_st, int* out_final,
                                char* out_text, size_t cap) {
    if (out_st) *out_st = HSPI_ASR_ST_IDLE;
    if (out_final) *out_final = 0;
    if (out_text && cap > 0) out_text[0] = '\0';
    if (!json || !json[0]) return false;
    JsonDocument doc;
    if (deserializeJson(doc, json) != DeserializationError::Ok) return false;
    if (out_st) *out_st = doc["st"] | (int)HSPI_ASR_ST_IDLE;
    const char* fn = doc["final"] | "";
    const char* lv = doc["live"] | "";
    const char* er = doc["err"] | "";
    if (out_final) *out_final = (fn[0] != '\0') ? 1 : 0;
    const char* txt = (fn[0] != '\0') ? fn : (lv[0] != '\0' ? lv : er);
    if (out_text && cap > 0 && txt && txt[0]) {
        utf8_safe_copy(out_text, cap, txt);
    }
    return true;
}

static void asr_format_listening_subtitle(const char* caption, char* out, size_t cap) {
    if (!out || cap == 0) return;
    if (!caption || !caption[0]) {
        utf8_safe_copy(out, cap, "正在听...");
        return;
    }
    const char* p = caption;
    const size_t len = strlen(caption);
    if (len > 48) {
        p = caption + (len - 48);
        while (*p && (((unsigned char)*p & 0xC0u) == 0x80u)) ++p;
    }
    static constexpr char kPre[] = "正在听: ";
    const size_t plen = sizeof(kPre) - 1;
    if (cap <= plen) {
        utf8_safe_copy(out, cap, p);
        return;
    }
    memcpy(out, kPre, plen);
    utf8_safe_copy(out + plen, cap - plen, p);
}

static bool asr_vad_emit_hspi(const int16_t* pcm, size_t n, void* user_ctx) {
    (void)user_ctx;
    if (!pcm || n == 0) return false;
    for (int retry = 0; retry < 20 && !s_asr_session_abort; ++retry) {
        if (s_pico_prog_active) {
            s_asr_session_abort = true;
            return false;
        }
        uint8_t ack = 0;
        const esp_err_t pe = hspi_asr_send_pcm(pcm, n, &ack);
        if (pe == ESP_OK && ack == HSPI_ACK_OK) {
            return true;
        }
        if (ack != HSPI_ACK_BUSY && pe == ESP_OK) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    return false;
}

static void asr_stream_task(void* arg) {
    (void)arg;
    static CPET_EXT_BSS int16_t chunk[640];
    static CPET_EXT_BSS voice_vad_t vad;
    static CPET_EXT_BSS char resp[512];
    static CPET_EXT_BSS char caption[VOICE_TEXT_MAX];
    static CPET_EXT_BSS char final_text[VOICE_TEXT_MAX];
    static CPET_EXT_BSS char parse_buf[VOICE_TEXT_MAX];
    static CPET_EXT_BSS char sub_buf[96];

    for (;;) {
        if (!s_asr_hold_active) {
            (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));
            continue;
        }
        if (s_pico_prog_active) {
            s_asr_session_abort = true;
            s_asr_capture_active = false;
            s_asr_hold_active = false;
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        caption[0] = '\0';
        final_text[0] = '\0';
        s_asr_for_ide = s_voice_hold_is_ide;
        bool asr_err = false;
        int st = HSPI_ASR_ST_IDLE;
        int is_final = 0;

        if (s_pico_prog_active) {
            s_asr_session_abort = true;
            continue;
        }
        if (s_asr_for_ide) {
            const cpet_net_status_t* ns = cpet_net_status_get();
            if (!ns || !ns->online) {
                printf("[Voice/IDE] ❌ 当前未联网，快速失败\n");
                voice_set_subtitle("当前未联网，请先连接 Wi-Fi");
                s_voice_subtitle_clear_ms = (uint32_t)(esp_timer_get_time() / 1000ULL) + 2500u;
                ide_set_build_status("当前未联网，请先连接 Wi-Fi");
                while (s_asr_hold_active && !s_asr_session_abort) {
                    vTaskDelay(pdMS_TO_TICKS(30));
                }
                if (!s_asr_session_abort) {
                    char chan_id[32] = {0};
                    ide_active_chan_id(chan_id, sizeof(chan_id));
                    ide_chan_push(chan_id, false, "当前未联网，语音识别不可用，请先在设置中连接 Wi-Fi 后再试");
                    s_lvgl_dirty = true;
                }
                continue;
            }
        }
        esp_err_t start_e = ESP_FAIL;
        for (int retry = 0; retry < 3; ++retry) {
            if (s_asr_session_abort || s_pico_prog_active) break;
            start_e = hspi_asr_ctrl(HSPI_ASR_CTRL_START, resp, sizeof(resp));
            if (start_e == ESP_OK) break;
            vTaskDelay(pdMS_TO_TICKS(30));
        }
        if (start_e != ESP_OK ||
            !asr_parse_ctrl_json(resp, &st, &is_final, parse_buf, sizeof(parse_buf)) ||
            st == HSPI_ASR_ST_ERROR) {
            const char* err_msg = parse_buf[0] ? parse_buf : "语音识别启动失败";
            printf("[Voice] ❌ %s (hspi=%d)\n", err_msg, (int)start_e);
            voice_set_subtitle(err_msg);
            s_voice_subtitle_clear_ms = (uint32_t)(esp_timer_get_time() / 1000ULL) + 2500u;
            while (s_asr_hold_active && !s_asr_session_abort) {
                vTaskDelay(pdMS_TO_TICKS(30));
            }
            if (s_asr_for_ide && !s_asr_session_abort) {
                const cpet_net_status_t* ns = cpet_net_status_get();
                const bool offline = (!ns || !ns->online);
                const char* st_txt = offline ? "当前未联网，请先连接 Wi-Fi" : err_msg;
                const char* bub_txt = offline ? "当前未联网，语音识别不可用，请先在设置中连接 Wi-Fi 后再试"
                                              : (parse_buf[0] ? parse_buf : "语音识别启动失败，请重试或改用键盘");
                char chan_id[32] = {0};
                ide_active_chan_id(chan_id, sizeof(chan_id));
                ide_set_build_status(st_txt);
                ide_chan_push(chan_id, false, bub_txt);
                s_lvgl_dirty = true;
            }
            continue;
        }

        voice_input_vad_init(&vad, VOICE_VAD_DEFAULT_RMS_TH,
                             VOICE_VAD_DEFAULT_PEAK_TH, VOICE_VAD_DEFAULT_HANG_MS);
        uint32_t last_poll_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
        while (!s_asr_session_abort) {
            if (s_pico_prog_active) {
                s_asr_session_abort = true;
                break;
            }
            const size_t av = voice_ring_available();
            if (av >= 640) {
                const size_t n = voice_ring_pop(chunk, 640);
                if (n > 0) {
                    (void)voice_input_vad_process(&vad, chunk, n, asr_vad_emit_hspi, nullptr);
                }
            } else if (!s_asr_hold_active) {
                break;
            } else {
                vTaskDelay(pdMS_TO_TICKS(20));
            }

            const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
            if ((now_ms - last_poll_ms) >= 160u) {
                last_poll_ms = now_ms;
                if (s_pico_prog_active) {
                    s_asr_session_abort = true;
                    break;
                }
                if (hspi_asr_ctrl(HSPI_ASR_CTRL_POLL, resp, sizeof(resp)) == ESP_OK &&
                    asr_parse_ctrl_json(resp, &st, &is_final, parse_buf, sizeof(parse_buf))) {
                    if (parse_buf[0] && st != HSPI_ASR_ST_ERROR) {
                        utf8_safe_copy(caption, sizeof(caption), parse_buf);
                        asr_format_listening_subtitle(caption, sub_buf, sizeof(sub_buf));
                        voice_set_subtitle(sub_buf);
                        if (is_final) {
                            utf8_safe_copy(final_text, sizeof(final_text), parse_buf);
                        }
                    } else if (st == HSPI_ASR_ST_STREAMING && !caption[0]) {
                        voice_set_subtitle("正在听...");
                    } else if (st == HSPI_ASR_ST_ERROR) {
                        asr_err = true;
                        utf8_safe_copy(caption, sizeof(caption), parse_buf);
                        break;
                    }
                }
            }
        }

        if (s_asr_session_abort || s_pico_prog_active) {
            if (!s_pico_prog_active) {
                (void)hspi_asr_ctrl(HSPI_ASR_CTRL_ABORT, resp, sizeof(resp));
            }
            continue;
        }

        /* 发送释放前剩余尾帧（>=160 samples 才经 VAD 判定发送，避免空噪） */
        while (voice_ring_available() > 0 && !s_pico_prog_active) {
            const size_t n = voice_ring_pop(chunk, 640);
            if (n >= 160) {
                (void)voice_input_vad_process(&vad, chunk, n, asr_vad_emit_hspi, nullptr);
            } else {
                break;
            }
        }
        voice_input_vad_flush_end(&vad);
        {
            const uint32_t fcnt = s_voice_pcm_frames;
            const int32_t peak = s_voice_pcm_peak;
            uint32_t rms = 0;
            if (fcnt > 0) {
                uint64_t mean = s_voice_pcm_sum_sq / (uint64_t)fcnt;
                uint64_t x = mean, y = (x + 1u) >> 1;
                while (y < x) { x = y; y = (x + mean / x) >> 1; }
                rms = (uint32_t)x;
            }
            printf("[Voice] pcm frames=%d peak=%d rms=%d\n",
                   (int)fcnt, (int)peak, (int)rms);
            printf("[Voice] vad active=%u dropped=%u (max_rms=%u max_peak=%u)\n",
                   (unsigned)vad.active_chunks, (unsigned)vad.dropped_chunks,
                   (unsigned)vad.max_rms, (unsigned)vad.max_peak);
        }

        if (!asr_err && !s_pico_prog_active) {
            (void)hspi_asr_ctrl(HSPI_ASR_CTRL_STOP, resp, sizeof(resp));
            const uint32_t wait_start = (uint32_t)(esp_timer_get_time() / 1000ULL);
            while (!s_pico_prog_active &&
                   ((uint32_t)(esp_timer_get_time() / 1000ULL) - wait_start) < 4000u) {
                if (hspi_asr_ctrl(HSPI_ASR_CTRL_POLL, resp, sizeof(resp)) == ESP_OK &&
                    asr_parse_ctrl_json(resp, &st, &is_final, parse_buf, sizeof(parse_buf))) {
                    if (st == HSPI_ASR_ST_ERROR) {
                        asr_err = true;
                        utf8_safe_copy(caption, sizeof(caption), parse_buf);
                        break;
                    }
                    if (parse_buf[0]) {
                        utf8_safe_copy(caption, sizeof(caption), parse_buf);
                        if (is_final || st == HSPI_ASR_ST_DONE) {
                            utf8_safe_copy(final_text, sizeof(final_text), parse_buf);
                        } else {
                            asr_format_listening_subtitle(caption, sub_buf, sizeof(sub_buf));
                            voice_set_subtitle(sub_buf);
                        }
                    }
                    if (st == HSPI_ASR_ST_DONE || st == HSPI_ASR_ST_IDLE) {
                        break;
                    }
                }
                vTaskDelay(pdMS_TO_TICKS(100));
            }
        }

        if (!final_text[0] && !asr_err && caption[0]) {
            utf8_safe_copy(final_text, sizeof(final_text), caption);
        }

        if (final_text[0]) {
            if (s_asr_for_ide) {
                printf("[Voice/IDE] 🎤 工坊需求: %s\n", final_text);
                voice_set_subtitle("工坊构建中...");
                s_voice_subtitle_clear_ms = (uint32_t)(esp_timer_get_time() / 1000ULL) + 6000u;
                ide_enqueue_build_req(final_text);
            } else {
                printf("[Voice] 🎤 用户: %s\n", final_text);
                chat_model_push(true, final_text);
                voice_set_subtitle("思考中...");
                s_voice_subtitle_clear_ms = (uint32_t)(esp_timer_get_time() / 1000ULL) + 12000u;

                portENTER_CRITICAL(&s_voice_chat_mux);
                utf8_safe_copy(s_voice_chat_req.text, sizeof(s_voice_chat_req.text), final_text);
                s_voice_chat_req.pending = true;
                portEXIT_CRITICAL(&s_voice_chat_mux);
                if (s_proactive_task_handle) {
                    xTaskNotifyGive(s_proactive_task_handle);
                }
            }
        } else if (asr_err) {
            const char* em = caption[0] ? caption : "语音识别失败";
            printf("[Voice] ❌ 识别失败: %s\n", em);
            voice_set_subtitle(em);
            s_voice_subtitle_clear_ms = (uint32_t)(esp_timer_get_time() / 1000ULL) + 2500u;
            if (s_asr_for_ide) {
                const cpet_net_status_t* ns = cpet_net_status_get();
                const bool offline = (!ns || !ns->online);
                const char* st_txt = offline ? "当前未联网，请先连接 Wi-Fi" : em;
                const char* bub_txt = offline ? "当前未联网，语音识别不可用，请先在设置中连接 Wi-Fi 后再试"
                                              : (caption[0] ? caption : "语音识别失败，请重试或改用键盘");
                char chan_id[32] = {0};
                ide_active_chan_id(chan_id, sizeof(chan_id));
                ide_set_build_status(st_txt);
                ide_chan_push(chan_id, false, bub_txt);
                s_lvgl_dirty = true;
            }
        } else {
            printf("[Voice] ⚠️ 未识别到有效语音\n");
            voice_set_subtitle("未听清，请重说");
            s_voice_subtitle_clear_ms = (uint32_t)(esp_timer_get_time() / 1000ULL) + 2000u;
            if (s_asr_for_ide) {
                const cpet_net_status_t* ns = cpet_net_status_get();
                const bool offline = (!ns || !ns->online);
                const char* st_txt = offline ? "当前未联网，请先连接 Wi-Fi" : "未识别到有效语音";
                const char* bub_txt = offline ? "当前未联网，语音识别不可用，请先在设置中连接 Wi-Fi 后再试"
                                              : "未识别到有效语音，请重试或改用键盘输入";
                char chan_id[32] = {0};
                ide_active_chan_id(chan_id, sizeof(chan_id));
                ide_set_build_status(st_txt);
                ide_chan_push(chan_id, false, bub_txt);
                s_lvgl_dirty = true;
            }
        }
    }
}

extern "C" void cpet_voice_repl_trigger(uint32_t sec) {
    const cpet_config_t* cfg = config_store_global();
    if (cfg && !cfg->ai_enabled) {
        voice_set_subtitle("AI 总开关已关闭");
        s_voice_subtitle_clear_ms = (uint32_t)(esp_timer_get_time() / 1000ULL) + 2000u;
        printf("[Voice] ❌ AI 总开关已关闭 (AI OFF)，跳过 VOICE 测试\n");
        return;
    }
    if (sec < 1u) sec = 1u;
    if (sec > 15u) sec = 15u;
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    s_repl_voice_until_ms = now_ms + sec * 1000u;
    s_repl_voice_hold = true;
    printf("[Voice] ▶ 开始 %u 秒语音测试（请对着麦克风说话）...\n", (unsigned)sec);
}
static uint8_t                               s_ide_active_idx          = 0xFFu;
static char                                  s_ide_pending_select_id[32] = {0};
static bool                                  s_ide_pending_select      = false;
static bool                                  s_ide_debug_view          = false;
static char                                  s_ide_build_status[48]    = "待命";
static char                                  s_ide_memory_hint[64]     = "共享记忆已就绪";
static EXT_RAM_BSS_ATTR uint8_t              s_skill_versions[CPET_AI_MAX_SKILLS];
static EXT_RAM_BSS_ATTR char                 s_shared_prompt_buf[1536];

static int ide_find_or_alloc_chan_locked(const char* app_id, bool create) {
    const char* key = (app_id && app_id[0]) ? app_id : "__new__";
    int empty = -1;
    for (int i = 0; i < IDE_MSG_SLOTS; ++i) {
        if (s_ide_chans[i].app_id[0] && strcmp(s_ide_chans[i].app_id, key) == 0) {
            return i;
        }
        if (empty < 0 && !s_ide_chans[i].app_id[0]) {
            empty = i;
        }
    }
    if (!create) return -1;
    if (empty < 0) {
        empty = 0;
        for (int i = 1; i < IDE_MSG_SLOTS; ++i) {
            if (strcmp(s_ide_chans[i].app_id, "__new__") != 0) {
                empty = i;
                break;
            }
        }
    }
    memset(&s_ide_chans[empty], 0, sizeof(s_ide_chans[empty]));
    utf8_safe_copy(s_ide_chans[empty].app_id, sizeof(s_ide_chans[empty].app_id), key);
    return empty;
}

static void ide_set_build_status(const char* text) {
    portENTER_CRITICAL(&s_ide_mux);
    utf8_safe_copy(s_ide_build_status, sizeof(s_ide_build_status), text ? text : "");
    portEXIT_CRITICAL(&s_ide_mux);
}

static void ide_active_chan_id(char* out, size_t cap) {
    if (!out || cap == 0) return;
    portENTER_CRITICAL(&s_ide_mux);
    const uint8_t idx = s_ide_active_idx;
    const char* key = (idx != 0xFFu && idx < s_lvgl_cached_skill_count && s_lvgl_cached_skills[idx].name[0])
                          ? s_lvgl_cached_skills[idx].name
                          : "__new__";
    utf8_safe_copy(out, cap, key);
    portEXIT_CRITICAL(&s_ide_mux);
}

static void ide_chan_push(const char* app_id, bool is_user, const char* text) {
    if (!text || !text[0]) return;
    portENTER_CRITICAL(&s_ide_mux);
    const int slot = ide_find_or_alloc_chan_locked(app_id, true);
    if (slot >= 0) {
        ide_msg_chan_t* ch = &s_ide_chans[slot];
        if (ch->count >= CPET_IDE_MAX_TURNS) {
            memmove(&ch->msgs[0], &ch->msgs[1],
                    (size_t)(CPET_IDE_MAX_TURNS - 1) * sizeof(ch->msgs[0]));
            ch->count = CPET_IDE_MAX_TURNS - 1;
        }
        cpet_chat_msg_t* m = &ch->msgs[ch->count++];
        m->is_user = is_user;
        utf8_safe_copy(m->text, sizeof(m->text), text);
        ch->seq++;
    }
    portEXIT_CRITICAL(&s_ide_mux);
}

static void ide_chan_migrate(const char* from_id, const char* to_id) {
    if (!from_id || !to_id || !to_id[0] || strcmp(from_id, to_id) == 0) return;
    portENTER_CRITICAL(&s_ide_mux);
    const int src = ide_find_or_alloc_chan_locked(from_id, false);
    if (src >= 0) {
        const int dst = ide_find_or_alloc_chan_locked(to_id, true);
        if (dst >= 0 && dst != src) {
            s_ide_chans[dst].count = s_ide_chans[src].count;
            s_ide_chans[dst].seq = s_ide_chans[src].seq + 1u;
            memcpy(s_ide_chans[dst].msgs, s_ide_chans[src].msgs, sizeof(s_ide_chans[dst].msgs));
            memset(&s_ide_chans[src], 0, sizeof(s_ide_chans[src]));
        }
    }
    portEXIT_CRITICAL(&s_ide_mux);
}

static void ide_chan_clear(const char* app_id) {
    if (!app_id || !app_id[0]) return;
    portENTER_CRITICAL(&s_ide_mux);
    const int slot = ide_find_or_alloc_chan_locked(app_id, false);
    if (slot >= 0) {
        memset(&s_ide_chans[slot], 0, sizeof(s_ide_chans[slot]));
    }
    portEXIT_CRITICAL(&s_ide_mux);
}

static void ide_chan_snapshot(const char* app_id, cpet_chat_msg_t* out, uint8_t* out_cnt, uint32_t* out_seq) {
    if (!out || !out_cnt) return;
    *out_cnt = 0;
    if (out_seq) *out_seq = 0;
    portENTER_CRITICAL(&s_ide_mux);
    const int slot = ide_find_or_alloc_chan_locked(app_id, false);
    if (slot >= 0) {
        const ide_msg_chan_t* ch = &s_ide_chans[slot];
        uint8_t n = ch->count;
        if (n > CPET_IDE_MAX_TURNS) n = CPET_IDE_MAX_TURNS;
        for (uint8_t i = 0; i < n; ++i) {
            out[i] = ch->msgs[i];
        }
        *out_cnt = n;
        if (out_seq) *out_seq = ch->seq;
    }
    portEXIT_CRITICAL(&s_ide_mux);
}

static bool app_id_exists_in_manifest(const JsonDocument& doc, const char* id) {
    if (!id || !id[0]) return false;
    JsonArrayConst arr = doc["apps"].as<JsonArrayConst>();
    if (!arr.isNull()) {
        for (JsonObjectConst a : arr) {
            const char* k = a["app_id"] | "";
            if (k[0] && strcmp(k, id) == 0) return true;
        }
    } else {
        JsonObjectConst obj = doc["apps"].as<JsonObjectConst>();
        if (!obj.isNull() && !obj[id].isNull()) return true;
    }
    return false;
}

static void cpet_generate_unique_skill_id(const char* spec, char* out, size_t cap) {
    if (!out || cap == 0) return;
    const char* prefix = "skill";
    if (spec && spec[0]) {
        if (strstr(spec, "计步") || strstr(spec, "步数")) prefix = "steps";
        else if (strstr(spec, "倒计时") || strstr(spec, "计时") || strstr(spec, "闹钟")) prefix = "timer";
        else if (strstr(spec, "灯") || strstr(spec, "闪")) prefix = "light";
        else if (strstr(spec, "温") || strstr(spec, "湿") || strstr(spec, "气压")) prefix = "sensor";
        else if (strstr(spec, "提醒")) prefix = "remind";
    }
    JsonDocument doc;
    const bool listed = program_store.list(doc);
    for (unsigned seq = 1; seq <= 99; ++seq) {
        snprintf(out, cap, "%s_%02u", prefix, seq);
        if (!listed || !app_id_exists_in_manifest(doc, out)) {
            return;
        }
    }
    const uint32_t ts = (uint32_t)(esp_timer_get_time() / 1000000ULL) % 100000u;
    snprintf(out, cap, "skill_%05u", (unsigned)ts);
}

/* ── 寻伴雷达后台异步同步与状态缓存（PSRAM） ── */
static portMUX_TYPE                          s_radar_mux             = portMUX_INITIALIZER_UNLOCKED;
static volatile bool                         s_radar_req_sync        = false;
static volatile bool                         s_radar_req_pair        = false;
static volatile bool                         s_radar_req_poke        = false;
static volatile bool                         s_radar_syncing         = false;
static volatile bool                         s_radar_cb_hint_fresh   = false;
static char                                  s_radar_poke_peer[LOC_DEVICE_ID_MAX] = {0};
static char                                  s_radar_event_hint[64]  = "点击好友光点切换 / 点击配对码刷新";
static char                                  s_radar_last_event_msg[96] = {0};
static uint8_t                               s_radar_last_sats       = 0;
static uint32_t                              s_radar_last_gnss_ms    = 0;
static uint32_t                              s_radar_last_sync_ms    = 0;
static uint32_t                              s_radar_last_cache_ms   = 0;
static volatile bool                         s_radar_cache_dirty     = true;
static EXT_RAM_BSS_ATTR cpet_radar_state_t   s_radar_cached_state;

/* ── 气压计楼层估计状态与 NVS ("cpet_loc"/"baro_p0") ── */
static baro_floor_t                          s_baro_floor            = {};
static uint32_t                              s_baro_last_poll_ms     = 0;
static uint32_t                              s_baro_last_nvs_save_ms = 0;
static float                                 s_baro_last_saved_p0    = 0.0f;

static float nvs_load_baro_p0(void) {
    nvs_handle_t nh;
    if (nvs_open("cpet_loc", NVS_READONLY, &nh) != ESP_OK) {
        return 0.0f;
    }
    uint32_t bits = 0;
    float p0 = 0.0f;
    if (nvs_get_u32(nh, "baro_p0", &bits) == ESP_OK) {
        memcpy(&p0, &bits, sizeof(p0));
    }
    nvs_close(nh);
    return baro_floor_pressure_valid(p0) ? p0 : 0.0f;
}

static void nvs_save_baro_p0(float p0) {
    if (!baro_floor_pressure_valid(p0)) return;
    nvs_handle_t nh;
    if (nvs_open("cpet_loc", NVS_READWRITE, &nh) == ESP_OK) {
        uint32_t bits = 0;
        memcpy(&bits, &p0, sizeof(bits));
        nvs_set_u32(nh, "baro_p0", bits);
        nvs_commit(nh);
        nvs_close(nh);
        s_baro_last_saved_p0 = p0;
    }
}

/* ── IMU 按需高速模式门控（技能运行态 20Hz，待机/其他页 1Hz 节能） ── */
extern "C" void cpet_imu_shake_tick(uint32_t now_ms);
static bool s_imu_fast_on = false;
static bool s_ai_imu_fast_pin = false;
static void cpet_set_imu_fast(bool on) {
    if (on == s_imu_fast_on) return;
    if (!hspi_master_ready() || s_pico_prog_active || usb_msc_is_active()) return;
    if (hspi_write_io_json(on ? "{\"imu_fast\":1}" : "{\"imu_fast\":0}") == ESP_OK) {
        s_imu_fast_on = on;
    }
}

/* ── S3 本地时钟 TZ=CST-8 + NVS 冷启兜底与定期落盘 ("cpet_time"/"last_ts") ── */
static uint32_t s_time_last_nvs_save_ms = 0;

static void cpet_time_save_nvs(int64_t ts) {
    if (ts <= 1700000000LL) return;
    nvs_handle_t nh;
    if (nvs_open("cpet_time", NVS_READWRITE, &nh) == ESP_OK) {
        if (nvs_set_i64(nh, "last_ts", ts) == ESP_OK) {
            nvs_commit(nh);
        }
        nvs_close(nh);
    }
}

static void cpet_time_restore_nvs(void) {
    setenv("TZ", "CST-8", 1);
    tzset();
    if (time(nullptr) > 1700000000) return;
    nvs_handle_t nh;
    if (nvs_open("cpet_time", NVS_READONLY, &nh) != ESP_OK) return;
    int64_t ts = 0;
    if (nvs_get_i64(nh, "last_ts", &ts) == ESP_OK && ts > 1700000000LL) {
        struct timeval tv = { (time_t)ts, 0 };
        settimeofday(&tv, nullptr);
        ESP_LOGI(TAG, "[TIME] 冷启 NVS 兜底恢复时间 ts=%lld", (long long)ts);
    }
    nvs_close(nh);
}

static uint16_t cpet_local_minute(uint32_t now_ms) {
    time_t now_s = time(nullptr);
    if (now_s > 1700000000) {
        struct tm lt = {};
        localtime_r(&now_s, &lt);
        return (uint16_t)(lt.tm_hour * 60 + lt.tm_min);
    }
    return (uint16_t)((now_ms / 60000u) % 1440u);
}

typedef struct {
    bool     pending;
    uint8_t  screen_style;
    uint32_t accent_rgb;
    char     sender[LOC_PET_NAME_MAX];
    char     text[CPET_POKE_TEXT_MAX];
} poke_ui_pending_t;

static portMUX_TYPE                          s_poke_ui_mux           = portMUX_INITIALIZER_UNLOCKED;
static EXT_RAM_BSS_ATTR poke_ui_pending_t    s_poke_ui_pending;

static portMUX_TYPE                          s_stage_mux             = portMUX_INITIALIZER_UNLOCKED;
static EXT_RAM_BSS_ATTR cpet_skill_stage_state_t s_stage_state;
static EXT_RAM_BSS_ATTR uint16_t             s_stage_paint_rgb[160 * 160];
static volatile bool                         s_stage_dirty           = false;
static bool                                  s_stage_was_running     = false;

static void utf8_safe_copy(char* dst, size_t cap, const char* src);

extern "C" void cpet_hal_set_led_disabled(bool disabled);

static void stage_reset_locked(bool active, const char* skill_name) {
    memset(&s_stage_state, 0, sizeof(s_stage_state));
    s_stage_state.active = active;
    if (skill_name && skill_name[0]) {
        utf8_safe_copy(s_stage_state.skill_name, sizeof(s_stage_state.skill_name), skill_name);
    }
    s_stage_dirty = true;
}

extern "C" void cpet_stage_notify_text(const char* text) {
    portENTER_CRITICAL(&s_stage_mux);
    utf8_safe_copy(s_stage_state.text, sizeof(s_stage_state.text), text ? text : "");
    s_stage_dirty = true;
    portEXIT_CRITICAL(&s_stage_mux);
}

extern "C" void cpet_stage_notify_face(uint8_t face_idx) {
    static const char* const kMoodCn[6] = { "开心", "难过", "困倦", "生气", "休息", "待机" };
    const char* label = (face_idx < 6u) ? kMoodCn[face_idx] : "待机";
    portENTER_CRITICAL(&s_stage_mux);
    utf8_safe_copy(s_stage_state.mood_label, sizeof(s_stage_state.mood_label), label);
    s_stage_dirty = true;
    portEXIT_CRITICAL(&s_stage_mux);
}

extern "C" void cpet_stage_notify_cv_text(uint8_t slot, const char* text) {
    if (slot >= CPET_STAGE_CV_SLOTS) slot = CPET_STAGE_CV_SLOTS - 1;
    portENTER_CRITICAL(&s_stage_mux);
    s_stage_state.active = true;
    s_stage_state.has_image = false;
    s_stage_state.has_canvas = true;
    s_stage_state.cv_text_valid[slot] = true;
    utf8_safe_copy(s_stage_state.cv_texts[slot], sizeof(s_stage_state.cv_texts[slot]), text ? text : "");
    s_stage_dirty = true;
    portEXIT_CRITICAL(&s_stage_mux);
}

extern "C" void cpet_stage_notify_cv_val(uint8_t slot, int32_t val) {
    if (slot >= CPET_STAGE_CV_SLOTS) slot = CPET_STAGE_CV_SLOTS - 1;
    if (val < 0) val = 0;
    if (val > 100) val = 100;
    portENTER_CRITICAL(&s_stage_mux);
    s_stage_state.active = true;
    s_stage_state.has_image = false;
    s_stage_state.has_canvas = true;
    s_stage_state.cv_val_valid[slot] = true;
    s_stage_state.cv_vals[slot] = val;
    s_stage_dirty = true;
    portEXIT_CRITICAL(&s_stage_mux);
}

extern "C" void cpet_stage_notify_cv_color(uint8_t slot, uint32_t rgb) {
    if (slot >= CPET_STAGE_CV_SLOTS) slot = CPET_STAGE_CV_SLOTS - 1;
    portENTER_CRITICAL(&s_stage_mux);
    s_stage_state.active = true;
    s_stage_state.has_image = false;
    s_stage_state.has_canvas = true;
    s_stage_state.cv_color_valid[slot] = true;
    s_stage_state.cv_colors[slot] = rgb & 0xFFFFFFu;
    s_stage_dirty = true;
    portEXIT_CRITICAL(&s_stage_mux);
}

static void cpet_stage_notify_painter(const uint16_t* rgb565, uint16_t w, uint16_t h, const char* caption) {
    if (!rgb565 || w == 0 || h == 0 || (size_t)w * (size_t)h > (160u * 160u)) return;
    const size_t px_count = (size_t)w * (size_t)h;
    portENTER_CRITICAL(&s_stage_mux);
    memcpy(s_stage_paint_rgb, rgb565, px_count * sizeof(uint16_t));
    s_stage_state.active = true;
    s_stage_state.has_image = true;
    s_stage_state.rgb565_pixels = s_stage_paint_rgb;
    s_stage_state.img_w = w;
    s_stage_state.img_h = h;
    utf8_safe_copy(s_stage_state.skill_name, sizeof(s_stage_state.skill_name), "AI 绘图 [试验]");
    utf8_safe_copy(s_stage_state.mood_label, sizeof(s_stage_state.mood_label), "画布");
    utf8_safe_copy(s_stage_state.text, sizeof(s_stage_state.text), caption ? caption : "实验画布输出");
    s_stage_dirty = true;
    portEXIT_CRITICAL(&s_stage_mux);
}

extern "C" void cpet_build_trace_ui(const char* msg) {
    if (!msg || !msg[0]) return;
    utf8_safe_copy(s_ide_build_status, sizeof(s_ide_build_status), msg);
    s_lvgl_dirty = true;
}

static void radar_set_event_hint(const char* text) {
    if (!text) return;
    portENTER_CRITICAL(&s_radar_mux);
    utf8_safe_copy(s_radar_event_hint, sizeof(s_radar_event_hint), text);
    s_radar_cache_dirty = true;
    portEXIT_CRITICAL(&s_radar_mux);
    s_lvgl_dirty = true;
}

static void radar_wake_bg_task(void) {
    if (s_proactive_task_handle) {
        xTaskNotifyGive(s_proactive_task_handle);
    }
}

static bool cpet_is_corrupted_pet_name(const char* s) {
    if (!s || !s[0]) return false;
    static const char* const kPrefixes[3] = {
        "你现在有点走神",
        "你现在想说点什么",
        "你想起用户很久",
    };
    for (size_t i = 0; i < 3; ++i) {
        if (strncmp(s, kPrefixes[i], strlen(kPrefixes[i])) == 0) {
            return true;
        }
    }
    return false;
}

static const char* cpet_sanitize_peer_display_name(const char* pet_name, const char* fallback_id) {
    if (pet_name && pet_name[0]) {
        return cpet_is_corrupted_pet_name(pet_name) ? "猫" : pet_name;
    }
    return (fallback_id && fallback_id[0]) ? fallback_id : "猫";
}

static void on_loc_nearby_cb(const LocPeer* peer, void* user_data) {
    (void)user_data;
    if (!peer) return;
    if (HardwareHal* h = cpet_hal()) {
        h->vibrate(120);
        h->led_pulse(0xFF9E3D, 800);
    }
    const char* name = cpet_sanitize_peer_display_name(peer->pet_name, peer->device_id);
    char msg[MEM_JOURNAL_TEXT_MAX];
    snprintf(msg, sizeof(msg), "找朋友：好友「%s」来到附近 %.0fm (%s)",
             name, (double)peer->distance_m,
             peer->bearing_dir[0] ? peer->bearing_dir : "附近");
    const uint32_t now_sec = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    (void)memory_store_add_journal(&s_memory_store, now_sec, msg);

    char hint[64];
    snprintf(hint, sizeof(hint), "附近发现 %s (%.0fm)!", name, (double)peer->distance_m);
    s_radar_cb_hint_fresh = true;
    radar_set_event_hint(hint);
    ESP_LOGI(TAG, "[LOC] 靠近提醒: %s %.0fm %s", name, (double)peer->distance_m, peer->bearing_dir);
}

extern "C" void cpet_trigger_poke_fx_local(const char* sender_name) {
    const char* name = (sender_name && sender_name[0]) ? sender_name : "好友";
    const cpet_config_t* cfg = config_store_global();
    cpet_poke_fx_t fx_local;
    if (cfg) {
        fx_local = cfg->poke_fx;
    } else {
        config_store_poke_fx_init_defaults(&fx_local);
    }

    const uint8_t mode = fx_local.mode;
    const bool do_vib = (mode == CPET_POKE_VIB_ONLY || mode == CPET_POKE_VIB_LED ||
                         mode == CPET_POKE_VIB_SCREEN || mode == CPET_POKE_ALL);
    const bool do_led = (mode == CPET_POKE_LED_ONLY || mode == CPET_POKE_VIB_LED ||
                         mode == CPET_POKE_LED_SCREEN || mode == CPET_POKE_ALL);
    const bool do_scr = (mode == CPET_POKE_SCREEN_ONLY || mode == CPET_POKE_VIB_SCREEN ||
                         mode == CPET_POKE_LED_SCREEN || mode == CPET_POKE_ALL);

    HardwareHal* h = cpet_hal();
    if (h) {
        if (do_vib) {
            h->vibrate_pattern(fx_local.vib_pattern, fx_local.vib_level);
        }
        if (do_led) {
            const uint32_t rgb = fx_local.led_rgb & 0xFFFFFFu;
            switch (fx_local.led_style) {
                case CPET_POKE_LED_FLASH:
                    h->led_flash(rgb, 3, 220);
                    break;
                case CPET_POKE_LED_SOLID:
                    h->led_set(rgb);
                    break;
                case CPET_POKE_LED_PULSE:
                default:
                    h->led_pulse(rgb, 1000);
                    break;
            }
        }
    }

    const bool scr_active = do_scr && (fx_local.screen_style != CPET_POKE_SCR_NONE);
    if (scr_active) {
        portENTER_CRITICAL(&s_poke_ui_mux);
        s_poke_ui_pending.screen_style = fx_local.screen_style;
        s_poke_ui_pending.accent_rgb   = fx_local.led_rgb & 0xFFFFFFu;
        utf8_safe_copy(s_poke_ui_pending.sender, sizeof(s_poke_ui_pending.sender), name);
        utf8_safe_copy(s_poke_ui_pending.text, sizeof(s_poke_ui_pending.text), fx_local.screen_text);
        s_poke_ui_pending.pending = true;
        portEXIT_CRITICAL(&s_poke_ui_mux);
    }

    char hint[64];
    if (fx_local.screen_text[0]) {
        snprintf(hint, sizeof(hint), "%s: %s", name, fx_local.screen_text);
    } else {
        snprintf(hint, sizeof(hint), "%s 拍了拍你!", name);
    }
    s_radar_cb_hint_fresh = true;
    radar_set_event_hint(hint);

    const char* vib_str = do_vib ? config_store_vib_pattern_name(fx_local.vib_pattern) : "off";
    const char* vib_lvl = do_vib ? config_store_vib_level_name(fx_local.vib_level) : "off";
    unsigned vib_mv     = do_vib ? (unsigned)config_store_vib_level_mv(fx_local.vib_level) : 0u;
    unsigned long led_v = do_led ? (unsigned long)(fx_local.led_rgb & 0xFFFFFFu) : 0ul;
    const char* led_st  = do_led ? config_store_poke_led_style_name(fx_local.led_style) : "off";
    const char* scr_st  = scr_active ? config_store_poke_screen_style_name(fx_local.screen_style) : "none";
    const char* txt_st  = fx_local.screen_text[0] ? fx_local.screen_text : "-";

    printf("[POKE_FX] from=%s mode=%s vib=%s(%s/%umv) led=#%06lX(%s) screen=%s text=%s\n",
           name, config_store_poke_mode_name(mode), vib_str, vib_lvl, vib_mv,
           led_v, led_st, scr_st, txt_st);
    fflush(stdout);
}

static void on_loc_poke_cb(const LocPeer* peer, void* user_data) {
    (void)user_data;
    if (!peer) return;
    const char* name = cpet_sanitize_peer_display_name(peer->pet_name, peer->device_id);
    cpet_trigger_poke_fx_local(name);
    ESP_LOGI(TAG, "[LOC] 收到拍一拍: %s", name);
}

static void on_loc_msg_cb(const LocPeer* peer, const char* msg, void* user_data) {
    (void)user_data;
    if (!peer || !msg || !msg[0]) return;
    const char* name = cpet_sanitize_peer_display_name(peer->pet_name, peer->device_id);
    const char* sas  = peer->sas_code[0] ? peer->sas_code : "----";
    printf("%s from=%s(%s) sas=%s: %s\n",
           peer->has_pqc ? "[LOC_MSG][PQC]" : "[LOC_MSG]",
           name, peer->device_id, sas, msg);
    fflush(stdout);
    if (HardwareHal* h = cpet_hal()) {
        h->vibrate(140);
        h->led_pulse(0x38BDF8, 800);
    }
    char ev[96];
    snprintf(ev, sizeof(ev), "%s: %s", name, msg);
    portENTER_CRITICAL(&s_radar_mux);
    utf8_safe_copy(s_radar_last_event_msg, sizeof(s_radar_last_event_msg), ev);
    portEXIT_CRITICAL(&s_radar_mux);
    char hint[64];
    snprintf(hint, sizeof(hint), "%s: %s", name, msg);
    s_radar_cb_hint_fresh = true;
    radar_set_event_hint(hint);
}

static void lvgl_refresh_radar_cache(uint32_t now_ms) {
    if (!loc_share_is_initialized()) return;
    if (!s_radar_cache_dirty && (now_ms - s_radar_last_cache_ms) < 500u) {
        return;
    }
    s_radar_last_cache_ms = now_ms ? now_ms : 1u;
    s_radar_cache_dirty = false;

    memset(&s_radar_cached_state, 0, sizeof(s_radar_cached_state));
    const loc_privacy_mode_t priv = loc_share_get_privacy_mode();
    s_radar_cached_state.privacy_mode = (uint8_t)priv;

    loc_fix_t fix = {};
    const bool has_fix = loc_share_get_effective_fix(&fix);
    const bool is_sim  = loc_share_is_simulated_fix();
    s_radar_cached_state.fix_valid     = has_fix;
    s_radar_cached_state.is_cached     = has_fix ? fix.is_cached : false;
    s_radar_cached_state.is_simulated  = is_sim;
    s_radar_cached_state.baro_calibrated = s_baro_floor.calibrated;
    s_radar_cached_state.gps_sats        = s_radar_last_sats;
    s_radar_cached_state.gps_fix_live    = (has_fix && !fix.is_cached && !is_sim);
    s_radar_cached_state.baro_hpa        = s_baro_floor.last_p_hpa;
    s_radar_cached_state.my_floor        = s_baro_floor.calibrated ? s_baro_floor.current_floor : 0;
    s_radar_cached_state.cache_age_sec = has_fix ? fix.cache_age_sec : 0u;
    s_radar_cached_state.sats          = has_fix ? fix.sats : s_radar_last_sats;
    loc_share_get_self_place(s_radar_cached_state.my_place, sizeof(s_radar_cached_state.my_place));

    if (priv == LOC_PRIVACY_OFF) {
        s_radar_cached_state.fix_source = 0;
    } else if (is_sim) {
        s_radar_cached_state.fix_source = 3;
    } else if (has_fix && !fix.is_cached) {
        s_radar_cached_state.fix_source = 1;
    } else if (has_fix && fix.is_cached) {
        s_radar_cached_state.fix_source = 2;
    } else {
        s_radar_cached_state.fix_source = 4;
    }

    (void)loc_share_get_pair_code(s_radar_cached_state.pair_code,
                                  sizeof(s_radar_cached_state.pair_code),
                                  &s_radar_cached_state.pair_ttl_sec);

    static EXT_RAM_BSS_ATTR LocPeer peers[LOC_MAX_PEERS];
    memset(peers, 0, sizeof(peers));
    size_t cnt = loc_share_get_peers(peers, LOC_MAX_PEERS);
    if (cnt > CPET_RADAR_MAX_PEERS) cnt = CPET_RADAR_MAX_PEERS;
    s_radar_cached_state.peer_count = (uint8_t)cnt;
    for (size_t i = 0; i < cnt; ++i) {
        cpet_radar_peer_t* dst = &s_radar_cached_state.peers[i];
        dst->active        = peers[i].active;
        dst->online        = peers[i].online;
        utf8_safe_copy(dst->device_id, sizeof(dst->device_id), peers[i].device_id);
        utf8_safe_copy(dst->pet_name, sizeof(dst->pet_name),
                       cpet_is_corrupted_pet_name(peers[i].pet_name) ? "猫" : peers[i].pet_name);
        dst->dist_m        = peers[i].distance_m;
        dst->bearing_deg   = peers[i].bearing_deg;
        utf8_safe_copy(dst->bearing_dir, sizeof(dst->bearing_dir), peers[i].bearing_dir);
        dst->is_cached     = peers[i].is_cached;
        dst->cache_age_sec = peers[i].cache_age_sec;
        utf8_safe_copy(dst->mood, sizeof(dst->mood), peers[i].mood);
        dst->poked_me      = peers[i].poked_me;
        utf8_safe_copy(dst->sas_code, sizeof(dst->sas_code), peers[i].sas_code);
        utf8_safe_copy(dst->last_msg, sizeof(dst->last_msg), peers[i].last_msg);
        utf8_safe_copy(dst->place_label, sizeof(dst->place_label), peers[i].place_label);
    }

    portENTER_CRITICAL(&s_radar_mux);
    utf8_safe_copy(s_radar_cached_state.event_hint, sizeof(s_radar_cached_state.event_hint),
                   s_radar_event_hint);
    utf8_safe_copy(s_radar_cached_state.last_event_msg, sizeof(s_radar_cached_state.last_event_msg),
                   s_radar_last_event_msg);
    portEXIT_CRITICAL(&s_radar_mux);
    s_radar_cached_state.syncing = s_radar_syncing;
}

/* ── 音乐曲库与播放控制状态（曲目表放 PSRAM，零占内部 DRAM） ── */
#define CPET_MUSIC_STORE_MAX_TRACKS 64
#define CPET_MUSIC_PATH_MAX         280
#define CPET_MUSIC_NAME_MAX         64

typedef struct {
    char path[CPET_MUSIC_PATH_MAX];
    char name[CPET_MUSIC_NAME_MAX];
} cpet_music_track_store_t;

static EXT_RAM_BSS_ATTR cpet_music_track_store_t s_music_tracks[CPET_MUSIC_STORE_MAX_TRACKS];
static EXT_RAM_BSS_ATTR uint32_t                 s_music_file_sizes[CPET_MUSIC_STORE_MAX_TRACKS];
static EXT_RAM_BSS_ATTR music_mgr_t              s_music_mgr;
static EXT_RAM_BSS_ATTR lrc_doc_t                s_lrc_doc;
static EXT_RAM_BSS_ATTR lrc_window_t             s_lrc_win;
static EXT_RAM_BSS_ATTR char                     s_lrc_loaded_path[CPET_MUSIC_PATH_MAX];
static uint16_t s_music_count        = 0;
static uint16_t s_music_index        = 0;
static uint8_t  s_music_vol          = 75;
static bool     s_music_scanned_once = false;
static bool     s_music_mgr_inited   = false;
static uint32_t s_music_last_auto_ms = 0;
static uint32_t s_music_cur_total_sec = 0;
static uint32_t s_music_lrc_sync_ms   = 0;
static std::atomic<bool> s_audio_msc_hold{false};
static SemaphoreHandle_t s_audio_wake_sem = NULL;

static void utf8_safe_copy(char* dst, size_t cap, const char* src) {
    (void)cpet_utf8_safe_copy(dst, cap, src);
}

static const char* music_prefs_path(void) {
    struct stat st;
    if (stat("/sdcard/media/music", &st) == 0 && S_ISDIR(st.st_mode)) {
        return "/sdcard/media/music/.music_prefs.txt";
    }
    return "/sdcard/.music_prefs.txt";
}

static void music_save_prefs(void) {
    if (!s_music_mgr_inited || usb_msc_is_active() || sd_card_is_via_msc() || !sd_card_mounted()) {
        return;
    }
    (void)music_mgr_save_prefs_file(&s_music_mgr, music_prefs_path());
}

static void music_strip_ext(const char* name, char* out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!name || !name[0]) return;
    utf8_safe_copy(out, cap, name);
    size_t len = strlen(out);
    if (len > 4) {
        const char* ext = out + len - 4;
        auto lc = [](char c) -> char { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; };
        if (ext[0] == '.' &&
            ((lc(ext[1]) == 'm' && lc(ext[2]) == 'p' && ext[3] == '3') ||
             (lc(ext[1]) == 'w' && lc(ext[2]) == 'a' && lc(ext[3]) == 'v'))) {
            out[len - 4] = '\0';
        }
    }
}

static void music_ensure_lrc_for_store(uint16_t store_idx) {
    if (store_idx >= s_music_count) {
        lrc_doc_init(&s_lrc_doc);
        s_lrc_loaded_path[0] = '\0';
        return;
    }
    const char* p = s_music_tracks[store_idx].path;
    if (strcmp(s_lrc_loaded_path, p) == 0) {
        return;
    }
    snprintf(s_lrc_loaded_path, sizeof(s_lrc_loaded_path), "%s", p);
    static EXT_RAM_BSS_ATTR char lrc_hit[LRC_PATH_MAX];
    if (lrc_load_for_audio(&s_lrc_doc, p, lrc_hit, sizeof(lrc_hit))) {
        ESP_LOGI(TAG, "[LRC] 已加载 %u 句歌词: %s", (unsigned)s_lrc_doc.line_count, lrc_hit);
    } else {
        ESP_LOGI(TAG, "[LRC] 未找到歌词: %s", s_music_tracks[store_idx].name);
    }
}

static uint32_t music_estimate_total_sec(uint16_t store_idx,
                                         uint16_t bitrate_kbps,
                                         uint32_t skipped_prefix) {
    if (store_idx >= s_music_count) return 0;
    if (s_music_file_sizes[store_idx] == 0) {
        struct stat st;
        if (stat(s_music_tracks[store_idx].path, &st) == 0 && st.st_size > 0) {
            s_music_file_sizes[store_idx] = (uint32_t)st.st_size;
        }
    }
    const uint32_t fsz = s_music_file_sizes[store_idx];
    if (bitrate_kbps > 0 && fsz > skipped_prefix) {
        const uint64_t bits = (uint64_t)(fsz - skipped_prefix) * 8ULL;
        const uint64_t bps  = (uint64_t)bitrate_kbps * 1000ULL;
        return (uint32_t)(bits / bps);
    }
    if (store_idx < s_music_mgr.track_count && s_music_mgr.tracks[store_idx].duration_sec > 0) {
        return s_music_mgr.tracks[store_idx].duration_sec;
    }
    return 0;
}

static void music_play_store_index(uint16_t store_idx, const char* reason) {
    if (store_idx >= s_music_count) return;
    s_music_index = store_idx;
    if (s_music_mgr_inited) {
        (void)music_mgr_select_store_index(&s_music_mgr, store_idx);
    }
    s_music_cur_total_sec = (store_idx < s_music_mgr.track_count)
                                ? s_music_mgr.tracks[store_idx].duration_sec
                                : 0u;
    music_ensure_lrc_for_store(store_idx);
    const audioplay::Err e = audioplay::audio_out.play(s_music_tracks[store_idx].path);
    ESP_LOGI(TAG, "[Music] %s[%u]: %s -> %s",
             reason ? reason : "播放", (unsigned)store_idx,
             s_music_tracks[store_idx].name, audioplay::err_name(e));
}

static bool music_is_mp3_name(const char* name) {
    if (!name || !name[0] || name[0] == '.') return false;
    const size_t len = strlen(name);
    if (len < 5) return false;
    const char* ext = name + len - 4;
    auto lc = [](char c) -> char { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; };
    return ext[0] == '.' && lc(ext[1]) == 'm' && lc(ext[2]) == 'p' && lc(ext[3]) == '3';
}

static void music_scan_dir(const char* dir_path) {
    if (!dir_path || s_music_count >= CPET_MUSIC_STORE_MAX_TRACKS) return;
    DIR* d = opendir(dir_path);
    if (!d) return;
    struct dirent* e;
    while ((e = readdir(d)) != nullptr) {
        if (s_music_count >= CPET_MUSIC_STORE_MAX_TRACKS) break;
        if (!music_is_mp3_name(e->d_name)) continue;

        static char full[CPET_MUSIC_PATH_MAX];
        const int plen = snprintf(full, sizeof(full), "%s/%s", dir_path, e->d_name);
        if (plen <= 0 || plen >= (int)sizeof(full)) continue;

        static struct stat st;
        if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) continue;

        bool dup = false;
        for (uint16_t k = 0; k < s_music_count; ++k) {
            if (strcmp(s_music_tracks[k].path, full) == 0) { dup = true; break; }
        }
        if (dup) continue;

        cpet_music_track_store_t* tr = &s_music_tracks[s_music_count];
        s_music_file_sizes[s_music_count] = (st.st_size > 0) ? (uint32_t)st.st_size : 0u;
        s_music_count++;
        snprintf(tr->path, sizeof(tr->path), "%s", full);
        utf8_safe_copy(tr->name, sizeof(tr->name), e->d_name);
    }
    closedir(d);
}

static void music_sync_ui(void) {
    const cpet_net_status_t* ns = cpet_net_status_get();
    const bool bt_on = (ns && ns->headset);
    s_ui_pages_model.bt_connected   = bt_on;
    s_ui_pages_model.a2dp_connected = bt_on;

    /* 从跨核短临界区快照读取音频状态，绝不与 Core 1 解码/HSPI 互斥锁竞争 */
    audioplay::AudioOutput::Snapshot snap;
    audioplay::audio_out.get_snapshot(&snap);

    uint8_t fill = snap.remote_fill;
    if (fill > 100u) {
        fill = audio_stream.remote_fill();
    }
    if (fill > 100u) fill = 0u;
    s_ui_pages_model.a2dp_buf_pct = fill;

    const audioplay::State st = snap.state;
    s_ui_pages_model.music_playing = (st == audioplay::State::PLAYING ||
                                      st == audioplay::State::STALLED ||
                                      st == audioplay::State::PAUSED);
    s_ui_pages_model.music_paused  = (st == audioplay::State::PAUSED);
    s_ui_pages_model.music_vol     = s_music_vol;
    s_ui_pages_model.music_count   = s_music_count;

    const char* cur = snap.path;
    if (cur && cur[0]) {
        for (uint16_t i = 0; i < s_music_count; ++i) {
            if (strcmp(s_music_tracks[i].path, cur) == 0) {
                s_music_index = i;
                if (s_music_mgr_inited && s_music_mgr.current_store_idx != (int16_t)i) {
                    (void)music_mgr_select_store_index(&s_music_mgr, i);
                }
                break;
            }
        }
    }
    if (s_music_count == 0) {
        s_music_index = 0;
    } else if (s_music_index >= s_music_count) {
        s_music_index = 0;
    }
    s_ui_pages_model.music_index = s_music_index;

    /* 如歌曲已切到新文件（例：REPL/AI 切歌），在 Core 0 同步加载对应 .lrc */
    if (!usb_msc_is_active() && !sd_card_is_via_msc() && sd_card_mounted() &&
        s_music_count > 0 && cur && cur[0] &&
        strcmp(s_lrc_loaded_path, s_music_tracks[s_music_index].path) != 0) {
        music_ensure_lrc_for_store(s_music_index);
    }

    /* 估算并缓存当前曲目总时长（秒） */
    if (s_music_count > 0 && snap.bitrate_kbps > 0) {
        const uint32_t est = music_estimate_total_sec(s_music_index, snap.bitrate_kbps, snap.skipped_prefix);
        if (est > 0) {
            s_music_cur_total_sec = est;
            if (s_music_mgr_inited && s_music_index < s_music_mgr.track_count) {
                s_music_mgr.tracks[s_music_index].duration_sec =
                    (uint16_t)(est > 65535u ? 65535u : est);
            }
        }
    } else if (s_music_count > 0 && s_music_mgr_inited && s_music_index < s_music_mgr.track_count) {
        if (s_music_cur_total_sec == 0) {
            s_music_cur_total_sec = s_music_mgr.tracks[s_music_index].duration_sec;
        }
    }

    /* 检测曲目自然播放结束（State::FINISHED），按歌单与播放顺序自动切下一首 */
    if (st == audioplay::State::FINISHED &&
        !s_audio_msc_hold.load(std::memory_order_acquire) &&
        !usb_msc_is_active() && !sd_card_is_via_msc() && sd_card_mounted() &&
        s_music_count > 0 && s_music_mgr_inited) {
        const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
        if (snap.bytes_sent > 0 || (uint32_t)(now_ms - s_music_last_auto_ms) >= 2000u) {
            int nxt = music_mgr_next(&s_music_mgr, true);
            if (nxt >= 0 && (uint16_t)nxt < s_music_count) {
                s_music_last_auto_ms = now_ms;
                music_play_store_index((uint16_t)nxt, "自动连播");
                s_lvgl_dirty = true;
            }
        }
    }

    if (s_music_count > 0) {
        utf8_safe_copy(s_ui_pages_model.music_title, sizeof(s_ui_pages_model.music_title),
                       s_music_tracks[s_music_index].name);
    } else if (cur && cur[0]) {
        const char* slash = strrchr(cur, '/');
        utf8_safe_copy(s_ui_pages_model.music_title, sizeof(s_ui_pages_model.music_title),
                       slash ? (slash + 1) : cur);
    } else {
        s_ui_pages_model.music_title[0] = '\0';
    }

    if (s_music_count == 0) {
        s_ui_pages_model.music_list_base = 0;
        s_ui_pages_model.music_list_n    = 0;
        memset(s_ui_pages_model.music_list, 0, sizeof(s_ui_pages_model.music_list));
    } else {
        const uint16_t base = (uint16_t)((s_music_index / UI_PAGE_MAX_MUSIC_ROWS) * UI_PAGE_MAX_MUSIC_ROWS);
        uint8_t n = 0;
        for (uint16_t i = 0; i < UI_PAGE_MAX_MUSIC_ROWS; ++i) {
            const uint16_t idx = (uint16_t)(base + i);
            if (idx < s_music_count) {
                utf8_safe_copy(s_ui_pages_model.music_list[i],
                               sizeof(s_ui_pages_model.music_list[i]),
                               s_music_tracks[idx].name);
                ++n;
            } else {
                s_ui_pages_model.music_list[i][0] = '\0';
            }
        }
        s_ui_pages_model.music_list_base = base;
        s_ui_pages_model.music_list_n    = n;
    }

    s_ui_pages_model.usb_msc_active = usb_msc_is_active();
}

static void music_rescan(void) {
    if (usb_msc_is_active() || sd_card_is_via_msc() || !sd_card_mounted()) {
        return;
    }
    static char cur_path[CPET_MUSIC_PATH_MAX];
    cur_path[0] = '\0';
    const char* cur = audioplay::audio_out.current();
    if (cur && cur[0]) {
        snprintf(cur_path, sizeof(cur_path), "%s", cur);
    }

    if (!s_music_mgr_inited) {
        music_mgr_init(&s_music_mgr, esp_random());
        s_music_mgr_inited = true;
        if (!music_mgr_load_prefs_file(&s_music_mgr, "/sdcard/media/music/.music_prefs.txt")) {
            (void)music_mgr_load_prefs_file(&s_music_mgr, "/sdcard/.music_prefs.txt");
        }
    }

    s_music_count = 0;
    memset(s_music_file_sizes, 0, sizeof(s_music_file_sizes));
    music_scan_dir("/sdcard/music");
    music_scan_dir("/sdcard/media/music");
    music_scan_dir("/sdcard");

    static EXT_RAM_BSS_ATTR cpet_music_track_store_t key;
    for (uint16_t i = 1; i < s_music_count; ++i) {
        key = s_music_tracks[i];
        const uint32_t key_sz = s_music_file_sizes[i];
        int j = (int)i - 1;
        while (j >= 0 && strcmp(s_music_tracks[j].name, key.name) > 0) {
            s_music_tracks[j + 1] = s_music_tracks[j];
            s_music_file_sizes[j + 1] = s_music_file_sizes[j];
            --j;
        }
        s_music_tracks[j + 1] = key;
        s_music_file_sizes[j + 1] = key_sz;
    }

    music_mgr_clear_tracks(&s_music_mgr);
    for (uint16_t i = 0; i < s_music_count; ++i) {
        char clean_title[48];
        music_strip_ext(s_music_tracks[i].name, clean_title, sizeof(clean_title));
        (void)music_mgr_add_track(&s_music_mgr,
                                  s_music_tracks[i].name,
                                  clean_title[0] ? clean_title : s_music_tracks[i].name,
                                  "TF 卡本地 MP3",
                                  0u);
    }

    bool matched_cur = false;
    if (cur_path[0]) {
        for (uint16_t i = 0; i < s_music_count; ++i) {
            if (strcmp(s_music_tracks[i].path, cur_path) == 0) {
                s_music_index = i;
                matched_cur = true;
                break;
            }
        }
    }
    if (s_music_count == 0) {
        s_music_index = 0;
    } else if (!matched_cur) {
        int first_v = music_mgr_view_store_index(&s_music_mgr, 0);
        s_music_index = (first_v >= 0) ? (uint16_t)first_v : 0u;
    }
    if (s_music_count > 0) {
        (void)music_mgr_select_store_index(&s_music_mgr, s_music_index);
        music_ensure_lrc_for_store(s_music_index);
    }
    s_music_scanned_once = true;
    ESP_LOGI(TAG, "[Music] 曲目扫描完成: %u 首 (收藏 %u)",
             (unsigned)s_music_count, (unsigned)music_mgr_favorite_count(&s_music_mgr));
}

static void on_ui_music_action(ui_music_action_t act, uint16_t index, void* user) {
    (void)user;
    if (s_audio_msc_hold.load(std::memory_order_acquire) ||
        usb_msc_is_active() || sd_card_is_via_msc()) {
        if (act == UI_MUSIC_ACT_VOL_UP) {
            s_music_vol = (s_music_vol <= 90u) ? (uint8_t)(s_music_vol + 10u) : 100u;
            audioplay::audio_out.set_volume(s_music_vol);
            if (HardwareHal* h = cpet_hal()) h->a2dp_volume(s_music_vol);
            ESP_LOGI(TAG, "[Music] 音量: %u%%", (unsigned)s_music_vol);
        } else if (act == UI_MUSIC_ACT_VOL_DOWN) {
            s_music_vol = (s_music_vol >= 10u) ? (uint8_t)(s_music_vol - 10u) : 0u;
            audioplay::audio_out.set_volume(s_music_vol);
            if (HardwareHal* h = cpet_hal()) h->a2dp_volume(s_music_vol);
            ESP_LOGI(TAG, "[Music] 音量: %u%%", (unsigned)s_music_vol);
        } else {
            ESP_LOGW(TAG, "[Music] U盘模式激活中，跳过 SD 卡/播放操作");
        }
        music_sync_ui();
        ui_pages_render_invalidate();
        return;
    }

    switch (act) {
        case UI_MUSIC_ACT_PLAY_PAUSE: {
            const audioplay::State st = audioplay::audio_out.state();
            if (st == audioplay::State::PLAYING || st == audioplay::State::STALLED) {
                (void)audioplay::audio_out.pause();
            } else if (st == audioplay::State::PAUSED || st == audioplay::State::READY) {
                (void)audioplay::audio_out.resume();
            } else {
                if (s_music_count == 0) music_rescan();
                if (s_music_count > 0) {
                    if (s_music_index >= s_music_count) s_music_index = 0;
                    music_play_store_index(s_music_index, "播放");
                }
            }
            break;
        }
        case UI_MUSIC_ACT_NEXT:
            if (s_music_count == 0) music_rescan();
            if (s_music_count > 0) {
                int nxt = s_music_mgr_inited ? music_mgr_next(&s_music_mgr, false) : -1;
                uint16_t target = (nxt >= 0 && (uint16_t)nxt < s_music_count)
                                      ? (uint16_t)nxt
                                      : (uint16_t)((s_music_index + 1u) % s_music_count);
                music_play_store_index(target, "下一首");
            }
            break;
        case UI_MUSIC_ACT_PREV:
            if (s_music_count == 0) music_rescan();
            if (s_music_count > 0) {
                int prv = s_music_mgr_inited ? music_mgr_prev(&s_music_mgr) : -1;
                uint16_t target = (prv >= 0 && (uint16_t)prv < s_music_count)
                                      ? (uint16_t)prv
                                      : ((s_music_index == 0) ? (uint16_t)(s_music_count - 1u)
                                                              : (uint16_t)(s_music_index - 1u));
                music_play_store_index(target, "上一首");
            }
            break;
        case UI_MUSIC_ACT_PLAY_INDEX:
            if (s_music_count == 0) music_rescan();
            if (index < s_music_count) {
                music_play_store_index(index, "点播");
            }
            break;
        case UI_MUSIC_ACT_VOL_UP:
            s_music_vol = (s_music_vol <= 90u) ? (uint8_t)(s_music_vol + 10u) : 100u;
            audioplay::audio_out.set_volume(s_music_vol);
            if (HardwareHal* h = cpet_hal()) h->a2dp_volume(s_music_vol);
            ESP_LOGI(TAG, "[Music] 音量: %u%%", (unsigned)s_music_vol);
            break;
        case UI_MUSIC_ACT_VOL_DOWN:
            s_music_vol = (s_music_vol >= 10u) ? (uint8_t)(s_music_vol - 10u) : 0u;
            audioplay::audio_out.set_volume(s_music_vol);
            if (HardwareHal* h = cpet_hal()) h->a2dp_volume(s_music_vol);
            ESP_LOGI(TAG, "[Music] 音量: %u%%", (unsigned)s_music_vol);
            break;
        case UI_MUSIC_ACT_RESCAN:
            music_rescan();
            break;
        default:
            break;
    }
    music_sync_ui();
    ui_pages_render_invalidate();
}

typedef int (*repl_line_hook_fn)(const char* line);
extern "C" void serial_repl_set_line_hook(repl_line_hook_fn fn);
typedef void (*repl_loc_change_fn)(void);
extern "C" void serial_repl_set_loc_change_hook(repl_loc_change_fn fn);

/* ── NVS 安全 PIN blob（"cpet_cfg"/"pin_auth"，与 cfg_json 物理隔离） ── */
static bool nvs_save_pin_blob(const pin_lock_t* pin) {
    uint8_t blob[PIN_AUTH_BLOB_SIZE];
    size_t blen = 0;
    if (!pin_lock_serialize(pin, blob, sizeof(blob), &blen)) return false;
    nvs_handle_t nh;
    if (nvs_open("cpet_cfg", NVS_READWRITE, &nh) != ESP_OK) return false;
    esp_err_t e = nvs_set_blob(nh, "pin_auth", blob, blen);
    if (e == ESP_OK) e = nvs_commit(nh);
    nvs_close(nh);
    return e == ESP_OK;
}

static bool nvs_load_pin_blob(pin_lock_t* pin) {
    nvs_handle_t nh;
    if (nvs_open("cpet_cfg", NVS_READONLY, &nh) != ESP_OK) return false;
    uint8_t blob[PIN_AUTH_BLOB_SIZE];
    size_t blen = sizeof(blob);
    esp_err_t e = nvs_get_blob(nh, "pin_auth", blob, &blen);
    nvs_close(nh);
    if (e != ESP_OK || blen < PIN_AUTH_BLOB_SIZE) return false;
    return pin_lock_deserialize(pin, blob, blen);
}

static void nvs_erase_pin_blob(void) {
    nvs_handle_t nh;
    if (nvs_open("cpet_cfg", NVS_READWRITE, &nh) == ESP_OK) {
        nvs_erase_key(nh, "pin_auth");
        nvs_commit(nh);
        nvs_close(nh);
    }
}

static void nvs_save_cfg_json(const cpet_config_t* cfg) {
    if (!cfg) return;
    char* jbuf = (char*)malloc(1024);
    if (!jbuf) return;
    memset(jbuf, 0, 1024);
    if (config_store_to_json(cfg, jbuf, 1024)) {
        nvs_handle_t nh;
        if (nvs_open("cpet_cfg", NVS_READWRITE, &nh) == ESP_OK) {
            nvs_set_str(nh, "cfg_json", jbuf);
            nvs_commit(nh);
            nvs_close(nh);
        }
        cpet_hal_set_led_disabled(!cfg->led_enabled);
        net_proxy.set_ai_enabled(cfg->ai_enabled);
    }
    free(jbuf);
}

/* ── TF 卡 .cwp 自定义壁纸流式加载到 PSRAM（硬上限 3MB，零内部 DRAM） ── */
static int cwp_file_read_cb(void* user, uint8_t* dst, size_t len) {
    FILE* fp = (FILE*)user;
    if (!fp) return -1;
    size_t rn = fread(dst, 1, len, fp);
    return (int)rn;
}

static bool cpet_load_custom_wallpaper(const char* path) {
    if (!path || !path[0]) return false;
    if (usb_msc_is_active() || sd_card_is_via_msc()) return false;
    FILE* fp = fopen(path, "rb");
    if (!fp) {
        ESP_LOGW(TAG, "自定义壁纸不存在: %s（回退内置星海）", path);
        wallpaper_cwp_reset(&s_custom_wp);
        ui_shell_set_custom_wallpaper(&s_shell, nullptr);
        return false;
    }
    uint8_t hdr_raw[WP_CWP_HEADER_BYTES];
    cwp_header_t hdr;
    if (fread(hdr_raw, 1, sizeof(hdr_raw), fp) != sizeof(hdr_raw) ||
        !wallpaper_cwp_parse_header(hdr_raw, sizeof(hdr_raw), &hdr)) {
        fclose(fp);
        ESP_LOGW(TAG, "自定义壁纸头无效/超限: %s（回退内置星海）", path);
        wallpaper_cwp_reset(&s_custom_wp);
        ui_shell_set_custom_wallpaper(&s_shell, nullptr);
        return false;
    }
    const size_t need_bytes = (size_t)hdr.width * (size_t)hdr.height * (size_t)hdr.frame_count * 2u;
    if (need_bytes > WP_CUSTOM_MAX_BYTES) {
        fclose(fp);
        return false;
    }
    if (need_bytes > s_custom_wp_cap || !s_custom_wp_buf) {
        if (s_custom_wp_buf) {
            heap_caps_free(s_custom_wp_buf);
            s_custom_wp_buf = nullptr;
            s_custom_wp_cap = 0;
        }
        s_custom_wp_buf = (uint16_t*)heap_caps_malloc(need_bytes, MALLOC_CAP_SPIRAM);
        if (!s_custom_wp_buf) {
            fclose(fp);
            ESP_LOGW(TAG, "PSRAM 分配壁纸缓冲失败 (%u B)", (unsigned)need_bytes);
            wallpaper_cwp_reset(&s_custom_wp);
            ui_shell_set_custom_wallpaper(&s_shell, nullptr);
            return false;
        }
        s_custom_wp_cap = need_bytes;
    }
    fseek(fp, 0, SEEK_SET);
    const bool ok = wallpaper_cwp_load_stream(&s_custom_wp, cwp_file_read_cb, fp,
                                              s_custom_wp_buf, s_custom_wp_cap);
    fclose(fp);
    if (ok) {
        snprintf(s_custom_wp_loaded_path, sizeof(s_custom_wp_loaded_path), "%s", path);
        ui_shell_set_custom_wallpaper(&s_shell, &s_custom_wp);
        ESP_LOGI(TAG, "✅ 已加载自定义壁纸 %s (%ux%u @%ufps x%u 帧, %u KB PSRAM)",
                 path, (unsigned)hdr.width, (unsigned)hdr.height,
                 (unsigned)hdr.fps, (unsigned)hdr.frame_count,
                 (unsigned)(need_bytes / 1024u));
        return true;
    }
    wallpaper_cwp_reset(&s_custom_wp);
    ui_shell_set_custom_wallpaper(&s_shell, nullptr);
    ESP_LOGW(TAG, "自定义壁纸帧数据损坏: %s（回退内置星海）", path);
    return false;
}

/* ── WebSerial C2C 壁纸直写（与 cyberpet_wallpaper_studio.html 100% 协议对齐） ── */
typedef struct {
    bool     active;
    FILE*    fp;
    char     part_path[96];
    char     final_path[CPET_WALLPAPER_PATH_MAX];
    uint32_t expected_size;
    uint32_t expected_crc;
    uint32_t received_size;
    uint32_t expected_seq;
    uint32_t crc_state;
} wp_rx_state_t;

static wp_rx_state_t s_wp_rx = {};

static uint32_t wp_crc32_update(uint32_t crc, const uint8_t* data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int k = 0; k < 8; ++k) {
            crc = (crc & 1u) ? (0xEDB88320u ^ (crc >> 1)) : (crc >> 1);
        }
    }
    return crc;
}

static bool wp_safe_filename(const char* name) {
    if (!name || !name[0] || strlen(name) > 40) return false;
    if (strstr(name, "..") != nullptr) return false;
    for (const char* p = name; *p; ++p) {
        const char c = *p;
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

static int b64_val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static int wp_b64_decode(const char* in, uint8_t* out, size_t cap) {
    size_t out_n = 0;
    uint32_t val = 0;
    int valb = -8;
    for (const char* p = in; *p; ++p) {
        if (*p == '=' || *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') continue;
        int d = b64_val(*p);
        if (d < 0) return -1;
        val = (val << 6) + (uint32_t)d;
        valb += 6;
        if (valb >= 0) {
            if (out_n >= cap) return -1;
            out[out_n++] = (uint8_t)((val >> valb) & 0xFFu);
            valb -= 8;
        }
    }
    return (int)out_n;
}

static void wp_rx_abort(void) {
    if (s_wp_rx.fp) {
        fclose(s_wp_rx.fp);
        s_wp_rx.fp = nullptr;
    }
    if (s_wp_rx.part_path[0]) {
        remove(s_wp_rx.part_path);
    }
    memset(&s_wp_rx, 0, sizeof(s_wp_rx));
}

static void on_ui_usb_msc_toggle(bool enable, void* user) {
    (void)user;
    if (enable) {
        if (usb_msc_is_active()) {
            s_ui_pages_model.usb_msc_active = true;
            snprintf(s_ui_pages_model.usb_msc_hint, sizeof(s_ui_pages_model.usb_msc_hint),
                     "U盘中:电脑弹出后点此退出");
            ui_pages_render_invalidate();
            return;
        }
        const uint32_t rem = usb_msc_guard_remaining_sec();
        if (rem > 0) {
            s_ui_pages_model.usb_msc_active = false;
            snprintf(s_ui_pages_model.usb_msc_hint, sizeof(s_ui_pages_model.usb_msc_hint),
                     "30s保护期,剩%us", (unsigned)rem);
            ESP_LOGW(TAG, "[USB_MSC] 拒绝开启：30s 保护期剩 %us", (unsigned)rem);
            ui_pages_render_invalidate();
            return;
        }

        /* USB MSC 停卡屏障：先置 hold 阻止 Core 1 再碰 /sdcard，再持锁停止播放并确认 FILE* 已关闭 */
        s_audio_msc_hold.store(true, std::memory_order_release);
        (void)audioplay::audio_out.stop();
        if (audioplay::audio_out.has_open_file()) {
            ESP_LOGW(TAG, "[USB_MSC] 音频文件句柄尚未关闭，复试一次 stop()");
            (void)audioplay::audio_out.stop();
        }
        wp_rx_abort();
        music_sync_ui();
        if (s_tf_cache_total_mb == 0 && sd_card_mounted()) {
            uint64_t tot_kb = 0, free_kb = 0;
            if (sd_card_info(&tot_kb, &free_kb)) {
                s_tf_cache_mounted  = true;
                s_tf_cache_total_mb = (uint32_t)(tot_kb / 1024ULL);
                s_tf_cache_free_mb  = (uint32_t)(free_kb / 1024ULL);
            }
        }

        const esp_err_t err = usb_msc_enter();
        if (err == ESP_OK) {
            s_ui_pages_model.usb_msc_active = true;
            snprintf(s_ui_pages_model.usb_msc_hint, sizeof(s_ui_pages_model.usb_msc_hint),
                     "U盘中:电脑弹出后点此退出");
            ESP_LOGI(TAG, "[USB_MSC] 已进入 U 盘模式");
        } else {
            s_audio_msc_hold.store(false, std::memory_order_release);
            s_ui_pages_model.usb_msc_active = usb_msc_is_active();
            snprintf(s_ui_pages_model.usb_msc_hint, sizeof(s_ui_pages_model.usb_msc_hint),
                     "失败:%s(0x%x)", esp_err_to_name(err), (unsigned)err);
            ESP_LOGE(TAG, "[USB_MSC] 进入失败: %s (0x%x)", esp_err_to_name(err), (unsigned)err);
        }
        ui_pages_render_invalidate();
        return;
    }

    if (usb_msc_is_active()) {
        snprintf(s_ui_pages_model.usb_msc_hint, sizeof(s_ui_pages_model.usb_msc_hint),
                 "正在安全保存并重启...");
        snprintf(s_shell.settings_msg, sizeof(s_shell.settings_msg),
                 "正在安全保存并重启...");
        s_lvgl_dirty = true;
        if (s_lvgl_ready) {
            cpet_ui_refresh(&s_lvgl_model);
            ui_lvgl_port_tick(16);
        }
        (void)usb_msc_exit_and_reboot();
    }
}

/* ── LVGL 8.4 模型同步与交互回调（全部在主循环上下文执行） ── */
static cpet_pet_mood_t lvgl_map_mood(uint8_t face) {
    switch (face) {
        case (uint8_t)Face::SAD:       return CPET_MOOD_CURIOUS;
        case (uint8_t)Face::TIRED:
        case (uint8_t)Face::SLEEP:     return CPET_MOOD_SLEEPY;
        case (uint8_t)Face::ANGRY:     return CPET_MOOD_THINKING;
        case (uint8_t)Face::IDLE:      return CPET_MOOD_LISTENING;
        case (uint8_t)Face::HAPPY:
        default:                       return CPET_MOOD_HAPPY;
    }
}

static const char* lvgl_mood_cn(cpet_pet_mood_t m) {
    switch (m) {
        case CPET_MOOD_LISTENING: return "倾听中";
        case CPET_MOOD_THINKING:  return "思考中";
        case CPET_MOOD_SLEEPY:    return "小憩中";
        case CPET_MOOD_CURIOUS:   return "好奇中";
        case CPET_MOOD_HAPPY:
        default:                  return "心情愉悦";
    }
}

static void lvgl_refresh_ide_hint(void) {
    static EXT_RAM_BSS_ATTR char tmp_prompt[1536];
    const char* target_id = nullptr;
    const char* target_name = nullptr;
    uint32_t target_ver = 0;
    if (s_ide_active_idx < s_lvgl_cached_skill_count) {
        target_id   = s_lvgl_cached_skills[s_ide_active_idx].name;
        target_name = s_lvgl_cached_skills[s_ide_active_idx].name;
        target_ver  = s_skill_versions[s_ide_active_idx];
    }
    (void)shared_mem_build_vibecoding_prompt(&s_memory_store,
                                             target_id, target_name, target_ver,
                                             tmp_prompt, sizeof(tmp_prompt));
    portENTER_CRITICAL(&s_ide_mux);
    utf8_safe_copy(s_shared_prompt_buf, sizeof(s_shared_prompt_buf), tmp_prompt);
    portEXIT_CRITICAL(&s_ide_mux);
    if (target_name && target_name[0]) {
        snprintf(s_ide_memory_hint, sizeof(s_ide_memory_hint),
                 "记忆已同步 %u条 · 编辑 %.20s",
                 (unsigned)s_memory_store.core_count, target_name);
    } else {
        snprintf(s_ide_memory_hint, sizeof(s_ide_memory_hint),
                 "记忆已同步 %u条核心 / %u条日记",
                 (unsigned)s_memory_store.core_count,
                 (unsigned)s_memory_store.journal_count);
    }
}

static void lvgl_refresh_skills_cache(void) {
    static EXT_RAM_BSS_ATTR cpet_ai_skill_t tmp_skills[CPET_AI_MAX_SKILLS];
    static EXT_RAM_BSS_ATTR uint8_t         tmp_vers[CPET_AI_MAX_SKILLS];
    uint8_t tmp_cnt = 0;
    memset(tmp_skills, 0, sizeof(tmp_skills));
    memset(tmp_vers, 0, sizeof(tmp_vers));

    JsonDocument doc;
    const bool listed = program_store.list(doc);
    if (listed) {
        JsonArrayConst arr = doc["apps"].as<JsonArrayConst>();
        if (!arr.isNull()) {
            for (JsonObjectConst a : arr) {
                if (tmp_cnt >= CPET_AI_MAX_SKILLS) break;
                const int active = a["active"] | -1;
                if (active < 0) continue;
                const char* id = a["app_id"] | "";
                if (!id[0]) continue;
                const uint8_t idx = tmp_cnt++;
                cpet_ai_skill_t* sk = &tmp_skills[idx];
                utf8_safe_copy(sk->name, sizeof(sk->name), id);
                tmp_vers[idx] = (uint8_t)(active & 0xFF);
                const char* st = a["status"] | "ready";
                snprintf(sk->summary, sizeof(sk->summary), "版本 v%d · %.16s", active, st);
            }
        } else {
            JsonObjectConst apps = doc["apps"].as<JsonObjectConst>();
            if (!apps.isNull()) {
                for (JsonPairConst kv : apps) {
                    if (tmp_cnt >= CPET_AI_MAX_SKILLS) break;
                    JsonObjectConst a = kv.value().as<JsonObjectConst>();
                    const int active = a["active"] | -1;
                    if (active < 0) continue;
                    const uint8_t idx = tmp_cnt++;
                    cpet_ai_skill_t* sk = &tmp_skills[idx];
                    utf8_safe_copy(sk->name, sizeof(sk->name), kv.key().c_str());
                    tmp_vers[idx] = (uint8_t)(active & 0xFF);
                    const char* st = a["status"] | "ready";
                    snprintf(sk->summary, sizeof(sk->summary), "版本 v%d · %.16s", active, st);
                }
            }
        }
    }

    char pending_id[32] = {0};
    bool has_pending = false;
    portENTER_CRITICAL(&s_ide_mux);
    memcpy(s_lvgl_cached_skills, tmp_skills, sizeof(s_lvgl_cached_skills));
    memcpy(s_skill_versions, tmp_vers, sizeof(s_skill_versions));
    s_lvgl_cached_skill_count = tmp_cnt;
    if (s_ide_pending_select) {
        utf8_safe_copy(pending_id, sizeof(pending_id), s_ide_pending_select_id);
        s_ide_pending_select = false;
        has_pending = true;
    }
    portEXIT_CRITICAL(&s_ide_mux);

    if (has_pending && pending_id[0]) {
        for (uint8_t si = 0; si < s_lvgl_cached_skill_count; ++si) {
            if (strcmp(s_lvgl_cached_skills[si].name, pending_id) == 0) {
                s_ide_active_idx = si;
                break;
            }
        }
    }
    if (s_ide_active_idx != 0xFFu && s_ide_active_idx >= s_lvgl_cached_skill_count) {
        s_ide_active_idx = (s_lvgl_cached_skill_count > 0) ? 0u : 0xFFu;
    }
    lvgl_refresh_ide_hint();
}

static void lvgl_sync_model(uint32_t now_ms) {
    static const char* kWeekNames[7] = {
        "星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"
    };
    const cpet_config_t* cfg = config_store_global();
    const cpet_net_status_t* ns = cpet_net_status_get();

    memset(&s_lvgl_model, 0, sizeof(s_lvgl_model));

    /* 1. 欢迎页 */
    s_lvgl_model.show_welcome = !s_welcome_dismissed;

    /* 2. 顶部状态栏与时间 */
    const lock_time_t* lt = &s_shell.lock.time;
    snprintf(s_lvgl_model.time_str, sizeof(s_lvgl_model.time_str),
             "%02u:%02u", (unsigned)lt->hour, (unsigned)lt->min);
    snprintf(s_lvgl_model.date_str, sizeof(s_lvgl_model.date_str),
             "%02u月%02u日 %s",
             (unsigned)(lt->month ? lt->month : 12u),
             (unsigned)(lt->day ? lt->day : 6u),
             kWeekNames[lt->wday % 7u]);

    uint8_t batt = s_ui_pages_model.battery_pct;
    if (batt > 100u) batt = 100u;
    s_lvgl_model.battery_pct    = batt;
    s_lvgl_model.battery_mv     = (uint16_t)(3500u + (uint16_t)batt * 7u);
    s_lvgl_model.charging       = s_ui_pages_model.charging;
    s_lvgl_model.wifi_connected     = (ns && ns->online != 0);
    s_lvgl_model.wifi_using_default = s_oobe_wifi_default;
    s_lvgl_model.wifi_prov_active   = s_oobe_prov_active;
    utf8_safe_copy(s_lvgl_model.wifi_active_ssid, sizeof(s_lvgl_model.wifi_active_ssid),
                   s_oobe_wifi_ssid[0] ? s_oobe_wifi_ssid : (s_oobe_wifi_default ? "Campus-Open" : ""));
    if (s_lvgl_model.wifi_connected) {
        utf8_safe_copy(s_lvgl_model.wifi_ssid, sizeof(s_lvgl_model.wifi_ssid),
                       s_lvgl_model.wifi_active_ssid);
    }
    utf8_safe_copy(s_lvgl_model.oobe_mac_str, sizeof(s_lvgl_model.oobe_mac_str),
                   (cfg && cfg->pet_id[0]) ? cfg->pet_id : "CP-INIT");
    s_lvgl_model.bt_connected   = (ns && ns->headset != 0) || (s_bt_state == 3u);
    if (s_lvgl_model.bt_connected) {
        utf8_safe_copy(s_lvgl_model.bt_device, sizeof(s_lvgl_model.bt_device),
                       s_bt_dev_name[0] ? s_bt_dev_name : (s_bt_dev_mac[0] ? s_bt_dev_mac : "蓝牙耳机"));
    } else {
        s_lvgl_model.bt_device[0] = '\0';
    }
    utf8_safe_copy(s_lvgl_model.bt_saved_name, sizeof(s_lvgl_model.bt_saved_name), s_bt_saved_name);
    utf8_safe_copy(s_lvgl_model.bt_saved_mac, sizeof(s_lvgl_model.bt_saved_mac), s_bt_saved_mac);
    s_lvgl_model.bt_state = s_lvgl_model.bt_connected ? 3u : s_bt_state;
    s_lvgl_model.bt_chime_enabled = cfg ? cfg->bt_chime_enabled : true;
    s_lvgl_model.bt_scan_count = (s_bt_scan_count <= CPET_BT_MAX_DEVS) ? s_bt_scan_count : CPET_BT_MAX_DEVS;
    for (uint8_t i = 0; i < CPET_BT_MAX_DEVS; ++i) {
        if (i < s_lvgl_model.bt_scan_count) s_lvgl_model.bt_scan_list[i] = s_bt_scan_list[i];
        else memset(&s_lvgl_model.bt_scan_list[i], 0, sizeof(cpet_bt_dev_t));
    }
    utf8_safe_copy(s_lvgl_model.bt_status_text, sizeof(s_lvgl_model.bt_status_text), s_bt_status_text);

    /* 3. 宠物空间（真实接通 6 维情绪引擎、活力值与持久化毛色） */
    if (cyber_pet.emotion_valid()) {
        switch (cyber_pet.emotion_result().mood) {
            case pet::Mood::EXCITED:
            case pet::Mood::CONTENT:   s_lvgl_model.mood = CPET_MOOD_HAPPY;     break;
            case pet::Mood::CURIOUS:   s_lvgl_model.mood = CPET_MOOD_CURIOUS;   break;
            case pet::Mood::TIRED:
            case pet::Mood::GLOOMY:    s_lvgl_model.mood = CPET_MOOD_SLEEPY;    break;
            case pet::Mood::BORED:
            case pet::Mood::IRRITATED: s_lvgl_model.mood = CPET_MOOD_THINKING;  break;
            case pet::Mood::CALM:
            default:                   s_lvgl_model.mood = CPET_MOOD_LISTENING; break;
        }
        snprintf(s_lvgl_model.mood_label, sizeof(s_lvgl_model.mood_label),
                 "心情 %s", cyber_pet.mood_name());
    } else {
        s_lvgl_model.mood = lvgl_map_mood(s_ui_pages_model.face);
        utf8_safe_copy(s_lvgl_model.mood_label, sizeof(s_lvgl_model.mood_label),
                       lvgl_mood_cn(s_lvgl_model.mood));
    }
    s_lvgl_model.pet_palette = (cfg && cfg->pet_pal < 5u) ? cfg->pet_pal : 1u;
    utf8_safe_copy(s_lvgl_model.pet_name, sizeof(s_lvgl_model.pet_name),
                   s_ui_pages_model.pet_name[0] ? s_ui_pages_model.pet_name : "猫");
    uint32_t pet_energy = cyber_pet.stats().energy;
    if (pet_energy > 100u) pet_energy = 100u;
    snprintf(s_lvgl_model.energy_label, sizeof(s_lvgl_model.energy_label),
             "活力 %u%%", (unsigned)pet_energy);
    utf8_safe_copy(s_lvgl_model.pet_bubble, sizeof(s_lvgl_model.pet_bubble),
                   s_ui_pages_model.bubble_text[0]
                       ? s_ui_pages_model.bubble_text
                       : "软乎乎的团子猫正在等你互动~");

    /* 4. 蓝牙音乐播放器 */
    {
        audioplay::AudioOutput::Snapshot msnap;
        audioplay::audio_out.get_snapshot(&msnap);

        s_lvgl_model.music_playing = (msnap.state == audioplay::State::PLAYING ||
                                      msnap.state == audioplay::State::STALLED);
        s_lvgl_model.music_volume  = s_music_vol;

        uint8_t fill = msnap.remote_fill;
        if (fill > 100u) fill = s_ui_pages_model.a2dp_buf_pct;
        if (fill > 100u) fill = 0u;
        s_lvgl_model.music_buffer_pct = fill;

        const bool active_file = (msnap.state == audioplay::State::PLAYING ||
                                  msnap.state == audioplay::State::PAUSED ||
                                  msnap.state == audioplay::State::STALLED ||
                                  msnap.state == audioplay::State::READY);
        s_lvgl_model.music_elapsed_sec = active_file ? (uint16_t)(msnap.played_ms / 1000u) : 0u;

        if (msnap.bitrate_kbps > 0 && s_music_index < s_music_count &&
            s_music_file_sizes[s_music_index] > msnap.skipped_prefix) {
            const uint64_t bits = (uint64_t)(s_music_file_sizes[s_music_index] - msnap.skipped_prefix) * 8ULL;
            const uint64_t bps  = (uint64_t)msnap.bitrate_kbps * 1000ULL;
            const uint32_t est  = (uint32_t)(bits / bps);
            if (est > 0) {
                s_music_cur_total_sec = est;
                if (s_music_mgr_inited && s_music_index < s_music_mgr.track_count) {
                    s_music_mgr.tracks[s_music_index].duration_sec =
                        (uint16_t)(est > 65535u ? 65535u : est);
                }
            }
        }
        s_lvgl_model.music_total_sec = s_music_cur_total_sec;

        if (s_music_mgr_inited) {
            s_lvgl_model.music_order           = (uint8_t)s_music_mgr.order;
            s_lvgl_model.music_playlist_id     = (uint8_t)s_music_mgr.active_playlist;
            utf8_safe_copy(s_lvgl_model.music_playlist_name,
                           sizeof(s_lvgl_model.music_playlist_name),
                           music_playlist_label(&s_music_mgr, s_music_mgr.active_playlist));
            s_lvgl_model.music_total_all_count = s_music_mgr.track_count;
            s_lvgl_model.music_fav_count       = music_mgr_favorite_count(&s_music_mgr);
            s_lvgl_model.music_cur_favorite    =
                (s_music_index < s_music_mgr.track_count) ? s_music_mgr.tracks[s_music_index].favorite : false;

            const uint16_t view_cnt = music_mgr_view_count(&s_music_mgr);
            uint8_t n_tracks = 0;
            for (uint16_t v = 0; v < view_cnt && v < CPET_MUSIC_MAX_TRACKS; ++v) {
                int sidx = music_mgr_view_store_index(&s_music_mgr, v);
                if (sidx < 0 || (uint16_t)sidx >= s_music_mgr.track_count) continue;
                const music_track_meta_t* tm = &s_music_mgr.tracks[sidx];
                utf8_safe_copy(s_lvgl_model.tracks[n_tracks].title,
                               sizeof(s_lvgl_model.tracks[n_tracks].title), tm->title);
                utf8_safe_copy(s_lvgl_model.tracks[n_tracks].artist,
                               sizeof(s_lvgl_model.tracks[n_tracks].artist), tm->artist);
                s_lvgl_model.tracks[n_tracks].duration_sec = tm->duration_sec;
                s_lvgl_model.tracks[n_tracks].favorite     = tm->favorite;
                ++n_tracks;
            }
            s_lvgl_model.music_track_count = n_tracks;
            int cur_v = (s_music_count > 0) ? music_mgr_view_index_of_store(&s_music_mgr, s_music_index) : -1;
            s_lvgl_model.music_track_idx = (cur_v >= 0 && cur_v < n_tracks) ? (uint8_t)cur_v : 0xFFu;
        } else {
            s_lvgl_model.music_order           = 0;
            s_lvgl_model.music_playlist_id     = 0;
            utf8_safe_copy(s_lvgl_model.music_playlist_name, sizeof(s_lvgl_model.music_playlist_name), "全部歌曲");
            s_lvgl_model.music_total_all_count = s_music_count;
            s_lvgl_model.music_fav_count       = 0;
            s_lvgl_model.music_cur_favorite    = false;
            uint8_t n_tracks = 0;
            for (uint16_t i = 0; i < s_music_count && i < CPET_MUSIC_MAX_TRACKS; ++i) {
                char clean_title[48];
                music_strip_ext(s_music_tracks[i].name, clean_title, sizeof(clean_title));
                utf8_safe_copy(s_lvgl_model.tracks[i].title, sizeof(s_lvgl_model.tracks[i].title),
                               clean_title[0] ? clean_title : s_music_tracks[i].name);
                utf8_safe_copy(s_lvgl_model.tracks[i].artist, sizeof(s_lvgl_model.tracks[i].artist),
                               "TF 卡本地 MP3");
                s_lvgl_model.tracks[i].duration_sec = 0;
                s_lvgl_model.tracks[i].favorite     = false;
                ++n_tracks;
            }
            s_lvgl_model.music_track_count = n_tracks;
            s_lvgl_model.music_track_idx   = (s_music_index < n_tracks) ? (uint8_t)s_music_index : 0xFFu;
        }

        s_lvgl_model.music_has_lrc = s_lrc_doc.loaded && (s_lrc_doc.line_count > 0);
        if (s_lvgl_model.music_has_lrc) {
            if ((uint32_t)(now_ms - s_music_lrc_sync_ms) >= 150u || s_lvgl_dirty) {
                s_music_lrc_sync_ms = now_ms;
                lrc_get_window(&s_lrc_doc, msnap.played_ms, &s_lrc_win);
                for (int k = 0; k < LRC_WINDOW_LINES; ++k) {
                    s_lvgl_model.music_lrc_valid[k] = s_lrc_win.valid[k];
                    if (s_lrc_win.valid[k] && s_lrc_win.lines[k]) {
                        utf8_safe_copy(s_lvgl_model.music_lrc_lines[k],
                                       sizeof(s_lvgl_model.music_lrc_lines[k]),
                                       s_lrc_win.lines[k]);
                    } else {
                        s_lvgl_model.music_lrc_lines[k][0] = '\0';
                    }
                }
            }
        } else {
            for (int k = 0; k < 5; ++k) {
                s_lvgl_model.music_lrc_valid[k] = false;
                s_lvgl_model.music_lrc_lines[k][0] = '\0';
            }
        }
    }

    /* 5. AI 对话与自编程实验室 */
    s_lvgl_model.ai_online = s_lvgl_model.wifi_connected && ai_engine.has_api_key();
    utf8_safe_copy(s_lvgl_model.ai_model, sizeof(s_lvgl_model.ai_model), ai_engine.model());
    const char* last_u = nullptr;
    const char* last_a = nullptr;
    for (size_t i = 0; i < s_ui_pages_model.chat_count; ++i) {
        if (s_ui_pages_model.chat[i].is_user) last_u = s_ui_pages_model.chat[i].text;
        else last_a = s_ui_pages_model.chat[i].text;
    }
    utf8_safe_copy(s_lvgl_model.ai_user_msg, sizeof(s_lvgl_model.ai_user_msg),
                   (last_u && last_u[0]) ? last_u : "点击或通过串口/语音发起 AI 对话");
    utf8_safe_copy(s_lvgl_model.ai_reply_msg, sizeof(s_lvgl_model.ai_reply_msg),
                   (last_a && last_a[0])
                       ? last_a
                       : (s_ui_pages_model.bubble_text[0] ? s_ui_pages_model.bubble_text : "本地沙箱与规则引擎待命"));
    s_lvgl_model.voice_listening = s_asr_hold_active;
    voice_get_subtitle(s_lvgl_model.voice_subtitle, sizeof(s_lvgl_model.voice_subtitle));
    bool need_skill_refresh = false;
    portENTER_CRITICAL(&s_ide_mux);
    if (s_lvgl_skills_dirty || s_ide_pending_select) {
        s_lvgl_skills_dirty = false;
        need_skill_refresh = true;
    }
    portEXIT_CRITICAL(&s_ide_mux);
    if (need_skill_refresh) {
        lvgl_refresh_skills_cache();
    }
    const bool fg_running = program_store.running();
    const char* fg_app = fg_running ? program_store.running_app() : "";
    s_lvgl_model.skill_count = s_lvgl_cached_skill_count;
    for (uint8_t i = 0; i < s_lvgl_cached_skill_count && i < CPET_AI_MAX_SKILLS; ++i) {
        s_lvgl_model.skills[i] = s_lvgl_cached_skills[i];
        s_lvgl_model.skills[i].running = (fg_running && fg_app && fg_app[0] &&
                                          strcmp(fg_app, s_lvgl_cached_skills[i].name) == 0);
    }

    /* 5b. OS 2.0 陪伴对话流 + VibeCoding IDE 会话 + 共享记忆状态 */
    s_lvgl_model.memory_synced = (s_memory_store.core_count > 0 ||
                                  s_memory_store.journal_count > 0 ||
                                  s_memory_store.recent_count > 0);
    portENTER_CRITICAL(&s_chat_model_mux);
    const size_t chat_n = (s_ui_pages_model.chat_count <= CPET_CHAT_MAX_MSGS)
                              ? s_ui_pages_model.chat_count
                              : (size_t)CPET_CHAT_MAX_MSGS;
    const size_t chat_off = (s_ui_pages_model.chat_count > chat_n)
                                ? (s_ui_pages_model.chat_count - chat_n)
                                : 0u;
    s_lvgl_model.companion_msg_count = (uint8_t)chat_n;
    for (size_t i = 0; i < chat_n; ++i) {
        s_lvgl_model.companion_msgs[i].is_user = s_ui_pages_model.chat[chat_off + i].is_user;
        utf8_safe_copy(s_lvgl_model.companion_msgs[i].text,
                       sizeof(s_lvgl_model.companion_msgs[i].text),
                       s_ui_pages_model.chat[chat_off + i].text);
    }
    portEXIT_CRITICAL(&s_chat_model_mux);

    s_lvgl_model.ide_session_count = s_lvgl_model.skill_count;
    for (uint8_t i = 0; i < s_lvgl_model.ide_session_count && i < CPET_AI_MAX_SKILLS; ++i) {
        cpet_ide_session_t* ses = &s_lvgl_model.ide_sessions[i];
        utf8_safe_copy(ses->app_name, sizeof(ses->app_name), s_lvgl_model.skills[i].name);
        ses->version = s_skill_versions[i];
        ses->running = s_lvgl_model.skills[i].running;
        utf8_safe_copy(ses->summary, sizeof(ses->summary), s_lvgl_model.skills[i].summary);
        snprintf(ses->updated_at, sizeof(ses->updated_at), "v%u", (unsigned)ses->version);
    }
    s_lvgl_model.ide_active_idx = (s_ide_active_idx < s_lvgl_model.ide_session_count)
                                      ? s_ide_active_idx : 0xFFu;
    s_lvgl_model.ide_debug_view = s_ide_debug_view;
    utf8_safe_copy(s_lvgl_model.ide_build_status, sizeof(s_lvgl_model.ide_build_status),
                   s_ide_build_status);
    utf8_safe_copy(s_lvgl_model.ide_memory_hint, sizeof(s_lvgl_model.ide_memory_hint),
                   s_ide_memory_hint);
    {
        const char* chan_key = (s_lvgl_model.ide_active_idx < s_lvgl_cached_skill_count)
                                   ? s_lvgl_cached_skills[s_lvgl_model.ide_active_idx].name
                                   : "__new__";
        ide_chan_snapshot(chan_key, s_lvgl_model.ide_debug_msgs,
                          &s_lvgl_model.ide_debug_count, &s_lvgl_model.ide_debug_seq);
    }

    /* 6. 设置中心 */
    s_lvgl_model.lock_enabled   = cfg ? cfg->lock_enabled : false;
    s_lvgl_model.pin_configured = pin_lock_is_enabled(&s_shell.pin);
    s_lvgl_model.pin_length     = s_pin_target_len;
    if (!cfg || cfg->screen_off_sec == 0) {
        snprintf(s_lvgl_model.screen_off_label, sizeof(s_lvgl_model.screen_off_label), "关闭");
    } else if (cfg->screen_off_sec >= 60u && (cfg->screen_off_sec % 60u) == 0) {
        snprintf(s_lvgl_model.screen_off_label, sizeof(s_lvgl_model.screen_off_label),
                 "%u 分钟", (unsigned)(cfg->screen_off_sec / 60u));
    } else {
        snprintf(s_lvgl_model.screen_off_label, sizeof(s_lvgl_model.screen_off_label),
                 "%u 秒", (unsigned)cfg->screen_off_sec);
    }
    snprintf(s_lvgl_model.aod_dur_label, sizeof(s_lvgl_model.aod_dur_label),
             "%u 秒", (unsigned)(cfg ? cfg->aod_timeout_sec : 8u));
    s_lvgl_model.wallpaper_idx = cfg ? cfg->wallpaper_id : 0u;
    utf8_safe_copy(s_lvgl_model.wallpaper_name, sizeof(s_lvgl_model.wallpaper_name),
                   wallpaper_name(s_lvgl_model.wallpaper_idx));
    s_lvgl_model.desktop_wallpaper_idx = s_wp_prefs.desktop_builtin_id;
    s_lvgl_model.lock_wallpaper_idx    = s_wp_prefs.lock_builtin_id;
    s_lvgl_model.wallpaper_dual_set    =
        (s_wp_prefs.desktop_builtin_id == s_wp_prefs.lock_builtin_id &&
         strcmp(s_wp_prefs.desktop_custom_path, s_wp_prefs.lock_custom_path) == 0);
    s_lvgl_model.wallpaper_picker_sel  = s_lvgl_model.desktop_wallpaper_idx;
    utf8_safe_copy(s_lvgl_model.ap_ssid, sizeof(s_lvgl_model.ap_ssid), "CyberPet-Setup");
    s_lvgl_model.ai_perm_mode = (cfg && cfg->ai_perm_mode <= 2u) ? cfg->ai_perm_mode : 1u;
    s_lvgl_model.wifi_scanning = s_wifi_scanning;
    s_lvgl_model.wifi_scan_count = (s_wifi_scan_count <= CPET_WIFI_MAX_APS) ? s_wifi_scan_count : CPET_WIFI_MAX_APS;
    for (uint8_t i = 0; i < CPET_WIFI_MAX_APS; ++i) {
        if (i < s_lvgl_model.wifi_scan_count) s_lvgl_model.wifi_scan_list[i] = s_wifi_scan_list[i];
        else memset(&s_lvgl_model.wifi_scan_list[i], 0, sizeof(cpet_wifi_ap_t));
    }
    utf8_safe_copy(s_lvgl_model.wifi_status_text, sizeof(s_lvgl_model.wifi_status_text), s_wifi_status_text);

    /* 7. 设备状态页（TF 容量每 5s 刷新一次，避免高频 VFS 访问） */
    utf8_safe_copy(s_lvgl_model.fw_version, sizeof(s_lvgl_model.fw_version), "v" CPET_VERSION_STRING);
    utf8_safe_copy(s_lvgl_model.arch_name, sizeof(s_lvgl_model.arch_name), "ESP32-S3 + ESP32-PICO");
    utf8_safe_copy(s_lvgl_model.device_id, sizeof(s_lvgl_model.device_id),
                   (cfg && cfg->pet_id[0]) ? cfg->pet_id : "CP-INIT");
    const bool msc_on = usb_msc_is_active();
    if (!msc_on && (s_tf_cache_ms == 0 || (now_ms - s_tf_cache_ms) >= 5000u)) {
        s_tf_cache_ms = now_ms ? now_ms : 1u;
        s_tf_cache_mounted = sd_card_mounted();
        if (s_tf_cache_mounted) {
            uint64_t tot_kb = 0, free_kb = 0;
            if (sd_card_info(&tot_kb, &free_kb)) {
                s_tf_cache_total_mb = (uint32_t)(tot_kb / 1024ULL);
                s_tf_cache_free_mb  = (uint32_t)(free_kb / 1024ULL);
            }
        } else {
            s_tf_cache_total_mb = 0;
            s_tf_cache_free_mb  = 0;
        }
    }
    s_lvgl_model.tf_mounted  = s_tf_cache_mounted;
    s_lvgl_model.tf_free_mb  = s_tf_cache_free_mb;
    s_lvgl_model.tf_total_mb = s_tf_cache_total_mb;
    utf8_safe_copy(s_lvgl_model.sensor_status, sizeof(s_lvgl_model.sensor_status), "未装配");

    /* 8. 四态锁屏与 USB-MSC 全屏浮层 */
    s_lvgl_model.pin_setup_step = 0;
    if (msc_on) {
        s_lvgl_model.overlay = CPET_OVERLAY_USB_MSC;
    } else if (s_shell.pin_setup_step != 0) {
        s_lvgl_model.overlay            = CPET_OVERLAY_PIN_ENTRY;
        s_lvgl_model.pin_length         = PIN_LOCK_MAX_LEN;
        s_lvgl_model.pin_setup_step     = s_shell.pin_setup_step;
        s_lvgl_model.pin_entered_digits = s_shell.pin_setup_len;
        s_lvgl_model.pin_error_hint     = (s_shell.pin_setup_msg[0] != '\0');
    } else if (lock_screen_is_locked(&s_shell.lock)) {
        switch (lock_screen_state(&s_shell.lock)) {
            case LOCK_SCREEN_OFF:
            case LOCK_AOD_CLOCK:
                s_lvgl_model.overlay = CPET_OVERLAY_AOD_CLOCK;
                break;
            case LOCK_WALLPAPER:
                s_lvgl_model.overlay = CPET_OVERLAY_LOCK_WALLPAPER;
                break;
            case LOCK_PIN_ENTRY:
                s_lvgl_model.overlay            = CPET_OVERLAY_PIN_ENTRY;
                s_lvgl_model.pin_length         = s_pin_target_len;
                s_lvgl_model.pin_entered_digits = s_shell.lock.pin_len;
                s_lvgl_model.pin_error_hint     = (s_shell.lock.status_msg[0] != '\0');
                break;
            default:
                s_lvgl_model.overlay = CPET_OVERLAY_NONE;
                break;
        }
    } else {
        s_lvgl_model.overlay = CPET_OVERLAY_NONE;
    }

    if (fg_running && fg_app && fg_app[0]) {
        snprintf(s_lvgl_model.lock_notif, sizeof(s_lvgl_model.lock_notif),
                 "运行中 · %.28s", fg_app);
    } else if (s_ui_pages_model.music_playing && !s_ui_pages_model.music_paused &&
               s_music_count > 0 && s_music_index < s_music_count) {
        utf8_safe_copy(s_lvgl_model.lock_notif, sizeof(s_lvgl_model.lock_notif),
                       s_music_tracks[s_music_index].name);
    } else if (s_ui_pages_model.usb_msc_hint[0]) {
        utf8_safe_copy(s_lvgl_model.lock_notif, sizeof(s_lvgl_model.lock_notif),
                       s_ui_pages_model.usb_msc_hint);
    } else {
        s_lvgl_model.lock_notif[0] = '\0';
    }

    /* 9. 寻伴雷达状态快照 */
    lvgl_refresh_radar_cache(now_ms);
    s_lvgl_model.radar = s_radar_cached_state;
}

static void oobe_poll_pico_creds(uint32_t now_ms, bool force) {
    if (s_pico_prog_active || !hspi_master_ready()) return;
    if (!force && s_oobe_creds_ms != 0u && (now_ms - s_oobe_creds_ms) < 4000u) return;
    s_oobe_creds_ms = now_ms ? now_ms : 1u;

    static EXT_RAM_BSS_ATTR uint8_t cbuf[512];
    hspi_cmd_header_t hdr = {};
    size_t n = 0;
    if (hspi_transact(HSPI_CMD_READ_RADAR, 0, nullptr, 0, &hdr, cbuf, sizeof(cbuf) - 1, &n) != ESP_OK || n == 0) {
        return;
    }
    cbuf[n] = '\0';
    const char* js = (const char*)cbuf;

    const char* p_ssid = strstr(js, "\"ssid\":\"");
    if (p_ssid) {
        p_ssid += 8;
        const char* end = strchr(p_ssid, '"');
        if (end && end >= p_ssid) {
            size_t len = (size_t)(end - p_ssid);
            if (len >= sizeof(s_oobe_wifi_ssid)) len = sizeof(s_oobe_wifi_ssid) - 1;
            memcpy(s_oobe_wifi_ssid, p_ssid, len);
            s_oobe_wifi_ssid[len] = '\0';
        }
    }
    const char* p_def = strstr(js, "\"wifi_default\":");
    if (p_def) s_oobe_wifi_default = (atoi(p_def + 15) != 0);
    const char* p_prov = strstr(js, "\"prov\":");
    if (p_prov) s_oobe_prov_active = (atoi(p_prov + 7) != 0);
    s_lvgl_dirty = true;
}

static void oobe_finish_and_enter(bool ensure_campus_atv) {
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    lock_screen_note_activity(&s_shell.lock, now_ms);

    if (ensure_campus_atv && (!s_oobe_wifi_ssid[0] || s_oobe_wifi_default) && hspi_master_ready()) {
        (void)hspi_write_cfg_json("{\"wifi_default\":1}");
    }

    cpet_config_t* cfg = config_store_global();
    if (cfg && !cfg->first_meet_done) {
        cfg->first_meet_done = true;
        nvs_save_cfg_json(cfg);
    }
    s_welcome_dismissed = true;
    s_lvgl_model.show_welcome = false;
    cpet_ui_set_page(CPET_PAGE_HOME, false);
    s_lvgl_dirty = true;
}

static void oobe_restart_flow(bool reset_nvs) {
    cpet_config_t* cfg = config_store_global();
    if (cfg) {
        cfg->first_meet_done = false;
        if (reset_nvs) {
            nvs_save_cfg_json(cfg);
        }
    }
    s_welcome_dismissed = false;
    s_oobe_pin_pending = false;
    s_oobe_pin_campus = false;
    s_oobe_creds_ms = 0;
    s_lvgl_model.show_welcome = true;
    s_lvgl_dirty = true;
    cpet_ui_replay_oobe();
}

static void lvgl_cb_welcome_enter(void* user_data) {
    (void)user_data;
    oobe_finish_and_enter(false);
}

static void lvgl_cb_welcome_use_campus(void* user_data) {
    (void)user_data;
    oobe_finish_and_enter(true);
}

static void lvgl_cb_setting_config_pin(void* user_data);

static void lvgl_cb_welcome_config_pin(bool ensure_campus_atv, void* user_data) {
    (void)user_data;
    s_oobe_pin_pending = true;
    s_oobe_pin_campus = ensure_campus_atv;
    lvgl_cb_setting_config_pin(nullptr);
}

static void lvgl_cb_welcome_start_prov(void* user_data) {
    (void)user_data;
    if (hspi_master_ready()) {
        (void)hspi_write_cfg_json("{\"prov\":1}");
    }
    s_oobe_prov_active = true;
    s_oobe_creds_ms = 0;
    s_lvgl_dirty = true;
}

static void lvgl_cb_welcome_restore_default(void* user_data) {
    (void)user_data;
    if (hspi_master_ready()) {
        (void)hspi_write_cfg_json("{\"wifi_default\":1}");
    }
    s_oobe_prov_active = false;
    s_oobe_wifi_default = true;
    utf8_safe_copy(s_oobe_wifi_ssid, sizeof(s_oobe_wifi_ssid), "Campus-Open");
    s_oobe_creds_ms = 0;
    s_lvgl_dirty = true;
}

static void bt_parse_status_json(const char* json) {
    if (!json || json[0] != '{') return;
    JsonDocument doc;
    if (deserializeJson(doc, json) != DeserializationError::Ok) return;

    s_bt_state = doc["st"] | (uint8_t)0u;
    const char* nm = doc["name"] | "";
    const char* mc = doc["mac"] | "";
    const char* snm = doc["saved_name"] | "";
    const char* smc = doc["saved_mac"] | "";
    utf8_safe_copy(s_bt_dev_name, sizeof(s_bt_dev_name), nm);
    utf8_safe_copy(s_bt_dev_mac, sizeof(s_bt_dev_mac), mc);
    if (smc[0]) {
        utf8_safe_copy(s_bt_saved_mac, sizeof(s_bt_saved_mac), smc);
        if (snm[0]) utf8_safe_copy(s_bt_saved_name, sizeof(s_bt_saved_name), snm);
    } else if (s_bt_state == 3u && mc[0]) {
        utf8_safe_copy(s_bt_saved_mac, sizeof(s_bt_saved_mac), mc);
        if (nm[0]) utf8_safe_copy(s_bt_saved_name, sizeof(s_bt_saved_name), nm);
    }

    uint8_t cnt = 0;
    JsonArrayConst arr = doc["list"].as<JsonArrayConst>();
    if (!arr.isNull()) {
        for (JsonObjectConst item : arr) {
            if (cnt >= CPET_BT_MAX_DEVS) break;
            utf8_safe_copy(s_bt_scan_list[cnt].bda, sizeof(s_bt_scan_list[cnt].bda), item["mac"] | "");
            utf8_safe_copy(s_bt_scan_list[cnt].name, sizeof(s_bt_scan_list[cnt].name), item["name"] | "");
            s_bt_scan_list[cnt].rssi = (int8_t)(item["rssi"] | -70);
            if (s_bt_scan_list[cnt].bda[0]) ++cnt;
        }
    }
    s_bt_scan_count = cnt;

    if (s_bt_state == 3u) {
        snprintf(s_bt_status_text, sizeof(s_bt_status_text), "%s",
                 s_bt_dev_name[0] ? s_bt_dev_name : (s_bt_dev_mac[0] ? s_bt_dev_mac : "已连接"));
    } else if (s_bt_state == 2u) {
        snprintf(s_bt_status_text, sizeof(s_bt_status_text), "正在连接 %s",
                 s_bt_dev_name[0] ? s_bt_dev_name : (s_bt_dev_mac[0] ? s_bt_dev_mac : "耳机..."));
    } else if (s_bt_state == 1u) {
        snprintf(s_bt_status_text, sizeof(s_bt_status_text), "扫描中 (发现 %u 台)", (unsigned)cnt);
    } else if (cnt > 0) {
        snprintf(s_bt_status_text, sizeof(s_bt_status_text), "发现 %u 台耳机，点选配对", (unsigned)cnt);
    } else {
        snprintf(s_bt_status_text, sizeof(s_bt_status_text), "未连接耳机");
    }
    s_lvgl_dirty = true;
}

static void bt_poll_status_now(uint32_t now_ms, bool force) {
    if (s_pico_prog_active || !hspi_master_ready()) return;
    if (!s_bt_chime_synced) {
        const cpet_config_t* cfg = config_store_global();
        uint8_t en = (cfg && !cfg->bt_chime_enabled) ? 0u : 1u;
        if (hspi_bt_ctrl(HSPI_BT_OP_CHIME_SET, &en, 1, s_bt_json_buf, sizeof(s_bt_json_buf)) == ESP_OK) {
            s_bt_chime_synced = true;
            bt_parse_status_json(s_bt_json_buf);
            s_bt_poll_ms = now_ms ? now_ms : 1u;
            return;
        }
    }
    if (s_bt_force_poll) {
        s_bt_force_poll = false;
        force = true;
    }
    const uint32_t interval =
        (s_bt_state == 2u) ? 500u :
        ((s_bt_state == 1u || s_shell.page == UI_PAGE_SETTINGS || s_shell.page == UI_PAGE_MUSIC)
            ? 1000u : 5000u);
    if (!force && s_bt_poll_ms != 0 && (now_ms - s_bt_poll_ms) < interval) return;
    s_bt_poll_ms = now_ms ? now_ms : 1u;
    if (hspi_bt_ctrl(HSPI_BT_OP_STATUS, nullptr, 0, s_bt_json_buf, sizeof(s_bt_json_buf)) == ESP_OK) {
        bt_parse_status_json(s_bt_json_buf);
    }
}

static void lvgl_cb_setting_replay_oobe(void* user_data) {
    (void)user_data;
    oobe_restart_flow(true);
}

static void lvgl_cb_setting_bt_scan(void* user_data) {
    (void)user_data;
    if (s_pico_prog_active || !hspi_master_ready()) return;
    s_bt_state = 1u;
    snprintf(s_bt_status_text, sizeof(s_bt_status_text), "正在扫描蓝牙耳机...");
    s_lvgl_dirty = true;
    if (hspi_bt_ctrl(HSPI_BT_OP_SCAN, nullptr, 0, s_bt_json_buf, sizeof(s_bt_json_buf)) == ESP_OK) {
        bt_parse_status_json(s_bt_json_buf);
    }
}

static void lvgl_cb_setting_bt_connect(const char* bda, void* user_data) {
    (void)user_data;
    if (!bda || !bda[0] || s_pico_prog_active || !hspi_master_ready()) return;
    s_bt_state = 2u;
    utf8_safe_copy(s_bt_dev_mac, sizeof(s_bt_dev_mac), bda);
    snprintf(s_bt_status_text, sizeof(s_bt_status_text), "正在连接 %s...", bda);
    s_lvgl_dirty = true;
    if (hspi_bt_ctrl(HSPI_BT_OP_CONNECT, (const uint8_t*)bda, strlen(bda),
                     s_bt_json_buf, sizeof(s_bt_json_buf)) == ESP_OK) {
        bt_parse_status_json(s_bt_json_buf);
    }
}

static void lvgl_cb_setting_bt_disconnect(void* user_data) {
    (void)user_data;
    if (s_pico_prog_active || !hspi_master_ready()) return;
    if (hspi_bt_ctrl(HSPI_BT_OP_DISCONNECT, nullptr, 0, s_bt_json_buf, sizeof(s_bt_json_buf)) == ESP_OK) {
        bt_parse_status_json(s_bt_json_buf);
    }
}

static void lvgl_cb_setting_bt_toggle_chime(bool enabled, void* user_data) {
    (void)user_data;
    cpet_config_t* cfg = config_store_global();
    if (cfg) {
        cfg->bt_chime_enabled = enabled;
        s_shell.cfg_dirty = true;
    }
    if (!s_pico_prog_active && hspi_master_ready()) {
        uint8_t en = enabled ? 1u : 0u;
        if (hspi_bt_ctrl(HSPI_BT_OP_CHIME_SET, &en, 1, s_bt_json_buf, sizeof(s_bt_json_buf)) == ESP_OK) {
            s_bt_chime_synced = true;
            bt_parse_status_json(s_bt_json_buf);
        }
    }
    s_lvgl_dirty = true;
}

static void lvgl_cb_setting_bt_test_chime(void* user_data) {
    (void)user_data;
    if (s_pico_prog_active || !hspi_master_ready()) return;
    if (hspi_bt_ctrl(HSPI_BT_OP_TEST_CHIME, nullptr, 0, s_bt_json_buf, sizeof(s_bt_json_buf)) == ESP_OK) {
        bt_parse_status_json(s_bt_json_buf);
    }
}

static void lvgl_cb_page_changed(cpet_page_id_t page, void* user_data) {
    (void)user_data;
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    lock_screen_note_activity(&s_shell.lock, now_ms);
    switch (page) {
        case CPET_PAGE_HOME:     s_shell.page = UI_PAGE_DESKTOP;  break;
        case CPET_PAGE_MUSIC:    s_shell.page = UI_PAGE_MUSIC;    s_bt_force_poll = true; break;
        case CPET_PAGE_AI_LAB:   s_shell.page = UI_PAGE_CHAT;     break;
        case CPET_PAGE_SETTINGS: s_shell.page = UI_PAGE_SETTINGS; s_bt_force_poll = true; break;
        case CPET_PAGE_STATUS:   s_shell.page = UI_PAGE_DREAMS;   break;
        default: break;
    }
}

static void lvgl_cb_music_toggle(void* user_data) {
    (void)user_data;
    on_ui_music_action(UI_MUSIC_ACT_PLAY_PAUSE, 0, nullptr);
    s_lvgl_dirty = true;
}

static void lvgl_cb_music_prev(void* user_data) {
    (void)user_data;
    on_ui_music_action(UI_MUSIC_ACT_PREV, 0, nullptr);
    s_lvgl_dirty = true;
}

static void lvgl_cb_music_next(void* user_data) {
    (void)user_data;
    on_ui_music_action(UI_MUSIC_ACT_NEXT, 0, nullptr);
    s_lvgl_dirty = true;
}

static void lvgl_cb_music_select(uint8_t idx, void* user_data) {
    (void)user_data;
    if (s_music_count == 0) music_rescan();
    int target = s_music_mgr_inited ? music_mgr_select_view_index(&s_music_mgr, idx) : (int)idx;
    if (target >= 0 && (uint16_t)target < s_music_count) {
        on_ui_music_action(UI_MUSIC_ACT_PLAY_INDEX, (uint16_t)target, nullptr);
    }
    s_lvgl_dirty = true;
}

static void lvgl_cb_music_vol_delta(int8_t delta, void* user_data) {
    (void)user_data;
    if (delta > 0) on_ui_music_action(UI_MUSIC_ACT_VOL_UP, 0, nullptr);
    else if (delta < 0) on_ui_music_action(UI_MUSIC_ACT_VOL_DOWN, 0, nullptr);
    s_lvgl_dirty = true;
}

static void lvgl_cb_music_cycle_order(void* user_data) {
    (void)user_data;
    if (!s_music_mgr_inited) music_rescan();
    if (s_music_mgr_inited) {
        music_play_order_t ord = music_mgr_cycle_order(&s_music_mgr);
        music_save_prefs();
        ESP_LOGI(TAG, "[Music] 播放顺序切换: %s", music_play_order_label(ord));
    }
    s_lvgl_dirty = true;
}

static void lvgl_cb_music_select_playlist(uint8_t playlist_id, void* user_data) {
    (void)user_data;
    if (!s_music_mgr_inited) music_rescan();
    if (s_music_mgr_inited) {
        music_mgr_set_playlist(&s_music_mgr, (music_playlist_id_t)playlist_id);
        music_save_prefs();
        ESP_LOGI(TAG, "[Music] 切换歌单: %s (%u 首)",
                 music_playlist_label(&s_music_mgr, (music_playlist_id_t)playlist_id),
                 (unsigned)music_mgr_view_count(&s_music_mgr));
    }
    s_lvgl_dirty = true;
}

static void lvgl_cb_music_toggle_favorite(uint8_t view_idx, void* user_data) {
    (void)user_data;
    if (!s_music_mgr_inited) music_rescan();
    if (s_music_mgr_inited && s_music_count > 0) {
        int store_idx = -1;
        if (view_idx == 0xFFu) {
            store_idx = (s_music_index < s_music_mgr.track_count) ? (int)s_music_index : -1;
        } else {
            store_idx = music_mgr_view_store_index(&s_music_mgr, view_idx);
        }
        if (store_idx >= 0) {
            bool now_fav = music_mgr_toggle_favorite(&s_music_mgr, (uint16_t)store_idx);
            music_save_prefs();
            ESP_LOGI(TAG, "[Music] %s: %s", now_fav ? "已收藏" : "取消收藏",
                     s_music_mgr.tracks[store_idx].filename);
        }
    }
    s_lvgl_dirty = true;
}

static void lvgl_cb_ai_run_skill(uint8_t skill_idx, void* user_data) {
    (void)user_data;
    if (skill_idx >= s_lvgl_cached_skill_count) return;
    const char* app_id = s_lvgl_cached_skills[skill_idx].name;
    if (!app_id[0]) return;
    if (program_store.running()) {
        const char* cur = program_store.running_app();
        const bool same = (cur && strcmp(cur, app_id) == 0);
        program_store.abort_run();
        app_scheduler_stop_fg(&s_sched);
        s_ui_pages_model.fg_skill_id[0] = '\0';
        portENTER_CRITICAL(&s_stage_mux);
        stage_reset_locked(false, nullptr);
        portEXIT_CRITICAL(&s_stage_mux);
        if (same) {
            s_lvgl_dirty = true;
            return;
        }
    }
    if (program_store.launch(app_id, *cpet_hal(), nullptr)) {
        (void)app_scheduler_start_fg(&s_sched, app_id);
        utf8_safe_copy(s_ui_pages_model.fg_skill_id, sizeof(s_ui_pages_model.fg_skill_id), app_id);
        portENTER_CRITICAL(&s_stage_mux);
        stage_reset_locked(true, app_id);
        portEXIT_CRITICAL(&s_stage_mux);
    }
    ide_mark_skills_dirty();
    s_lvgl_dirty = true;
}

static void lvgl_cb_setting_toggle_lock(bool enabled, void* user_data) {
    (void)user_data;
    cpet_config_t* cfg = config_store_global();
    if (!cfg) return;
    cfg->lock_enabled = enabled;
    s_shell.cfg_dirty = true;
    s_lvgl_dirty = true;
}

static void lvgl_cb_setting_config_pin(void* user_data) {
    (void)user_data;
    memset(s_shell.pin_setup_first, 0, sizeof(s_shell.pin_setup_first));
    memset(s_shell.pin_setup_buf, 0, sizeof(s_shell.pin_setup_buf));
    s_shell.pin_setup_len = 0;
    s_shell.pin_setup_msg[0] = '\0';
    s_shell.pin_setup_step = 1;
    s_lvgl_dirty = true;
}

static void lvgl_cb_setting_cycle_screen_off(void* user_data) {
    (void)user_data;
    cpet_config_t* cfg = config_store_global();
    if (!cfg) return;
    switch (cfg->screen_off_sec) {
        case 0:   cfg->screen_off_sec = 15;  break;
        case 15:  cfg->screen_off_sec = 30;  break;
        case 30:  cfg->screen_off_sec = 60;  break;
        case 60:  cfg->screen_off_sec = 120; break;
        default:  cfg->screen_off_sec = 0;   break;
    }
    s_shell.cfg_dirty = true;
    s_lvgl_dirty = true;
}

static void lvgl_cb_setting_cycle_aod(void* user_data) {
    (void)user_data;
    cpet_config_t* cfg = config_store_global();
    if (!cfg) return;
    switch (cfg->aod_timeout_sec) {
        case 5:  cfg->aod_timeout_sec = 8;  break;
        case 8:  cfg->aod_timeout_sec = 15; break;
        case 15: cfg->aod_timeout_sec = 30; break;
        default: cfg->aod_timeout_sec = 5;  break;
    }
    s_shell.cfg_dirty = true;
    s_lvgl_dirty = true;
}

static void lvgl_cb_setting_cycle_wallpaper(void* user_data) {
    (void)user_data;
    cpet_config_t* cfg = config_store_global();
    if (!cfg) return;
    cfg->wallpaper_id = (uint8_t)((cfg->wallpaper_id + 1u) % WP_COUNT);
    s_shell.cfg_dirty = true;
    s_lvgl_dirty = true;
}

static void lvgl_cb_setting_lock_now(void* user_data) {
    (void)user_data;
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    lock_screen_lock_now(&s_shell.lock, now_ms);
    s_lvgl_dirty = true;
}

static void lvgl_cb_setting_enter_usb_msc(void* user_data) {
    (void)user_data;
    on_ui_usb_msc_toggle(true, nullptr);
    s_lvgl_dirty = true;
}

static uint8_t wifi_priority_for_ssid(const char* ssid) {
    if (!ssid || !ssid[0]) return 2;
    if (strcmp(ssid, "Campus-Open") == 0) return 0;
    if (strstr(ssid, "Xiaomi") != nullptr ||
        strstr(ssid, "iPhone") != nullptr ||
        strstr(ssid, "热点") != nullptr) {
        return 1;
    }
    return 2;
}

static bool wifi_connect_with_cfg(const char* ssid, const char* pass, char* out_msg, size_t cap) {
    if (out_msg && cap) out_msg[0] = '\0';
    if (!ssid || !ssid[0]) {
        if (out_msg && cap) snprintf(out_msg, cap, "Wi-Fi 名称不能为空");
        return false;
    }
    if (s_pico_prog_active || !hspi_master_ready()) {
        snprintf(s_wifi_status_text, sizeof(s_wifi_status_text), "HSPI 未就绪，无法下发");
        if (out_msg && cap) snprintf(out_msg, cap, "网关通道未就绪，请稍后再试");
        s_lvgl_dirty = true;
        return false;
    }
    const uint8_t prio = wifi_priority_for_ssid(ssid);
    JsonDocument doc;
    doc["ssid"] = ssid;
    doc["pass"] = pass ? pass : "";
    doc["priority"] = prio;
    char jbuf[192] = {0};
    size_t jn = serializeJson(doc, jbuf, sizeof(jbuf));
    if (jn == 0 || jn >= sizeof(jbuf)) {
        if (out_msg && cap) snprintf(out_msg, cap, "Wi-Fi 配置超长");
        return false;
    }
    esp_err_t err = hspi_write_cfg_json(jbuf);
    if (err != ESP_OK) {
        snprintf(s_wifi_status_text, sizeof(s_wifi_status_text), "下发失败: %.24s", ssid);
        if (out_msg && cap) snprintf(out_msg, cap, "下发 Wi-Fi 凭据失败 (%s)", esp_err_to_name(err));
        s_lvgl_dirty = true;
        return false;
    }
    utf8_safe_copy(s_oobe_wifi_ssid, sizeof(s_oobe_wifi_ssid), ssid);
    s_oobe_wifi_default = (strcmp(ssid, "Campus-Open") == 0);
    s_oobe_prov_active = false;
    s_oobe_creds_ms = 0;
    snprintf(s_wifi_status_text, sizeof(s_wifi_status_text), "正在连接: %.28s", ssid);
    if (out_msg && cap) {
        snprintf(out_msg, cap, "已添加并切换 Wi-Fi「%s」（优先级 %u）", ssid, (unsigned)prio);
    }
    ESP_LOGI(TAG, "[WIFI] 下发配网 ssid=%s pass_len=%u priority=%u",
             ssid, (unsigned)(pass ? strlen(pass) : 0), (unsigned)prio);
    s_lvgl_dirty = true;
    return true;
}

static void wifi_scan_task(void* arg) {
    (void)arg;
    esp_err_t e = hspi_wifi_scan(s_wifi_scan_json, sizeof(s_wifi_scan_json));
    if (e == ESP_OK && s_wifi_scan_json[0]) {
        JsonDocument doc;
        if (deserializeJson(doc, s_wifi_scan_json) == DeserializationError::Ok &&
            doc["aps"].is<JsonArray>()) {
            cpet_wifi_ap_t parsed[CPET_WIFI_MAX_APS];
            memset(parsed, 0, sizeof(parsed));
            uint8_t cnt = 0;
            for (JsonVariant v : doc["aps"].as<JsonArray>()) {
                if (!v.is<JsonObject>()) continue;
                const char* s = v["ssid"] | "";
                if (!s[0]) continue;
                bool dup = false;
                int8_t rssi = (int8_t)(v["rssi"] | -80);
                for (uint8_t k = 0; k < cnt; ++k) {
                    if (strcmp(parsed[k].ssid, s) == 0) {
                        if (rssi > parsed[k].rssi) parsed[k].rssi = rssi;
                        dup = true;
                        break;
                    }
                }
                if (dup) continue;
                bool is_open = false;
                if (v["open"].is<bool>()) {
                    is_open = v["open"].as<bool>();
                } else if (v["auth"].is<int>()) {
                    is_open = (v["auth"].as<int>() == 0);
                } else if (v["auth"].is<const char*>()) {
                    const char* a = v["auth"].as<const char*>();
                    is_open = (strcasecmp(a, "OPEN") == 0 || strcasecmp(a, "NONE") == 0);
                } else if (strcmp(s, "Campus-Open") == 0) {
                    is_open = true;
                }
                if (cnt < CPET_WIFI_MAX_APS) {
                    utf8_safe_copy(parsed[cnt].ssid, sizeof(parsed[cnt].ssid), s);
                    parsed[cnt].rssi = rssi;
                    parsed[cnt].open = is_open;
                    cnt++;
                } else {
                    uint8_t min_i = 0;
                    for (uint8_t k = 1; k < CPET_WIFI_MAX_APS; ++k) {
                        if (parsed[k].rssi < parsed[min_i].rssi) min_i = k;
                    }
                    if (rssi > parsed[min_i].rssi) {
                        utf8_safe_copy(parsed[min_i].ssid, sizeof(parsed[min_i].ssid), s);
                        parsed[min_i].rssi = rssi;
                        parsed[min_i].open = is_open;
                    }
                }
            }
            for (uint8_t i = 0; i < cnt; ++i) {
                for (uint8_t j = i + 1; j < cnt; ++j) {
                    if (parsed[j].rssi > parsed[i].rssi) {
                        cpet_wifi_ap_t tmp = parsed[i];
                        parsed[i] = parsed[j];
                        parsed[j] = tmp;
                    }
                }
            }
            memcpy(s_wifi_scan_list, parsed, sizeof(parsed));
            s_wifi_scan_count = cnt;
            snprintf(s_wifi_status_text, sizeof(s_wifi_status_text), "扫到 %u 个热点，点选连接", (unsigned)cnt);
        } else {
            snprintf(s_wifi_status_text, sizeof(s_wifi_status_text), "扫描结果解析失败");
        }
    } else {
        snprintf(s_wifi_status_text, sizeof(s_wifi_status_text), "Wi-Fi 扫描超时或未就绪");
    }
    s_wifi_scanning = false;
    s_lvgl_dirty = true;
    vTaskDelete(nullptr);
}

static void lvgl_cb_setting_set_ai_perm(uint8_t mode, void* user_data) {
    (void)user_data;
    if (mode > MCP_AI_PERM_CREATIVE) mode = MCP_AI_PERM_STANDARD;
    cpet_config_t* cfg = config_store_global();
    if (!cfg) return;
    cfg->ai_perm_mode = mode;
    program_store.set_ai_perm_mode(mode);
    nvs_save_cfg_json(cfg);
    s_lvgl_dirty = true;
    ESP_LOGI(TAG, "[AI-PERM] 切换权限档位 -> %u (%s)",
             (unsigned)mode,
             mode == 0 ? "极简" : (mode == 2 ? "创造" : "标准"));
}

static void lvgl_cb_setting_wifi_scan(void* user_data) {
    (void)user_data;
    if (s_wifi_scanning || s_pico_prog_active || !hspi_master_ready()) return;
    s_wifi_scanning = true;
    snprintf(s_wifi_status_text, sizeof(s_wifi_status_text), "正在扫描附近 Wi-Fi...");
    s_lvgl_dirty = true;
    if (xTaskCreate(wifi_scan_task, "wifi_scan", 4096, nullptr, 3, nullptr) != pdPASS) {
        s_wifi_scanning = false;
        snprintf(s_wifi_status_text, sizeof(s_wifi_status_text), "扫描任务创建失败");
        s_lvgl_dirty = true;
    }
}

static void lvgl_cb_setting_wifi_connect(const char* ssid, const char* pass, void* user_data) {
    (void)user_data;
    (void)wifi_connect_with_cfg(ssid, pass, nullptr, 0);
}

static void lvgl_cb_lock_unlock_swipe(void* user_data) {
    (void)user_data;
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    lock_screen_on_touch(&s_shell.lock, APP_TOUCH_GESTURE_SWIPE, TOUCH_SWIPE_UP,
                         200, 400, now_ms, &s_shell.pin);
    s_lvgl_dirty = true;
}

static void lvgl_cb_pin_digit(char digit, void* user_data) {
    (void)user_data;
    if (digit < '0' || digit > '9') return;
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);

    if (s_shell.pin_setup_step != 0) {
        if (s_shell.pin_setup_len < PIN_LOCK_MAX_LEN) {
            s_shell.pin_setup_buf[s_shell.pin_setup_len++] = digit;
            s_shell.pin_setup_buf[s_shell.pin_setup_len] = '\0';
            s_shell.pin_setup_msg[0] = '\0';
        }
        if (s_shell.pin_setup_len >= PIN_LOCK_MAX_LEN) {
            if (s_shell.pin_setup_step == 1) {
                snprintf(s_shell.pin_setup_first, sizeof(s_shell.pin_setup_first),
                         "%s", s_shell.pin_setup_buf);
                memset(s_shell.pin_setup_buf, 0, sizeof(s_shell.pin_setup_buf));
                s_shell.pin_setup_len = 0;
                s_shell.pin_setup_step = 2;
            } else {
                if (strcmp(s_shell.pin_setup_first, s_shell.pin_setup_buf) == 0 &&
                    pin_lock_set(&s_shell.pin, s_shell.pin_setup_buf, nullptr)) {
                    s_pin_target_len = pin_lock_length(&s_shell.pin);
                    if (nvs_save_pin_blob(&s_shell.pin)) {
                        ui_shell_mark_pin_saved(&s_shell);
                    } else {
                        s_shell.pin_dirty = true;
                    }
                    if (cpet_config_t* cfg = config_store_global()) {
                        if (!cfg->lock_enabled) {
                            cfg->lock_enabled = true;
                            nvs_save_cfg_json(cfg);
                            ui_shell_mark_config_saved(&s_shell);
                        }
                    }
                    s_shell.pin_setup_step = 0;
                    memset(s_shell.pin_setup_first, 0, sizeof(s_shell.pin_setup_first));
                    memset(s_shell.pin_setup_buf, 0, sizeof(s_shell.pin_setup_buf));
                    s_shell.pin_setup_len = 0;
                    s_shell.pin_setup_msg[0] = '\0';
                    if (s_oobe_pin_pending) {
                        const bool campus = s_oobe_pin_campus;
                        s_oobe_pin_pending = false;
                        s_oobe_pin_campus = false;
                        oobe_finish_and_enter(campus);
                    }
                } else {
                    memset(s_shell.pin_setup_first, 0, sizeof(s_shell.pin_setup_first));
                    memset(s_shell.pin_setup_buf, 0, sizeof(s_shell.pin_setup_buf));
                    s_shell.pin_setup_len = 0;
                    s_shell.pin_setup_step = 1;
                    snprintf(s_shell.pin_setup_msg, sizeof(s_shell.pin_setup_msg), "mismatch");
                }
            }
        }
        s_lvgl_dirty = true;
        return;
    }

    if (s_shell.lock.state == LOCK_PIN_ENTRY) {
        s_shell.lock.last_activity_ms = now_ms;
        if (pin_lock_is_locked_out(&s_shell.pin)) {
            snprintf(s_shell.lock.status_msg, sizeof(s_shell.lock.status_msg), "locked");
            s_lvgl_dirty = true;
            return;
        }
        if (s_shell.lock.pin_len < s_pin_target_len && s_shell.lock.pin_len < PIN_LOCK_MAX_LEN) {
            s_shell.lock.pin_buf[s_shell.lock.pin_len++] = digit;
            s_shell.lock.pin_buf[s_shell.lock.pin_len] = '\0';
            s_shell.lock.status_msg[0] = '\0';
        }
        if (s_shell.lock.pin_len >= s_pin_target_len) {
            const pin_verify_result_t res = pin_lock_verify(&s_shell.pin, s_shell.lock.pin_buf);
            memset(s_shell.lock.pin_buf, 0, sizeof(s_shell.lock.pin_buf));
            s_shell.lock.pin_len = 0;
            if (res == PIN_VERIFY_OK || res == PIN_VERIFY_DISABLED) {
                lock_screen_force_unlock(&s_shell.lock, now_ms);
            } else {
                snprintf(s_shell.lock.status_msg, sizeof(s_shell.lock.status_msg), "wrong");
            }
        }
        s_lvgl_dirty = true;
    }
}

static void lvgl_cb_pin_backspace(void* user_data) {
    (void)user_data;
    if (s_shell.pin_setup_step != 0) {
        if (s_shell.pin_setup_len > 0) {
            s_shell.pin_setup_buf[--s_shell.pin_setup_len] = '\0';
            s_lvgl_dirty = true;
        }
        return;
    }
    if (s_shell.lock.state == LOCK_PIN_ENTRY && s_shell.lock.pin_len > 0) {
        s_shell.lock.pin_buf[--s_shell.lock.pin_len] = '\0';
        s_lvgl_dirty = true;
    }
}

static void lvgl_cb_pin_cancel(void* user_data) {
    (void)user_data;
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    if (s_shell.pin_setup_step != 0) {
        s_shell.pin_setup_step = 0;
        s_oobe_pin_pending = false;
        s_oobe_pin_campus = false;
        memset(s_shell.pin_setup_first, 0, sizeof(s_shell.pin_setup_first));
        memset(s_shell.pin_setup_buf, 0, sizeof(s_shell.pin_setup_buf));
        s_shell.pin_setup_len = 0;
        s_shell.pin_setup_msg[0] = '\0';
        s_lvgl_dirty = true;
        return;
    }
    if (s_shell.lock.state == LOCK_PIN_ENTRY) {
        lock_screen_on_key(&s_shell.lock, 3, now_ms);
        s_lvgl_dirty = true;
    }
}

static void lvgl_cb_usb_msc_safe_exit(void* user_data) {
    (void)user_data;
    on_ui_usb_msc_toggle(false, nullptr);
}

extern "C" bool cpet_chat_turn(const char* user_msg, char* out_say, size_t say_cap);
static void cpet_save_memory_and_cfg(void);

static void lvgl_cb_companion_voice_hold(bool pressed, void* user_data) {
    (void)user_data;
    printf("[UI] companion voice_hold=%d\n", pressed ? 1 : 0);
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    lock_screen_note_activity(&s_shell.lock, now_ms);
    if (pressed) {
        const cpet_config_t* cfg = config_store_global();
        if (cfg && !cfg->ai_enabled) {
            s_ui_voice_hold = false;
            voice_set_subtitle("AI 总开关已关闭");
            s_voice_subtitle_clear_ms = now_ms + 2000u;
            printf("[Voice] ❌ AI 总开关已关闭 (AI OFF)\n");
            s_lvgl_dirty = true;
            return;
        }
        s_voice_hold_is_ide = false;
    }
    s_ui_voice_hold = pressed;
    s_lvgl_dirty = true;
}

static void lvgl_cb_companion_voice_cancel(void* user_data) {
    (void)user_data;
    printf("[UI] companion voice_cancel (slide/press_lost)\n");
    s_ui_voice_hold = false;
    s_voice_hold_is_ide = false;
    s_asr_hold_active = false;
    s_asr_capture_active = false;
    s_asr_session_abort = true;
    voice_set_subtitle("");
    s_voice_subtitle_clear_ms = 0;
    s_lvgl_dirty = true;
}

static void ide_enqueue_build_req(const char* spec) {
    if (!spec || !spec[0]) return;
    portENTER_CRITICAL(&s_ide_mux);
    const uint8_t idx = s_ide_active_idx;
    const bool is_new = (idx == 0xFFu || idx >= s_lvgl_cached_skill_count);
    char chan_id[32] = {0};
    utf8_safe_copy(chan_id, sizeof(chan_id), is_new ? "__new__" : s_lvgl_cached_skills[idx].name);
    portEXIT_CRITICAL(&s_ide_mux);

    portENTER_CRITICAL(&s_ide_req_mux);
    if (s_ide_req.pending || s_ide_busy) {
        portEXIT_CRITICAL(&s_ide_req_mux);
        utf8_safe_copy(s_ide_build_status, sizeof(s_ide_build_status), "上一条仍在处理中，请稍候");
        ide_chan_push(chan_id, false, "上一条仍在处理中，请稍候");
        s_lvgl_dirty = true;
        return;
    }
    s_ide_req.is_new = is_new;
    s_ide_req.target_idx = idx;
    if (!is_new) {
        utf8_safe_copy(s_ide_req.app_id, sizeof(s_ide_req.app_id), chan_id);
    } else {
        s_ide_req.app_id[0] = '\0';
    }
    utf8_safe_copy(s_ide_req.spec, sizeof(s_ide_req.spec), spec);
    s_ide_req.pending = true;
    portEXIT_CRITICAL(&s_ide_req_mux);

    ide_chan_push(chan_id, true, spec);
    utf8_safe_copy(s_ide_build_status, sizeof(s_ide_build_status), "准备构建微技能...");
    s_lvgl_dirty = true;
    if (s_proactive_task_handle) {
        xTaskNotifyGive(s_proactive_task_handle);
    }
}

static void lvgl_cb_ide_back(void* user_data) {
    (void)user_data;
    s_ide_debug_view = false;
    s_lvgl_dirty = true;
}

static void lvgl_cb_ide_send_text(const char* text, void* user_data) {
    (void)user_data;
    if (!text || !text[0]) return;
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    lock_screen_note_activity(&s_shell.lock, now_ms);
    ide_enqueue_build_req(text);
}

static void lvgl_cb_ide_voice_hold(bool pressed, void* user_data) {
    (void)user_data;
    printf("[UI/IDE] voice_hold=%d\n", pressed ? 1 : 0);
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    lock_screen_note_activity(&s_shell.lock, now_ms);
    if (pressed) {
        const cpet_config_t* cfg = config_store_global();
        if (cfg && !cfg->ai_enabled) {
            s_ui_voice_hold = false;
            voice_set_subtitle("AI 总开关已关闭");
            s_voice_subtitle_clear_ms = now_ms + 2000u;
            s_lvgl_dirty = true;
            return;
        }
        s_voice_hold_is_ide = true;
    }
    s_ui_voice_hold = pressed;
    s_lvgl_dirty = true;
}

static void lvgl_cb_ide_voice_cancel(void* user_data) {
    lvgl_cb_companion_voice_cancel(user_data);
}

static void lvgl_cb_companion_send_text(const char* text, void* user_data) {
    (void)user_data;
    if (!text || !text[0]) return;
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    lock_screen_note_activity(&s_shell.lock, now_ms);
    chat_model_push(true, text);
    s_lvgl_dirty = true;
    portENTER_CRITICAL(&s_kbd_chat_mux);
    utf8_safe_copy(s_kbd_chat_req.text, sizeof(s_kbd_chat_req.text), text);
    s_kbd_chat_req.pending = true;
    portEXIT_CRITICAL(&s_kbd_chat_mux);
    if (s_proactive_task_handle) {
        xTaskNotifyGive(s_proactive_task_handle);
    }
}

static void lvgl_cb_ide_new_app(void* user_data) {
    (void)user_data;
    s_ide_active_idx = 0xFFu;
    s_ide_debug_view = true;
    utf8_safe_copy(s_ide_build_status, sizeof(s_ide_build_status), "新建会话就绪");
    static EXT_RAM_BSS_ATTR char tmp_new_prompt[1536];
    (void)shared_mem_build_vibecoding_prompt(&s_memory_store, nullptr, nullptr, 0,
                                             tmp_new_prompt, sizeof(tmp_new_prompt));
    portENTER_CRITICAL(&s_ide_mux);
    utf8_safe_copy(s_shared_prompt_buf, sizeof(s_shared_prompt_buf), tmp_new_prompt);
    portEXIT_CRITICAL(&s_ide_mux);
    snprintf(s_ide_memory_hint, sizeof(s_ide_memory_hint),
             "新建应用 · 共享记忆 %u条", (unsigned)s_memory_store.core_count);
    s_lvgl_dirty = true;
}

static void lvgl_cb_ide_select_app(uint8_t idx, void* user_data) {
    (void)user_data;
    if (idx >= s_lvgl_cached_skill_count) return;
    s_ide_active_idx = idx;
    s_ide_debug_view = true;
    snprintf(s_ide_build_status, sizeof(s_ide_build_status),
             "调试 v%u · 就绪", (unsigned)s_skill_versions[idx]);
    lvgl_refresh_ide_hint();
    s_lvgl_dirty = true;
}

static void lvgl_cb_ide_test_run(uint8_t idx, void* user_data) {
    lvgl_cb_ai_run_skill(idx, user_data);
    if (idx < s_lvgl_cached_skill_count) {
        s_ide_active_idx = idx;
        const bool is_running = program_store.running() &&
                                program_store.is_running(s_lvgl_cached_skills[idx].name);
        snprintf(s_ide_build_status, sizeof(s_ide_build_status),
                 "%s", is_running ? "沙盒测试运行中" : "已停止测试");
    }
    s_lvgl_dirty = true;
}

static void lvgl_cb_app_longpress_edit(uint8_t idx, void* user_data) {
    (void)user_data;
    if (idx >= s_lvgl_cached_skill_count) return;
    s_ide_active_idx = idx;
    s_ide_debug_view = true;
    snprintf(s_ide_build_status, sizeof(s_ide_build_status),
             "二次编辑 v%u", (unsigned)s_skill_versions[idx]);
    lvgl_refresh_ide_hint();
    cpet_ui_set_os_view(CPET_OS_VIEW_IDE_DEBUG, false);
    s_lvgl_dirty = true;
}

static void lvgl_cb_app_longpress_rollback(uint8_t idx, void* user_data) {
    (void)user_data;
    if (idx >= s_lvgl_cached_skill_count) return;
    const char* app_id = s_lvgl_cached_skills[idx].name;
    if (!app_id[0]) return;
    const uint32_t ver = s_skill_versions[idx];
    if (program_store.rollback_app(app_id)) {
        (void)shared_mem_record_app_event(&s_memory_store, APP_EVT_ROLLED_BACK,
                                          app_id, app_id, ver, "用户长按回滚");
        cpet_save_memory_and_cfg();
        utf8_safe_copy(s_ide_build_status, sizeof(s_ide_build_status), "已回滚上一版本");
    } else {
        utf8_safe_copy(s_ide_build_status, sizeof(s_ide_build_status), "无历史版本可回滚");
    }
    ide_mark_skills_dirty();
    s_lvgl_dirty = true;
}

static void lvgl_cb_app_longpress_delete(uint8_t idx, void* user_data) {
    (void)user_data;
    if (idx >= s_lvgl_cached_skill_count) return;
    const char* app_id = s_lvgl_cached_skills[idx].name;
    if (!app_id[0]) return;
    const uint32_t ver = s_skill_versions[idx];
    if (program_store.is_running(app_id)) {
        program_store.abort_run();
        app_scheduler_stop_fg(&s_sched);
        s_ui_pages_model.fg_skill_id[0] = '\0';
        portENTER_CRITICAL(&s_stage_mux);
        stage_reset_locked(false, nullptr);
        portEXIT_CRITICAL(&s_stage_mux);
    }
    if (program_store.remove_app(app_id)) {
        ide_chan_clear(app_id);
        (void)shared_mem_record_app_event(&s_memory_store, APP_EVT_DELETED,
                                          app_id, app_id, ver, "用户从桌面卸载");
        cpet_save_memory_and_cfg();
        utf8_safe_copy(s_ide_build_status, sizeof(s_ide_build_status), "已删除应用");
        if (s_ide_active_idx == idx) {
            s_ide_active_idx = 0xFFu;
            s_ide_debug_view = false;
        }
    }
    ide_mark_skills_dirty();
    s_lvgl_dirty = true;
}

static void lvgl_cb_wallpaper_apply(uint8_t wp_idx, bool set_lock, bool set_desktop, void* user_data) {
    (void)user_data;
    if (!set_lock && !set_desktop) return;
    cpet_config_t* cfg = config_store_global();
    const wallpaper_target_t target =
        (set_lock && set_desktop) ? WP_TARGET_BOTH
                                  : (set_lock ? WP_TARGET_LOCK : WP_TARGET_DESKTOP);
    const char* custom_path = (wp_idx == WP_CUSTOM && cfg && cfg->wallpaper_path[0])
                                  ? cfg->wallpaper_path
                                  : nullptr;
    (void)wallpaper_prefs_apply(&s_wp_prefs, target, wp_idx, custom_path);
    if (custom_path) {
        if (!s_wp_custom_psram) {
            s_wp_custom_psram = (uint16_t*)heap_caps_malloc(
                (size_t)CPET_SCREEN_W * (size_t)CPET_SCREEN_H * sizeof(uint16_t),
                MALLOC_CAP_SPIRAM);
        }
        if (s_wp_custom_psram) {
            wallpaper_img_info_t info = {};
            if (!wallpaper_image_decode_file(custom_path, CPET_SCREEN_W, CPET_SCREEN_H,
                                             s_wp_custom_psram,
                                             (size_t)CPET_SCREEN_W * (size_t)CPET_SCREEN_H,
                                             &info)) {
                ESP_LOGW(TAG, "[WP] TF 自定义壁纸解码失败: %s", custom_path);
            }
        }
    }
    if (cfg) {
        if (set_desktop) {
            cfg->wallpaper_id = wp_idx;
        }
        s_shell.cfg_dirty = true;
    }
    s_lvgl_dirty = true;
}

static void lvgl_cb_radar_cycle_privacy(void* user_data) {
    (void)user_data;
    if (!loc_share_is_initialized()) return;
    const loc_privacy_mode_t cur = loc_share_get_privacy_mode();
    loc_privacy_mode_t next = LOC_PRIVACY_FUZZY;
    const char* hint = "已切至模糊共享";
    switch (cur) {
        case LOC_PRIVACY_PRECISE: next = LOC_PRIVACY_FUZZY;   hint = "已切至模糊共享"; break;
        case LOC_PRIVACY_FUZZY:   next = LOC_PRIVACY_GHOST;   hint = "已切至隐身模式"; break;
        case LOC_PRIVACY_GHOST:   next = LOC_PRIVACY_OFF;     hint = "定位共享已关闭"; break;
        case LOC_PRIVACY_OFF:
        default:                  next = LOC_PRIVACY_PRECISE; hint = "已切至精确共享"; break;
    }
    (void)loc_share_set_privacy_mode(next);
    radar_set_event_hint(hint);
    if (next != LOC_PRIVACY_OFF) {
        s_radar_req_sync = true;
        radar_wake_bg_task();
    }
}

static void lvgl_cb_radar_refresh_pair(void* user_data) {
    (void)user_data;
    if (!loc_share_is_initialized()) return;
    s_radar_req_pair = true;
    radar_set_event_hint("正在生成 6 位配对码...");
    radar_wake_bg_task();
}

static void lvgl_cb_radar_poke(const char* peer_id, void* user_data) {
    (void)user_data;
    if (!loc_share_is_initialized() || !peer_id || !peer_id[0]) return;
    portENTER_CRITICAL(&s_radar_mux);
    utf8_safe_copy(s_radar_poke_peer, sizeof(s_radar_poke_peer), peer_id);
    s_radar_req_poke = true;
    portEXIT_CRITICAL(&s_radar_mux);
    radar_set_event_hint("正在发送拍一拍...");
    radar_wake_bg_task();
}

static void lvgl_cb_radar_sync_now(void* user_data) {
    (void)user_data;
    if (!loc_share_is_initialized()) return;
    s_radar_req_sync = true;
    radar_set_event_hint("正在同步好友位置...");
    radar_wake_bg_task();
}

static void lvgl_cb_radar_baro_cal_1f(void* user_data) {
    (void)user_data;
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    HardwareHal* hb = cpet_hal();
    float p_hpa = hb ? ((float)hb->sensor_read(SensorId::PRESSURE) / 100.0f) : 0.0f;
    if (!baro_floor_pressure_valid(p_hpa)) {
        p_hpa = s_baro_floor.last_p_hpa;
    }
    if (!baro_floor_calibrate(&s_baro_floor, p_hpa, 1, now_ms)) {
        radar_set_event_hint("气压无效，请稍候重试");
        s_radar_cache_dirty = true;
        s_lvgl_dirty = true;
        return;
    }
    nvs_save_baro_p0(s_baro_floor.p0_hpa);
    s_baro_last_saved_p0 = s_baro_floor.p0_hpa;
    if (loc_share_is_initialized()) {
        loc_share_set_floor(s_baro_floor.current_floor);
    }
    radar_set_event_hint("已标定1F");
    s_radar_cache_dirty = true;
    s_lvgl_dirty = true;
    ESP_LOGI(TAG, "[BARO] UI 标定 1F: p_now=%.2f hPa -> p0=%.2f hPa",
             (double)p_hpa, (double)s_baro_floor.p0_hpa);
}

static void lvgl_cb_pet_palette_change(uint8_t pal, void* user_data) {
    (void)user_data;
    if (pal >= 5u) pal = 1u;
    cpet_config_t* cfg = config_store_global();
    if (cfg && cfg->pet_pal != pal) {
        cfg->pet_pal = pal;
        s_shell.cfg_dirty = true;
    }
    s_lvgl_dirty = true;
}

extern "C" presence_t* cpet_presence(void);

static void lvgl_cb_pet_interact(cpet_pet_act_t act, uint8_t combo, void* user_data) {
    (void)user_data;
    static const char* const kFeedLines[] = {
        "嚼嚼……嗯！今天的小鱼干特别香！",
        "啊呜一口吞掉，活力瞬间回满啦～",
        "碗底都舔干净了，还能再来一小块吗？",
        "吃饱饱揣好小手，团子变得更软糯了！",
        "吧唧吧唧～被投喂的感觉真幸福喵！"
    };
    static const char* const kPetLines[] = {
        "呼噜呼噜……这个力道刚刚好～",
        "耳朵软下来啦，再多顺几下头顶吧。",
        "眯起眼睛享受按摩中，别停下呀～",
        "被撸得暖烘烘的，脸颊都要变粉了。",
        "舒服到快摊成一张糯米饼啦～"
    };
    static const char* const kPlayLines[] = {
        "盯——！逗猫棒别跑，看我飞扑！",
        "嘿咻！两只爪爪都举高高了～",
        "左摇右晃！今天反应速度满格！",
        "蹦跶一下超级解压，一起再来一回合！",
        "尾巴翘起来了，猫猫全力应战！"
    };
    static const char* const kPokeLow[] = {
        "哎呀，忽然戳我干嘛啦！",
        "Q弹团子可不是给你当解压球的喔～",
        "耳朵都要被戳成飞机耳了！",
        "嘿，刚在发呆就被你点了一下～",
        "软乎乎的一戳就弹回来了吧？"
    };
    static const char* const kPokeMid[] = {
        "喂喂连戳这么多下，脸都红啦！",
        "别戳啦别戳啦，糯米团子要化掉了！",
        "哼唧，再点我就要挥爪爪抗议咯～",
        "哎呀真拿你没办法，那就勉强让你再戳一下……",
        "连击这么快，手不酸吗？猫都要晕了！"
    };
    static const char* const kPokeHigh[] = {
        "好呀好呀，戳上瘾了是不是！炸毛警告！",
        "超级连击达成！本猫宣布今天由你全权顺毛！",
        "咚咚咚弹个不停，猫猫原地起飞啦～",
        "哼哼，看在本猫心情极好的份上，原谅你的连击！",
        "已经变成终极弹力糯米团子形态了！"
    };

    static uint32_t s_line_seq = 0;
    const uint32_t seq = s_line_seq++;
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    lock_screen_note_activity(&s_shell.lock, now_ms);
    presence_note_interaction(cpet_presence(), now_ms);

    cyber_pet.note_interaction();
    uint16_t vib_ms = 45u;
    const char* line = kPokeLow[0];
    const char* act_desc = "轻戳";

    switch (act) {
        case CPET_PET_ACT_FEED:
            cyber_pet.impulse(pet::Event::FEED, 1.0);
            vib_ms = 55u;
            line = kFeedLines[seq % (sizeof(kFeedLines) / sizeof(kFeedLines[0]))];
            act_desc = "喂食";
            break;
        case CPET_PET_ACT_PET:
            cyber_pet.impulse(pet::Event::PRAISE, 0.9);
            vib_ms = 65u;
            line = kPetLines[seq % (sizeof(kPetLines) / sizeof(kPetLines[0]))];
            act_desc = "撸猫";
            break;
        case CPET_PET_ACT_PLAY:
            cyber_pet.impulse(pet::Event::PLAY, 1.0);
            vib_ms = 75u;
            line = kPlayLines[seq % (sizeof(kPlayLines) / sizeof(kPlayLines[0]))];
            act_desc = "逗猫";
            break;
        case CPET_PET_ACT_POKE:
        default:
            cyber_pet.impulse((combo >= 6u) ? pet::Event::PLAY : pet::Event::PRAISE, 0.5);
            vib_ms = (combo >= 6u) ? 70u : 45u;
            if (combo <= 2u) {
                line = kPokeLow[seq % (sizeof(kPokeLow) / sizeof(kPokeLow[0]))];
            } else if (combo <= 5u) {
                line = kPokeMid[seq % (sizeof(kPokeMid) / sizeof(kPokeMid[0]))];
            } else {
                line = kPokeHigh[seq % (sizeof(kPokeHigh) / sizeof(kPokeHigh[0]))];
            }
            act_desc = "连戳";
            break;
    }

    if (HardwareHal* h = cpet_hal()) {
        h->vibrate(vib_ms);
    }
    strncpy(s_ui_pages_model.mood_label, cyber_pet.mood_name(),
            sizeof(s_ui_pages_model.mood_label) - 1);
    s_ui_pages_model.mood_label[sizeof(s_ui_pages_model.mood_label) - 1] = '\0';
    utf8_safe_copy(s_ui_pages_model.bubble_text, sizeof(s_ui_pages_model.bubble_text), line);
    s_lvgl_dirty = true;

    /* 连击彩蛋（combo==5 或 10）且在线 + >=30s 冷却：异步唤醒 proactive_task 补一句 AI 个性气泡 */
    const cpet_config_t* cfg = config_store_global();
    const cpet_net_status_t* ns = cpet_net_status_get();
    if (act == CPET_PET_ACT_POKE && (combo == 5u || combo == 10u) &&
        s_proactive_task_handle &&
        ns && ns->online && ai_engine.has_api_key() &&
        (!cfg || cfg->ai_enabled) &&
        (s_pet_ai_last_ms == 0u || (now_ms - s_pet_ai_last_ms) >= 30000u)) {
        s_pet_ai_last_ms = now_ms;
        char prompt[160];
        snprintf(prompt, sizeof(prompt),
                 "人连续%s了你%u下，你现在心情是%s、活力%u%%，请用可爱傲娇的猫语气简短回应一句（不超过28字）。",
                 act_desc, (unsigned)combo, cyber_pet.mood_name(), (unsigned)cyber_pet.stats().energy);
        portENTER_CRITICAL(&s_pet_ai_mux);
        utf8_safe_copy(s_pet_ai_req.text, sizeof(s_pet_ai_req.text), prompt);
        s_pet_ai_req.pending = true;
        portEXIT_CRITICAL(&s_pet_ai_mux);
        xTaskNotifyGive(s_proactive_task_handle);
    }
}

static void lvgl_cb_skill_stage_stop(void* user_data) {
    (void)user_data;
    if (program_store.running()) {
        program_store.abort_run();
        app_scheduler_stop_fg(&s_sched);
    }
    s_ui_pages_model.fg_skill_id[0] = '\0';
    portENTER_CRITICAL(&s_stage_mux);
    stage_reset_locked(false, nullptr);
    portEXIT_CRITICAL(&s_stage_mux);
    ide_mark_skills_dirty();
    s_lvgl_dirty = true;
}

static const cpet_ui_callbacks_t s_lvgl_cbs = {
    .on_welcome_enter          = lvgl_cb_welcome_enter,
    .on_page_changed           = lvgl_cb_page_changed,
    .on_music_toggle_play      = lvgl_cb_music_toggle,
    .on_music_prev             = lvgl_cb_music_prev,
    .on_music_next             = lvgl_cb_music_next,
    .on_music_select_track     = lvgl_cb_music_select,
    .on_music_volume_delta     = lvgl_cb_music_vol_delta,
    .on_ai_run_skill           = lvgl_cb_ai_run_skill,
    .on_setting_toggle_lock    = lvgl_cb_setting_toggle_lock,
    .on_setting_config_pin     = lvgl_cb_setting_config_pin,
    .on_setting_cycle_screen_off = lvgl_cb_setting_cycle_screen_off,
    .on_setting_cycle_aod      = lvgl_cb_setting_cycle_aod,
    .on_setting_cycle_wallpaper = lvgl_cb_setting_cycle_wallpaper,
    .on_setting_lock_now       = lvgl_cb_setting_lock_now,
    .on_setting_enter_usb_msc  = lvgl_cb_setting_enter_usb_msc,
    .on_lock_unlock_swipe      = lvgl_cb_lock_unlock_swipe,
    .on_pin_digit              = lvgl_cb_pin_digit,
    .on_pin_backspace          = lvgl_cb_pin_backspace,
    .on_pin_cancel             = lvgl_cb_pin_cancel,
    .on_usb_msc_safe_exit      = lvgl_cb_usb_msc_safe_exit,
    .user_data                 = nullptr,
    .on_companion_voice_hold   = lvgl_cb_companion_voice_hold,
    .on_companion_voice_cancel = lvgl_cb_companion_voice_cancel,
    .on_companion_send_text    = lvgl_cb_companion_send_text,
    .on_ide_new_app            = lvgl_cb_ide_new_app,
    .on_ide_select_app         = lvgl_cb_ide_select_app,
    .on_ide_test_run           = lvgl_cb_ide_test_run,
    .on_ide_back               = lvgl_cb_ide_back,
    .on_ide_send_text          = lvgl_cb_ide_send_text,
    .on_ide_voice_hold         = lvgl_cb_ide_voice_hold,
    .on_ide_voice_cancel       = lvgl_cb_ide_voice_cancel,
    .on_app_longpress_edit     = lvgl_cb_app_longpress_edit,
    .on_app_longpress_rollback = lvgl_cb_app_longpress_rollback,
    .on_app_longpress_delete   = lvgl_cb_app_longpress_delete,
    .on_wallpaper_apply        = lvgl_cb_wallpaper_apply,
    .on_radar_cycle_privacy    = lvgl_cb_radar_cycle_privacy,
    .on_radar_refresh_pair     = lvgl_cb_radar_refresh_pair,
    .on_radar_poke             = lvgl_cb_radar_poke,
    .on_radar_sync_now         = lvgl_cb_radar_sync_now,
    .on_welcome_use_campus     = lvgl_cb_welcome_use_campus,
    .on_welcome_start_prov     = lvgl_cb_welcome_start_prov,
    .on_welcome_restore_default = lvgl_cb_welcome_restore_default,
    .on_welcome_config_pin     = lvgl_cb_welcome_config_pin,
    .on_setting_replay_oobe    = lvgl_cb_setting_replay_oobe,
    .on_skill_stage_stop       = lvgl_cb_skill_stage_stop,
    .on_setting_bt_scan        = lvgl_cb_setting_bt_scan,
    .on_setting_bt_connect     = lvgl_cb_setting_bt_connect,
    .on_setting_bt_disconnect  = lvgl_cb_setting_bt_disconnect,
    .on_setting_bt_toggle_chime = lvgl_cb_setting_bt_toggle_chime,
    .on_setting_bt_test_chime  = lvgl_cb_setting_bt_test_chime,
    .on_pet_interact           = lvgl_cb_pet_interact,
    .on_pet_palette_change     = lvgl_cb_pet_palette_change,
    .on_music_cycle_order      = lvgl_cb_music_cycle_order,
    .on_music_select_playlist  = lvgl_cb_music_select_playlist,
    .on_music_toggle_favorite  = lvgl_cb_music_toggle_favorite,
    .on_setting_set_ai_perm    = lvgl_cb_setting_set_ai_perm,
    .on_setting_wifi_scan      = lvgl_cb_setting_wifi_scan,
    .on_setting_wifi_connect   = lvgl_cb_setting_wifi_connect,
    .on_radar_baro_cal_1f      = lvgl_cb_radar_baro_cal_1f,
};

static_assert(CPET_TCA_P_KEY1 == 0 && CPET_TCA_P_KEY2 == 1 &&
              CPET_TCA_P_KEY3 == 2 && CPET_TCA_P_KEY4 == 3 &&
              CPET_TCA_P_TP_INT == 4 && CPET_TCA_P_PICO_PWR_EN == 5 &&
              CPET_TCA_P_PICO_PROG == 6 && CPET_TCA_P_TG_INT == 7 &&
              CPET_ADDR_TCA9534 == 0x20,
              "TCA9534 pin map mismatch");

static constexpr uint8_t kTcaRegOutput = 0x01u;
static constexpr uint8_t kTcaRegConfig = 0x03u;
static constexpr uint8_t kTcaInputMask = 0x9Fu;
static constexpr uint8_t kTcaOutputMask = 0x60u;

static SemaphoreHandle_t  s_tca_p6_mux         = nullptr;
static esp_pm_lock_handle_t s_pico_prog_pm_lock = nullptr;
static bool               s_pico_prog_pm_held  = false;

static void pico_prog_pm_lock(bool hold) {
    if (!s_pico_prog_pm_lock) {
        (void)esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "pico_prog", &s_pico_prog_pm_lock);
    }
    if (!s_pico_prog_pm_lock) return;
    if (hold && !s_pico_prog_pm_held) {
        if (esp_pm_lock_acquire(s_pico_prog_pm_lock) == ESP_OK) {
            s_pico_prog_pm_held = true;
        }
    } else if (!hold && s_pico_prog_pm_held) {
        s_pico_prog_pm_held = false;
        (void)esp_pm_lock_release(s_pico_prog_pm_lock);
    }
}

static void pico_prog_usb_dp_pullup(bool on) {
    REG_SET_BIT(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_PAD_PULL_OVERRIDE);
    REG_CLR_BIT(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_DP_PULLDOWN);
    if (on) {
        REG_SET_BIT(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_DP_PULLUP);
    } else {
        REG_CLR_BIT(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_DP_PULLUP);
    }
}

static bool pico_prog_tca_cfg_safe(uint8_t cfg) {
    return ((cfg & kTcaInputMask) == kTcaInputMask) &&
           ((cfg & kTcaOutputMask) == 0u);
}

/* 原子切换 TCA9534.P6 (USB 路由) 并同步保持 P5=0 (PICO 供电)，绝不写 REG_CONFIG，绝不触碰 P0/P4/P7 */
static esp_err_t pico_prog_set_mux_safe(bool usb_to_s3) {
    if (!s_tca_p6_mux) {
        s_tca_p6_mux = xSemaphoreCreateMutex();
    }
    const bool locked = (s_tca_p6_mux != nullptr) &&
                        (xSemaphoreTake(s_tca_p6_mux, pdMS_TO_TICKS(500)) == pdTRUE);
    if (s_tca_p6_mux && !locked) {
        return ESP_ERR_TIMEOUT;
    }
    const bool bus_locked = cpet_i2c_lock(500);
    if (!bus_locked) {
        if (locked) xSemaphoreGive(s_tca_p6_mux);
        return ESP_ERR_TIMEOUT;
    }

    const uint8_t mask = (uint8_t)((1u << CPET_TCA_P_PICO_PROG) | (1u << CPET_TCA_P_PICO_PWR_EN));
    const uint8_t want = usb_to_s3 ? (uint8_t)(1u << CPET_TCA_P_PICO_PROG) : 0x00u;

    uint8_t cfg = 0xFFu;
    uint8_t cur = 0xFFu;
    esp_err_t e = cpet_i2c_read8(CPET_ADDR_TCA9534, kTcaRegConfig, &cfg);
    if (e == ESP_OK && !pico_prog_tca_cfg_safe(cfg)) {
        e = ESP_ERR_INVALID_STATE;
    }
    if (e == ESP_OK) {
        e = cpet_i2c_read8(CPET_ADDR_TCA9534, kTcaRegOutput, &cur);
    }
    if (e == ESP_OK) {
        const uint8_t next = (uint8_t)((cur & (uint8_t)~mask) | want);
        if (next != cur) {
            e = cpet_i2c_write8(CPET_ADDR_TCA9534, kTcaRegOutput, next);
        }
    }
    if (e == ESP_OK) {
        uint8_t rb = 0xFFu;
        e = cpet_i2c_read8(CPET_ADDR_TCA9534, kTcaRegOutput, &rb);
        if (e == ESP_OK && (uint8_t)(rb & mask) != want) {
            e = ESP_ERR_INVALID_STATE;
        }
    }

    cpet_i2c_unlock();
    if (locked) {
        xSemaphoreGive(s_tca_p6_mux);
    }
    return e;
}

static void pico_prog_watchdog_task(void* arg) {
    int secs = (int)(intptr_t)arg;
    if (secs <= 0) secs = 60;

    vTaskDelay(pdMS_TO_TICKS((uint32_t)secs * 1000u));

    while (pico_prog_set_mux_safe(true) != ESP_OK) {
        /* 失败不静音放弃，200ms 后重试，确保绝不把 USB 遗留在 CH340X 侧 */
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    s_pico_prog_active = false;
    vTaskDelay(pdMS_TO_TICKS(100));
    pico_prog_usb_dp_pullup(true);
    vTaskDelay(pdMS_TO_TICKS(1500));
    pico_prog_pm_lock(false);
    cpet_log_guard_set_suspend(false);
    printf("[PICO_PROG] 看门狗到期：已自动将 TCA9534.P6 恢复为 1 (USB -> S3, P5=0)\n");
    fflush(stdout);
    vTaskDelete(NULL);
}

static int cpet_sys_repl_line_hook(const char* line) {
    if (!line || !line[0]) return 0;
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);

    if (strcmp(line, "PICO PROG") == 0 || strncmp(line, "PICO PROG ", 10) == 0) {
        long secs = 60;
        if (line[9] == ' ') {
            const char* arg = line + 10;
            while (*arg == ' ' || *arg == '\t') ++arg;
            if (*arg != '\0') {
                char* endp = nullptr;
                secs = strtol(arg, &endp, 10);
                while (endp && (*endp == ' ' || *endp == '\t')) ++endp;
                if (!endp || endp == arg || *endp != '\0' || secs <= 0) {
                    printf("[PICO_PROG] 拒绝：秒数无效，用法 PICO PROG <20..120>\n");
                    fflush(stdout);
                    return 1;
                }
                if (secs < 20) secs = 20;
                if (secs > 120) secs = 120;
            }
        }

        const uint32_t rem = usb_msc_guard_remaining_sec();
        if (rem > 0) {
            printf("[PICO_PROG] 拒绝：开机 30s 抢烧保护期中，剩余 %us\n", (unsigned)rem);
            fflush(stdout);
            return 1;
        }
        if (usb_msc_is_active()) {
            printf("[PICO_PROG] 拒绝：当前处于 USB U 盘模式\n");
            fflush(stdout);
            return 1;
        }
        if (s_pico_prog_active) {
            printf("[PICO_PROG] 拒绝：已在 PICO PROG 窗口中\n");
            fflush(stdout);
            return 1;
        }

        uint8_t tca_cfg = 0xFFu;
        uint8_t tca_out = 0xFFu;
        if (cpet_i2c_read8(CPET_ADDR_TCA9534, kTcaRegConfig, &tca_cfg) != ESP_OK ||
            cpet_i2c_read8(CPET_ADDR_TCA9534, kTcaRegOutput, &tca_out) != ESP_OK) {
            printf("[PICO_PROG] 拒绝：TCA9534 I2C 读取失败\n");
            fflush(stdout);
            return 1;
        }
        if (!pico_prog_tca_cfg_safe(tca_cfg)) {
            printf("[PICO_PROG] 拒绝：TCA9534 CONFIG=0x%02X 不安全 (期望 0x9F)\n", tca_cfg);
            fflush(stdout);
            return 1;
        }

        if (tg28_present()) {
            (void)tg28_set_rail(TG28_RAIL_ALDO1, true);
            (void)tg28_set_rail(TG28_RAIL_ALDO2, true);
            (void)tg28_set_rail(TG28_RAIL_ALDO3, true);
        }

        printf("[PICO_PROG] 将在 80ms SE0 后切至 CH340X (PICO 串口)，%ld 秒后自动切回 S3 (原 P5=%u -> 保持 P5=0)\n",
               secs, (unsigned)((tca_out >> CPET_TCA_P_PICO_PWR_EN) & 1u));
        fflush(stdout);
        (void)fsync(fileno(stdout));

        cpet_log_guard_set_suspend(true);
        (void)usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(100));

        /* 禁止 S3 在 USB 断开期间进入 Light Sleep (否则 PM_SLP_DISABLE_GPIO / CPU 掉电会破坏 USB/I2C 状态) */
        pico_prog_pm_lock(true);

        /* 先武装高优先级看门狗任务再断开 S3 USB D+，与 bringup_s3_v55 1:1 对齐 */
        TaskHandle_t wd_task = nullptr;
        if (xTaskCreate(pico_prog_watchdog_task, "pico_prog_wd", 6144,
                        (void*)(intptr_t)secs, 5, &wd_task) != pdPASS) {
            pico_prog_pm_lock(false);
            cpet_log_guard_set_suspend(false);
            printf("[PICO_PROG] 失败：看门狗任务创建失败，已中止切换\n");
            fflush(stdout);
            return 1;
        }
        s_pico_prog_active = true;

        /* 80ms SE0：先释放 S3 USB D+ 上拉让主机断开，再原子写 P6=0,P5=0 切到 CH340X */
        pico_prog_usb_dp_pullup(false);
        vTaskDelay(pdMS_TO_TICKS(80));

        if (pico_prog_set_mux_safe(false) != ESP_OK) {
            if (wd_task) {
                vTaskDelete(wd_task);
            }
            s_pico_prog_active = false;
            (void)pico_prog_set_mux_safe(true);
            vTaskDelay(pdMS_TO_TICKS(100));
            pico_prog_usb_dp_pullup(true);
            vTaskDelay(pdMS_TO_TICKS(1500));
            pico_prog_pm_lock(false);
            cpet_log_guard_set_suspend(false);
            printf("[PICO_PROG] 失败：TCA9534.P6=0/P5=0 写入/校验失败，已回退 S3 USB\n");
            fflush(stdout);
            return 1;
        }
        return 1;
    }

    if (strcmp(line, "USBMSC ON") == 0) {
        const uint32_t rem = usb_msc_guard_remaining_sec();
        if (rem > 0) {
            on_ui_usb_msc_toggle(true, nullptr);
            printf("[USB_MSC] 拒绝：30s 保护期中，剩余 %us\n", (unsigned)rem);
            return 1;
        }
        printf("[USB_MSC] 正在切换至 USB U 盘模式...\n");
        on_ui_usb_msc_toggle(true, nullptr);
        printf("[USB_MSC] active=%d hint=%s\n",
               usb_msc_is_active() ? 1 : 0, s_ui_pages_model.usb_msc_hint);
        return 1;
    }

    if (strcmp(line, "DISP") == 0 || strcmp(line, "DISP?") == 0 ||
        strncmp(line, "DISP ", 5) == 0) {
        if (strcmp(line, "DISP") == 0 || strcmp(line, "DISP?") == 0) {
            printf("[DISP] qspi_hz=%lu stesl=%u te_hz=%lu\n",
                   (unsigned long)amoled_diag_get_qspi_hz(),
                   (unsigned)amoled_diag_get_te_scanline(),
                   (unsigned long)amoled_get_te_hz());
            return 1;
        }
        const char* arg = line + 5;
        while (*arg == ' ' || *arg == '\t') ++arg;
        if (strncmp(arg, "HZ ", 3) == 0) {
            int mhz = atoi(arg + 3);
            if (mhz != 40 && mhz != 50) {
                printf("[DISP] 拒绝：仅支持 DISP HZ 40 | 50\n");
                return 1;
            }
            esp_err_t e = amoled_set_bus(0, mhz * 1000000);
            printf("[DISP] HZ=%dMHz -> %s\n", mhz, esp_err_to_name(e));
            return 1;
        }
        if (strncmp(arg, "STESL ", 6) == 0) {
            char* endp = nullptr;
            long val = strtol(arg + 6, &endp, 10);
            while (endp && (*endp == ' ' || *endp == '\t')) ++endp;
            if (!endp || endp == (arg + 6) || *endp != '\0' || val < 0 || val >= AMOLED_H) {
                printf("[DISP] 拒绝：用法 DISP STESL <0..%d>\n", AMOLED_H - 1);
                return 1;
            }
            esp_err_t e = amoled_diag_set_te_scanline((uint16_t)val);
            printf("[DISP] STESL=%ld -> %s\n", val, esp_err_to_name(e));
            return 1;
        }
        printf("[DISP] 用法: DISP? | DISP HZ <40|50> | DISP STESL <0..%d>\n", AMOLED_H - 1);
        return 1;
    }

    if (strcmp(line, "PINCLEAR") == 0) {
        pin_lock_force_clear(&s_shell.pin);
        s_pin_target_len = PIN_LOCK_MAX_LEN;
        lock_screen_force_unlock(&s_shell.lock, now_ms);
        nvs_erase_pin_blob();
        ui_shell_mark_pin_saved(&s_shell);
        ui_pages_render_invalidate();
        s_lvgl_dirty = true;
        printf("[PIN] 救援清除完成：已清空 PIN、解除锁定并解锁屏幕\n");
        return 1;
    }
    if (strcmp(line, "PIN?") == 0) {
        cpet_config_t* cfg = config_store_global();
        printf("[PIN] configured=%d pin_len=%u lock_enabled=%d lockout_rem_ms=%u lock_state=%d\n",
               pin_lock_is_enabled(&s_shell.pin) ? 1 : 0,
               (unsigned)pin_lock_length(&s_shell.pin),
               (cfg && cfg->lock_enabled) ? 1 : 0,
               (unsigned)pin_lock_lockout_rem_ms(&s_shell.pin),
               (int)lock_screen_state(&s_shell.lock));
        return 1;
    }
    if (strncmp(line, "PIN ", 4) == 0) {
        const char* arg = line + 4;
        while (*arg == ' ') ++arg;
        if (!pin_lock_is_valid_format(arg) ||
            !pin_lock_set(&s_shell.pin, arg, nullptr)) {
            printf("[PIN] 用法: PIN <4-6位纯数字>\n");
            return 1;
        }
        s_pin_target_len = pin_lock_length(&s_shell.pin);
        if (nvs_save_pin_blob(&s_shell.pin)) {
            ui_shell_mark_pin_saved(&s_shell);
        } else {
            s_shell.pin_dirty = true;
        }
        if (cpet_config_t* cfg = config_store_global()) {
            if (!cfg->lock_enabled) {
                cfg->lock_enabled = true;
                nvs_save_cfg_json(cfg);
                ui_shell_mark_config_saved(&s_shell);
            }
        }
        s_lvgl_dirty = true;
        printf("[PIN] 已设置 %u 位锁屏密码并开启开机锁屏\n",
               (unsigned)pin_lock_length(&s_shell.pin));
        return 1;
    }
    if (strcmp(line, "LOCK ON") == 0 || strcmp(line, "LOCK OFF") == 0) {
        const bool en = (strcmp(line, "LOCK ON") == 0);
        if (cpet_config_t* cfg = config_store_global()) {
            cfg->lock_enabled = en;
            nvs_save_cfg_json(cfg);
            ui_shell_mark_config_saved(&s_shell);
        }
        s_lvgl_dirty = true;
        printf("[LOCK] 开机锁屏已%s\n", en ? "开启" : "关闭");
        return 1;
    }
    if (strcmp(line, "LOCKNOW") == 0) {
        lock_screen_lock_now(&s_shell.lock, now_ms);
        printf("[LOCK] 已立即锁屏 (state=%d)\n", (int)lock_screen_state(&s_shell.lock));
        return 1;
    }
    if (strcmp(line, "WRIST") == 0) {
        const bool ok = ui_shell_on_wrist_raise(&s_shell, now_ms);
        printf("[LOCK] 模拟抬手唤醒 -> %s (state=%d)\n",
               ok ? "AOD_CLOCK" : "ignored", (int)lock_screen_state(&s_shell.lock));
        return 1;
    }
    if (strcmp(line, "OOBE") == 0 || strcmp(line, "OOBE RESET") == 0) {
        oobe_restart_flow(true);
        printf("[OOBE] 已重置 first_meet_done=0 并保存 NVS，立即重播开机动画与网络配置向导\n");
        return 1;
    }
    if (strcmp(line, "BARO") == 0 || strncmp(line, "BARO ", 5) == 0) {
        HardwareHal* h = cpet_hal();
        const float p_hpa = h ? ((float)h->sensor_read(SensorId::PRESSURE) / 100.0f) : 0.0f;
        const char* sub = (line[4] == ' ') ? (line + 5) : "";
        while (*sub == ' ' || *sub == '\t') ++sub;
        if (sub[0] == '\0') {
            if (baro_floor_pressure_valid(p_hpa) && s_baro_floor.calibrated) {
                const int8_t fl = baro_floor_update(&s_baro_floor, p_hpa);
                if (loc_share_is_initialized()) {
                    loc_share_set_floor(fl);
                }
            }
            char self_place[32] = {0};
            if (loc_share_is_initialized()) {
                loc_share_get_self_place(self_place, sizeof(self_place));
            }
            printf("[BARO] cal=%d p0=%.2f hPa p_now=%.2f hPa dh=%.2fm floor=%d place=%s\n",
                   s_baro_floor.calibrated ? 1 : 0,
                   (double)s_baro_floor.p0_hpa,
                   (double)p_hpa,
                   (double)s_baro_floor.last_delta_h_m,
                   (int)s_baro_floor.current_floor,
                   self_place[0] ? self_place : "-");
            return 1;
        }
        if (strcmp(sub, "CAL") == 0 || strncmp(sub, "CAL ", 4) == 0) {
            int known_floor = 1;
            const char* farg = (sub[3] == ' ') ? (sub + 4) : "";
            while (*farg == ' ' || *farg == '\t') ++farg;
            if (farg[0] != '\0') {
                char* endp = nullptr;
                long v = strtol(farg, &endp, 10);
                while (endp && (*endp == ' ' || *endp == '\t')) ++endp;
                if (!endp || endp == farg || *endp != '\0' || v == 0 || v < -5 || v > 30) {
                    printf("[BARO] ❌ 拒绝：楼层无效，用法 BARO CAL [-5..30, 非0]\n");
                    return 1;
                }
                known_floor = (int)v;
            }
            if (!baro_floor_calibrate(&s_baro_floor, p_hpa, (int8_t)known_floor, now_ms)) {
                printf("[BARO] ❌ 标定失败 (DPS368 当前气压=%.2f hPa 无效或楼层=%d 越界)\n",
                       (double)p_hpa, known_floor);
                return 1;
            }
            nvs_save_baro_p0(s_baro_floor.p0_hpa);
            if (loc_share_is_initialized()) {
                loc_share_set_floor(s_baro_floor.current_floor);
            }
            s_radar_cache_dirty = true;
            s_lvgl_dirty = true;
            printf("[BARO] ✅ 已标定 %dF: p_now=%.2f hPa -> p0_1F=%.2f hPa\n",
                   known_floor, (double)p_hpa, (double)s_baro_floor.p0_hpa);
            return 1;
        }
        printf("[BARO] 用法: BARO | BARO CAL [floor]\n");
        return 1;
    }
    if (strncmp(line, "WP_BEGIN ", 9) == 0) {
        if (usb_msc_is_active() || sd_card_is_via_msc()) {
            printf("[WP] ERR: U盘模式激活中，禁止写 TF 卡\n");
            return 1;
        }
        wp_rx_abort();
        char name[41] = {0};
        unsigned long sz = 0;
        unsigned long crc = 0;
        if (sscanf(line + 9, "%40s %lu %lx", name, &sz, &crc) != 3) {
            printf("[WP] ERR: WP_BEGIN 格式应为 WP_BEGIN <name> <size> <crc32_hex>\n");
            return 1;
        }
        if (!wp_safe_filename(name)) {
            printf("[WP] ERR: 非法文件名 %s\n", name);
            return 1;
        }
        if (sz <= WP_CWP_HEADER_BYTES || sz > WP_CUSTOM_MAX_BYTES) {
            printf("[WP] ERR: 大小越界 (%lu B, 上限 %u B)\n", sz, (unsigned)WP_CUSTOM_MAX_BYTES);
            return 1;
        }
        mkdir("/sdcard/wallpapers", 0755);
        snprintf(s_wp_rx.final_path, sizeof(s_wp_rx.final_path), "/sdcard/wallpapers/%s", name);
        snprintf(s_wp_rx.part_path, sizeof(s_wp_rx.part_path), "/sdcard/wallpapers/%s.part", name);
        s_wp_rx.fp = fopen(s_wp_rx.part_path, "wb");
        if (!s_wp_rx.fp) {
            printf("[WP] ERR: 无法创建 %s（TF 卡已挂载？）\n", s_wp_rx.part_path);
            wp_rx_abort();
            return 1;
        }
        s_wp_rx.active        = true;
        s_wp_rx.expected_size = (uint32_t)sz;
        s_wp_rx.expected_crc  = (uint32_t)crc;
        s_wp_rx.received_size = 0;
        s_wp_rx.expected_seq  = 0;
        s_wp_rx.crc_state     = 0xFFFFFFFFu;
        printf("[WP] READY %s %u %08X\n", name, (unsigned)sz, (unsigned)crc);
        return 1;
    }
    if (strncmp(line, "WP_DATA ", 8) == 0) {
        if (!s_wp_rx.active || !s_wp_rx.fp) {
            printf("[WP] ERR: 未开始传输\n");
            return 1;
        }
        unsigned long seq = 0;
        const char* p = line + 8;
        char* endp = nullptr;
        seq = strtoul(p, &endp, 10);
        if (!endp || *endp != ' ') {
            printf("[WP] ERR: WP_DATA 缺 seq\n");
            wp_rx_abort();
            return 1;
        }
        if ((uint32_t)seq != s_wp_rx.expected_seq) {
            printf("[WP] ERR: 序号错位 got=%lu expect=%u\n", seq, (unsigned)s_wp_rx.expected_seq);
            wp_rx_abort();
            return 1;
        }
        uint8_t raw[512];
        int n = wp_b64_decode(endp + 1, raw, sizeof(raw));
        if (n <= 0 || s_wp_rx.received_size + (uint32_t)n > s_wp_rx.expected_size) {
            printf("[WP] ERR: Base64 解码或长度超限 (seq=%lu n=%d)\n", seq, n);
            wp_rx_abort();
            return 1;
        }
        if (fwrite(raw, 1, (size_t)n, s_wp_rx.fp) != (size_t)n) {
            printf("[WP] ERR: TF 卡写入失败\n");
            wp_rx_abort();
            return 1;
        }
        s_wp_rx.crc_state = wp_crc32_update(s_wp_rx.crc_state, raw, (size_t)n);
        s_wp_rx.received_size += (uint32_t)n;
        s_wp_rx.expected_seq++;
        return 1;
    }
    if (strncmp(line, "WP_END", 6) == 0) {
        if (!s_wp_rx.active || !s_wp_rx.fp) {
            printf("[WP] ERR: 无进行中的壁纸传输\n");
            return 1;
        }
        unsigned long end_crc = s_wp_rx.expected_crc;
        if (line[6] == ' ') (void)sscanf(line + 7, "%lx", &end_crc);
        fclose(s_wp_rx.fp);
        s_wp_rx.fp = nullptr;
        const uint32_t actual_crc = s_wp_rx.crc_state ^ 0xFFFFFFFFu;
        if (s_wp_rx.received_size != s_wp_rx.expected_size ||
            actual_crc != s_wp_rx.expected_crc ||
            (uint32_t)end_crc != actual_crc) {
            printf("[WP] ERR: 校验失败 size=%u/%u crc=%08X/%08X\n",
                   (unsigned)s_wp_rx.received_size, (unsigned)s_wp_rx.expected_size,
                   (unsigned)actual_crc, (unsigned)s_wp_rx.expected_crc);
            wp_rx_abort();
            return 1;
        }
        remove(s_wp_rx.final_path);
        if (rename(s_wp_rx.part_path, s_wp_rx.final_path) != 0) {
            printf("[WP] ERR: 重命名失败\n");
            wp_rx_abort();
            return 1;
        }
        char saved_path[CPET_WALLPAPER_PATH_MAX];
        snprintf(saved_path, sizeof(saved_path), "%s", s_wp_rx.final_path);
        memset(&s_wp_rx, 0, sizeof(s_wp_rx));

        cpet_config_t* cfg = config_store_global();
        snprintf(cfg->wallpaper_path, sizeof(cfg->wallpaper_path), "%s", saved_path);
        cfg->wallpaper_id = WP_CUSTOM;
        nvs_save_cfg_json(cfg);
        const bool loaded = cpet_load_custom_wallpaper(saved_path);
        printf("[WP] OK %s CRC=%08X loaded=%d\n", saved_path, (unsigned)actual_crc, loaded ? 1 : 0);
        return 1;
    }
    return 0;
}

extern "C" bool cpet_chat_turn(const char* user_msg, char* out_say, size_t say_cap);
extern "C" bool cpet_run_build_pipeline(const char* app_id, const char* user_spec,
                                        char* out_reason, size_t reason_cap);
extern "C" bool cpet_run_ai_painter(const char* preferred_service, const char* prompt,
                                    char* out_hint, size_t hint_cap);
extern "C" void cpet_on_key_gesture(uint8_t key_index, int gesture_code);
extern "C" void cpet_on_touch_gesture(int ev_code, int tx, int ty, int gesture_code);

/* TAG 已前置定义在文件顶部 */
/* ══════════════════════════════════════════════════════════════════════════
 * v0.8.83：`app_invoke` 的**执行汇点**
 *
 * 🔴 背景：`app_invoke` 此前只做准入、**从不执行** —— AI 拿到"成功"
 *    而什么都没发生（见 `sandbox_vm.h` 里 `RunCtl::app_invoke_sink` 的说明）。
 *
 * 🔴 **本函数现在返回 0（拒绝）—— 这是刻意的，而且比以前诚实。**
 *
 *    原因：本固件**不内置 T2 应用**。按项目约定，基座只提供**能力**
 *    （见 `功能分级与能力框架.md` 与用户对"基座与扩展应用的边界"的要求），
 *    具体应用由用户/以 AI 自行按需创造。而 `app_invoke` 的白名单
 *    （`music` / `voice` / `gallery`）是**权限契约**，不是实现。
 *
 *    ⇒ 于是语义变成：**"这件事被授权了，但当前没有提供者"** ——
 *      报 `FAULT_NO_PROVIDER`（**正常终态**：不回滚、不拉黑），
 *      AI 因此知道"不是我的程序写错了，而是这台设备没有那个应用"。
 *
 *    ⚠️ 这比旧行为**严格更好**：旧行为是**报成功而什么都没做**，
 *      AI 无从修正；现在是"明确告诉它缺什么"。
 *
 *    ⚠️ 将来接上 T2 应用时，**只需要在这里分发** ——
 *      VM、沙盒、准入、资源仲裁都不用再改。
 * ══════════════════════════════════════════════════════════════════════════ */
/* ⚠️ `TAG` 在本文件**后面**才定义（L95），而 `ESP_LOG*` 需要它在作用域内。
 *    所以在汇点前面先声明一次 —— 否则报 "TAG was not declared"，
 *    而错误指向的是日志语句、不是缺声明。 */
static int app_invoke_sink_dispatch(const char* app, const char* action, void* user) {
    (void)user;
    /* ⚠️ 只记录、不执行：日志能让用户看到"AI 请求了哪个应用动作"，
     *    而"没接上"这件事**必须可见**，否则又回到"安静地什么都没发生"。 */
    ESP_LOGI(TAG, "🔔 AI 请求应用动作：%s.%s（**当前无 T2 应用提供者** -> 报 NO_PROVIDER）",
             app ? app : "?", action ? action : "?");
    return 0;
}
#include "i2s_in.h"               /* v0.8.80: 设备侧 I2S 采集 */   /* v0.8.79: 采集侧接上音频电平 */   /* MIG(ML-0301): 让 proactive_engine 真正跑起来 */

/* ══════════════════════════════════════════════════════════════════════════
 * 软件生命周期：开机自动运行 active 应用 MIG(ML-0102)
 *
 * 为什么需要它：草稿区里程序能装进 LittleFS、也能从串口 REPL 手动 RUN，
 * 但**没有任何"开机自动跑"的调度** ⇒ "多次运行 / 掉电续跑"不成立。
 *
 * 这里只做编排；**选择策略**在 boot_select_core（纯逻辑，35 项宿主测试）：
 *   boot 标记优先 → boot_priority 降序 → last_active_ts 降序
 *   ＋ 启动黑名单（上次开机跑它就崩 ⇒ 本次跳过），防止"开机即崩→重启"死循环。
 * ══════════════════════════════════════════════════════════════════════════ */
static bootsel::Blacklist s_boot_bl;
static bool              s_boot_ready = false;

static void cpet_boot_load_meta(bootsel::AppMeta* out, size_t cap, size_t& n) {
    n = 0;
    JsonDocument m;
    if (!program_store.list(m)) return;
    /* 注意：必须取 JsonObjectConst 视图，否则迭代器给出 JsonPair（非 const），
     * 而 kv.value().as<JsonObjectConst>() 需要 JsonPairConst（ArduinoJson v7）。 */
    JsonObjectConst apps = m["apps"].as<JsonObjectConst>();
    if (apps.isNull()) return;

    for (JsonPairConst kv : apps) {
        if (n >= cap) break;
        JsonObjectConst a = kv.value().as<JsonObjectConst>();
        /* 判定"已安装"：manifest 里有 active 版本号即可（>=1） */
        int active = a["active"] | 0;
        if (active < 1) continue;

        bootsel::AppMeta& e = out[n];
        memset(&e, 0, sizeof(e));
        strncpy(e.app_id, kv.key().c_str(), bootsel::APP_ID_MAX - 1);
        e.installed      = true;
        /* 版本被标 crashed ⇒ 视为崩溃（run_active 遇 fault 会写这个标记） */
        const char* st = a["status"] | "";
        e.crashed        = (strcmp(st, "crashed") == 0);
        /* MIG(ML-0269)：**持久化**禁令。这是跨重启的那一半 ——
         * 内存黑名单（s_boot_bl）只能防同一次开机内的重试。 */
        e.boot_blocked   = (a["boot_blocked"] | false) == true;
        e.boot_wanted    = (a["boot"] | false) || (a["autostart"] | false);
        e.boot_priority  = (uint16_t)(a["boot_priority"] | 0);
        e.last_active_ts = (uint32_t)(a["last_active_ts"] | 0);
        ++n;
    }
}

extern "C" void cpet_boot_run_active(void) {
    if (!boot_phase_allows_ai_autostart(&s_boot_view)) {
        ESP_LOGI(TAG, "开机自启：当前处于 %s（safe=%d），跳过 AI 自启",
                 boot_phase_name(s_boot_view.phase),
                 (int)s_boot_view.safe_mode_active);
        return;
    }
    if (!s_boot_ready) {
        bootsel::blacklist_clear(s_boot_bl);
        s_boot_ready = true;
    }

    static bootsel::AppMeta metas[16];
    size_t n = 0;
    cpet_boot_load_meta(metas, sizeof(metas) / sizeof(metas[0]), n);
    if (n == 0) {
        ESP_LOGI(TAG, "开机自启：程序存储为空，跳过");
        return;
    }

    const char* view[bootsel::BOOT_BLACKLIST_MAX];
    size_t k = bootsel::blacklist_view(s_boot_bl, view, bootsel::BOOT_BLACKLIST_MAX);

    bootsel::SelectResult sel = bootsel::select_boot_app(metas, n, view, k);
    if (!sel.ok || sel.reason != bootsel::Reason::OK) {
        ESP_LOGI(TAG, "开机自启：无明确标记 boot_wanted 的应用（装了 %u 个，reason=%s），跳过自启",
                 (unsigned)n, bootsel::reason_name(sel.reason));
        return;
    }

    ESP_LOGI(TAG, "开机自启：选择 '%s'（priority=%u reason=%s）",
             sel.app_id, (unsigned)sel.priority, bootsel::reason_name(sel.reason));

    if (program_store.launch(sel.app_id, *cpet_hal(), nullptr)) {
        (void)app_scheduler_start_fg(&s_sched, sel.app_id);
        strncpy(s_ui_pages_model.fg_skill_id, sel.app_id, sizeof(s_ui_pages_model.fg_skill_id) - 1);
        ESP_LOGI(TAG, "开机自启：'%s' 已点火（切片执行，主循环保持响应）", sel.app_id);
    } else {
        ESP_LOGE(TAG, "❌ 开机自启：'%s' 启动失败（装载失败或已有程序在跑）", sel.app_id);
        bootsel::blacklist_add(s_boot_bl, sel.app_id);
    }
}

/* ── v0.17.0：记忆与配置持久化辅助 ── */
static void cpet_save_memory_and_cfg(void) {
    static EXT_RAM_BSS_ATTR char mbuf[4096];
    if (memory_store_to_json(&s_memory_store, mbuf, sizeof(mbuf))) {
        FILE* fp = fopen("/ailib/mind/core.json", "wb");
        if (!fp) fp = fopen("/littlefs/mind_core.json", "wb");
        if (fp) {
            fwrite(mbuf, 1, strlen(mbuf), fp);
            fclose(fp);
        }
    }
    nvs_save_cfg_json(config_store_global());
}

extern "C" void cpet_save_cfg_nvs(void) {
    nvs_save_cfg_json(config_store_global());
}

/* ── AI 三档权限硬件控制统一调度器（全部过 mcp_tool_authorize_mode，USER_ONLY 100% Fail-Closed）── */
extern "C" bool cpet_exec_mcp_hw_tool(const char* tool_json,
                                      mcp_caller_t caller,
                                      const mcp_user_auth_t* auth,
                                      char* out_msg,
                                      size_t msg_cap) {
    if (out_msg && msg_cap) out_msg[0] = '\0';
    if (!tool_json || !tool_json[0]) return false;

    JsonDocument tdoc;
    if (deserializeJson(tdoc, tool_json) != DeserializationError::Ok || !tdoc.is<JsonObject>()) {
        if (out_msg && msg_cap) snprintf(out_msg, msg_cap, "硬件工具参数 JSON 解析失败");
        return false;
    }

    const char* tool = tdoc["tool"] | (tdoc["name"] | "");
    cpet_config_t* cfg = config_store_global();
    const uint8_t pm = (cfg && cfg->ai_perm_mode <= 2u) ? cfg->ai_perm_mode : MCP_AI_PERM_STANDARD;
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    const int32_t arg_param = tdoc["ms"] | (tdoc["brightness"] | (tdoc["level"] | 0));

    mcp_policy_verdict_t verdict = {};
    if (!mcp_tool_authorize_mode(tool, caller, pm, auth, now_ms, arg_param, &verdict)) {
        ESP_LOGW(TAG, "[AI-PERM] 工具拦截 tool=%s mode=%u code=%d reason=%s",
                 tool, (unsigned)pm, (int)verdict.code, verdict.reason);
        if (out_msg && msg_cap) snprintf(out_msg, msg_cap, "%s", verdict.reason);
        return false;
    }

    if (strcmp(tool, "display_brightness") == 0) {
        int br = tdoc["brightness"] | (tdoc["level"] | (tdoc["val"] | 160));
        if (br < 20) br = 20;   /* 硬物理下限 20 防黑屏失联 */
        if (br > 255) br = 255;
        (void)amoled_set_brightness((uint8_t)br);
        if (cfg) {
            cfg->brightness = (uint8_t)br;
            nvs_save_cfg_json(cfg);
        }
        s_lvgl_dirty = true;
        ESP_LOGI(TAG, "[AI-HW] display_brightness -> %d", br);
        if (out_msg && msg_cap) snprintf(out_msg, msg_cap, "屏幕亮度已调至 %d", br);
        return true;
    }

    if (strcmp(tool, "haptic_pattern") == 0) {
        const char* pat = tdoc["pattern"] | "tap";
        uint8_t pat_id = 5u; /* tap */
        if (strcmp(pat, "double") == 0) pat_id = 1u;
        else if (strcmp(pat, "alert") == 0) pat_id = 2u;
        else if (strcmp(pat, "celebrate") == 0) pat_id = 3u;
        else if (strcmp(pat, "heartbeat") == 0) pat_id = 4u;
        const uint8_t lvl = (cfg && cfg->poke_fx.vib_level <= 2u) ? cfg->poke_fx.vib_level : 1u;
        if (HardwareHal* h = cpet_hal()) {
            h->vibrate_pattern(pat_id, lvl);
        } else {
            (void)power_vibrate_pattern(pat_id, lvl);
        }
        ESP_LOGI(TAG, "[AI-HW] haptic_pattern -> %s (id=%u, lvl=%u)", pat, (unsigned)pat_id, (unsigned)lvl);
        if (out_msg && msg_cap) snprintf(out_msg, msg_cap, "已触发震动节奏: %.24s", pat);
        return true;
    }

    if (strcmp(tool, "rgb_led_set") == 0) {
        if (cfg && !cfg->led_enabled) {
            if (out_msg && msg_cap) snprintf(out_msg, msg_cap, "灯效总开关已关闭");
            return false;
        }
        int r = 0, g = 0, b = 0;
        if (tdoc["color"].is<JsonArrayConst>() && tdoc["color"].as<JsonArrayConst>().size() >= 3) {
            JsonArrayConst arr = tdoc["color"].as<JsonArrayConst>();
            r = arr[0] | 0; g = arr[1] | 0; b = arr[2] | 0;
        } else if (!tdoc["rgb"].isNull()) {
            uint32_t raw = tdoc["rgb"] | 0u;
            r = (int)((raw >> 16) & 0xFFu);
            g = (int)((raw >> 8) & 0xFFu);
            b = (int)(raw & 0xFFu);
        } else {
            r = tdoc["r"] | 0; g = tdoc["g"] | 0; b = tdoc["b"] | 0;
        }
        auto clamp255 = [](int v) -> int { return (v < 0) ? 0 : ((v > 255) ? 255 : v); };
        r = clamp255(r);
        g = clamp255(g);
        b = clamp255(b);
        int bri = tdoc["brightness"] | (tdoc["level"] | 100);
        if (bri < 0) bri = 0;
        if (bri > 100) bri = 100;
        /* 硬亮度上限：WS2812 单通道最多放行 50% (128/255) 占空比，防止刺眼/过流 */
        const uint8_t sr = (uint8_t)((r * bri) / 200);
        const uint8_t sg = (uint8_t)((g * bri) / 200);
        const uint8_t sb = (uint8_t)((b * bri) / 200);
        const uint32_t rgb24 = ((uint32_t)sr << 16) | ((uint32_t)sg << 8) | (uint32_t)sb;
        int dur_ms = tdoc["ms"] | 0;
        if (dur_ms < 0) dur_ms = 0;
        if (dur_ms > 5000) dur_ms = 5000;
        if (HardwareHal* h = cpet_hal()) {
            if (dur_ms > 0) h->led_pulse(rgb24, (uint16_t)dur_ms);
            else h->led_set(rgb24);
        }
        ESP_LOGI(TAG, "[AI-HW] rgb_led_set -> #%06lX (bri=%d%% ms=%d)",
                 (unsigned long)rgb24, bri, dur_ms);
        if (out_msg && msg_cap) snprintf(out_msg, msg_cap, "RGB 灯光已设置 (#%06lX)", (unsigned long)rgb24);
        return true;
    }

    if (strcmp(tool, "audio_control") == 0) {
        const char* act = tdoc["action"] | (tdoc["cmd"] | "toggle");
        if (!tdoc["volume"].isNull() || strcmp(act, "volume") == 0 || strcmp(act, "vol") == 0) {
            int vol = tdoc["volume"] | (tdoc["val"] | (int)s_music_vol);
            if (vol < 0) vol = 0;
            if (vol > 100) vol = 100;
            s_music_vol = (uint8_t)vol;
            audioplay::audio_out.set_volume(s_music_vol);
            if (HardwareHal* h = cpet_hal()) h->a2dp_volume(s_music_vol);
            music_sync_ui();
            ui_pages_render_invalidate();
            ESP_LOGI(TAG, "[AI-HW] audio_control volume -> %u%%", (unsigned)s_music_vol);
            if (out_msg && msg_cap) snprintf(out_msg, msg_cap, "音量已调至 %u%%", (unsigned)s_music_vol);
            return true;
        }
        if (strcmp(act, "next") == 0) {
            on_ui_music_action(UI_MUSIC_ACT_NEXT, 0, nullptr);
        } else if (strcmp(act, "prev") == 0) {
            on_ui_music_action(UI_MUSIC_ACT_PREV, 0, nullptr);
        } else if (strcmp(act, "play") == 0) {
            const audioplay::State st = audioplay::audio_out.state();
            if (st != audioplay::State::PLAYING && st != audioplay::State::STALLED) {
                on_ui_music_action(UI_MUSIC_ACT_PLAY_PAUSE, 0, nullptr);
            }
        } else if (strcmp(act, "pause") == 0) {
            const audioplay::State st = audioplay::audio_out.state();
            if (st == audioplay::State::PLAYING || st == audioplay::State::STALLED) {
                on_ui_music_action(UI_MUSIC_ACT_PLAY_PAUSE, 0, nullptr);
            }
        } else {
            on_ui_music_action(UI_MUSIC_ACT_PLAY_PAUSE, 0, nullptr);
        }
        ESP_LOGI(TAG, "[AI-HW] audio_control action -> %s", act);
        if (out_msg && msg_cap) snprintf(out_msg, msg_cap, "已执行音乐控制: %.24s", act);
        return true;
    }

    if (strcmp(tool, "imu_mode_set") == 0) {
        const bool fast = (tdoc["fast"] | false) ||
                          (tdoc["imu_fast"] | false) ||
                          ((tdoc["hz"] | 1) >= 10);
        s_ai_imu_fast_pin = fast;
        cpet_set_imu_fast(program_store.running() || s_ai_imu_fast_pin);
        ESP_LOGI(TAG, "[AI-HW] imu_mode_set -> %s", fast ? "20Hz" : "1Hz");
        if (out_msg && msg_cap) snprintf(out_msg, msg_cap, "IMU 采样已切至 %s", fast ? "20Hz" : "1Hz");
        return true;
    }

    if (strcmp(tool, "baro_calibrate") == 0) {
        int floor_i = tdoc["floor"] | 1;
        if (floor_i == 0 || floor_i < -5 || floor_i > 30) {
            if (out_msg && msg_cap) snprintf(out_msg, msg_cap, "楼层无效，需在 -5..30 且非 0");
            return false;
        }
        float p_hpa = s_baro_floor.last_p_hpa;
        if (!baro_floor_pressure_valid(p_hpa)) {
            if (HardwareHal* hb = cpet_hal()) {
                p_hpa = (float)hb->sensor_read(SensorId::PRESSURE) / 100.0f;
            }
        }
        if (!baro_floor_calibrate(&s_baro_floor, p_hpa, (int8_t)floor_i, now_ms)) {
            if (out_msg && msg_cap) snprintf(out_msg, msg_cap, "气压无效，无法标定楼层");
            return false;
        }
        nvs_save_baro_p0(s_baro_floor.p0_hpa);
        if (loc_share_is_initialized()) {
            loc_share_set_floor(s_baro_floor.current_floor);
        }
        s_radar_cache_dirty = true;
        s_lvgl_dirty = true;
        ESP_LOGI(TAG, "[AI-HW] baro_calibrate %dF -> p0=%.2f hPa",
                 floor_i, (double)s_baro_floor.p0_hpa);
        if (out_msg && msg_cap) snprintf(out_msg, msg_cap, "已完成 %dF 气压标定", floor_i);
        return true;
    }

    if (out_msg && msg_cap) snprintf(out_msg, msg_cap, "工具暂未绑定本地执行器: %.24s", tool);
    return false;
}

static bool finish_build_install_and_launch(const char* app_id,
                                            const char* user_spec,
                                            uint32_t cur_ver,
                                            char* out_reason,
                                            size_t reason_cap) {
    char err[128] = {0};
    if (!program_store.install(app_id, s_bpipe.verified_json,
                               strlen(s_bpipe.verified_json), err, sizeof(err))) {
        if (out_reason && reason_cap) utf8_safe_copy(out_reason, reason_cap, err);
        utf8_safe_copy(s_ide_build_status, sizeof(s_ide_build_status), "[试验功能] 安装写入失败");
        s_lvgl_dirty = true;
        return false;
    }
    const uint32_t new_ver = cur_ver + 1u;
    (void)shared_mem_record_app_event(
        &s_memory_store,
        (cur_ver == 0u) ? APP_EVT_CREATED : APP_EVT_EDITED,
        app_id, app_id, new_ver, user_spec);
    cpet_save_memory_and_cfg();

    if (!program_store.running() &&
        program_store.launch(app_id, *cpet_hal(), nullptr)) {
        (void)app_scheduler_start_fg(&s_sched, app_id);
        utf8_safe_copy(s_ui_pages_model.fg_skill_id,
                       sizeof(s_ui_pages_model.fg_skill_id), app_id);
        portENTER_CRITICAL(&s_stage_mux);
        stage_reset_locked(true, app_id);
        portEXIT_CRITICAL(&s_stage_mux);
    }
    snprintf(s_ide_build_status, sizeof(s_ide_build_status),
             "[试验功能] %s v%u 已就绪", app_id, (unsigned)new_ver);
    utf8_trim_incomplete_tail(s_ide_build_status);
    ide_mark_skills_dirty();
    s_lvgl_dirty = true;
    return true;
}

static bool is_safe_job_id(const char* s) {
    if (!s || !s[0]) return false;
    size_t n = 0;
    for (; s[n] && n < 64u; ++n) {
        const char c = s[n];
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
                        (c >= 'A' && c <= 'Z') || c == '_' || c == '-';
        if (!ok) return false;
    }
    return n > 0 && s[n] == '\0';
}

/* 云端数字孪生 AI 造功能优先通道：POST /v1/ai/build_job -> 1.5s 短轮询 GET -> 本地沙箱校验；
 * 任一环节 429/503/404/不可达/校验未过时返回 false，由调用方无缝回退到本地直连 DeepSeek。 */
static bool try_cloud_twin_build(const char* app_id,
                                 const char* user_spec,
                                 uint8_t pm,
                                 uint32_t cur_ver,
                                 bool trace,
                                 char* out_reason,
                                 size_t reason_cap,
                                 bool* out_bpipe_touched) {
    if (out_bpipe_touched) *out_bpipe_touched = false;
    char relay_url[LOC_URL_MAX] = {0};
    if (!loc_share_get_server_url(relay_url, sizeof(relay_url)) || relay_url[0] == '\0') {
        return false;
    }
    size_t ulen = strlen(relay_url);
    while (ulen > 0 && relay_url[ulen - 1] == '/') {
        relay_url[--ulen] = '\0';
    }
    if (ulen == 0) return false;

    auto trace_msg = [trace](const char* msg) {
        printf("%s\n", msg);
        if (trace) cpet_build_trace_ui(msg);
    };

    const char* dev_id = loc_share_get_device_id();
    const char* dev_tok = loc_share_get_device_token();
    const cpet_config_t* cfg = config_store_global();
    const char* eff_id = (dev_id && dev_id[0]) ? dev_id : (cfg ? cfg->pet_id : "");

    char post_url[LOC_URL_MAX + 32];
    snprintf(post_url, sizeof(post_url), "%s/v1/ai/build_job", relay_url);

    JsonDocument jreq;
    jreq["device_id"] = eff_id;
    jreq["device_token"] = dev_tok ? dev_tok : "";
    jreq["app_id"] = app_id;
    jreq["prompt"] = user_spec;
    jreq["ai_perm_mode"] = (int)pm;
    String job_body, post_resp;
    serializeJson(jreq, job_body);

    trace_msg("[云端孪生 1/4] 提交 410x502 数字孪生构建任务...");
    int post_st = 0;
    if (!net_proxy.http_request("POST", post_url, "{\"Content-Type\":\"application/json\"}",
                                job_body.c_str(), post_resp, &post_st, 15000) ||
        (post_st != 200 && post_st != 202)) {
        if (post_st == 429) {
            trace_msg("[云端孪生] 云端限额已满(429)，无缝切换本地生成...");
        } else if (post_st == 503) {
            trace_msg("[云端孪生] 云端队列繁忙(503)，无缝切换本地生成...");
        } else {
            char msg[96];
            snprintf(msg, sizeof(msg), "[云端孪生] 服务暂不可用(%d)，无缝回退本地生成...", post_st);
            trace_msg(msg);
        }
        return false;
    }

    JsonDocument pdoc_init;
    if (deserializeJson(pdoc_init, post_resp) != DeserializationError::Ok) {
        trace_msg("[云端孪生] 任务回执解析失败，回退本地生成...");
        return false;
    }
    const char* job_id = pdoc_init["job_id"] | "";
    if (!is_safe_job_id(job_id)) {
        trace_msg("[云端孪生] 缺少有效 job_id，回退本地生成...");
        return false;
    }

    char poll_url[LOC_URL_MAX + 96];
    snprintf(poll_url, sizeof(poll_url), "%s/v1/ai/build_job/%s", relay_url, job_id);

    int err_streak = 0;
    for (int poll = 0; poll < 30; ++poll) {
        vTaskDelay(pdMS_TO_TICKS(1500));
        String poll_resp;
        int poll_st = 0;
        if (!net_proxy.http_request("GET", poll_url, "{\"Accept\":\"application/json\"}",
                                    nullptr, poll_resp, &poll_st, 10000)) {
            if (poll_st == 404 || poll_st == 429 || poll_st == 503 || poll_st == 401 || ++err_streak >= 3) {
                char msg[96];
                snprintf(msg, sizeof(msg), "[云端孪生] 轮询中断(%d)，回退本地生成...", poll_st);
                trace_msg(msg);
                return false;
            }
            continue;
        }
        err_streak = 0;

        JsonDocument pdoc;
        if (deserializeJson(pdoc, poll_resp) != DeserializationError::Ok) {
            continue;
        }
        const char* status = pdoc["status"] | "";
        const char* stage_msg = pdoc["stage_msg"] | "";
        int stage = pdoc["stage"] | 0;
        if (stage_msg[0]) {
            char line[128];
            snprintf(line, sizeof(line), "[云端孪生 %d/4] %.88s",
                     (stage >= 1 && stage <= 4) ? stage : 2, stage_msg);
            utf8_trim_incomplete_tail(line);
            trace_msg(line);
        } else if (stage == 2) {
            trace_msg("[云端孪生 2/4] 410x502 渲染自检...");
        } else if (stage == 3) {
            trace_msg("[云端孪生 3/4] 视觉自动调优...");
        }

        if (strcmp(status, "done") == 0) {
            String dsl_str;
            JsonVariantConst dsl_v = pdoc["s3_dsl_json"];
            if (dsl_v.is<const char*>()) {
                dsl_str = dsl_v.as<const char*>();
            } else if (dsl_v.is<JsonObjectConst>()) {
                serializeJson(dsl_v, dsl_str);
            }
            if (dsl_str.length() == 0) {
                trace_msg("[云端孪生] 返回空 DSL，回退本地生成...");
                return false;
            }
            trace_msg("[Build 3/4] 云端孪生产物送入本地沙箱校验...");
            if (out_bpipe_touched) *out_bpipe_touched = true;
            const bpipe_state_t st = build_pipeline_on_reply(&s_bpipe, &s_kb_store, dsl_str.c_str());
            if (st == BPIPE_STATE_READY) {
                trace_msg("[Build 4/4] 安装并启动云端孪生应用...");
                return finish_build_install_and_launch(app_id, user_spec, cur_ver, out_reason, reason_cap);
            }
            trace_msg("[云端孪生] 产物未通过本地安全校验，自动回退本地生成...");
            return false;
        }
        if (strcmp(status, "failed") == 0 || strcmp(status, "error") == 0) {
            trace_msg("[云端孪生] 云端构建未通过，自动回退本地生成...");
            return false;
        }
    }
    trace_msg("[云端孪生] 等待超时，自动回退本地生成...");
    return false;
}

/* ── v0.17.0：自编程 2.0 闭环管线设备侧执行入口 ── */
extern "C" bool cpet_run_build_pipeline(const char* app_id, const char* user_spec,
                                        char* out_reason, size_t reason_cap) {
    if (out_reason && reason_cap) out_reason[0] = '\0';
    if (!app_id || !app_id[0] || !user_spec || !user_spec[0]) return false;

    const cpet_config_t* cfg = config_store_global();
    const bool trace = (!cfg || cfg->show_build_trace);
    if (cfg && !cfg->ai_enabled) {
        if (out_reason && reason_cap) snprintf(out_reason, reason_cap, "AI 全局开关已关闭 (AI OFF)");
        printf("[AI] 全局开关已关闭 (AI OFF)，已拦截自编程请求\n");
        return false;
    }
    const uint8_t pm = (cfg && cfg->ai_perm_mode <= 2u) ? cfg->ai_perm_mode : MCP_AI_PERM_STANDARD;
    {
        if (pm == MCP_AI_PERM_MINIMAL || !mcp_tool_check_mode("canvas_draw", MCP_CALLER_AI, pm)) {
            if (out_reason && reason_cap) {
                snprintf(out_reason, reason_cap, "极简模式禁止 AI 自编程，请在设置中切换到「标准」或「创造」");
            }
            printf("[AI-PERM] MINIMAL 模式拦截自编程请求 (%s)\n", app_id);
            return false;
        }
    }

    {
        const cpet_net_status_t* ns = cpet_net_status_get();
        if (!ns || !ns->online) {
            if (out_reason && reason_cap) {
                snprintf(out_reason, reason_cap, "当前未联网，请先在设置中连接 Wi-Fi 后再试");
            }
            utf8_safe_copy(s_ide_build_status, sizeof(s_ide_build_status), "当前未联网，请先连接 Wi-Fi");
            s_lvgl_dirty = true;
            printf("[Build] ❌ 当前未联网，已快速失败 (%s)\n", app_id);
            return false;
        }
    }

    auto emit_trace = [trace](const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
        if (!trace) return;
        char buf[128];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        utf8_trim_incomplete_tail(buf);
        printf("%s\n", buf);
        cpet_build_trace_ui(buf);
    };

    emit_trace("[Build 1/4] 构造提示词与能力路由 (%s)...", app_id);
    ai_engine.ensure_api_key(false);
    uint32_t cur_ver = 0;
    {
        JsonDocument mdoc;
        if (program_store.list(mdoc)) {
            JsonArrayConst arr = mdoc["apps"].as<JsonArrayConst>();
            if (!arr.isNull()) {
                for (JsonObjectConst a : arr) {
                    const char* k = a["app_id"] | "";
                    if (k[0] && strcmp(k, app_id) == 0) {
                        const int act = a["active"] | 0;
                        if (act > 0) cur_ver = (uint32_t)act;
                        break;
                    }
                }
            } else {
                JsonObjectConst a = mdoc["apps"][app_id].as<JsonObjectConst>();
                if (!a.isNull()) {
                    const int act = a["active"] | 0;
                    if (act > 0) cur_ver = (uint32_t)act;
                }
            }
        }
    }
    static CPET_EXT_BSS char build_mem_prompt[1536];
    static EXT_RAM_BSS_ATTR char prompt_buf[1536];
    static EXT_RAM_BSS_ATTR char full_build_prompt[3072];
    (void)shared_mem_build_vibecoding_prompt(&s_memory_store, app_id, app_id, cur_ver,
                                             build_mem_prompt, sizeof(build_mem_prompt));
    if (build_pipeline_start(&s_bpipe, &s_kb_store, user_spec,
                             prompt_buf, sizeof(prompt_buf)) == 0) {
        if (out_reason && reason_cap) snprintf(out_reason, reason_cap, "自编程提示词构造失败");
        return false;
    }
    utf8_safe_copy(s_bpipe.app_id, sizeof(s_bpipe.app_id), app_id);
    s_bpipe.ai_perm_mode = pm;

    bool cloud_touched_bpipe = false;
    if (try_cloud_twin_build(app_id, user_spec, pm, cur_ver, trace,
                             out_reason, reason_cap, &cloud_touched_bpipe)) {
        return true;
    }
    if (cloud_touched_bpipe) {
        (void)build_pipeline_start(&s_bpipe, &s_kb_store, user_spec, prompt_buf, sizeof(prompt_buf));
        utf8_safe_copy(s_bpipe.app_id, sizeof(s_bpipe.app_id), app_id);
        s_bpipe.ai_perm_mode = pm;
    }

    if (build_mem_prompt[0]) {
        snprintf(full_build_prompt, sizeof(full_build_prompt), "%s\n%s",
                 build_mem_prompt, prompt_buf);
        cpet_utf8_sanitize_inplace(full_build_prompt, true);
    } else {
        utf8_safe_copy(full_build_prompt, sizeof(full_build_prompt), prompt_buf);
    }

    const char* cur_prompt = full_build_prompt;
    for (int round = 0; round <= BUILD_MAX_REPAIR_ROUNDS; ++round) {
        if (round == 0) {
            emit_trace("[Build 2/4] 请求云端 AI 生成方案...");
        } else {
            emit_trace("[Build 2/4] 自动修复第 %d/%d 轮 (原因: %.48s)",
                       round, BUILD_MAX_REPAIR_ROUNDS,
                       s_bpipe.last_error[0] ? s_bpipe.last_error : "校验未通过");
        }
        JsonDocument req;
        JsonArray msgs = req["messages"].to<JsonArray>();
        JsonObject m = msgs.add<JsonObject>();
        m["role"] = "user";
        m["content"] = cur_prompt;

        String body, resp, content;
        ai_engine.build_turns_body("dsl", msgs, true, body);
        if (!net_proxy.deepseek(body, resp, 45000) || !ai_engine.parse_chat_reply(resp.c_str(), content)) {
            if (out_reason && reason_cap) snprintf(out_reason, reason_cap, "自编程网络或响应解析失败");
            utf8_safe_copy(s_ide_build_status, sizeof(s_ide_build_status), "[试验功能] 网络或响应解析失败");
            s_lvgl_dirty = true;
            return false;
        }

        emit_trace("[Build 3/4] 本地沙箱校验与安全检查...");
        bpipe_state_t st = build_pipeline_on_reply(&s_bpipe, &s_kb_store, content.c_str());
        if (st == BPIPE_STATE_READY) {
            emit_trace("[Build 4/4] 安装并启动应用 (%s)...", app_id);
            return finish_build_install_and_launch(app_id, user_spec, cur_ver, out_reason, reason_cap);
        }
        if (st == BPIPE_STATE_UNSUPPORTED || st == BPIPE_STATE_FAILED) {
            if (out_reason && reason_cap) {
                utf8_safe_copy(out_reason, reason_cap,
                               s_bpipe.last_error[0] ? s_bpipe.last_error : "自编程超出能力或修复未通过");
            }
            /* 试验功能预期管理人设 */
            utf8_safe_copy(s_ide_build_status, sizeof(s_ide_build_status), "[试验功能] 超出能力范围");
            s_lvgl_dirty = true;
            return false;
        }
        cur_prompt = s_bpipe.repair_prompt;
    }
    utf8_safe_copy(s_ide_build_status, sizeof(s_ide_build_status), "[试验功能] 构建未通过");
    s_lvgl_dirty = true;
    return false;
}

/* ── v0.17.0：云端 AI 绘图全链路（请求组装 -> 下载 -> RGB565 解码 -> 画布相框渲染）── */
extern "C" bool cpet_run_ai_painter(const char* preferred_service, const char* prompt,
                                    char* out_hint, size_t hint_cap) {
    if (out_hint && hint_cap) out_hint[0] = '\0';
    if (usb_msc_is_active() || sd_card_is_via_msc()) {
        if (out_hint && hint_cap) snprintf(out_hint, hint_cap, "U盘模式中禁用绘图落卡");
        return false;
    }
    if (!prompt || !prompt[0]) return false;

    static EXT_RAM_BSS_ATTR ai_painter_req_t req;
    const uint32_t seed = (uint32_t)(esp_timer_get_time() / 1000ULL);
    if (!ai_painter_build_request(&s_web_reg, &s_web_vault, preferred_service,
                                  prompt, 160, 160, seed, &req)) {
        if (out_hint && hint_cap) snprintf(out_hint, hint_cap, "绘图请求构造被拒绝");
        return false;
    }
    if (out_hint && hint_cap) {
        snprintf(out_hint, hint_cap, "%s", req.cat_hint);
    }

    media_dl_result_t dlr;
    memset(&dlr, 0, sizeof(dlr));
    bool dl_ok = media_download(req.url, MEDIA_TYPE_IMAGE, 0, "ai_paint.img", 1, 25000, &dlr);
    web_tool_report_result(&s_web_reg, req.service_id, dlr.http_status, dl_ok);
    if (!dl_ok) {
        if (out_hint && hint_cap) snprintf(out_hint, hint_cap, "图片下载失败：%s", dlr.err);
        return false;
    }

    static EXT_RAM_BSS_ATTR uint8_t  raw_img[65536];
    static EXT_RAM_BSS_ATTR uint8_t  scratch_img[65536];
    static EXT_RAM_BSS_ATTR uint16_t rgb_img[160 * 160];
    int32_t rlen = media_store_read(MEDIA_TYPE_IMAGE, "ai_paint.img", raw_img, sizeof(raw_img));
    if (rlen <= 0) return false;

    /* 若返回的是含图片 URL 的 JSON（POST_JSON 模式），提取 URL 后二次拉取图片字节 */
    if (req.kind == WEB_TOOL_KIND_PAINTER_POST_JSON) {
        char img_url[URL_POLICY_MAX_LEN] = {0};
        if (!ai_painter_extract_image_url((const char*)raw_img, (size_t)rlen,
                                          img_url, sizeof(img_url))) {
            return false;
        }
        if (!media_download(img_url, MEDIA_TYPE_IMAGE, 0, "ai_paint.img", 1, 25000, &dlr)) {
            return false;
        }
        rlen = media_store_read(MEDIA_TYPE_IMAGE, "ai_paint.img", raw_img, sizeof(raw_img));
        if (rlen <= 0) return false;
    }

    if (!ai_painter_decode_image(raw_img, (size_t)rlen, 160, 160,
                                 scratch_img, sizeof(scratch_img),
                                 rgb_img, 160 * 160)) {
        if (out_hint && hint_cap) snprintf(out_hint, hint_cap, "图片格式解码未通过");
        return false;
    }

    (void)ui_engine.set_image(rgb_img, 160, 160, UICore::UI_IMG_CENTER, 96);
    if (ui_engine.renderer_ptr()->canvas) {
        (void)ai_painter_render_card(ui_engine.renderer_ptr(), rgb_img, 160, 160,
                                     prompt, req.cat_hint);
    }
    cpet_stage_notify_painter(rgb_img, 160, 160, prompt);
    return true;
}

/* ── v0.17.0：统一对话回合入口（首次破冰 / 结构化 JSON 信封 / 三层记忆 / 触发建技能与画画）── */
static bool try_handle_ai_wifi_command(const char* user_msg,
                                       const cpet_config_t* cfg,
                                       char* out_reply,
                                       size_t reply_cap) {
    if (!user_msg || !user_msg[0] || !out_reply || reply_cap == 0) return false;
    const char* p_conn = strstr(user_msg, "连接");
    if (!p_conn) return false;
    const char* q = p_conn + strlen("连接");
    while (*q == ' ' || *q == '\t') ++q;
    if (strncasecmp(q, "wi-fi", 5) == 0) q += 5;
    else if (strncasecmp(q, "wifi", 4) == 0) q += 4;
    else return false;

    while (*q == ' ' || *q == '\t' || *q == ':') ++q;
    if (strncmp(q, "：", 3) == 0) q += 3;
    while (*q == ' ' || *q == '\t') ++q;
    if (*q == '\0') return false;

    char ssid[33] = {0};
    char pass[65] = {0};
    const char* p_pw = strstr(q, "密码");
    if (p_pw) {
        size_t slen = (size_t)(p_pw - q);
        while (slen > 0 && (q[slen - 1] == ' ' || q[slen - 1] == '\t' || q[slen - 1] == ',')) slen--;
        if (slen >= sizeof(ssid)) slen = sizeof(ssid) - 1;
        memcpy(ssid, q, slen);
        ssid[slen] = '\0';

        const char* pw = p_pw + strlen("密码");
        while (*pw == ' ' || *pw == '\t' || *pw == ':') ++pw;
        if (strncmp(pw, "：", 3) == 0) pw += 3;
        while (*pw == ' ' || *pw == '\t') ++pw;
        size_t plen = strlen(pw);
        while (plen > 0 && (pw[plen - 1] == ' ' || pw[plen - 1] == '\t' ||
                            pw[plen - 1] == '\r' || pw[plen - 1] == '\n')) {
            plen--;
        }
        if (plen >= sizeof(pass)) plen = sizeof(pass) - 1;
        memcpy(pass, pw, plen);
        pass[plen] = '\0';
    } else {
        size_t slen = 0;
        while (q[slen] && q[slen] != ' ' && q[slen] != '\t' &&
               q[slen] != '\r' && q[slen] != '\n' && slen < sizeof(ssid) - 1) {
            ssid[slen] = q[slen];
            slen++;
        }
        ssid[slen] = '\0';
    }
    if (!ssid[0]) return false;

    const uint8_t pm = (cfg && cfg->ai_perm_mode <= 2u) ? cfg->ai_perm_mode : MCP_AI_PERM_STANDARD;
    const bool allowed = mcp_tool_check_mode("wifi_add_profile", MCP_CALLER_AI, pm);
    ESP_LOGI(TAG, "[AI-PERM] wifi_add_profile mode=%u allowed=%d ssid=%s",
             (unsigned)pm, allowed ? 1 : 0, ssid);
    if (!allowed) {
        snprintf(out_reply, reply_cap,
                 "添加 Wi-Fi「%.24s」需在设置切至「创造」模式（当前：%s），或直接在设置页配网。",
                 ssid, pm == MCP_AI_PERM_MINIMAL ? "极简" : "标准");
        return true;
    }
    (void)wifi_connect_with_cfg(ssid, pass, out_reply, reply_cap);
    return true;
}

extern "C" bool cpet_chat_turn_ex(const char* user_msg, char* out_say, size_t say_cap, bool record_chat) {
    if (out_say && say_cap) out_say[0] = '\0';
    if (!user_msg || !user_msg[0]) return false;

    cpet_config_t* cfg = config_store_global();
    const uint8_t pm = (cfg && cfg->ai_perm_mode <= 2u) ? cfg->ai_perm_mode : MCP_AI_PERM_STANDARD;
    const uint32_t now_sec = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    if (s_voice_skip_user_push) {
        s_voice_skip_user_push = false;
    } else if (record_chat) {
        chat_model_push(true, user_msg);
    }

    /* ① 若尚未完成首次破冰相识，仅真实用户对话走 first_meet 状态机 */
    if (record_chat && !cfg->first_meet_done) {
        first_meet_step_t st = first_meet_on_user_reply(&s_first_meet, cfg,
                                                        &s_memory_store, now_sec, user_msg);
        strncpy(s_ui_pages_model.pet_name, config_store_effective_pet_name(cfg),
                sizeof(s_ui_pages_model.pet_name) - 1);
        strncpy(s_ui_pages_model.bubble_text, s_first_meet.cat_utterance,
                sizeof(s_ui_pages_model.bubble_text) - 1);
        chat_model_push(false, s_first_meet.cat_utterance);
        if (out_say && say_cap) {
            snprintf(out_say, say_cap, "%s", s_first_meet.cat_utterance);
        }
        if (st == FM_STEP_DONE && s_first_meet.build_spec[0]) {
            char gen_id[24] = {0};
            char b_why[128] = {0};
            cpet_generate_unique_skill_id(s_first_meet.build_spec, gen_id, sizeof(gen_id));
            (void)cpet_run_build_pipeline(gen_id, s_first_meet.build_spec,
                                          b_why, sizeof(b_why));
        }
        cpet_save_memory_and_cfg();
        return true;
    }

    /* ①b 对话配网指令：受 MCP 3 档权限模式管控（仅 CREATIVE=2 放行 wifi_add_profile） */
    if (record_chat) {
        char wifi_reply[224] = {0};
        if (try_handle_ai_wifi_command(user_msg, cfg, wifi_reply, sizeof(wifi_reply))) {
            strncpy(s_ui_pages_model.bubble_text, wifi_reply, sizeof(s_ui_pages_model.bubble_text) - 1);
            chat_model_push(false, wifi_reply);
            if (out_say && say_cap) snprintf(out_say, say_cap, "%s", wifi_reply);
            return true;
        }
    }

    /* ② 日常对话：注入猫身份前缀 + 实时硬件体感快照 + 三层记忆检索块，请求 SYSTEM_CHAT_JSON */
    ai_engine.ensure_api_key(false);
    static EXT_RAM_BSS_ATTR char persona_hdr[256];
    static EXT_RAM_BSS_ATTR char hw_live_hdr[320];
    static EXT_RAM_BSS_ATTR char mem_block[1536];
    static EXT_RAM_BSS_ATTR char ui_ctx[720];
    static EXT_RAM_BSS_ATTR char full_user_msg[3200];
    chat_envelope_build_persona_prefix(cfg, persona_hdr, sizeof(persona_hdr));
    HardwareHal* h = cpet_hal();
    hw_live_snapshot_t snap = {};
    snap.battery_pct    = s_ui_pages_model.battery_pct;
    snap.charging       = s_ui_pages_model.charging;
    /* sensor_read() 的温湿压是 ×100 定点（见 sensor_read.h），这里要除回真实单位。
     * v0.20.0 曾直接把定点值当 °C/%/hPa 交给猫（室温会显示成 2500 °C），已修正。 */
    snap.temp_c         = h ? (float)h->sensor_read(SensorId::TEMPERATURE) / 100.0f : 25.0f;
    snap.humidity_pct   = h ? (float)h->sensor_read(SensorId::HUMIDITY) / 100.0f : 50.0f;
    snap.pressure_hpa   = h ? (float)h->sensor_read(SensorId::PRESSURE) / 100.0f : 1013.0f;
    snap.steps          = h ? (uint32_t)h->sensor_read(SensorId::STEPS) : 0u;
    snap.is_moving      = h ? (h->sensor_read(SensorId::IMU_SHAKE) != 0) : false;
    snap.a2dp_connected = s_ui_pages_model.a2dp_connected;
    snap.sd_mounted     = sd_card_mounted();   /* v0.20.0 曾写死 true */
    snap.uvc_attached   = s_uvc_endoscope.is_open;
    snprintf(snap.active_app, sizeof(snap.active_app), "%s", s_ui_pages_model.fg_skill_id);
    hw_self_awareness_format_live(&snap, hw_live_hdr, sizeof(hw_live_hdr));
    bool has_shared_prompt = false;
    portENTER_CRITICAL(&s_ide_mux);
    if (s_shared_prompt_buf[0]) {
        utf8_safe_copy(mem_block, sizeof(mem_block), s_shared_prompt_buf);
        has_shared_prompt = true;
    }
    portEXIT_CRITICAL(&s_ide_mux);
    if (!has_shared_prompt) {
        memory_store_format_prompt_block(&s_memory_store, user_msg, mem_block, sizeof(mem_block));
    }
    /* v0.21.0：界面状态与桌面小猫近况。只读；可能与主循环并发读到半新半旧的文字，只影响描述，不影响状态。 */
    ui_ctx[0] = '\0';
    if (s_shell_ready) ui_shell_context(&s_shell, (uint32_t)(esp_timer_get_time() / 1000ULL), ui_ctx, sizeof(ui_ctx));
    cpet_utf8_sanitize_inplace(persona_hdr, true);
    cpet_utf8_sanitize_inplace(hw_live_hdr, true);
    cpet_utf8_sanitize_inplace(ui_ctx, true);
    cpet_utf8_sanitize_inplace(mem_block, true);
    snprintf(full_user_msg, sizeof(full_user_msg), "%s\n%s\n%s\n%s\n%s说：%s",
             persona_hdr, hw_live_hdr, ui_ctx, mem_block, config_store_owner_call(cfg), user_msg);
    cpet_utf8_sanitize_inplace(full_user_msg, true);

    JsonDocument req;
    JsonArray msgs = req["messages"].to<JsonArray>();
    JsonObject m = msgs.add<JsonObject>();
    m["role"] = "user";
    m["content"] = full_user_msg;

    String body, resp, content;
    ai_engine.build_turns_body("chat_json", msgs, false, body);
    if (!net_proxy.deepseek(body, resp, 45000) || !ai_engine.parse_chat_reply(resp.c_str(), content)) {
        if (out_say && say_cap) snprintf(out_say, say_cap, "网络未连通或无响应");
        return false;
    }

    chat_envelope_t* env = (chat_envelope_t*)malloc(sizeof(chat_envelope_t));
    if (!env) {
        if (out_say && say_cap) snprintf(out_say, say_cap, "内存不足");
        return false;
    }
    if (!chat_envelope_parse(content.c_str(), env)) {
        free(env);
        if (out_say && say_cap) snprintf(out_say, say_cap, "对话响应解析失败");
        return false;
    }

    if (!record_chat) {
        env->rename[0] = '\0';
    }
    if (pm != MCP_AI_PERM_MINIMAL && chat_envelope_apply_config(env, cfg)) {
        strncpy(s_ui_pages_model.pet_name, config_store_effective_pet_name(cfg),
                sizeof(s_ui_pages_model.pet_name) - 1);
        if (record_chat && env->rename[0] != '\0' && loc_share_is_initialized()) {
            (void)loc_share_set_pet_name(config_store_effective_pet_name(cfg));
        }
        if (env->poke_fx.has_vib_level) {
            HardwareHal* h = cpet_hal();
            if (h) h->vibrate_set_level(cfg->poke_fx.vib_level);
        }
    }
    if (record_chat) {
        if (env->mem[0]) {
            memory_store_add_core_fact(&s_memory_store, env->mem);
            memory_store_add_journal(&s_memory_store, now_sec, env->mem);
        }
        char masked_mem[256];
        sanitize_user_chat_text(user_msg, masked_mem, sizeof(masked_mem));
        memory_store_push_turn(&s_memory_store, true, masked_mem);
        memory_store_push_turn(&s_memory_store, false, env->say);
        cpet_save_memory_and_cfg();
    }

    if (env->has_face) {
        s_ui_pages_model.face = (uint8_t)env->face;
    }
    /* v0.21.0：表情与界面修改交给主循环（见 s_ui_pending 的说明） */
    if (env->has_face || (pm != MCP_AI_PERM_MINIMAL && env->ui[0])) {
        portENTER_CRITICAL(&s_ui_pending_mux);
        s_ui_pending.has_face = env->has_face;
        s_ui_pending.face = (uint8_t)env->face;
        if (pm != MCP_AI_PERM_MINIMAL) {
            memcpy(s_ui_pending.ui, env->ui, sizeof(s_ui_pending.ui));
        } else {
            s_ui_pending.ui[0] = '\0';
        }
        s_ui_pending.pending = true;
        portEXIT_CRITICAL(&s_ui_pending_mux);
    }
    if (pm != MCP_AI_PERM_MINIMAL) {
        if (env->rest_min > 0) {
            cfg->rest_until_ms = millis() + (uint32_t)env->rest_min * 60000u;
        }
    }
    strncpy(s_ui_pages_model.bubble_text, env->say, sizeof(s_ui_pages_model.bubble_text) - 1);
    if (record_chat) {
        for (uint8_t mi = 0; mi < env->msg_count; mi++) {
            chat_model_push(false, env->msgs[mi]);
        }

        if (env->build[0]) {
            if (pm == MCP_AI_PERM_MINIMAL) {
                chat_model_push(false, "[极简模式] 已拦截自编程请求，请在设置切换至「标准」或「创造」模式");
            } else {
                char gen_id[24] = {0};
                char b_why[128] = {0};
                cpet_generate_unique_skill_id(env->build, gen_id, sizeof(gen_id));
                const bool build_ok = cpet_run_build_pipeline(gen_id, env->build, b_why, sizeof(b_why));
                /* 试验功能预期管理人设 */
                if (build_ok) {
                    char ok_msg[140];
                    snprintf(ok_msg, sizeof(ok_msg),
                             "[试验功能] 微技能 %s 已生成！跑歪了随时点停止别骂我喵~", gen_id);
                    chat_model_push(false, ok_msg);
                } else {
                    chat_model_push(
                        false,
                        "[试验功能] 喵…本猫小脑袋没编通这个，目前只擅长轻量计时/传感器/声光小工具，换个简单点的试试吧~");
                }
            }
        }
        if (env->draw[0] && mcp_tool_check_mode("ai_draw", MCP_CALLER_AI, pm)) {
            char p_hint[160] = {0};
            (void)cpet_run_ai_painter(env->web_tool[0] ? env->web_tool : nullptr,
                                      env->draw, p_hint, sizeof(p_hint));
        }
        if (env->tool_call[0] != '\0') {
            char t_msg[160] = {0};
            if (!cpet_exec_mcp_hw_tool(env->tool_call, MCP_CALLER_AI, nullptr, t_msg, sizeof(t_msg)) && t_msg[0]) {
                chat_model_push(false, t_msg);
            }
        }
    }

    if (out_say && say_cap) {
        if (env->has_face) {
            snprintf(out_say, say_cap, "[%s] %s",
                     chat_expression_face_name(env->face), env->say);
        } else {
            snprintf(out_say, say_cap, "%s", env->say);
        }
    }
    free(env);
    return true;
}

extern "C" bool cpet_chat_turn(const char* user_msg, char* out_say, size_t say_cap) {
    return cpet_chat_turn_ex(user_msg, out_say, say_cap, true);
}

/* ── v0.17.0：按键手势与触屏手势接进调度器、5页导航与 T9 软键盘 ── */
extern "C" void cpet_on_key_gesture(uint8_t key_index, int gesture_code) {
    sched_key_id_t kid = (sched_key_id_t)(key_index + 1);
    sched_key_mode_t km = SCHED_KEY_MODE_SINGLE;
    if (gesture_code == (int)APP_KEY_GESTURE_LONG) km = SCHED_KEY_MODE_LONG;
    else if (gesture_code == (int)APP_KEY_GESTURE_DOUBLE) km = SCHED_KEY_MODE_DOUBLE;

    if (usb_msc_is_active() && kid == SCHED_KEY4 && km == SCHED_KEY_MODE_SINGLE) {
        on_ui_usb_msc_toggle(false, nullptr);
        return;
    }

    sched_key_policy_t pol = app_scheduler_filter_key(&s_sched, kid, km);
    if (pol == SCHED_KEY_KILL_FG_APP) {
        if (program_store.running()) {
            program_store.abort_run();
        }
        if (s_elf_mod.loaded) {
            cpet_elf_unload(&s_elf_mod);
        }
        cpet_ota_guest_return_to_base(&s_ota_guest_mgr, false);
        s_ui_pages_model.fg_skill_id[0] = '\0';
        portENTER_CRITICAL(&s_stage_mux);
        stage_reset_locked(false, nullptr);
        portEXIT_CRITICAL(&s_stage_mux);
        ide_mark_skills_dirty();
        s_lvgl_dirty = true;
        ESP_LOGW(TAG, "🛑 KEY3 长按：已紧急强杀前台技能/插件并确保启动槽锁回 ota_0");
        return;
    }

    if (s_boot_view.phase == BOOT_PHASE_FACTORY && kid == SCHED_KEY4) {
        s_boot_in.factory_dismissed = true;
        return;
    }
    if (s_boot_view.phase == BOOT_PHASE_SAFE && kid == SCHED_KEY1) {
        s_boot_in.safe_acknowledged = true;
        return;
    }

    if (s_lvgl_ready) {
        const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
        if (lock_screen_is_locked(&s_shell.lock)) {
            if (gesture_code == (int)APP_KEY_GESTURE_SINGLE) {
                (void)lock_screen_on_key(&s_shell.lock, key_index, now_ms);
                s_lvgl_dirty = true;
            }
            return;
        }
        lock_screen_note_activity(&s_shell.lock, now_ms);
        if (gesture_code != (int)APP_KEY_GESTURE_SINGLE) {
            return;
        }
        if (s_shell.pin_setup_step != 0) {
            if (key_index == 3) {
                lvgl_cb_pin_cancel(nullptr);
            }
            return;
        }
        if (!s_welcome_dismissed) {
            if (key_index == 0 || key_index == 3) {
                s_welcome_dismissed = true;
                s_lvgl_pending_page = (int8_t)CPET_PAGE_HOME;
                s_lvgl_dirty = true;
            }
            return;
        }
        const cpet_page_id_t cur_pg = cpet_ui_get_page();
        if (key_index == 0) {
            s_lvgl_pending_page = (int8_t)(((uint8_t)cur_pg + 1u) % CPET_PAGE_COUNT);
            s_lvgl_dirty = true;
        } else if (key_index == 3) {
            s_lvgl_pending_page = (int8_t)CPET_PAGE_HOME;
            s_lvgl_dirty = true;
        } else if (cur_pg == CPET_PAGE_MUSIC) {
            if (key_index == 1) {
                on_ui_music_action(UI_MUSIC_ACT_PREV, 0, nullptr);
                s_lvgl_dirty = true;
            } else if (key_index == 2) {
                on_ui_music_action(UI_MUSIC_ACT_PLAY_PAUSE, 0, nullptr);
                s_lvgl_dirty = true;
            }
        }
        return;
    }

    /* 兜底（LVGL 未就绪时由 ui_shell 接管） */
    (void)ui_shell_on_key(&s_shell, key_index, gesture_code);
}

extern "C" bool cpet_app_is_locked(void) {
    return s_shell_ready && lock_screen_is_locked(&s_shell.lock);
}

extern "C" bool cpet_app_on_wrist_raise(void) {
    if (!s_shell_ready) return false;
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    const bool woke = ui_shell_on_wrist_raise(&s_shell, now_ms);
    if (woke) s_lvgl_dirty = true;
    return woke;
}

extern "C" void cpet_on_touch_gesture_dir(int ev_code, int tx, int ty, int gesture_code, int swipe_dir) {
    (void)ev_code;
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    if (s_lvgl_ready) {
        if (lock_screen_is_locked(&s_shell.lock)) {
            const lock_state_t st = lock_screen_state(&s_shell.lock);
            if (st == LOCK_SCREEN_OFF || st == LOCK_AOD_CLOCK ||
                (st == LOCK_WALLPAPER && gesture_code == (int)APP_TOUCH_GESTURE_SWIPE) ||
                (st == LOCK_PIN_ENTRY && gesture_code == (int)APP_TOUCH_GESTURE_SWIPE &&
                 swipe_dir == (int)TOUCH_SWIPE_RIGHT)) {
                (void)lock_screen_on_touch(&s_shell.lock, gesture_code,
                                           (app_touch_swipe_dir_t)swipe_dir, tx, ty, now_ms, &s_shell.pin);
                s_lvgl_dirty = true;
            }
            return;
        }
        lock_screen_note_activity(&s_shell.lock, now_ms);
        return;
    }
    const ui_shell_action_t act = ui_shell_on_touch_dir(
        &s_shell, gesture_code, (app_touch_swipe_dir_t)swipe_dir, tx, ty, now_ms);
    if (act == UI_SHELL_AI_GUESS && s_kbd.raw_digits[0]) {
        char prompt[96];
        snprintf(prompt, sizeof(prompt), "T9数字串:%s", s_kbd.raw_digits);
        JsonDocument req;
        JsonArray msgs = req["messages"].to<JsonArray>();
        JsonObject m = msgs.add<JsonObject>();
        m["role"] = "user";
        m["content"] = prompt;
        String body, resp, guessed;
        ai_engine.build_turns_body("chat", msgs, false, body);
        if (net_proxy.deepseek(body, resp, 45000) &&
            ai_engine.parse_chat_reply(resp.c_str(), guessed)) {
            kbd_apply_ai_guess(&s_kbd, guessed.c_str());
        }
    } else if (act == UI_SHELL_SUBMIT_TEXT) {
        char reply[192] = {0};
        (void)cpet_chat_turn(s_shell.submit_text, reply, sizeof(reply));
    }
}

extern "C" void cpet_on_touch_gesture(int ev_code, int tx, int ty, int gesture_code) {
    cpet_on_touch_gesture_dir(ev_code, tx, ty, gesture_code, (int)TOUCH_SWIPE_NONE);
}
/* ══════════════════════════════════════════════════════════════════════════
 * 装配
 * ══════════════════════════════════════════════════════════════════════════ */
/* MIG(ML-0279)：自检的三个适配器。
 * 它们是**薄封装**，只做类型转换 —— 判据全在 ai_selftest 模块里（宿主可测）。
 * ⚠️ Program 约 9.4 KB，必须 static 驻留 BSS：放在栈上会超过本任务栈（8 KB）。
 * ⚠️ 必须放在**文件作用域**（`cpet_app_begin()` 之外）—— 我第一版把它们
 *    插进了 begin 的函数体里，编译器报 "a function-definition is not allowed here"。
 *    这里放在 `cpet_boot_run_active()` 之后、`cpet_app_begin()` 之前。 */
static CPET_EXT_BSS SandboxVM::Program s_selftest_prog;

static int cpet_selftest_compile(const char* json, void* prog_out,
                                 char* err, size_t err_cap) {
    return sandbox_vm.compile(json, strlen(json),
                              *(SandboxVM::Program*)prog_out, err, err_cap) ? 1 : 0;
}

static int cpet_selftest_run(const void* prog, int32_t* result_out) {
    int32_t in[1] = {0};
    SandboxVM::RunResult r = sandbox_vm.run(*(const SandboxVM::Program*)prog,
                                            *cpet_hal(), in, 0, nullptr);
    if (result_out) *result_out = r.result;
    return r.ok ? 1 : 0;
}

static int cpet_selftest_validate(const char* payload) {
    /* 🔴 v0.10.47：`Result` 现在约 **8.4 KB**（json 缓冲 2048→8192），
     * **不能放栈** —— 本函数在自检链里被 `cpet_app_begin()` 调用，
     * 而那条链跑在 `app_main`（栈只有几 KB）。
     * ⇒ 用 `static` + `EXT_RAM_BSS_ATTR` 放 PSRAM（内部 DRAM 只剩 ~12.5 KB 余量，
     *   见 check_psram_placement.ps1）。自检是单线程的一次性调用，共享一个实例安全。 */
    static EXT_RAM_BSS_ATTR build_payload::Result vr;
    const bool ok = build_payload::validate(payload, "auto", vr);
    if (!ok && vr.error[0]) {
        /* 打出来，便于现场判断"是拒绝了坏输入"还是"拒绝了本该接受的输入" */
        ESP_LOGI(TAG, "[selftest] 入口校验拒绝：%s", vr.error);
    }
    return ok ? 1 : 0;
}

/** 供 REPL 手动重跑自检（`SELFTEST`）。 */
extern "C" int cpet_app_selftest(char* out, size_t cap) {
    ai_selftest_deps_t deps;
    memset(&deps, 0, sizeof(deps));
    deps.compile  = &cpet_selftest_compile;
    deps.run      = &cpet_selftest_run;
    deps.validate = &cpet_selftest_validate;
    deps.prog_buf = &s_selftest_prog;
    deps.prog_buf_size = sizeof(s_selftest_prog);

    static ai_selftest_report_t rep;
    const int ok = ai_selftest_run(&deps, &rep);
    if (out && cap) ai_selftest_render(&rep, out, cap);
    return ok;
}

/* ══════════════════════════════════════════════════════════════════════════
 * MIG(ML-0301)：主动性运行时
 *
 * 缺口实测：`proactive_engine` **实现完整、67 项宿主用例全绿**，
 * 而**设备侧零消费者** —— 全工程只有它自己的头文件与实现引用它。
 * 也就是说：**"宠物会主动互动"从来没有运行过。**
 *
 * 这是第 14 次同类缺陷（能力存在、已实现、**没有人调用**），
 * 而且它踩的正是用户明确要求过的那一条：
 * "AI 必须要有主动互动的意识，而不是只回答问题响应需求"。
 *
 * ⚠️ 音频那条触发目前**仍拿不到数据**（I2S 搬运未写）——
 *    所以本接线先让**心跳/静置**两条来源生效：
 *    即使没有任何外部信号，宠物也会按心跳周期想点事、自言自语。
 *    音频电平等 `audio_in` 就绪后接到同一个 `in.audio_level` 即可。
 * ══════════════════════════════════════════════════════════════════════════ */
static proactive_runtime_t s_proactive;
/* v0.8.79：采集流水线（字节 -> 整帧 -> 单声道 -> 电平）。
 * 设备侧由 `cpet_audio_feed()` 把 I2S 读到的字节喂进来。 */
static audio_pipeline_t s_audio_pipe;
static uint8_t s_proactive_charging = 0;   /* 供 sink 取用（MIG(ML-0304)）*/
static tts_cache_t s_tts;   /* MIG(ML-0308)：语音缓存（只由主动性任务访问）*/

/* MIG(ML-0302)：在场/对话状态。
 * ⚠️ 为什么要有 `cpet_presence()` 这个访问器：触摸轮询在 **hal_bridge.cpp**（main 侧），
 *    而本文件属于 cpet_app 组件 —— 依赖方向是 main → cpet_app，
 *    所以由 main 侧来调，而不是把触摸逻辑塞进业务层。 */
static presence_t s_presence;

extern "C" presence_t* cpet_presence(void) { return &s_presence; }

/* MIG(ML-0305)：提案投递箱。
 * ⚠️ **并发约定**：只有一个生产者（`cpet_app_tick`，主循环）与一个消费者
 *    （下面的主动性任务）。本结构体**没有内部锁** —— 语义与并发原语刻意分开，
 *    这样语义可以在宿主机上逐条断言（见 T37）。 */
static proactive_mailbox_t s_mailbox;

/** 主动性任务：从投递箱取请求 → **真正发出去** → 把回应显示出来。
 *
 * 🔴 为什么必须是独立任务：`cpet_proactive_chat()` 里是**同步 HTTP**
 *    （`net_proxy.deepseek()`）。放在 `cpet_app_tick()`（每 20ms）里会
 *    冻住 UI 与音频。这里阻塞只影响这个任务自己。 */
static void cpet_refresh_shared_companion_prompt(void) {
    static CPET_EXT_BSS shared_mem_app_summary_t apps[CPET_AI_MAX_SKILLS];
    static CPET_EXT_BSS char tmp_companion_prompt[1536];
    memset(apps, 0, sizeof(apps));
    size_t app_cnt = 0;
    portENTER_CRITICAL(&s_ide_mux);
    app_cnt = (s_lvgl_cached_skill_count <= CPET_AI_MAX_SKILLS)
                  ? s_lvgl_cached_skill_count
                  : (size_t)CPET_AI_MAX_SKILLS;
    for (size_t i = 0; i < app_cnt; ++i) {
        utf8_safe_copy(apps[i].app_id, sizeof(apps[i].app_id), s_lvgl_cached_skills[i].name);
        utf8_safe_copy(apps[i].name, sizeof(apps[i].name), s_lvgl_cached_skills[i].name);
        apps[i].version = s_skill_versions[i];
        utf8_safe_copy(apps[i].summary, sizeof(apps[i].summary), s_lvgl_cached_skills[i].summary);
    }
    portEXIT_CRITICAL(&s_ide_mux);
    (void)shared_mem_build_companion_prompt(&s_memory_store, apps, app_cnt,
                                            tmp_companion_prompt, sizeof(tmp_companion_prompt));
    portENTER_CRITICAL(&s_ide_mux);
    utf8_safe_copy(s_shared_prompt_buf, sizeof(s_shared_prompt_buf), tmp_companion_prompt);
    portEXIT_CRITICAL(&s_ide_mux);
}

static unsigned query_installed_skill_version(const char* app_id) {
    if (!app_id || !app_id[0]) return 1u;
    JsonDocument vdoc;
    if (!program_store.list(vdoc)) return 1u;
    JsonArrayConst arr = vdoc["apps"].as<JsonArrayConst>();
    if (!arr.isNull()) {
        for (JsonObjectConst a : arr) {
            const char* id = a["app_id"] | "";
            if (id[0] && strcmp(id, app_id) == 0) {
                const int act = a["active"] | 1;
                return (act > 0) ? (unsigned)act : 1u;
            }
        }
    } else {
        JsonObjectConst a = vdoc["apps"][app_id].as<JsonObjectConst>();
        if (!a.isNull()) {
            const int act = a["active"] | 1;
            return (act > 0) ? (unsigned)act : 1u;
        }
    }
    return 1u;
}

static void proactive_task(void* arg) {
    (void)arg;
    static char reason[160];
    static CPET_EXT_BSS char voice_msg[VOICE_TEXT_MAX];
    static CPET_EXT_BSS char voice_say[192];
    static CPET_EXT_BSS char kbd_msg[VOICE_TEXT_MAX];
    static CPET_EXT_BSS char kbd_say[192];
    static CPET_EXT_BSS char pet_msg[VOICE_TEXT_MAX];
    static CPET_EXT_BSS ide_build_req_t ide_take;
    static CPET_EXT_BSS char ide_why[128];
    static CPET_EXT_BSS char ide_reply[160];
    for (;;) {
        {
            bool has_ide = false;
            portENTER_CRITICAL(&s_ide_req_mux);
            if (s_ide_req.pending && s_ide_req.spec[0]) {
                ide_take = s_ide_req;
                s_ide_req.pending = false;
                s_ide_busy = true;
                has_ide = true;
            }
            portEXIT_CRITICAL(&s_ide_req_mux);
            if (has_ide) {
                if (ide_take.is_new || !ide_take.app_id[0]) {
                    cpet_generate_unique_skill_id(ide_take.spec, ide_take.app_id, sizeof(ide_take.app_id));
                }
                ide_why[0] = '\0';
                const bool ok = cpet_run_build_pipeline(ide_take.app_id, ide_take.spec,
                                                        ide_why, sizeof(ide_why));
                portENTER_CRITICAL(&s_ide_req_mux);
                s_ide_busy = false;
                portEXIT_CRITICAL(&s_ide_req_mux);
                if (ok) {
                    if (ide_take.is_new) {
                        ide_chan_migrate("__new__", ide_take.app_id);
                    }
                    const unsigned built_ver = query_installed_skill_version(ide_take.app_id);
                    portENTER_CRITICAL(&s_ide_mux);
                    utf8_safe_copy(s_ide_pending_select_id, sizeof(s_ide_pending_select_id), ide_take.app_id);
                    s_ide_pending_select = true;
                    s_lvgl_skills_dirty = true;
                    portEXIT_CRITICAL(&s_ide_mux);
                    snprintf(ide_reply, sizeof(ide_reply),
                             "已构建并安装 %s（v%u），可点击上方运行。",
                             ide_take.app_id, built_ver);
                    ide_chan_push(ide_take.app_id, false, ide_reply);
                } else {
                    const char* chan_id = ide_take.is_new ? "__new__" : ide_take.app_id;
                    if (strncmp(ide_why, "当前未联网", 15) == 0) {
                        utf8_safe_copy(ide_reply, sizeof(ide_reply), ide_why);
                    } else {
                        snprintf(ide_reply, sizeof(ide_reply),
                                 "构建未通过：%s", ide_why[0] ? ide_why : "请换个轻量描述重试");
                    }
                    ide_chan_push(chan_id, false, ide_reply);
                    ide_mark_skills_dirty();
                }
                voice_set_subtitle("");
                s_voice_subtitle_clear_ms = 0;
                s_lvgl_dirty = true;
                continue;
            }
        }
        {
            bool has_pet_ai = false;
            portENTER_CRITICAL(&s_pet_ai_mux);
            if (s_pet_ai_req.pending && s_pet_ai_req.text[0]) {
                utf8_safe_copy(pet_msg, sizeof(pet_msg), s_pet_ai_req.text);
                s_pet_ai_req.pending = false;
                has_pet_ai = true;
            }
            portEXIT_CRITICAL(&s_pet_ai_mux);
            if (has_pet_ai) {
                const cpet_config_t* pcfg = config_store_global();
                if (!pcfg || pcfg->ai_enabled) {
                    reason[0] = 0;
                    if (cpet_proactive_chat(pet_msg, reason, sizeof(reason)) && reason[0]) {
                        chat_expression_t ce;
                        if (chat_expression_parse(reason, &ce) && ce.text[0]) {
                            proactive_mailbox_post_display(
                                &s_mailbox, ce.has_face ? (int)ce.face : (int)ui_engine.face(), ce.text);
                        } else {
                            proactive_mailbox_post_display(&s_mailbox, (int)ui_engine.face(), reason);
                        }
                    }
                }
            }
        }
        {
            bool has_kbd = false;
            portENTER_CRITICAL(&s_kbd_chat_mux);
            if (s_kbd_chat_req.pending && s_kbd_chat_req.text[0]) {
                utf8_safe_copy(kbd_msg, sizeof(kbd_msg), s_kbd_chat_req.text);
                s_kbd_chat_req.pending = false;
                has_kbd = true;
            }
            portEXIT_CRITICAL(&s_kbd_chat_mux);
            if (has_kbd) {
                cpet_refresh_shared_companion_prompt();
                kbd_say[0] = '\0';
                s_voice_skip_user_push = true;
                const bool ok = cpet_chat_turn(kbd_msg, kbd_say, sizeof(kbd_say));
                s_voice_skip_user_push = false;
                if (!ok && kbd_say[0]) {
                    chat_model_push(false, kbd_say);
                    utf8_safe_copy(s_ui_pages_model.bubble_text,
                                   sizeof(s_ui_pages_model.bubble_text), kbd_say);
                }
                ESP_LOGI(TAG, "💬 键盘对话完成 ok=%d reply_len=%u",
                         ok ? 1 : 0, (unsigned)strlen(kbd_say));
                ide_mark_skills_dirty();
                s_lvgl_dirty = true;
                continue;
            }
        }
        {
            bool has_voice = false;
            portENTER_CRITICAL(&s_voice_chat_mux);
            if (s_voice_chat_req.pending && s_voice_chat_req.text[0]) {
                utf8_safe_copy(voice_msg, sizeof(voice_msg), s_voice_chat_req.text);
                s_voice_chat_req.pending = false;
                has_voice = true;
            }
            portEXIT_CRITICAL(&s_voice_chat_mux);
            if (has_voice) {
                const cpet_config_t* vcfg = config_store_global();
                if (vcfg && !vcfg->ai_enabled) {
                    voice_set_subtitle("AI 总开关已关闭");
                    s_voice_subtitle_clear_ms = (uint32_t)(esp_timer_get_time() / 1000ULL) + 2000u;
                    printf("[Voice] ❌ AI 总开关已关闭 (AI OFF)，跳过对话\n");
                } else {
                    cpet_refresh_shared_companion_prompt();
                    voice_say[0] = '\0';
                    s_voice_skip_user_push = true;
                    const bool ok = cpet_chat_turn(voice_msg, voice_say, sizeof(voice_say));
                    s_voice_skip_user_push = false;
                    if (!ok && voice_say[0]) {
                        chat_model_push(false, voice_say);
                        utf8_safe_copy(s_ui_pages_model.bubble_text,
                                       sizeof(s_ui_pages_model.bubble_text), voice_say);
                    }
                    voice_set_subtitle("");
                    s_voice_subtitle_clear_ms = 0;
                    ide_mark_skills_dirty();
                    s_lvgl_dirty = true;
                    printf("[Voice] 🤖 回复: %s\n", voice_say[0] ? voice_say : "(无)");
                }
                continue;
            }
        }
        initiative_req_t req;
        uint32_t posted_ms = 0;
        if (proactive_mailbox_take(&s_mailbox, &req,
                                   (uint32_t)(esp_timer_get_time() / 1000ULL),
                                   &posted_ms)) {
            const cpet_config_t* pcfg = config_store_global();
            if (pcfg && !pcfg->ai_enabled) {
                ESP_LOGI(TAG, "[AI] 全局开关已关闭 (AI OFF)，跳过主动对话");
                continue;
            }
            ESP_LOGI(TAG, "💭 主动发问：%s", req.message);
            reason[0] = 0;
            if (cpet_proactive_chat(req.message, reason, sizeof(reason))) {
                /* 落到 UI：**主动说的话和用户问的答共用同一个显示面**，
                 * 用户才不需要分辨"这句是谁说的"。
                 *
                 * MIG(ML-0306)：**同时换表情**。用户要的是"有主动互动的意识"，
                 * 而"意识"在感知上是由**声音 + 表情 + 动作**一起构成的；
                 * 只有一行字的宠物更像一个通知栏。
                 * 表情由**说话的模型自己**在回答开头给出（`[happy] ...`），
                 * 本处只做格式解析、**不做关键词猜测** ——
                 * 猜错的表情（例如把"不开心"读成笑脸）比不换表情更糟。 */
                chat_expression_t ce;
                if (chat_expression_parse(reason[0] ? reason : "...", &ce) && ce.has_face) {
                    /* 🔴 v0.8.77：**UI 只由主循环写**。
                     *
                     * v0.8.76 我在这里直接调了 `ui_engine.set_face()/set_text()` ——
                     * 而**这段代码跑在主动性任务里**，`ui_engine.tick()`
                     * 同时在主循环里读同一批字段并据此算脏区。
                     * `UICore` 没有任何并发保护（全文件搜不到锁）⇒
                     * 两个任务**无同步地**读写同一个对象。
                     *
                     * 它是真机上最难查的那一类：平时看着正常，
                     * 偶尔一次撕裂的脸/正文，且**无法复现**。
                     *
                     * ⇒ 现在只把结果放进反向槽，由 `cpet_app_tick()` 取走并应用。
                     *
                     * ⚠️ **动作与颜色仍然立刻发出**：它们不改任何共享状态
                     *    （`vibrate()` 只是开一下电源轨并定时关断），
                     *    而且立刻发生才有意义 —— 隔 20ms 再震就是另一个手感。
                     *    只有"改共享对象的字段"这件事需要回到主循环。 */
                    {
                        const expression_act_t act = expression_act_for(ce.face);
                        HardwareHal* h = cpet_hal();
                        if (h && act.vibrate_ms > 0) h->vibrate(act.vibrate_ms);
                        proactive_mailbox_post_display(&s_mailbox, (int)ce.face, ce.text);
                        ESP_LOGI(TAG, "🎭 表情动作：震 %ums（已关闭背景常亮灯，正文交主循环显示）",
                                 (unsigned)act.vibrate_ms);
                    }
                    ESP_LOGI(TAG, "💭 主动回应已交给主循环（表情 %s）",
                             chat_expression_face_name(ce.face));
                } else {
                    /* 没有可用标签 -> **保持当前表情**（不动），只显示正文。
                     *
                     * ⚠️ v0.8.77：这里也必须走反向槽 —— 我改上面那一支时
                     *    差点漏掉它，而它同样跑在主动性任务里、
                     *    同样在无同步地写 `ui_engine`。
                     *    "两条分支只改了一条"是这类修复最常见的残留。
                     *
                     * 表情沿用**当前值**：`ce.face` 在解析失败时是 `IDLE`，
                     * 直接用会把"保持当前表情"变成"切成 idle" —— 语义反了。 */
                    proactive_mailbox_post_display(&s_mailbox, (int)ui_engine.face(), ce.text);
                    ESP_LOGI(TAG, "💭 主动回应已交给主循环（表情不变）");
                }

                /* MIG(ML-0307)：**该不该出声**。
                 *
                 * 这里先做决策并**如实报告原因**，而不是静默跳过 ——
                 * 否则用户只会看到"它不说话"，永远查不清是哪一环缺了。
                 *
                 * 🔴 本设备**没有喇叭**：`beep()` 驱动的是马达，全工程 `tts` 出现 0 次，
                 *    音频唯一的出路是 S3 → HSPI → PICO → A2DP → 蓝牙耳机。
                 *    所以"说话"需要**云端合成**（一次网络往返），
                 *    而合成必然**迟到** ⇒ 迟到的话配着新的表情就是答非所问。
                 *    拦截逻辑在 `vocalize_check_ticket()`，并在 T39 逐条断言。
                 *
                 * ⚠️ **合成通路尚未接**（需要云端 TTS 接口）。本轮做到"决策 + 版本记录 +
                 *    如实报告原因"，不假装它已经开始出声。 */
                {
                    const int ps2 = presence_tick(&s_presence,
                                                  (uint32_t)(esp_timer_get_time() / 1000ULL));
                    vocalize_input_t vin;
                    memset(&vin, 0, sizeof(vin));
                    vin.text = ce.text;
                    vin.has_link = (uint8_t)(audioplay::audio_out.ready() ? 1 : 0);
                    vin.audio_busy = (uint8_t)(audioplay::audio_out.state() != audioplay::State::IDLE ? 1 : 0);
                    vin.user_present = (uint8_t)(ps2 & 1);
                    vin.in_conversation = (uint8_t)((ps2 >> 1) & 1);
                    const vocalize_reason_t can = vocalize_should_speak(&vin);
                    const vocalize_reason_t play = vocalize_can_play(&vin);
                    /* 记住"这句话是哪个表情版本下说的" —— 合成回来时要比对，
                     * 表情翻页了就放弃出声（见 vocalize.h 的说明）。 */
                    const uint32_t gen = ui_engine.face_generation();
                    const cpet_config_t* cfg = config_store_global();
                    const cpet_net_status_t* ns = cpet_net_status_get();
                    const bool tts_gate_ok = voice_input_can_play_tts(
                        cfg ? cfg->tts_enabled : false,
                        ns ? ns->headset : false,
                        ce.text);
                    if (can == VOCALIZE_OK && play == VOCALIZE_OK && tts_gate_ok) {
                        const uint32_t tkey = tts_cache_key(ce.text, "default");
                        const uint32_t tnow = (uint32_t)(esp_timer_get_time() / 1000ULL);
                        const tts_cache_lookup_t hit = tts_cache_lookup(&s_tts, tkey, tnow);
                        if (hit.state == TTS_SLOT_UNAVAILABLE) {
                            ESP_LOGI(TAG, "🔇 语音：本固件尚无合成能力（%s），不占用缓存槽",
                                     tts_cache_reason_name(hit.state));
                        } else if (hit.state == TTS_SLOT_READY) {
                            ESP_LOGI(TAG, "🔊 缓存命中（%u 字节）—— 播放通路尚未接",
                                     (unsigned)s_tts.slot[hit.index].bytes);
                        } else if (hit.state == TTS_SLOT_PENDING) {
                            ESP_LOGI(TAG, "🔊 该句正在合成中，跳过");
                        } else if (hit.state == TTS_SLOT_FAILED) {
                            ESP_LOGI(TAG, "🔇 该句刚失败过，暂不重试");
                        } else {
                            const int idx = tts_cache_begin(&s_tts, tkey, tnow);
                            ESP_LOGI(TAG, "🔊 新句需合成（槽 %d，表情版本 %u）",
                                     idx, (unsigned)gen);
                        }
                        ESP_LOGI(TAG, "🔇 不出声：该说=%s 能播=%s",
                                 vocalize_reason_name(can), vocalize_reason_name(play));
                    }
                }
            } else {
                ESP_LOGW(TAG, "主动请求失败：%s", reason[0] ? reason : "(无原因)");
            }
        }

        /* v0.17.0：后台白日梦反刍引擎（当闲置 ≥30min 且电量充裕时，在独立任务中静默反刍） */
        {
            const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
            const int ps_dd = presence_tick(&s_presence, now_ms);
            daydream_env_t denv;
            memset(&denv, 0, sizeof(denv));
            denv.now_ms          = now_ms;
            denv.idle_ms         = presence_idle_ms(&s_presence, now_ms);
            denv.local_minute    = cpet_local_minute(now_ms);
            denv.day_index       = (uint16_t)(now_ms / 86400000u);
            denv.battery_pct     = cyber_pet.sense().battery_pct;
            denv.charging        = (s_proactive_charging != 0);
            denv.in_conversation = ((ps_dd >> 1) & 1) != 0;

            const cpet_config_t* cfg = config_store_global();
            if ((!cfg || cfg->ai_enabled) && daydream_should_run(&s_daydream, cfg, &denv)) {
                static EXT_RAM_BSS_ATTR char dd_prompt[1024];
                char sens_sum[96];
                snprintf(sens_sum, sizeof(sens_sum), "T=%.1fC,steps=%d,batt=%d%%",
                         cyber_pet.sense().temperature,
                         (int)cyber_pet.sense().steps,
                         (int)cyber_pet.sense().battery_pct);
                if (daydream_build_user_prompt(cfg, &s_memory_store, sens_sum,
                                               dd_prompt, sizeof(dd_prompt)) > 0) {
                    cpet_utf8_sanitize_inplace(dd_prompt, true);
                    JsonDocument req;
                    JsonArray msgs = req["messages"].to<JsonArray>();
                    JsonObject m = msgs.add<JsonObject>();
                    m["role"] = "user";
                    m["content"] = dd_prompt;
                    String body, resp, content;
                    ai_engine.build_turns_body("daydream", msgs, true, body);
                    if (net_proxy.deepseek(body, resp, 45000) &&
                        ai_engine.parse_chat_reply(resp.c_str(), content)) {
                        if (daydream_apply_reply(&s_daydream, &s_memory_store, now_ms,
                                                 now_ms / 1000u, content.c_str())) {
                            if (s_ui_pages_model.dream_count < UI_PAGE_MAX_DREAMS) {
                                strncpy(s_ui_pages_model.dreams[s_ui_pages_model.dream_count++],
                                        s_daydream.last_diary, 127);
                            }
                            cpet_save_memory_and_cfg();
                            ESP_LOGI(TAG, "🌙 白日梦反刍完成：%s", s_daydream.last_diary);
                        }
                    }
                }
            }
        }
        /* 寻伴雷达：后台异步配对码 / 拍一拍 / 自适应周期同步（绝不阻塞 16ms UI 主循环） */
        if (loc_share_is_initialized()) {
            if (s_radar_req_pair) {
                s_radar_req_pair = false;
                char code[LOC_PAIR_CODE_LEN] = {0};
                uint32_t ttl = 0;
                const loc_status_t st = loc_share_refresh_pair_code(code, sizeof(code), &ttl);
                if (st == LOC_OK) {
                    char hint[64];
                    snprintf(hint, sizeof(hint), "配对码 %s (10分钟有效)", code);
                    radar_set_event_hint(hint);
                } else if (st == LOC_ERR_NO_SERVER_URL) {
                    radar_set_event_hint("未配置服务器地址 (LOC SERVER)");
                } else {
                    radar_set_event_hint("配对码刷新失败，请检查网络");
                }
            }

            if (s_radar_req_poke) {
                char pid[LOC_DEVICE_ID_MAX] = {0};
                portENTER_CRITICAL(&s_radar_mux);
                s_radar_req_poke = false;
                utf8_safe_copy(pid, sizeof(pid), s_radar_poke_peer);
                portEXIT_CRITICAL(&s_radar_mux);
                if (pid[0]) {
                    uint32_t retry = 0;
                    const loc_status_t st = loc_share_send_poke(pid, &retry);
                    if (st == LOC_OK) {
                        radar_set_event_hint("已向好友发送拍一拍!");
                    } else if (st == LOC_ERR_COOLDOWN) {
                        char hint[64];
                        snprintf(hint, sizeof(hint), "拍一拍冷却中，请等 %us", (unsigned)retry);
                        radar_set_event_hint(hint);
                    } else if (st == LOC_ERR_NO_SERVER_URL) {
                        radar_set_event_hint("未配置服务器地址 (LOC SERVER)");
                    } else {
                        radar_set_event_hint("拍一拍发送失败，请检查网络");
                    }
                }
            }

            const uint32_t sync_now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
            const bool on_radar = s_lvgl_ready && (cpet_ui_get_os_view() == CPET_VIEW_RADAR);
            const uint32_t sync_interval = on_radar ? 5000u : 60000u;
            const bool manual = s_radar_req_sync;
            const bool due = (s_radar_last_sync_ms == 0u) ||
                             ((sync_now_ms - s_radar_last_sync_ms) >= sync_interval);
            const bool chat_or_asr_busy = s_ide_req.pending || s_kbd_chat_req.pending ||
                                          s_voice_chat_req.pending || s_asr_hold_active ||
                                          s_asr_capture_active;
            if ((manual || due) && !chat_or_asr_busy) {
                s_radar_req_sync = false;
                const loc_privacy_mode_t priv = loc_share_get_privacy_mode();
                char srv[LOC_URL_MAX] = {0};
                const bool has_srv = loc_share_get_server_url(srv, sizeof(srv));
                const cpet_net_status_t* ns = cpet_net_status_get();
                const bool online = (ns && ns->online != 0);

                if (priv == LOC_PRIVACY_OFF) {
                    if (manual) radar_set_event_hint("定位已关闭，请先切换隐私模式");
                    s_radar_last_sync_ms = sync_now_ms;
                } else if (!has_srv) {
                    if (manual) radar_set_event_hint("未配置服务器 (LOC SERVER <url>)");
                    s_radar_last_sync_ms = sync_now_ms;
                } else if (!online) {
                    if (manual) radar_set_event_hint("网络未连接，暂无法同步");
                    s_radar_last_sync_ms = sync_now_ms;
                } else {
                    s_radar_syncing = true;
                    s_radar_cache_dirty = true;
                    s_lvgl_dirty = true;
                    s_radar_cb_hint_fresh = false;
                    const loc_status_t st = loc_share_sync();
                    s_radar_syncing = false;
                    s_radar_last_sync_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
                    if (st == LOC_OK) {
                        if (!s_radar_cb_hint_fresh && manual) {
                            char hint[64];
                            snprintf(hint, sizeof(hint), "同步完成 · 共 %u 位好友",
                                     (unsigned)loc_share_get_peer_count());
                            radar_set_event_hint(hint);
                        } else {
                            s_radar_cache_dirty = true;
                            s_lvgl_dirty = true;
                        }
                    } else if (manual) {
                        radar_set_event_hint(st == LOC_ERR_AUTH_FAIL ? "同步鉴权失败 (401)" : "同步失败，请稍后重试");
                    } else {
                        s_radar_cache_dirty = true;
                    }
                }
            }
        }

        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(200));
    }
}


/** 上一次的传感器快照，用来算"本周期变化量"。 */
static int32_t s_pro_last_steps = -1;
static int32_t s_pro_last_batt  = -1;

/** 提案落地（MIG(ML-0304)）：把提案**构造成一次具体的 AI 请求**。
 *
 * 这一步以前只打一行日志 —— 也就是说"宠物有主动互动的意识"最终**什么都没有发生**。
 * 现在它至少产出一条**确定、可复现、带上"为什么"**的请求文本。
 *
 * 🔴 **但请求还没有真的发出去**，原因是硬的：
 *    `cpet_proactive_chat()` 走 `net_proxy.deepseek()`，是**同步 HTTP**，
 *    而本 sink 由 `cpet_app_tick()` 每 20ms 调用一次；在这里阻塞一次网络往返
 *    会冻住 UI 与音频。正确做法是**独立低优先级任务**（main 侧创建），
 *    那是紧随其后的一步，不是本轮。
 *    ⇒ 本轮如实做到"构造出请求并在日志里可见"，**不假装它已经会说**。 */
static int proactive_sink(proactive_action_t action, proactive_trigger_t trigger, void* user) {
    (void)user;
    initiative_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000ULL);
    ctx.mood_name   = cyber_pet.mood_name();
    ctx.tone        = nullptr;
    ctx.battery_pct = cyber_pet.sense().battery_pct;
    ctx.charging    = (uint8_t)(s_proactive_charging ? 1 : 0);
    ctx.local_minute = cpet_local_minute(now);

    initiative_req_t req;
    if (!initiative_build(action, trigger, &ctx, &req)) {
        ESP_LOGW(TAG, "主动行为 %s 构造请求失败", proactive_action_name(action));
        return 0;
    }
    /* 投递（**不阻塞**）：真正的网络往返由 `proactive_task` 承担。
     * 投递失败只有一种可能：参数非法 —— 单槽覆盖不会因为"满"而失败。 */
    if (!proactive_mailbox_post(&s_mailbox, &req, now)) {
        ESP_LOGW(TAG, "主动请求投递失败");
        return 0;
    }
    ESP_LOGI(TAG, "💭 主动提案已投递（%s / 因为 %s）",
             proactive_action_name(action), proactive_trigger_name(trigger));
    return 1;
}
extern "C" void cpet_app_begin(void* hal_ptr) {
    HardwareHal* hal = (HardwareHal*)hal_ptr;
    if (!hal) {
        ESP_LOGE(TAG, "❌ HAL 为空，业务层未装配");
        return;
    }

    /* ① 规则引擎绑定 HAL —— **AI 产物只能落到这组方法上**（安全红线）*/
    cpet_time_restore_nvs();
    io_engine.bind(*hal);
    ESP_LOGI(TAG, "io_engine 已绑定 HAL（AI 沙箱唯一能力面）");

    /* ①b MIG(ML-0274)：把**真实按键跳变**接进规则引擎。
     *     此前 `key_press` 触发器永远收不到事件 ⇒ AI 写的
     *     "按 KEY1 闪灯"规则在真机上永不触发，且不报错。 */
    {
        extern void cpet_hal_key_hook_install(void);
        cpet_hal_key_hook_install();
        ESP_LOGI(TAG, "按键事件已接入 io_engine（key_press 触发器生效）");
    }

    /* ①c 🔴 MIG(ML-0300)：**资源仲裁器接入**。
     *
     * 到 v0.8.39 为止，`resource_arbiter_t` **只存在于宿主用例里** ——
     * 设备侧从未实例化过它。后果很具体：沙盒执行 `download` / `show_meme` /
     * `app_invoke` 时都要过资源准入，而 `ctl.arbiter` 恒为 `nullptr`，
     * 而 `capability_acquire()` 在 `nullptr` 时**跳过检查** ⇒
     * **"资源准入"在真机上一直是无处可依的**（一个静默的空检查）。
     *
     * 这是"能力存在、已实现、**没有人调用**"的又一例，只是发生在**接线层** ——
     * 所以修补它的地方也只能是接线层（本文件）。
     *
     * ⚠️ 必须在 `program_store` 之前：`program_store.begin()` 之后紧接着就会
     *    `cpet_boot_run_active()` 点火开机自启程序，那时准入检查就已经要生效了。 */
    {
        cpet_arbiter_begin();                 /* 初始化 + 装上充电探测 */
        program_store.set_arbiter(cpet_arbiter());
        ESP_LOGI(TAG, "资源仲裁器已接入沙盒（USB/充电/卡/音频 的互斥开始生效）");
    }

    /* ①d MIG(ML-0301)：主动性运行时。**这是"宠物会主动互动"第一次真的被启动。**
     *     此前 `proactive_engine` 设备侧零消费者（见本文件上方说明）。 */
    {
        const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000ULL);
        /* v0.8.79：采集流水线（2 通道 @48k，与 es7210_config_48k_2ch 一致）。
     * 字节由 `cpet_audio_feed()` 喂入 —— 设备侧接 I2S，宿主侧直接调。 */
    audio_pipeline_init(&s_audio_pipe, 2, 48000);
    /* v0.8.80：把流水线交给 I2S 采集层（它只拿指针，不持有状态）。
     * ⚠️ **先绑流水线、再开通道**：反过来的话，通道已开而 `s_pipe` 还是空，
     *    头几拍读到的数据会被**丢掉**（`i2s_in_poll` 在没有流水线时直接返回 0）。 */
    i2s_in_bind_pipeline(&s_audio_pipe);
    i2s_in_set_raw_tap(voice_i2s_raw_tap, nullptr);
    /* ⚠️ **不在 `begin` 里开 I2S**：`es7210_config_48k_2ch()`（从模式，需要 S3 先给
     *    BCLK/LRCK）必须**先**配好。顺序反了会得到"通道建好了但没有任何数据"，
     *    而两处都不报错。开通道放在 `cpet_app_start_audio()`（在 es7210 之后调）。 */
    /* v0.8.83：把 app_invoke 的执行汇点接进装载层。
     * ⚠️ 不接的话 `app_invoke` 仍是**空操作却报成功**（见上面那个函数）。 */
    program_store.set_app_invoke_sink(app_invoke_sink_dispatch, nullptr);
    if (const cpet_config_t* cfg_pm = config_store_global()) {
        program_store.set_ai_perm_mode(cfg_pm->ai_perm_mode);
    }
    proactive_runtime_init(&s_proactive, now);
        proactive_runtime_set_sink(&s_proactive, proactive_sink, nullptr);
        presence_init(&s_presence, now);
        proactive_mailbox_init(&s_mailbox);
        tts_cache_init(&s_tts);
        /* 低优先级（2）：主动搭话**绝不能**和主循环抢 CPU ——
         * 它是一次可有可无的社交行为，不值得让 UI 掉帧。
         * 栈 16384：调用链经过 cpet_chat_turn (chat_envelope_t ~2.2KB) +
         * net_proxy.deepseek (uint8_t buf[4096] + JsonDocument) + daydream，
         * 原 8192 实测会在网络失败/日志路径触发 stack overflow。 */
        if (xTaskCreate(proactive_task, "cpet_proactive", 16384, nullptr, 2, &s_proactive_task_handle) != pdPASS) {
            ESP_LOGW(TAG, "⚠️ 主动性任务创建失败：它会想事但说不出话");
        } else {
            ESP_LOGI(TAG, "✅ 主动性任务已启动（会在独立任务里发请求，不阻塞主循环）");
        }
        if (xTaskCreate(asr_stream_task, "cpet_asr", 6144, nullptr, 3, &s_asr_task_handle) != pdPASS) {
            ESP_LOGW(TAG, "⚠️ 语音流式 ASR 任务创建失败");
        } else {
            ESP_LOGI(TAG, "✅ 语音流式 ASR 任务已启动");
        }
        ESP_LOGI(TAG, "主动性运行时已启动（心跳/静置来源生效；音频待 I2S 搬运）");
    }

    /* ② 生命系统 / 音频流。
     *    ⚠️ UI **不在这里** begin：`UICore::begin()` 需要一块 402 KB 的画布，
     *    而画布必须在 PSRAM 里分配、并且要等屏初始化完成 —— 那两件事都在
     *    main 侧（`hal_ui_begin()`，见 hal_bridge.cpp 与 main.c ⑤b）。
     *    本组件刻意不认识 AMOLED/PSRAM，以保持它能在宿主机上单独编译。
     *    画布未就绪时 `ui_engine` 的 setter 仍然安全（只置状态，tick 空转）。 */
    cyber_pet.begin();
    audio_stream.begin();
    audioplay::audio_out.begin();   /* MIG(ML-0240): 播放器（解码 + 下行）就绪 */
    audioplay::audio_out.set_volume(s_music_vol);

    /* ③ AI 自编程链路自检 —— MIG(ML-0279)：由原来的"只有一条 2+3 探针"
     *    升级成 `ai_selftest` 模块（7 项，宿主侧用**同一份实现**测过 28 项）。
     *
     * 为什么值得升级：原来那条探针只证明"一段顺序算术能编译能跑"。
     * 而一个**失效的校验器**（对坏输入也返回成功）会让整套宿主测试静默通过 ——
     * 那才是最危险的形态。所以自检必须包含**反向**断言：
     *   坏 opcode / 坏标签 / 非 JSON / 错 format 都必须被**拒绝**。
     *
     * ⚠️ 自检里的程序用 `label.id` + `jmp.target`（不是 `n`），
     *    这是我在写这段时**踩过的坑**：字段名写错时编译能过，
     *    到运行期才 fault —— 现象与"产品坏了"一模一样。 */
    {
        ai_selftest_deps_t deps;
        memset(&deps, 0, sizeof(deps));
        deps.compile  = &cpet_selftest_compile;
        deps.run      = &cpet_selftest_run;
        deps.validate = &cpet_selftest_validate;
        deps.prog_buf = &s_selftest_prog;
        deps.prog_buf_size = sizeof(s_selftest_prog);

        static ai_selftest_report_t rep;
        static char rbuf[768];
        const int all_ok = ai_selftest_run(&deps, &rep);
        ai_selftest_render(&rep, rbuf, sizeof(rbuf));
        ESP_LOGI(TAG, "AI 自编程链路自检：%s\n%s",
                 all_ok ? "✅ 全部通过" : "❌ 有失败项", rbuf);
        if (!all_ok) {
            /* 自检失败是**产品级**问题，必须显著告警 —— 尤其"坏输入被接受"
             * 那一类：它意味着沙盒/入口校验形同虚设，AI 产物不再被约束。 */
            ESP_LOGE(TAG, "🔴 自检存在 FAIL：AI 产物可能未被正确校验，请先排查再使用");
        }
    }

    ESP_LOGI(TAG, "业务层装配完成：UI / 生命系统 / 音频流 / 规则引擎 / 沙箱");

    /* ④ 🔴 持久化层 —— 打通「AI 写程序 → 掉电保存 → 重启装载」闭环。
     *    LittleFS 挂在 partitions.csv 的 `littlefs` 分区（2MB @ 0x820000）。*/
    if (program_store.begin()) {
        ESP_LOGI(TAG, "✅ program_store 就绪（已装载 %d 个 AI 程序）",
                 program_store.count());
        /* ===== 软件生命周期：开机自动运行 active 应用 MIG(ML-0102) =====
         * 草稿区的缺口：程序能装、能从串口 REPL 手动 RUN，但**没有任何开机自启调度**。
         * 这里补上编排（策略本身在 boot_select_core，已 35 项宿主测试）。
         * 关键保护：**启动黑名单**——若上次开机跑某 app 就崩，这次不再选它，
         * 避免"一开机就崩、崩了就重启"的死循环。 */
        cpet_boot_run_active();
    } else {
        ESP_LOGW(TAG, "⚠️ program_store 不可用 —— LittleFS 挂载失败");
        ESP_LOGW(TAG, "   排查：`idf.py partition-table` 确认 littlefs 分区存在；"
                      "首次烧录需 `idf.py flash` 写入分区表");
    }

    /* ⑤ 会话持久化（AI 对话历史）*/
    if (app_sessions.begin()) {
        ESP_LOGI(TAG, "✅ app_sessions 就绪（会话持久化）");
    } else {
        ESP_LOGW(TAG, "⚠️ app_sessions 不可用（依赖 LittleFS）");
    }

    /* ⑥ 云端 AI 引擎 —— **S3 不带 WiFi**，出网经 PICO 网关代理
     *    （`HSPI_CMD_WRITE_NET_REQ` / `READ_NET_RESP`，见 net_proxy.cpp）*/
    ai_engine.begin();
    ESP_LOGI(TAG, "✅ ai_engine 就绪（endpoint=%s model=%s）",
             ai_engine.endpoint(), ai_engine.model());
    ESP_LOGI(TAG, "   API key 由 NVS 注入（不进源码）；出网经 PICO 代理");

    /* ⑦ v0.12.0：加载/创建系统级 ConfigStore 与宠物唯一身份 (pet_identity)，
     *    并检查 TF 卡是否存在 `/sdcard/setup.json` 一键导入配置。 */
    {
        cpet_config_t* cfg = config_store_global();
        config_store_init_defaults(cfg);
        nvs_handle_t nh;
        if (nvs_open("cpet_cfg", NVS_READWRITE, &nh) == ESP_OK) {
            static EXT_RAM_BSS_ATTR char jbuf[1024];
            memset(jbuf, 0, sizeof(jbuf));
            size_t jlen = sizeof(jbuf);
            if (nvs_get_str(nh, "cfg_json", jbuf, &jlen) == ESP_OK && jlen > 2) {
                config_store_from_json(cfg, jbuf, strlen(jbuf));
            }
            static EXT_RAM_BSS_ATTR pet_identity_record_t id_rec;
            memset(&id_rec, 0, sizeof(id_rec));
            size_t blen = sizeof(id_rec);
            if (nvs_get_blob(nh, "id_rec", &id_rec, &blen) != ESP_OK || !id_rec.valid) {
                uint8_t s3_rng[32] = {0}, pico_rng[32] = {0};
                esp_fill_random(s3_rng, 32);
                if (hspi_read_random(pico_rng) == ESP_OK) {
                    for (int i = 0; i < 32; i++) s3_rng[i] ^= pico_rng[i];
                }
                if (pet_identity_generate(s3_rng, 1730246400u, &id_rec)) {
                    nvs_set_blob(nh, "id_rec", &id_rec, sizeof(id_rec));
                    config_store_set_pet_id(cfg, id_rec.pet_id, true);
                    if (config_store_to_json(cfg, jbuf, sizeof(jbuf))) {
                        nvs_set_str(nh, "cfg_json", jbuf);
                    }
                    nvs_commit(nh);
                    ESP_LOGI(TAG, "🆔 已首次生成宠物唯一身份：%s（自称=%s，称呼用户=%s）",
                             cfg->pet_id,
                             config_store_effective_pet_name(cfg),
                             config_store_owner_call(cfg));
                }
            } else {
                config_store_set_pet_id(cfg, id_rec.pet_id, true);
                ESP_LOGI(TAG, "🆔 已加载宠物唯一身份：%s（自称=%s，称呼用户=%s）",
                         cfg->pet_id,
                         config_store_effective_pet_name(cfg),
                         config_store_owner_call(cfg));
            }
            /* TF 卡 /sdcard/setup.json 一键配网与改名导入 */
            FILE* fp = fopen("/sdcard/setup.json", "rb");
            if (fp) {
                static EXT_RAM_BSS_ATTR char sbuf[512];
                memset(sbuf, 0, sizeof(sbuf));
                size_t rn = fread(sbuf, 1, sizeof(sbuf) - 1, fp);
                fclose(fp);
                static EXT_RAM_BSS_ATTR cpet_setup_import_t imp;
                memset(&imp, 0, sizeof(imp));
                if (config_store_parse_setup_json(sbuf, rn, &imp)) {
                    hspi_write_cfg_json(sbuf);
                    if (imp.has_apikey) {
                        ai_engine.set_api_key(imp.apikey);
                        cfg->apikey_verified = true;
                    }
                    if (imp.has_pet_name) {
                        config_store_set_pet_name(cfg, imp.pet_name);
                    }
                    if (config_store_to_json(cfg, jbuf, sizeof(jbuf))) {
                        nvs_set_str(nh, "cfg_json", jbuf);
                        nvs_commit(nh);
                    }
                    rename("/sdcard/setup.json", "/sdcard/setup.json.imported");
                    ESP_LOGI(TAG, "✅ 已从 TF 卡 /sdcard/setup.json 导入配网与初始配置");
                }
            }
            nvs_close(nh);
        }
        cpet_hal_set_led_disabled(!cfg->led_enabled);
        net_proxy.set_ai_enabled(cfg->ai_enabled);

        if (cpet_is_corrupted_pet_name(cfg->pet_name)) {
            config_store_set_pet_name(cfg, "");
            nvs_save_cfg_json(cfg);
            ESP_LOGW(TAG, "[SelfHeal] 检测到历史主动对话污染 pet_name，已重置为默认「猫」");
        }

        /* ⑦b 初始化找朋友位置共享引擎（S3 MAC 派生 device_id + 宠物昵称 + 回调） */
        {
            loc_share_config_t lcfg = {};
            lcfg.pet_name = config_store_effective_pet_name(cfg);
            lcfg.default_privacy = LOC_PRIVACY_FUZZY;
            lcfg.has_default_privacy = true;
            if (loc_share_init(&lcfg) == LOC_OK) {
                baro_floor_init(&s_baro_floor, nvs_load_baro_p0());
                s_baro_last_saved_p0 = s_baro_floor.p0_hpa;
                loc_share_set_nearby_callback(on_loc_nearby_cb, nullptr);
                loc_share_set_poke_callback(on_loc_poke_cb, nullptr);
                loc_share_set_msg_callback(on_loc_msg_cb, nullptr);
                s_radar_cache_dirty = true;
                ESP_LOGI(TAG, "📡 找朋友已就绪 (id=%s pet=%s mode=%d)",
                         loc_share_get_device_id(),
                         loc_share_get_pet_name(),
                         (int)loc_share_get_privacy_mode());
            } else {
                ESP_LOGW(TAG, "⚠️ loc_share_init 失败");
            }
        }

        /* ⑧ v0.15.0：挂载 16 MB 专属 AI 自编程与记忆分区 `ai_lib` (`/ailib` @ 0x1000000) */
        size_t total_kb = 0, used_kb = 0;
        if (cpet_mount_ailib(&total_kb, &used_kb)) {
            ESP_LOGI(TAG, "✅ /ailib (16MB ai_lib) 已挂载：total=%u KB used=%u KB (Golden范例=%u)",
                     (unsigned)total_kb, (unsigned)used_kb,
                     (unsigned)kb_store_builtin_count());
        } else {
            ESP_LOGW(TAG, "⚠️ /ailib (ai_lib) 挂载未就绪，回退使用 /littlefs");
        }

        /* ⑨ v0.17.0：初始化三层记忆、白日梦、首次相识、知识库、自编程管线、网络工具与 5 页桌面 */
        memory_store_init(&s_memory_store);
        {
            static EXT_RAM_BSS_ATTR char mbuf[4096];
            FILE* fp = fopen("/ailib/mind/core.json", "rb");
            if (!fp) fp = fopen("/littlefs/mind_core.json", "rb");
            if (fp) {
                size_t rn = fread(mbuf, 1, sizeof(mbuf) - 1, fp);
                fclose(fp);
                mbuf[rn] = '\0';
                memory_store_from_json(&s_memory_store, mbuf, rn);
            }
        }
        daydream_init(&s_daydream);
        first_meet_init(&s_first_meet, cfg);
        kb_store_init(&s_kb_store);
        build_pipeline_init(&s_bpipe);
        web_vault_init(&s_web_vault);
        web_tool_registry_init(&s_web_reg);
        {
            static EXT_RAM_BSS_ATTR char wbuf[2048];
            FILE* fp = fopen("/sdcard/settings/web_tools.json", "rb");
            if (fp) {
                size_t rn = fread(wbuf, 1, sizeof(wbuf) - 1, fp);
                fclose(fp);
                wbuf[rn] = '\0';
                (void)web_vault_load_json(&s_web_vault, wbuf, rn);
            }
            FILE* rfp = fopen("/ailib/web_tools/registry.json", "rb");
            if (rfp) {
                size_t rn = fread(wbuf, 1, sizeof(wbuf) - 1, rfp);
                fclose(rfp);
                wbuf[rn] = '\0';
                (void)web_tool_registry_from_json(&s_web_reg, wbuf, rn);
            }
        }
        app_scheduler_init(&s_sched);
        cpet_elf_module_init(&s_elf_mod);
        cpet_ota_guest_init(&s_ota_guest_mgr);
        uvc_endoscope_init(&s_uvc_endoscope);
        voice_input_init(&s_voice);
        kbd_close(&s_kbd);
        ui_pages_model_init(&s_ui_pages_model);
        /* v0.21.0：界面交互层 + 字库 + 主题历史 + 锁屏/PIN/壁纸挂接 */
        ui_shell_init(&s_shell, &s_ui_pages_model, &s_kbd, (uint32_t)esp_random());
        ui_shell_bind_config(&s_shell, cfg);
        ui_shell_set_music_cb(&s_shell, on_ui_music_action, nullptr);
        ui_shell_set_usb_msc_cb(&s_shell, on_ui_usb_msc_toggle, nullptr);
        music_sync_ui();
        pin_lock_seed(&s_shell.pin, (uint32_t)esp_random());
        if (nvs_load_pin_blob(&s_shell.pin)) {
            s_pin_target_len = pin_lock_length(&s_shell.pin);
            ESP_LOGI(TAG, "🔒 已从 NVS 加载 PIN 鉴权状态 (enabled=%d, len=%u, locked=%d)",
                     pin_lock_is_enabled(&s_shell.pin) ? 1 : 0,
                     (unsigned)s_pin_target_len,
                     pin_lock_is_locked_out(&s_shell.pin) ? 1 : 0);
        } else {
            s_pin_target_len = pin_lock_length(&s_shell.pin);
        }
        wallpaper_prefs_init_default(&s_wp_prefs);
        (void)wallpaper_prefs_apply(&s_wp_prefs, WP_TARGET_BOTH, cfg->wallpaper_id,
                                    cfg->wallpaper_path[0] ? cfg->wallpaper_path : nullptr);
        if (cfg->wallpaper_id == WP_CUSTOM && cfg->wallpaper_path[0]) {
            (void)cpet_load_custom_wallpaper(cfg->wallpaper_path);
        }
        serial_repl_set_line_hook(cpet_sys_repl_line_hook);
        serial_repl_set_loc_change_hook([]() {
            s_radar_cache_dirty = true;
            s_lvgl_dirty = true;
        });
        cpet_serial_set_msc_hook(usb_msc_is_active);
        s_last_panel_mode = LOCK_PANEL_ON;
        {
            const esp_partition_t* fp = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                                                 (esp_partition_subtype_t)0x41, "font");
            const void* fmap = nullptr;
            esp_partition_mmap_handle_t fh;
            if (fp && esp_partition_mmap(fp, 0, fp->size, ESP_PARTITION_MMAP_DATA, &fmap, &fh) == ESP_OK) {
                if (cpet_font_pack_mount(fmap, fp->size)) {
                    const void* cpft_ptr = nullptr;
                    size_t cpft_len = 0;
                    if (cpet_font_pack_get_cpft(&cpft_ptr, &cpft_len) &&
                        font_cjk_mount_blob((const uint8_t*)cpft_ptr, cpft_len)) {
                        ESP_LOGI(TAG, "CPFN+CPFT 字库已挂载（font 分区 %u KB）", (unsigned)(fp->size / 1024));
                    } else {
                        ESP_LOGI(TAG, "CPFN LVGL 字库已挂载（font 分区 %u KB）", (unsigned)(fp->size / 1024));
                    }
                } else if (font_cjk_mount_blob((const uint8_t*)fmap, fp->size)) {
                    ESP_LOGI(TAG, "旧版 CPFT 字库已挂载（font 分区 %u KB），LVGL 回退 Montserrat", (unsigned)(fp->size / 1024));
                } else {
                    ESP_LOGW(TAG, "font 分区既非 CPFN 也非 CPFT，中文将回退兜底字形");
                }
            } else {
                ESP_LOGW(TAG, "找不到或无法映射 font 分区，中文将回退兜底字形");
            }
        }
        {
            const esp_partition_t* dp = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                                                 (esp_partition_subtype_t)0x42, "dict");
            const void* dmap = nullptr;
            esp_partition_mmap_handle_t dh;
            if (dp && esp_partition_mmap(dp, 0, dp->size, ESP_PARTITION_MMAP_DATA, &dmap, &dh) == ESP_OK) {
                if (pinyin_engine_mount_blob(dmap, dp->size)) {
                    ESP_LOGI(TAG, "拼音扩展词库 CPPY 已挂载（dict 分区 %u KB，%u 词条）",
                             (unsigned)(dp->size / 1024),
                             (unsigned)pinyin_engine_ext_dict_count());
                } else {
                    ESP_LOGW(TAG, "dict 分区非有效 CPPY 词库，退回内置 kBuiltinDict");
                }
            } else {
                ESP_LOGW(TAG, "找不到或无法映射 dict 分区，使用内置 kBuiltinDict");
            }
        }
        {
            static EXT_RAM_BSS_ATTR char tbuf[12288];   /* 8 个版本含自定义造型约 9 KB */
            FILE* fp = fopen("/ailib/ui/theme.json", "rb");
            if (fp) {
                size_t rn = fread(tbuf, 1, sizeof(tbuf) - 1, fp);
                fclose(fp);
                tbuf[rn] = '\0';
                if (!ui_shell_load_themes(&s_shell, tbuf, rn)) {
                    ESP_LOGW(TAG, "theme.json 无有效版本，使用出厂科技风");
                }
            }
        }
        s_shell_ready = true;
        strncpy(s_ui_pages_model.pet_id, cfg->pet_id, sizeof(s_ui_pages_model.pet_id) - 1);
        strncpy(s_ui_pages_model.pet_name, config_store_effective_pet_name(cfg),
                sizeof(s_ui_pages_model.pet_name) - 1);
        if (!cfg->first_meet_done && s_first_meet.cat_utterance[0]) {
            strncpy(s_ui_pages_model.bubble_text, s_first_meet.cat_utterance,
                    sizeof(s_ui_pages_model.bubble_text) - 1);
        }
        memset(&s_boot_in, 0, sizeof(s_boot_in));
        s_boot_in.has_identity    = (cfg->pet_id[0] != '\0');
        s_boot_in.has_api_key     = ai_engine.has_api_key();
        s_boot_in.apikey_verified = cfg->apikey_verified;
        s_boot_in.first_meet_done = cfg->first_meet_done;
        s_boot_view = boot_phase_evaluate(&s_boot_in);

        /* ⑩ 初始化 LVGL 8.4 显示/触摸移植层与中文产品 UI */
        s_welcome_dismissed = cfg->first_meet_done;
        if (cfg->first_meet_done && (cfg->lock_enabled || pin_lock_is_enabled(&s_shell.pin))) {
            const uint32_t lock_boot_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
            lock_screen_enter_lock(&s_shell.lock, pin_lock_is_enabled(&s_shell.pin), lock_boot_ms);
        }
        if (ui_lvgl_port_init()) {
            const uint32_t boot_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
            lvgl_sync_model(boot_ms);
            ui_lvgl_app_init(&s_lvgl_model, &s_lvgl_cbs);
            s_lvgl_model_prev = s_lvgl_model;
            s_lvgl_dirty = false;
            s_lvgl_last_tick_ms = boot_ms;
            s_lvgl_ready = true;
            ESP_LOGI(TAG, "✅ LVGL 8.4 中文产品 UI 已挂载（欢迎页/桌面/音乐/AI实验室/设置/状态/锁屏/U盘）");
        } else {
            ESP_LOGE(TAG, "❌ ui_lvgl_port_init 失败，LVGL UI 未启用");
        }
    }
}

/* ══════════════════════════════════════════════════════════════════════════
 * 高频 UI 渲染节拍（~60Hz / 16ms，独立于 100ms 内务逻辑）
 * ══════════════════════════════════════════════════════════════════════════ */
extern "C" void cpet_app_ui_tick(uint32_t now_ms) {
    /* 先应用主动性任务交回来的显示请求 */
    {
        proactive_display_t disp;
        if (proactive_mailbox_take_display(&s_mailbox, &disp)) {
            ui_engine.set_face((Face)disp.face);
            ui_engine.set_text(disp.text);
            s_ui_pages_model.face = (uint8_t)disp.face;
            strncpy(s_ui_pages_model.bubble_text, disp.text,
                    sizeof(s_ui_pages_model.bubble_text) - 1);
            s_lvgl_dirty = true;
            if (disp.truncated) {
                ESP_LOGW(TAG, "⚠️ 主动回应的正文超过 %u 字节，已截断",
                         (unsigned)PROACTIVE_DISPLAY_TEXT_MAX);
            }
        }
    }

    /* 应用对话回复交回来的表情与界面修改 */
    if (s_shell_ready) {
        static CPET_EXT_BSS ui_reply_slot_t take;
        bool have = false;
        portENTER_CRITICAL(&s_ui_pending_mux);
        if (s_ui_pending.pending) {
            take = s_ui_pending;
            s_ui_pending.pending = false;
            have = true;
        }
        portEXIT_CRITICAL(&s_ui_pending_mux);
        if (have) {
            const bool changed = ui_shell_apply_reply(&s_shell, take.has_face, take.face, take.ui, now_ms);
            if (take.ui[0]) {
                ESP_LOGI(TAG, "界面修改%s：%s", changed ? "已应用" : "被拒绝", s_shell.ui_feedback);
            }
            s_lvgl_dirty = true;
        }

        HardwareHal* hh = cpet_hal();
        pet_motion_t mo = {};
        if (hh) {
            mo.accel_mg[0] = hh->sensor_read(SensorId::ACCEL_X);
            mo.accel_mg[1] = hh->sensor_read(SensorId::ACCEL_Y);
            mo.accel_mg[2] = hh->sensor_read(SensorId::ACCEL_Z);
            mo.gyro_mdps[0] = hh->sensor_read(SensorId::GYRO_X);
            mo.gyro_mdps[1] = hh->sensor_read(SensorId::GYRO_Y);
            mo.gyro_mdps[2] = hh->sensor_read(SensorId::GYRO_Z);
            /* 全 0 说明 IMU 还没读到数（未上电或驱动未就绪），不当成失重 */
            mo.valid = (mo.accel_mg[0] | mo.accel_mg[1] | mo.accel_mg[2]) != 0;
        }
        /* 开机 30s 抢烧窗口内不触发自动息屏（手动 LOCKNOW 除外） */
        if (now_ms < 30000u && !lock_screen_is_locked(&s_shell.lock)) {
            lock_screen_note_activity(&s_shell.lock, now_ms);
        }
        ui_shell_tick(&s_shell, now_ms, &mo);

        if (s_lvgl_ready) {
            if (s_lvgl_pending_page >= 0 && s_lvgl_pending_page < CPET_PAGE_COUNT) {
                cpet_ui_set_page((cpet_page_id_t)s_lvgl_pending_page, true);
                s_lvgl_pending_page = -1;
            }
            const bool ui_busy = ui_lvgl_port_is_touch_pressed() || (lv_anim_count_running() > 0);
            if (!ui_busy) {
                bt_poll_status_now(now_ms, false);
            }
            lvgl_sync_model(now_ms);
            if (s_lvgl_dirty || memcmp(&s_lvgl_model, &s_lvgl_model_prev, sizeof(s_lvgl_model)) != 0) {
                cpet_ui_refresh(&s_lvgl_model);
                s_lvgl_model_prev = s_lvgl_model;
                s_lvgl_dirty = false;
            }
            {
                static EXT_RAM_BSS_ATTR poke_ui_pending_t poke_take;
                bool poke_have = false;
                portENTER_CRITICAL(&s_poke_ui_mux);
                if (s_poke_ui_pending.pending) {
                    poke_take = s_poke_ui_pending;
                    s_poke_ui_pending.pending = false;
                    poke_have = true;
                }
                portEXIT_CRITICAL(&s_poke_ui_mux);
                if (poke_have) {
                    cpet_ui_show_poke_overlay(poke_take.sender,
                                              poke_take.screen_style,
                                              poke_take.accent_rgb,
                                              poke_take.text);
                }
            }
            {
                const bool fg_run = program_store.running();
                if (fg_run && !s_stage_was_running) {
                    const char* app_n = program_store.running_app();
                    portENTER_CRITICAL(&s_stage_mux);
                    stage_reset_locked(true, (app_n && app_n[0]) ? app_n : "实验微技能");
                    portEXIT_CRITICAL(&s_stage_mux);
                } else if (!fg_run && s_stage_was_running) {
                    s_ui_pages_model.fg_skill_id[0] = '\0';
                    ide_mark_skills_dirty();
                    s_lvgl_dirty = true;
                    portENTER_CRITICAL(&s_stage_mux);
                    if (!s_stage_state.has_image) {
                        stage_reset_locked(false, nullptr);
                    }
                    portEXIT_CRITICAL(&s_stage_mux);
                }
                s_stage_was_running = fg_run;

                if (s_stage_dirty) {
                    static EXT_RAM_BSS_ATTR cpet_skill_stage_state_t stage_snap;
                    portENTER_CRITICAL(&s_stage_mux);
                    stage_snap = s_stage_state;
                    s_stage_dirty = false;
                    portEXIT_CRITICAL(&s_stage_mux);
                    cpet_ui_update_skill_stage(&stage_snap);
                }
            }
            uint32_t dt_ms = (now_ms >= s_lvgl_last_tick_ms) ? (now_ms - s_lvgl_last_tick_ms) : 16u;
            if (dt_ms == 0u) dt_ms = 1u;
            if (dt_ms > 2000u) dt_ms = 2000u;
            s_lvgl_last_tick_ms = now_ms;
            ui_lvgl_port_tick(dt_ms);
        }

        /* 面板电源边沿控制：仅在 LOCK_PANEL_OFF/AOD/ON 变化边沿控屏，绝不停蓝牙音频 */
        const lock_panel_mode_t pm = lock_screen_panel_mode(&s_shell.lock);
        if (pm != s_last_panel_mode) {
            const lock_panel_mode_t prev_pm = s_last_panel_mode;
            s_last_panel_mode = pm;
            if (amoled_ready()) {
                const cpet_config_t* cfg_b = config_store_global();
                const unsigned off_s = cfg_b ? (unsigned)cfg_b->screen_off_sec : 0u;
                const unsigned aod_s = (cfg_b && cfg_b->aod_timeout_sec > 0) ? (unsigned)cfg_b->aod_timeout_sec : 8u;
                const int lst = (int)lock_screen_state(&s_shell.lock);
                if (pm == LOCK_PANEL_OFF) {
                    ESP_LOGI(TAG, "[PANEL] amoled_sleep(true): reason=lock_panel_off prev=%d lock_state=%d screen_off=%us aod=%us",
                             (int)prev_pm, lst, off_s, aod_s);
                    (void)amoled_sleep(true);
                } else if (pm == LOCK_PANEL_AOD) {
                    if (prev_pm == LOCK_PANEL_OFF) {
                        ESP_LOGI(TAG, "[PANEL] amoled_sleep(false): reason=wake_aod lock_state=%d screen_off=%us aod=%us",
                                 lst, off_s, aod_s);
                        (void)amoled_sleep(false);
                    }
                    (void)amoled_set_brightness(48);
                } else {
                    if (prev_pm == LOCK_PANEL_OFF) {
                        ESP_LOGI(TAG, "[PANEL] amoled_sleep(false): reason=wake_on lock_state=%d screen_off=%us aod=%us",
                                 lst, off_s, aod_s);
                        (void)amoled_sleep(false);
                    }
                    (void)amoled_set_brightness(cfg_b ? cfg_b->brightness : 200);
                }
            }
        }
    }

    if (!s_lvgl_ready) {
        ui_engine.tick();
    }
}

/* ══════════════════════════════════════════════════════════════════════════
 * Core 0 音频节拍（仅留给 ASR 语音采音 DMA 排空；MP3 解码与 A2DP 推流已拆至 Core 1）
 * ══════════════════════════════════════════════════════════════════════════ */
extern "C" void cpet_app_audio_tick(void) {
    if (s_audio_msc_hold.load(std::memory_order_acquire) ||
        usb_msc_is_active() || sd_card_is_via_msc()) {
        return;
    }
    if (s_asr_capture_active) {
        (void)i2s_in_poll_burst(8, 1);
    }
}

/* ══════════════════════════════════════════════════════════════════════════
 * Core 1 独立音频推流任务（cpet_audio: Core 1, Prio 4, Stack 10240 B）
 *   · 与 Core 0 LVGL 物理隔离，满载 2032 B 包对齐 HSPI，持续吞吐 ~330-360 KB/s
 *   · 50%~70% 滞回背压（>=70% 蓄水，<=55% 补水），每连发 4 包让出 1ms 公平共享 SPI
 *   · 严禁在 AudioOutput 互斥锁内 vTaskDelay；尊重 s_audio_msc_hold 停卡屏障
 * ══════════════════════════════════════════════════════════════════════════ */
static void cpet_audio_task(void* arg) {
    (void)arg;
    bool high_water_wait = false;

    for (;;) {
        if (!audioplay::audio_out.ready() ||
            s_audio_msc_hold.load(std::memory_order_acquire) ||
            usb_msc_is_active() || sd_card_is_via_msc()) {
            high_water_wait = false;
            if (s_audio_wake_sem) {
                (void)xSemaphoreTake(s_audio_wake_sem, pdMS_TO_TICKS(30));
            } else {
                vTaskDelay(pdMS_TO_TICKS(30));
            }
            continue;
        }

        const audioplay::State st = audioplay::audio_out.state();
        if (st != audioplay::State::PLAYING && st != audioplay::State::STALLED) {
            high_water_wait = false;
            if (s_audio_wake_sem) {
                (void)xSemaphoreTake(s_audio_wake_sem, pdMS_TO_TICKS(30));
            } else {
                vTaskDelay(pdMS_TO_TICKS(30));
            }
            continue;
        }

        const cpet_net_status_t* ns = cpet_net_status_get();
        const bool bt_online = (ns && ns->headset);

        if (high_water_wait || st == audioplay::State::STALLED) {
            const uint32_t wait_ms = bt_online ? 50u : 150u;
            if (s_audio_wake_sem) {
                (void)xSemaphoreTake(s_audio_wake_sem, pdMS_TO_TICKS(wait_ms));
            } else {
                vTaskDelay(pdMS_TO_TICKS(wait_ms));
            }
            if (s_audio_msc_hold.load(std::memory_order_acquire) ||
                usb_msc_is_active() || sd_card_is_via_msc()) {
                continue;
            }
            const audioplay::State st_now = audioplay::audio_out.state();
            if (st_now != audioplay::State::PLAYING && st_now != audioplay::State::STALLED) {
                high_water_wait = false;
                continue;
            }
            const uint8_t fill = audio_stream.poll_remote_fill();
            audioplay::audio_out.set_remote_fill(fill);
            if (fill <= 55u || fill > 100u) {
                high_water_wait = false;
                if (st_now == audioplay::State::STALLED && fill <= audioplay::FILL_LOW) {
                    audioplay::audio_out.tick();
                }
            }
            continue;
        }

        bool stalled_or_err = false;
        for (int burst = 0; burst < 4; ++burst) {
            if (s_audio_msc_hold.load(std::memory_order_acquire) ||
                usb_msc_is_active() || sd_card_is_via_msc()) {
                break;
            }
            uint8_t fill = audio_stream.remote_fill();
            if (fill >= 70u && fill <= 100u) {
                high_water_wait = true;
                break;
            }
            audioplay::audio_out.set_remote_fill(fill);

            const uint32_t before = audioplay::audio_out.bytes_sent();
            audioplay::audio_out.tick();

            const audioplay::State cur_st = audioplay::audio_out.state();
            if (cur_st != audioplay::State::PLAYING) {
                if (cur_st == audioplay::State::STALLED) {
                    high_water_wait = true;
                }
                break;
            }

            const uint8_t new_fill = audio_stream.remote_fill();
            audioplay::audio_out.set_remote_fill(new_fill);
            if (new_fill >= 70u && new_fill <= 100u) {
                high_water_wait = true;
                break;
            }

            const uint32_t after = audioplay::audio_out.bytes_sent();
            if (after == before) {
                stalled_or_err = true;
                break;
            }
        }

        vTaskDelay(pdMS_TO_TICKS(stalled_or_err ? 10 : 1));
    }
}

extern "C" void cpet_app_audio_task_start(void) {
    if (s_audio_task) return;
    if (!s_audio_wake_sem) {
        s_audio_wake_sem = xSemaphoreCreateBinary();
        audioplay::audio_out.attach_wake_sem((void*)s_audio_wake_sem);
    }
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(
        cpet_audio_task, "cpet_audio", 10240, NULL, 4, &s_audio_task, 1,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        ok = xTaskCreatePinnedToCore(
            cpet_audio_task, "cpet_audio", 6144, NULL, 4, &s_audio_task, 1);
    }
    if (ok == pdPASS) {
        ESP_LOGI("Audio", "cpet_audio 任务已启动 (PSRAM/DRAM stack, free_int=%u)",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    } else {
        ESP_LOGE("Audio", "❌ cpet_audio 任务创建失败! free_int=%u free_psram=%u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    }
}

/* ══════════════════════════════════════════════════════════════════════════
 * 周期维护（100ms 内务逻辑：生命系统/定时器/调度/主题落盘/主动性）
 * ══════════════════════════════════════════════════════════════════════════ */
extern "C" void cpet_app_tick(uint32_t now_ms) {
    if (usb_msc_is_active()) {
        (void)usb_msc_poll_auto_exit();
    }
    static uint32_t s_last_gateway_poll_ms = 0u;
    const bool touch_pressed = ui_lvgl_port_is_touch_pressed();
    const bool ui_busy = touch_pressed ||
                         (s_lvgl_ready && lv_anim_count_running() > 0);
    const bool gateway_starved = !touch_pressed &&
                                 (s_last_gateway_poll_ms == 0u ||
                                  (uint32_t)(now_ms - s_last_gateway_poll_ms) >= 1000u);
    if (!s_pico_prog_active && !usb_msc_is_active() && (!ui_busy || gateway_starved)) {
        s_last_gateway_poll_ms = now_ms ? now_ms : 1u;
        cpet_gateway_poll();
    }
    if (!s_asr_capture_active) {
        (void)i2s_in_poll();
    }
    cpet_hal_poll(now_ms);   /* 定时器到期 → 派发 io_engine 事件 */

    /* 开机 HSPI 就绪后主动向 PICO 请求时间同步（{"time_req":1}），若 10s 后仍无有效墙钟则补发一次 */
    if (!s_pico_prog_active && !usb_msc_is_active() && hspi_master_ready()) {
        if (!s_time_req_sent) {
            if (hspi_write_io_json("{\"time_req\":1}") == ESP_OK) {
                s_time_req_sent = true;
                s_time_req_first_ms = now_ms ? now_ms : 1u;
                ESP_LOGI(TAG, "[TIME] 已发送开机时间同步请求 {\"time_req\":1}");
            }
        } else if (!s_time_req_retried &&
                   s_time_req_first_ms != 0u &&
                   (uint32_t)(now_ms - s_time_req_first_ms) >= 10000u) {
            s_time_req_retried = true;
            if (time(nullptr) <= 1700000000) {
                (void)hspi_write_io_json("{\"time_req\":1}");
                ESP_LOGI(TAG, "[TIME] 10s 仍未同步时间，补发 {\"time_req\":1}");
            }
        }
    }

    /* KEY1 (key_index==0) 连续按住 >= 2.0s 触发安全关机（绝不裸写 PMIC 0x22/0x23） */
    {
        HardwareHal* hk = cpet_hal();
        const bool k1_pressed = (hk && hk->input_read(InputSrc::KEY1) != 0);
        if (k1_pressed && !s_pico_prog_active) {
            if (!s_key1_down) {
                s_key1_down = true;
                s_key1_down_ms = now_ms;
            } else if (!s_key1_shutdown_fired &&
                       (uint32_t)(now_ms - s_key1_down_ms) >= 2000u) {
                s_key1_shutdown_fired = true;
                hk->vibrate(80);
                vTaskDelay(pdMS_TO_TICKS(85));
                power_mgr_tick();
                ESP_LOGW(TAG, "[PWR] KEY1 长按 2s 触发安全关机");
                printf("[PWR] KEY1 长按 2s 触发安全关机\n");
                power_mgr_off();
                return;
            }
        } else {
            s_key1_down = false;
            s_key1_down_ms = 0;
        }
    }

    /* v0.17.0：推进 boot_phase 状态机与 KEY2 按住对讲状态机 */
    {
        HardwareHal* h = cpet_hal();
        const cpet_config_t* cfg = config_store_global();
        const cpet_net_status_t* ns = cpet_net_status_get();
        s_boot_in.elapsed_ms      = now_ms;
        s_boot_in.has_identity    = (cfg && cfg->pet_id[0] != '\0');
        s_boot_in.wifi_state      = (ns && ns->online) ? 2 : 0;
        s_boot_in.has_api_key     = ai_engine.has_api_key();
        s_boot_in.apikey_verified = cfg ? (cfg->apikey_verified || ai_engine.has_api_key()) : false;
        s_boot_in.first_meet_done = cfg ? cfg->first_meet_done : false;
        if (now_ms <= BOOT_ANIM_DURATION_MS && h) {
            if (h->input_read(InputSrc::KEY1)) s_boot_in.key1_held_ms += 20;
            if (h->input_read(InputSrc::KEY4)) s_boot_in.key4_held_ms += 20;
        }
        s_boot_view = boot_phase_evaluate(&s_boot_in);

        if (s_repl_voice_hold && s_repl_voice_until_ms != 0 &&
            (int32_t)(now_ms - s_repl_voice_until_ms) >= 0) {
            s_repl_voice_hold = false;
            s_repl_voice_until_ms = 0;
        }
        if (s_voice_subtitle_clear_ms != 0 &&
            (int32_t)(now_ms - s_voice_subtitle_clear_ms) >= 0) {
            s_voice_subtitle_clear_ms = 0;
            if (!s_asr_hold_active && !s_voice_ai_off_shown) {
                voice_set_subtitle("");
            }
        }
        const bool ai_on = (!cfg || cfg->ai_enabled);
        const bool raw_hold = !s_pico_prog_active &&
                              ((h && h->input_read(InputSrc::KEY2) != 0) ||
                               s_ui_voice_hold || s_repl_voice_hold);
        if (s_pico_prog_active) {
            s_asr_session_abort = true;
            s_asr_capture_active = false;
            s_asr_hold_active = false;
        }
        if (raw_hold && !ai_on) {
            if (!s_voice_ai_off_shown) {
                s_voice_ai_off_shown = true;
                voice_set_subtitle("AI 总开关已关闭");
                s_voice_subtitle_clear_ms = now_ms + 2000u;
                printf("[Voice] ❌ AI 总开关已关闭 (AI OFF)，跳过语音输入\n");
            }
        } else if (!raw_hold && s_voice_ai_off_shown) {
            s_voice_ai_off_shown = false;
        }
        const bool key2_down = ai_on ? raw_hold : false;
        static bool s_asr_prev_recording = false;
        voice_state_t vst = voice_input_poll_key2(&s_voice, key2_down, now_ms);
        if (vst == VOICE_STATE_RECORDING && !s_asr_prev_recording) {
            s_asr_prev_recording = true;
            portENTER_CRITICAL(&s_asr_ring_mux);
            s_asr_ring_w = 0;
            s_asr_ring_r = 0;
            portEXIT_CRITICAL(&s_asr_ring_mux);
            s_tap_48k_carry_frames = 0;
            s_voice_pcm_frames = 0;
            s_voice_pcm_peak = 0;
            s_voice_pcm_sum_sq = 0;
            s_asr_session_abort = false;
            s_asr_capture_active = true;
            s_asr_hold_active = true;
            s_voice_subtitle_clear_ms = 0;
            voice_set_subtitle("正在连接识别...");
            if (s_asr_task_handle) {
                xTaskNotifyGive(s_asr_task_handle);
            }
        } else if (s_asr_prev_recording && vst != VOICE_STATE_RECORDING) {
            s_asr_prev_recording = false;
            s_asr_capture_active = false;
            s_asr_hold_active = false;
            if (vst == VOICE_STATE_ERR_TOO_SHORT) {
                s_asr_session_abort = true;
                voice_set_subtitle("按住时间太短");
                s_voice_subtitle_clear_ms = now_ms + 1500u;
            } else {
                s_asr_session_abort = false;
                voice_set_subtitle("识别收尾中...");
                s_voice_subtitle_clear_ms = now_ms + 5000u;
            }
            s_voice.state = VOICE_STATE_IDLE;
            if (s_asr_task_handle) {
                xTaskNotifyGive(s_asr_task_handle);
            }
        } else if (vst == VOICE_STATE_DONE && s_voice.transcript[0]) {
            s_voice.state = VOICE_STATE_IDLE;
        }
    }

    ai_engine.ensure_api_key(false);
    oobe_poll_pico_creds(now_ms, false);
    first_run_note_key(ai_engine.has_api_key());

    first_run_tick(now_ms, [](const first_run_view_t* v, void* /*user*/) {
        if (v->stage == FR_READY) ui_engine.set_first_run(nullptr);
        else                      ui_engine.set_first_run(v);
    }, nullptr);

    cyber_pet.tick(now_ms);  /* 生命体征心跳（保持 100ms 内务节拍） */

    /* v0.17.0：同步 5 页桌面状态（UI 渲染与推屏已独立至 16ms cpet_app_ui_tick） */
    {
        const cpet_config_t* cfg = config_store_global();
        const cpet_net_status_t* ns = cpet_net_status_get();
        if (cfg) {
            strncpy(s_ui_pages_model.pet_id, cfg->pet_id, sizeof(s_ui_pages_model.pet_id) - 1);
            strncpy(s_ui_pages_model.pet_name, config_store_effective_pet_name(cfg),
                    sizeof(s_ui_pages_model.pet_name) - 1);
            s_ui_pages_model.tts_enabled = cfg->tts_enabled;
            s_ui_pages_model.brightness  = cfg->brightness;
        }
        strncpy(s_ui_pages_model.mood_label, cyber_pet.mood_name(),
                sizeof(s_ui_pages_model.mood_label) - 1);
        s_ui_pages_model.wifi_state     = (ns && ns->online) ? 2 : 0;
        s_ui_pages_model.a2dp_connected = (ns && ns->headset);
        s_ui_pages_model.battery_pct    = cyber_pet.sense().battery_pct;
        s_ui_pages_model.charging       = cyber_pet.sense().charging;
        if (cfg) {
            snprintf(s_ui_pages_model.owner_call, sizeof(s_ui_pages_model.owner_call), "%s",
                     config_store_owner_call(cfg));
        }
        if (s_shell_ready) {
            /* 每秒同步一次本地时间到锁屏时钟，并刷新音乐页/蓝牙耳机/U盘状态 */
            static uint32_t s_last_clock_sec = 0xFFFFFFFFu;
            const uint32_t cur_sec = now_ms / 1000u;
            if (cur_sec != s_last_clock_sec) {
                s_last_clock_sec = cur_sec;
                time_t tv = time(nullptr);
                struct tm lt;
                if (tv > 1700000000 && localtime_r(&tv, &lt) != nullptr) {
                    lock_screen_set_time(&s_shell.lock,
                                         (uint8_t)lt.tm_hour, (uint8_t)lt.tm_min, (uint8_t)lt.tm_sec,
                                         (uint8_t)(lt.tm_mon + 1), (uint8_t)lt.tm_mday, (uint8_t)lt.tm_wday);
                } else {
                    const uint32_t up_min = cur_sec / 60u;
                    lock_screen_set_time(&s_shell.lock,
                                         (uint8_t)((12u + (up_min / 60u)) % 24u),
                                         (uint8_t)(up_min % 60u),
                                         (uint8_t)(cur_sec % 60u),
                                         12u, 5u, 6u);
                }
                if (!s_music_scanned_once && !usb_msc_is_active() && !sd_card_is_via_msc() && sd_card_mounted()) {
                    music_rescan();
                }
                music_sync_ui();
            } else if (audioplay::audio_out.state() == audioplay::State::FINISHED &&
                       !usb_msc_is_active() && !sd_card_is_via_msc()) {
                /* 曲目自然播完在 100ms 节拍内立刻无缝连播，不必等待整秒切换 */
                music_sync_ui();
            }

            /* 响应设置页配置/PIN 持久化脏标志（PIN 仅写独立 blob，绝不进 cfg_json） */
            if (ui_shell_config_need_save(&s_shell)) {
                nvs_save_cfg_json(cfg);
                ui_shell_mark_config_saved(&s_shell);
                if (!usb_msc_is_active() && !sd_card_is_via_msc() &&
                    cfg && cfg->wallpaper_id == WP_CUSTOM && cfg->wallpaper_path[0] &&
                    strcmp(s_custom_wp_loaded_path, cfg->wallpaper_path) != 0) {
                    (void)cpet_load_custom_wallpaper(cfg->wallpaper_path);
                }
            }
            if (ui_shell_pin_need_save(&s_shell)) {
                if (pin_lock_is_enabled(&s_shell.pin)) {
                    (void)nvs_save_pin_blob(&s_shell.pin);
                } else {
                    nvs_erase_pin_blob();
                }
                ui_shell_mark_pin_saved(&s_shell);
            }
        }
        if (s_shell_ready && ui_shell_themes_need_save(&s_shell)) {
            static EXT_RAM_BSS_ATTR char tbuf[12288];   /* 8 个版本含自定义造型约 9 KB */
            if (ui_shell_save_themes(&s_shell, tbuf, sizeof(tbuf))) {
                FILE* fp = fopen("/ailib/ui/theme.json.tmp", "wb");
                if (fp) {
                    fwrite(tbuf, 1, strlen(tbuf), fp);
                    fclose(fp);
                    remove("/ailib/ui/theme.json");
                    rename("/ailib/ui/theme.json.tmp", "/ailib/ui/theme.json");
                }
            }
        }
    }

    ai_engine.set_tone(cyber_pet.tone_prompt());
    /* 音频推流已拆至高频 cpet_app_audio_tick()（5ms 主循环），此处不再重复调用 */

    /* v0.17.0：轮询后台触发技能槽与推进前台切片执行程序 */
    {
        const char* bg_ids[SCHED_BG_SLOTS_MAX] = {nullptr};
        size_t bg_n = app_scheduler_poll_bg(&s_sched, now_ms / 1000u,
                                            (uint8_t)SensorId::STEPS,
                                            cyber_pet.sense().steps,
                                            bg_ids, SCHED_BG_SLOTS_MAX);
        for (size_t i = 0; i < bg_n; ++i) {
            if (!program_store.running() && bg_ids[i]) {
                (void)program_store.launch(bg_ids[i], *cpet_hal(), nullptr);
            }
        }
    }

    cpet_imu_shake_tick(now_ms);
    cpet_set_imu_fast(program_store.running() || s_ai_imu_fast_pin);

    if (program_store.running()) {
        if (const cpet_config_t* cfg_pm = config_store_global()) {
            program_store.set_ai_perm_mode(cfg_pm->ai_perm_mode);
        }
        static char running_id[24];
        snprintf(running_id, sizeof(running_id), "%s", program_store.running_app());
        bool still = program_store.tick(*cpet_hal());
        if (!still) {
            cpet_set_imu_fast(s_ai_imu_fast_pin);
            app_scheduler_stop_fg(&s_sched);
            s_ui_pages_model.fg_skill_id[0] = '\0';
            portENTER_CRITICAL(&s_stage_mux);
            stage_reset_locked(false, nullptr);
            portEXIT_CRITICAL(&s_stage_mux);
            ESP_LOGI(TAG, "AI 程序结束：%s reason=%s insns=%u elapsed=%ums",
                     running_id,
                     ProgramStore::stop_reason_name(program_store.last_stop_reason()),
                     (unsigned)program_store.last_insns(),
                     (unsigned)program_store.last_elapsed_ms());
        }
    }

    if ((s_time_last_nvs_save_ms == 0u && time(nullptr) > 1700000000) ||
        (s_time_last_nvs_save_ms != 0u && (now_ms - s_time_last_nvs_save_ms) >= 600000u)) {
        time_t now_s = time(nullptr);
        if (now_s > 1700000000) {
            cpet_time_save_nvs((int64_t)now_s);
            s_time_last_nvs_save_ms = now_ms ? now_ms : 1u;
        }
    }

    /* MIG(ML-0301)：主动性 —— **每个主循环周期都要跑**。 */
    {
        HardwareHal* h = cpet_hal();
        proactive_runtime_input_t in;
        memset(&in, 0, sizeof(in));
        in.now_ms = now_ms;
        in.local_minute = cpet_local_minute(now_ms);
        in.battery_pct = h ? h->sensor_read(SensorId::BATTERY) : 100;
        in.charging = (h && (h->charging_status() & 0x03)) ? 1 : 0;
        s_proactive_charging = in.charging;
        const int ps = presence_tick(&s_presence, now_ms);
        in.user_present    = (uint8_t)(ps & 1);
        in.in_conversation = (uint8_t)((ps >> 1) & 1);
        in.idle_ms         = presence_idle_ms(&s_presence, now_ms);

        /* v0.17.0：若用户回到设备前且白日梦准备好了主动搭话话题，立即投递 */
        if (in.user_present && !in.in_conversation) {
            char dd_topic[128] = {0};
            if (daydream_pop_proactive_topic(&s_daydream, dd_topic, sizeof(dd_topic))) {
                initiative_req_t req;
                memset(&req, 0, sizeof(req));
                req.system_type = "chat";
                req.action  = PRO_ACT_REACH_OUT;
                req.trigger = PRO_TRIG_IDLE;
                strncpy(req.message, dd_topic, sizeof(req.message) - 1);
                (void)proactive_mailbox_post(&s_mailbox, &req, now_ms);
            }
        }

        const int32_t steps = h ? h->sensor_read(SensorId::STEPS) : 0;
        const int32_t batt  = in.battery_pct;
        if (s_pro_last_steps >= 0) {
            const int32_t ds = steps - s_pro_last_steps;
            const int32_t db = batt - s_pro_last_batt;
            const int32_t as = ds < 0 ? -ds : ds;
            const int32_t ab = db < 0 ? -db : db;
            in.sensor_delta = as > ab ? as : ab;
        }
        s_pro_last_steps = steps;
        s_pro_last_batt = batt;

        in.audio_level = (int32_t)s_audio_pipe.last.rms;
        in.audio_baseline = (int32_t)s_audio_pipe.last.baseline;
        in.baseline_ready = audio_pipeline_baseline_ready(&s_audio_pipe) ? 1 : 0;

        proactive_decision_t dec;
        proactive_runtime_tick(&s_proactive, &in, &dec);
    }

    /* 气压计楼层持续喂数（每 1s 读取真实 DPS368 气压 -> 更新当前楼层与 loc_share） */
    if (!s_pico_prog_active &&
        !usb_msc_is_active() &&
        (s_baro_last_poll_ms == 0u || (now_ms - s_baro_last_poll_ms) >= 1000u)) {
        s_baro_last_poll_ms = now_ms ? now_ms : 1u;
        HardwareHal* hb = cpet_hal();
        const float p_hpa = hb ? ((float)hb->sensor_read(SensorId::PRESSURE) / 100.0f) : 0.0f;
        if (baro_floor_pressure_valid(p_hpa)) {
            if (s_baro_floor.calibrated) {
                const int8_t fl = baro_floor_update(&s_baro_floor, p_hpa);
                if (loc_share_is_initialized() && fl != loc_share_get_floor()) {
                    loc_share_set_floor(fl);
                    s_radar_cache_dirty = true;
                }
            } else {
                s_baro_floor.last_p_hpa = p_hpa;
            }
        }
    }

    /* 寻伴雷达：非 OFF 模式下每 2s 从 PICO 拉取一次 GNSS 快照并喂给 loc_share（不因 !ui_busy 饿死） */
    if (loc_share_is_initialized() &&
        !s_pico_prog_active &&
        !usb_msc_is_active() &&
        loc_share_get_privacy_mode() != LOC_PRIVACY_OFF &&
        (s_radar_last_gnss_ms == 0u || (now_ms - s_radar_last_gnss_ms) >= 2000u)) {
        s_radar_last_gnss_ms = now_ms ? now_ms : 1u;
        hspi_gnss_packet_t pkt = {};
        if (hspi_master_read_gnss(&pkt) == ESP_OK) {
            loc_share_update_gnss_diag(pkt.fix, pkt.sats, pkt.nmea_lines,
                                       pkt.gga_lines, pkt.flags, pkt.age_sec);
            const bool fix_valid = (pkt.fix > 0u) && ((pkt.flags & HSPI_GNSS_FLAG_FRESH_FIX) != 0u);
            const double lat = (double)pkt.lat_e7 / 1e7;
            const double lon = (double)pkt.lon_e7 / 1e7;
            (void)loc_share_update_gnss_fix(fix_valid, lat, lon, pkt.sats, 0.0f);
            if (fix_valid && baro_floor_pressure_valid(s_baro_floor.last_p_hpa)) {
                campus_match_t cm = {};
                campus_map_match(true, lat, lon, &cm);
                const bool was_cal = s_baro_floor.calibrated;
                baro_floor_auto_anchor_outdoor(&s_baro_floor, s_baro_floor.last_p_hpa,
                                               fix_valid, false, &cm, now_ms);
                if (s_baro_floor.calibrated) {
                    const int8_t fl = baro_floor_update(&s_baro_floor, s_baro_floor.last_p_hpa);
                    loc_share_set_floor(fl);
                    if (!was_cal ||
                        (fabsf(s_baro_floor.p0_hpa - s_baro_last_saved_p0) >= 0.3f &&
                         (s_baro_last_nvs_save_ms == 0u || (now_ms - s_baro_last_nvs_save_ms) >= 300000u))) {
                        nvs_save_baro_p0(s_baro_floor.p0_hpa);
                        s_baro_last_nvs_save_ms = now_ms ? now_ms : 1u;
                    }
                }
            }
            s_radar_last_sats = pkt.sats;
            s_radar_cache_dirty = true;
        }
    }
}

/** 触摸轮询（与按键同频，20ms）—— 状态跳变时会派发 TOUCH 事件给 io_engine */
extern "C" void cpet_app_poll_touch(void) {
    cpet_hal_poll_touch();
}
