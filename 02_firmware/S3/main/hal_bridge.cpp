/**
 * @file hal_bridge.cpp
 * @brief C HAL → C++ `HardwareHal` 桥接层（ESP-IDF 版）
 *
 * 背景：
 *   · `cpet_app` 的业务层（io_engine / sandbox_vm）只认 C++ 抽象接口
 *     `HardwareHal`（见 `hardware_hal.h`）—— 这是 **AI 沙箱的唯一能力面**。
 *   · 本工程的硬件层 `hal_s3.c` 是 C 接口（便于 P4 复用）。
 *   ⇒ 本文件把两者接起来：**C 实现 → C++ 虚函数**。
 *
 * 🔴 AI 编程界线（不可逾越）：
 *   `system_action(DEEP_SLEEP)` 是 AI **可调用**的动作 ⇒ 它**最多到 L3**（断网省电），
 *   **绝不能到 L4 关机**。L4 只在 `power_mgr_off()`，不在本接口上。
 *   配合 PMIC 层 `REG22H[1]=0`（关掉 TG28 默认开启的长按关机）双重保障。
 */

#include "hardware_hal.h"
#include "ui_core.h"
#include "life_system.h"
#include "io_engine.h"
#include "audio_stream.h"
#include "audio_output.h"       /* MIG(ML-0241): mp3_control 的真实实现 */
#include "media_store.h"        /* MIG(ML-0190): 媒体库（AI 下载落盘的能力面） */
#include "media_path.h"         /* MIG(ML-0294): 相对路径 → (类型, 文件名) */
#include "music_playlist.h"     /* v0.9.2: mp3 next/prev 的顺序切换（纯逻辑，宿主可测） */
#include "meme_render.h"        /* MIG(ML-0294): 表情/梗图的检索→解码→贴图 */
#include "expression.h"          /* v0.10.48: 情绪->灯色 / 情绪->表情包桶（规格真源）*/
#include "meme_fetch.h"          /* v0.8.70: trend 选择器 -> 索引里的文件名 */
#include "url_policy.h"          /* v0.8.71: 出站 URL 策略（AI 自编程的网络边界）*/
#include "net_policy_config.h"   /* v0.8.72: 卡上的出站白名单 */
#include "net_policy_apply.h"
#include "trend_manifest.h"        /* v0.8.74: 热梗清单（URL 的来源）*/
#include "card_config_reload.h"     /* v0.8.75: 两份卡上配置的统一载入/重载 */
#include "resource_arbiter.h"    /* MIG(ML-0299): 硬件占用探测（充电） */
#include "presence.h"           /* MIG(ML-0302): 触摸/按键 -> 在场状态 */
#include "media_downloader.h"   /* MIG(ML-0190): 下载编排 */
#include "dl_source.h"          /* v0.10.7: "用哪个 URL"的决定（T73 守着）*/
#include "sensor_read.h"        /* v0.10.8: 传感器映射表（T74 守着）*/
#include "timer_slots.h"        /* v0.10.9: 定时器槽位（T75 守着）*/
#include "trend_hint.h"         /* v0.10.13: trend 选择器切分（T76 守着）*/   /* MIG(ML-0190): 下载编排 */

extern "C" void cpet_stage_notify_text(const char* text);
extern "C" void cpet_stage_notify_face(uint8_t face_idx);
extern "C" void cpet_stage_notify_cv_text(uint8_t slot, const char* text);
extern "C" void cpet_stage_notify_cv_val(uint8_t slot, int32_t val);
extern "C" void cpet_stage_notify_cv_color(uint8_t slot, uint32_t rgb);

extern "C" {
#include "hal_s3.h"
#include "hspi_master.h"
#include "cst820.h"
#include "sd_card.h"
#include "amoled_co5300.h"     /* MIG(ML-0268): UI 推屏（带行距的位图） */
#include "ui_lvgl_port.h"      /* LVGL 8.4 触摸注入接口 */
#include "app_key_gesture.h" /* MIG(ML-0275): 按键手势归类（纯逻辑） */
#include "app_touch_gesture.h" /* MIG(ML-0282): 触摸手势归类（纯逻辑） */
#ifdef ESP_PLATFORM
#include "esp_attr.h"   /* v0.9.1: EXT_RAM_BSS_ATTR (static object -> PSRAM) */
#define CPET_EXT_BSS EXT_RAM_BSS_ATTR
#else
#define CPET_EXT_BSS
#endif
#include "esp_heap_caps.h"  /* 画布必须放 PSRAM（402 KB 放不进内部 SRAM） */
#include "esp_timer.h"
#include <stdio.h>
#include <string.h>
}

/* MIG(ML-0302)：在场状态（实现在 cpet_app_glue.cpp）。
 * 触摸轮询在本文件（main 侧），而业务层在 cpet_app —— 依赖方向是 main → cpet_app，
 * 所以由这里去调，而不是把触摸逻辑塞进业务层。 */
extern "C" presence_t* cpet_presence(void);

/** 毫秒时钟（统一入口，便于 P4 替换）*/
static inline uint32_t hal_now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

/* 业务层单例（由 cpet_app 提供）*/
extern UICore       ui_engine;
extern LifeSystem   cyber_pet;
extern IoRuleEngine io_engine;

/* 陀螺仪/加速度缓存（由 PICO 经 HSPI 事件更新；单位 milli-dps / milli-g）*/
extern "C" volatile int32_t g_gyro[3];
extern "C" volatile int32_t g_accel[3];

/* ══════════════════════════════════════════════════════════════════════════
 * MIG(ML-0268)：UI 画布 + 推屏
 *
 * 为什么画布必须放 PSRAM：410×502×2 B ≈ **402 KB**。S3 内部 SRAM 共 512 KB，
 * 还要分给 WiFi/BT 协议栈、FreeRTOS 任务栈、各驱动缓冲 —— 放内部会直接
 * 分配失败（或把别的分配挤死）。本模块自带 8 MB PSRAM，用它才是正解。
 *
 * 推屏策略：`UICore::tick()` 只把**脏区**交给我们（见 ui_core.cpp），
 * 这里用 `amoled_draw_bitmap_strided()` 逐行送 —— 脏区是画布的子矩形，
 * 行距是画布宽 410 而不是矩形宽，连续读会斜切。
 * ══════════════════════════════════════════════════════════════════════════ */
static uint16_t* s_ui_canvas = nullptr;

/* ══════════════════════════════════════════════════════════════════════════
 * MIG(ML-0294)：`show_meme` 的**按路径取字节**（v0.8.35/36 记下的最后一条阻塞）
 *
 * 缺口很具体：`media_store_read(type, name, ...)` 要的是**类型 + 文件名**，
 * 而 `meme_library` 的索引里存的是**相对路径**（"media/image/001_cheer.bmp"）。
 * 拆解本身是**纯字符串逻辑**，已抽到 `media_path.[ch]` 并在 T31 里断言
 * （含目录穿越、未知目录、空文件名等拒绝规则）—— 这里只把它接到真实读取上。
 *
 * ⚠️ 像素缓冲是**静态**的：200x200 的数组若放任务栈会直接把主循环栈撑爆。
 * ══════════════════════════════════════════════════════════════════════════ */
static CPET_EXT_BSS uint16_t s_meme_px[UICore::UI_IMG_BUF_PX];

/* ══════════════════════════════════════════════════════════════════════════
 * MIG(v0.8.60)：JPEG 的**中间平面缓冲**（PSRAM）
 *
 * 🔴 为什么 BMP 不需要而 JPEG 需要：BMP 是逐行的，可以"按目标尺寸直接取样"；
 *    JPEG 的熵编码是**块间差分**的（DC 预测跨块累加），要拿到任意一个像素
 *    都必须从扫描头顺序解到那里 ⇒ 各分量平面必须**先整张解出来**，
 *    之后才能按目标尺寸取样。见 `meme_render.h` 里 `jpeg_scratch` 的说明。
 *
 * ⚠️ 大小取 256 KB 的依据（如实记账）：
 *    · 展示上限 200x200（`UI_IMG_MAX_W/H`）
 *    · 4:2:0 需要约 1.5 字节/像素 ⇒ 200*200*1.5 = 60000 字节
 *    · 4:4:4（三个分量各占满）需要 3 字节/像素 ⇒ 120000 字节
 *    ⇒ 256 KB 对两种采样都**留了一倍余量**。
 *    放 PSRAM（与画布同一策略）—— 内部 SRAM 放不下。
 *
 * ⚠️ **不分配也照样能用**：`jpeg_scratch = nullptr` 时 JPEG 候选会被
 *    明确跳过，BMP 通路不受影响。所以这里的失败是**降级**而不是崩溃。
 * ══════════════════════════════════════════════════════════════════════════ */
static uint8_t* s_meme_jpeg_scratch = nullptr;
static const size_t MEME_JPEG_SCRATCH_BYTES = 256 * 1024;

static void hal_meme_ensure_jpeg_scratch(void) {
    if (s_meme_jpeg_scratch) return;                  /* 幂等 */
    s_meme_jpeg_scratch = (uint8_t*)heap_caps_malloc(MEME_JPEG_SCRATCH_BYTES,
                                                     MALLOC_CAP_SPIRAM);
    if (!s_meme_jpeg_scratch) {
        /* 不致命：只是解不了 JPEG。之所以要打印，是因为"表情不显示"
         * 与"分配失败"之间没有别的线索。 */
        printf("[Meme] JPEG 中间缓冲分配失败（%u 字节）：JPEG 素材将被跳过\n",
               (unsigned)MEME_JPEG_SCRATCH_BYTES);
    }
}


/** `meme_render` 的取字节回调：相对路径 → `media_store_read()`。
 *  用普通函数而非捕获 lambda —— `meme_provider_fn` 是**裸函数指针**。 */
static int hal_meme_provider(const char* path, meme_blob_t* out, void* user) {
    (void)user;
    if (!path || !out) return 0;
    if (sd_card_is_via_msc() || !sd_card_mounted()) return 0;
    if (!media_store_ready()) return 0;

    media_path_t p;
    if (!media_path_parse(path, &p)) {
        printf("[Meme] 拒绝：索引路径非法 `%s`\n", path);
        return 0;
    }
    /* 同步读（与 media_fetch 同一笔账）。缓冲静态，不占栈。 */
    static EXT_RAM_BSS_ATTR uint8_t s_file_buf[24 * 1024];
    const int32_t n = media_store_read(p.type, p.name, s_file_buf, sizeof(s_file_buf));
    if (n <= 0) return 0;                 /* 素材不存在 / 读取失败 */
    out->data = s_file_buf;
    out->len = (size_t)n;
    return 1;
}

/**
 * 装配 UI 画布并接入屏。**必须在 amoled_init_sequence() 之后调用**。
 * 失败不阻塞启动：UI 画布拿不到时其余功能（规则/沙盒/音频/网络）照常，
 * 只是"AI 的 text/face/page 看不见"—— 并且这里会明确打印原因，
 * 而不是像从前那样静默停在日志上。
 */
extern "C" void hal_ui_begin(void) {
    /* LVGL 8.4 已在 cpet_app_begin() 中经 ui_lvgl_port_init() 分配 PSRAM 条带缓冲并接管推屏；
     * 此处不再分配旧 402KB 锯齿 Canvas 或注册 hal_ui_flush，避免抢屏与双份内存开销。 */
    s_ui_canvas = nullptr;
    if (amoled_ready()) {
        printf("[UI] ✅ 已移交 LVGL 8.4 接管 CO5300 屏（旧锯齿 Canvas 已停用）\n");
    } else {
        printf("[UI] ⚠️ 屏未就绪：LVGL 推屏暂跳过\n");
    }
}

/* ══════════════════════════════════════════════════════════════════════════
 * C++ HAL 实现
 * ══════════════════════════════════════════════════════════════════════════ */
/* ══════════════════════════════════════════════════════════════════════════
 * v0.8.75: the card's two config files, loaded as ONE unit and reloadable
 *
 * net.json (outbound allowlist) and trends.json (trending manifest) both lived
 * on the card since v0.8.72/74 but were read exactly once, on the first download
 * after boot, so changing them needed a restart -- and nobody reads the docs to
 * learn that.
 *
 * The decision logic is in card_config_reload (pure, asserted case by case in
 * T50). This part only reads bytes and prints something actionable.
 *
 * Why the two loaders are merged into one: they are premises for each other,
 * because the manifest's URLs are filtered against the allowlist. Loading them
 * separately leaves a window where the allowlist has been replaced and the
 * manifest has not -- and that window is precisely the privilege path this
 * design exists to close, where the allowlist tightened while the manifest kept
 * its now invalid authorisation. card_cfg_apply guarantees the order internally.
 *
 * These are free functions outside S3HalIdf so the RELOAD entry point can be a
 * free function too. A HardwareHal virtual would drag config reloading into the
 * capability surface, and "reload the config every five seconds" is not a thing
 * the pet should be able to program. The HAL is a global singleton, so at file
 * scope there is still exactly one state.
 * ══════════════════════════════════════════════════════════════════════════ */
static CPET_EXT_BSS card_cfg_state_t  s_card_cfg;
static net_policy_view_t s_card_cfg_view;

static void card_cfg_print(const card_cfg_state_t* c, card_cfg_result_t r) {
    switch (r) {
    case CARD_CFG_APPLIED:
        printf("[Cfg] applied: allowlist %d host(s)%s, trends %d item(s)\n",
               c->net.host_count,
               c->net.enabled ? " (enforce on)" : " (enforce off)",
               c->trends.count);
        break;
    case CARD_CFG_KEPT_OLD_NET:
        printf("[Cfg] net.json is broken -> KEEPING the previous allowlist "
               "(the boundary does not weaken)\n");
        break;
    case CARD_CFG_KEPT_OLD_TRENDS:
        printf("[Cfg] trends.json is broken -> KEEPING the previous manifest\n");
        break;
    case CARD_CFG_ABSENT_FIRST:
        printf("[Cfg] no net.json / trends.json on the card "
               "(unconfigured: structural checks only)\n");
        break;
    case CARD_CFG_NOTHING_PRESENT:
        printf("[Cfg] both configs are GONE (deleted?) -> keeping the previous ones\n");
        break;
    }
    /* Every dropped entry is reported: "configured but did not take effect"
     * happens here more than anywhere else. */
    for (int i = 0; i < c->net.rejects_recorded; ++i) {
        printf("[Cfg]    net dropped \"%s\" (reason %u)\n",
               c->net.rejects[i].text, (unsigned)c->net.rejects[i].reason);
    }
    for (int i = 0; i < c->trends.rejects_recorded; ++i) {
        printf("[Cfg]    trends dropped \"%s\" (reason %u)\n",
               c->trends.rejects[i].path, (unsigned)c->trends.rejects[i].reason);
    }
}

static void card_cfg_load_into(card_cfg_state_t* st, net_policy_view_t* view, int force) {
    if (st->loaded && !force) return;

    /* Two separate static buffers. An earlier version read both files into one
     * buffer and then held two overlapping pointers into it, so the second read
     * clobbered the first. Separate buffers make that impossible rather than
     * merely unlikely. */
    static EXT_RAM_BSS_ATTR uint8_t net_buf[4096];
    static EXT_RAM_BSS_ATTR uint8_t trends_buf[8192];

    card_cfg_input_t in;
    memset(&in, 0, sizeof(in));
    in.net_len = -1;
    in.trends_len = -1;

    const int32_t nn = media_store_read(MEDIA_TYPE_TEXT, "net.json", net_buf, sizeof(net_buf));
    if (nn > 0) { in.net_text = (const char*)net_buf; in.net_len = (int)nn; }

    const int32_t tn = media_store_read(MEDIA_TYPE_TEXT, "trends.json", trends_buf, sizeof(trends_buf));
    if (tn > 0) { in.trends_text = (const char*)trends_buf; in.trends_len = (int)tn; }

    const card_cfg_result_t r = card_cfg_apply(st, &in);
    /* Rebuild the flattened view on EVERY load: net_policy_view_fill points into
     * net.hosts, and assigning net wholesale moves that storage. Keeping the old
     * pointers would read the previous allowlist. */
    (void)net_policy_view_fill(&st->net, view);
    card_cfg_print(st, r);
}
extern "C" void cpet_on_touch_gesture(int ev_code, int tx, int ty, int gesture_code);
extern "C" void cpet_on_touch_gesture_dir(int ev_code, int tx, int ty, int gesture_code, int swipe_dir);
extern "C" bool cpet_app_is_locked(void);
static volatile bool s_led_disabled = false;

extern "C" void cpet_hal_set_led_disabled(bool disabled) {
    s_led_disabled = disabled;
    if (disabled) {
        /* 立即灭灯（连发 3 次防单帧丢失，避免常亮残留） */
        for (int i = 0; i < 3; ++i) {
            hspi_write_io_json("{\"do\":\"led_set\",\"rgb\":0}");
            if (i < 2) vTaskDelay(pdMS_TO_TICKS(15));
        }
    }
}

extern "C" bool cpet_hal_is_led_disabled(void) {
    return s_led_disabled;
}

class S3HalIdf : public HardwareHal {
public:
    /* ── 灯 / 蜂鸣（经 HSPI 转发给 PICO 的 WS2812 / 或本地震动）── */
    void led_set(uint32_t rgb) override {
        if (s_led_disabled) return;
        char j[64];
        snprintf(j, sizeof(j), "{\"do\":\"led_set\",\"rgb\":%lu}", (unsigned long)rgb);
        hspi_write_io_json(j);
    }
    void led_flash(uint32_t rgb, uint16_t count, uint16_t period_ms) override {
        if (s_led_disabled) return;
        char j[96];
        snprintf(j, sizeof(j),
                 "{\"do\":\"led_flash\",\"rgb\":%lu,\"count\":%u,\"period_ms\":%u}",
                 (unsigned long)rgb, count, period_ms);
        hspi_write_io_json(j);
    }
    void led_pulse(uint32_t rgb, uint16_t duration_ms) override {
        if (s_led_disabled) return;
        char j[96];
        snprintf(j, sizeof(j),
                 "{\"do\":\"led_pulse\",\"rgb\":%lu,\"duration_ms\":%u}",
                 (unsigned long)rgb, duration_ms);
        hspi_write_io_json(j);
    }

    /* ── MIG(ML-0287)：震动 ────────────────────────────────────────────────
     * ⚠️ 先说清楚一件容易搞混的事：**`beep()` 其实已经在驱动同一个马达** ——
     *    因为蜂鸣器被取消了，`beep` 就降级成了触觉反馈（`hal_vibrate`）。
     *    所以严格说"震动完全不可达"并不准确：AI 写 `beep` 会让它抖。
     *
     *    但那是**借道**，不是**表达**：
     *      · 语义错位 —— `beep(freq,dur)` 里的 `freq` 被丢弃，AI 以为在调音调；
     *      · 参数也不对 —— `beep` 的时长在语义上属于"声音"，与"抖多久"不同量纲；
     *      · 提示词里没有"震动"这个词，所以 AI **根本不会想到**可以抖
     *        （这正是"能力在、AI 不知道"的判定标准）。
     *    ⇒ 加一个诚实的动词，让意图能被直接表达。`beep` 保持原样不退场
     *    （既有产物里有它，删掉会让老程序失效）。 */
    void vibrate(uint16_t duration_ms) override {
        hal_vibrate(duration_ms ? duration_ms : 80);
    }

    void vibrate_set_level(uint8_t level) override {
        if (level > 2) level = 2;
        hal_vibrate_set_level(level);
    }

    void vibrate_pattern(uint8_t pattern, uint8_t level) override {
        if (level > 2) level = 2;
        hal_vibrate_pattern(pattern, level);
    }

    /* 蜂鸣器已取消 ⇒ 降级为**震动马达**触觉反馈（PMIC DLDO1）*/
    void beep(uint16_t freq_hz, uint16_t duration_ms) override {
        (void)freq_hz;
        vibrate(duration_ms);          /* 与 vibrate 走同一条路，避免两处各写一份 */
    }

    /* ── UI ── */
    void ui_page(UiPage page) override {
        ui_engine.set_page(page);
        if (page == UiPage::WATCH) {
            ui_engine.set_screensaver_mode(UICore::ScreensaverMode::CLOCK);
        } else if (page == UiPage::ALBUM) {
            ui_engine.set_screensaver_mode(UICore::ScreensaverMode::WALLPAPER);
        } else {
            ui_engine.set_screensaver_mode(UICore::ScreensaverMode::NONE);
        }
    }
    /* ══════════════════════════════════════════════════════════════════════
     * `ui_face` —— **情绪与表情的分工**（v0.10.48 产品规格）
     * ══════════════════════════════════════════════════════════════════════
     * 规格：①所有表情以**表情包**输出 ②情绪由**指示灯**输出
     *       ③屏幕上**不做字符化的表情**。
     *
     * 所以这一条不再"画一张脸"，而是**两件事**：
     *   · 灯：按情绪给一个固定颜色（`expression_led_rgb`）；
     *   · 屏：放一张**该情绪的表情包**（`meme_show`）。
     *
     * ⚠️ 为什么"同一种情绪不会永远是同一张图"：
     *    `meme_show` 用 `hal_now_ms()` 当种子，而表情库里同一情绪下有
     *    **多条**候选（EXCITED 就有 001_cheer / 002_love / 003_yeah），
     *    各自带 tag 与权重 ⇒ 每次调用会轮到不同的那张。
     *    **"抽象/猎奇/可爱"多套表情包就是这么来的**，不必给 `face`
     *    再加一个风格参数（那会让 AI 多一个必填项，而它大概率写不对）。
     *
     * ⚠️ 没素材时**不退回画脸**：只亮灯、屏幕留白。
     *    规格 ③ 是硬约束 —— "没有表情包"不等于"可以画一张"。
     *
     * `set_face()` 仍要调：它维护**状态与版本号**（`face_gen_`），不再触发绘制。 */
    void ui_face(Face face) override {
        static_assert((int)Face::HAPPY == 0 && (int)Face::IDLE == 5,
                      "expression 的映射表按 0..5 排序，Face 枚举改了必须同步");
        ui_engine.set_face(face);

        const uint8_t idx = (uint8_t)face;
        const uint32_t rgb = expression_led_rgb(idx);       /* 0 = 越界 */
        (void)rgb;
        if (rgb == 0) printf("[Expr] 未知情绪 %u：只记状态，不改灯/不放表情包\n", (unsigned)idx);

        const int mood = expression_mood_of(idx);
        if (mood >= 0) {
            /* AUTO（tag=0）⇒ 让池子与权重决定；`builtin_only=1` ⇒ 只用出厂自带的，
             * 免得"为了显示一个表情"去联网。 */
            int st = 0;
            meme_show(0, mood, expression_style_tags(EXPR_STYLE_AUTO), 1, &st);
            if (st != MEME_SHOW_STATUS_OK) {
                printf("[Expr] 情绪 %u 没有可用表情包（status=%d）：只亮灯，不画脸\n",
                       (unsigned)idx, st);
            }
        }
        cpet_stage_notify_face(idx);
    }
    void ui_text(const char* text) override {
        ui_engine.set_text(text);
        cpet_stage_notify_text(text);
    }
    void cv_text(uint8_t slot, const char* text) override {
        cpet_stage_notify_cv_text(slot, text);
    }
    void cv_val(uint8_t slot, int32_t val) override {
        cpet_stage_notify_cv_val(slot, val);
    }
    void cv_color(uint8_t slot, uint32_t rgb) override {
        cpet_stage_notify_cv_color(slot, rgb);
    }
    void ui_font_size(uint8_t scale) override { ui_engine.set_font_size(scale); }
    void ui_screensaver(uint8_t mode) override {
        ui_engine.set_screensaver_mode((UICore::ScreensaverMode)mode);
    }

    /* ── 音频（A2DP 经 HSPI 到 PICO）── */
    void a2dp_mute(bool on) override {
        char j[48];
        snprintf(j, sizeof(j), "{\"do\":\"a2dp_mute\",\"on\":%s}", on ? "true" : "false");
        hspi_write_io_json(j);
    }
    void a2dp_volume(uint8_t vol) override {
        audioplay::audio_out.set_volume(vol);
        char j[48];
        snprintf(j, sizeof(j), "{\"do\":\"a2dp_volume\",\"volume\":%u}", vol);
        hspi_write_io_json(j);
    }
    void mp3_control(Mp3Cmd cmd) override {
        /* MIG(ML-0241): 由占位改为真实控制。
         * 语义边界：这里**只控制播放器**（暂停/恢复/停止），
         * "播放某一首"由 REPL/媒体库指定文件（audio_out.play）。
         * 当前曲目 = 最近一次 load 的曲目，暂停/恢复即作用于它。 */
        if (sd_card_is_via_msc() || !sd_card_mounted()) {
            printf("[MP3] U盘模式或TF卡未挂载，跳过播放控制\n");
            return;
        }
        switch (cmd) {
            case Mp3Cmd::STOP:
                audioplay::audio_out.stop();
                printf("[MP3] stop\n");
                break;
            case Mp3Cmd::PAUSE:
                audioplay::audio_out.pause();
                printf("[MP3] pause\n");
                break;
            case Mp3Cmd::PLAY:
                audioplay::audio_out.resume();
                printf("[MP3] play/resume\n");
                break;
            case Mp3Cmd::NEXT:
            case Mp3Cmd::PREV: {
                /* v0.9.2: 真正接上列表切换。
                 *
                 * 原来这里是 `printf("列表切换待接")` 然后什么都不做 ——
                 * 而 `next`/`prev` **写在提示词里**（`MP3_NAMES`），
                 * 所以 AI 调用 `mp3 {do:"next"}` 会收到成功、设备毫无反应。
                 * 这与本项目记过的"能力存在但没人调"是**镜像**形状：
                 * 能力**被承诺了**、入口**通了**、实现**是空的**。
                 *
                 * 顺序切换的**判据**抽在 `music_playlist.cpp`（宿主可测，
                 * 含空列表 / 只有一首 / 当前曲目不在列表 / 首尾回绕），
                 * 这里只负责取列表、拼路径、调播放器 —— 薄到没有分支可错。
                 *
                 * ⚠️ 路径必须经 `media_store_dir` 拼，**不要自己拼**：
                 *    v0.8.94 的真缺陷就是写入侧与查找侧的目录不一致。
                 */
                const int dir = (cmd == Mp3Cmd::NEXT) ? +1 : -1;
                /* 16 首 × 64 字节：与 REPL 的 MEDIA 列表同一形状与上限。
                 * static ⇒ 不占任务栈（本项目已有"大对象放栈上会爆栈"的教训）。 */
                static char names[16 * 64];
                const uint32_t n = media_store_list(MEDIA_TYPE_MUSIC, names, 16, 64);
                if (n == 0) {
                    printf("[MP3] %s：媒体库里没有音乐\n", dir > 0 ? "next" : "prev");
                    break;
                }
                const int pick = music_playlist_step(names, n, 64,
                                                    audioplay::audio_out.current(), dir);
                if (pick < 0) {
                    printf("[MP3] %s：列表里没有可播的曲目\n", dir > 0 ? "next" : "prev");
                    break;
                }
                char mdir[160];
                if (!media_store_dir(MEDIA_TYPE_MUSIC, mdir, sizeof(mdir))) {
                    printf("[MP3] %s：媒体库未就绪\n", dir > 0 ? "next" : "prev");
                    break;
                }
                char path[224];
                if (snprintf(path, sizeof(path), "%s/%s", mdir, names + (size_t)pick * 64)
                    >= (int)sizeof(path)) {
                    printf("[MP3] %s：路径过长\n", dir > 0 ? "next" : "prev");
                    break;
                }
                const audioplay::Err e = audioplay::audio_out.play(path);
                printf("[MP3] %s -> %s（%s）\n", dir > 0 ? "next" : "prev",
                       names + (size_t)pick * 64, audioplay::err_name(e));
                break;
            }
            default:
                break;
        }
    }

    /* ── 背光 ── */
    void backlight(uint8_t level) override { hal_backlight(level); }

    /* ── 定时器（由 main 的主循环轮询到期）── */
    void timer_set(const char* name, uint32_t seconds) override {
        uint32_t flags = 0;
        const timer_slot_status_t st =
            timer_set_slot(&timers_, name, seconds, hal_now_ms(), &flags);
        if (st == TIMER_SLOT_FULL) {
            /* ⚠️ HAL 接口是 void，**改不了** ⇒ 至少**说出来**。
             * 原实现从这里直接返回，AI 以为设好了，而定时器**根本不存在**。 */
            printf("[Timer] ⚠️ 槽位已满（%d 个）—— '%s' %lus **未排入**\n",
                   TIMER_SLOT_COUNT, name ? name : "", (unsigned long)seconds);
            return;
        }
        if (flags & TIMER_NAME_TRUNCATED) {
            printf("[Timer] ⚠️ 名字超长被截断（上限 %d 字节）—— 前缀相同的名字会互相混淆\n",
                   TIMER_NAME_CAP - 1);
        }
        printf("[Timer] set '%s' %lus\n", name ? name : "", (unsigned long)seconds);
    }

    /* 🔴 AI 可调用的系统动作 —— **最多到 L3，绝不到 L4** */
    void system_action(SystemAction a) override {
        if (a == SystemAction::DEEP_SLEEP) {
            printf("[SYS] deep_sleep => L3 深度待机（屏睡眠，PICO 保持连接）\n");
            hal_system_action_deep_sleep();
        }
    }

    /* ── 只读传感器/输入 ──
     *
     * 🔴 v0.10.8：映射表已抽到 `sensor_read.[ch]`，由 **T74（36 项）** 守着。
     *
     * 抽出的判据：**可判定但不可观测**。原来的 19 行 `switch` 写错了
     * 不会崩、不会报错 —— 只是触摸坐标对调、某一路忘了 ×100
     * （阈值规则**永远不触发**）、或新增枚举忘了加 case（落 0，
     * 而 **0 是合法读数**）。而它喂的是规则引擎的 `sensor_threshold` 触发器，
     * 于是用户看到的是"**这条规则莫名其妙不生效**"。
     *
     * ⚠️ 这里只做**打包**（把全局量装进 `sensor_readings_t`）。
     *    这样映射本身是纯函数，测试才能给每一路**互不相同**的值 ——
     *    否则任何接错都看不出来（"用常量填充"的老错误）。
     *
     * 🔴 **下面这组 static_assert 是必需的，不是装饰。**
     *    `(sensor_read_id_t)id` 这个 cast **只有在两边枚举顺序一致时才成立**，
     *    而一致性**没有任何东西在守** —— `hardware_hal.h` 的 `SensorId` 注释里
     *    自己写着"以下为追加项，必须排在末尾，保持既有编号不变"，
     *    说明**有人会去动它**。一旦有人把新项插在中间（编译器不拦），
     *    映射就会**整体错位**：温度读到气压、触摸读到陀螺仪 ——
     *    而且**不报任何错**。这是本项目最怕的失败形态。
     *    ⇒ 把"顺序一致"变成**编译期**约束。 */
    static_assert((int)SensorId::TEMPERATURE == (int)SENSOR_READ_TEMPERATURE, "SensorId 顺序漂移");
    static_assert((int)SensorId::PRESSURE    == (int)SENSOR_READ_PRESSURE,    "SensorId 顺序漂移");
    static_assert((int)SensorId::HUMIDITY    == (int)SENSOR_READ_HUMIDITY,    "SensorId 顺序漂移");
    static_assert((int)SensorId::IMU_SHAKE   == (int)SENSOR_READ_IMU_SHAKE,   "SensorId 顺序漂移");
    static_assert((int)SensorId::BATTERY     == (int)SENSOR_READ_BATTERY,     "SensorId 顺序漂移");
    static_assert((int)SensorId::STEPS       == (int)SENSOR_READ_STEPS,       "SensorId 顺序漂移");
    static_assert((int)SensorId::GYRO_X      == (int)SENSOR_READ_GYRO_X,      "SensorId 顺序漂移");
    static_assert((int)SensorId::GYRO_Y      == (int)SENSOR_READ_GYRO_Y,      "SensorId 顺序漂移");
    static_assert((int)SensorId::GYRO_Z      == (int)SENSOR_READ_GYRO_Z,      "SensorId 顺序漂移");
    static_assert((int)SensorId::ACCEL_X     == (int)SENSOR_READ_ACCEL_X,     "SensorId 顺序漂移");
    static_assert((int)SensorId::ACCEL_Y     == (int)SENSOR_READ_ACCEL_Y,     "SensorId 顺序漂移");
    static_assert((int)SensorId::ACCEL_Z     == (int)SENSOR_READ_ACCEL_Z,     "SensorId 顺序漂移");
    static_assert((int)SensorId::TOUCH_X     == (int)SENSOR_READ_TOUCH_X,     "SensorId 顺序漂移");
    static_assert((int)SensorId::TOUCH_Y     == (int)SENSOR_READ_TOUCH_Y,     "SensorId 顺序漂移");
    static_assert((int)SensorId::TOUCH_DOWN  == (int)SENSOR_READ_TOUCH_DOWN,  "SensorId 顺序漂移");
    /* InputSrc：KEY1..KEY4 = 0..3、TOUCH = 4（`input_read_value` 按这个编号取）。 */
    static_assert((int)InputSrc::KEY1 == 0, "InputSrc 顺序漂移");
    static_assert((int)InputSrc::KEY4 == 3, "InputSrc 顺序漂移");
    static_assert((int)InputSrc::TOUCH == 4, "InputSrc 顺序漂移");
    int32_t sensor_read(SensorId id) override {
        const EnvironmentalSense& s = cyber_pet.sense();
        sensor_readings_t r;
        r.temperature  = s.temperature;
        r.pressure_hpa = s.pressure_hPa;
        r.humidity     = s.humidity;
        r.shaking      = s.shaking ? 1 : 0;
        r.battery_pct  = s.battery_pct;
        r.steps        = s.steps;
        r.gyro[0] = g_gyro[0];  r.gyro[1] = g_gyro[1];  r.gyro[2] = g_gyro[2];
        r.accel[0] = g_accel[0]; r.accel[1] = g_accel[1]; r.accel[2] = g_accel[2];
        r.touch_x = s_tp_x;
        r.touch_y = s_tp_y;
        r.touch_down = s_tp_down ? 1 : 0;
        return sensor_read_value((sensor_read_id_t)id, &r);
    }

    int32_t input_read(InputSrc src) override {
        if (src >= InputSrc::KEY1 && src <= InputSrc::KEY4) {
            const int32_t keys[4] = {
                hal_input_read(0), hal_input_read(1),
                hal_input_read(2), hal_input_read(3)
            };
            return input_read_value((int)src, keys, s_tp_down ? 1 : 0);
        }
        return input_read_value((int)src, nullptr, s_tp_down ? 1 : 0);
    }

    /* 充电状态：v29 读 PMIC IRQ 寄存器（v27 的 TP4056 开漏已废）
     * bit0=充电中 bit1=已充满 —— 语义与旧版保持兼容 */
    uint8_t charging_status() override { return hal_charging_status(); }

    void notify(uint32_t event_id) override {
        printf("[Notify] event=%u (生命系统按自己规则解释)\n", (unsigned)event_id);
    }

    /* ══════════════════════════════════════════════════════════════════════
     * 媒体获取（MIG(ML-0190)）—— AI 产物触达网络的**唯一**动词。
     *
     * 边界设计（为什么这里几乎不写逻辑）：
     *   目录 / 扩展名白名单 / 单文件上限 / 剩余空间 / 原子落盘 / 路径穿越防护
     *   全部由 media_downloader + media_store + media_download_core **强制**；
     *   本方法只做三件事：① 前置条件检查 ② 类型校验 ③ 调用下载。
     *   ⇒ 即使 AI 生成恶意 URL/文件名，落盘位置与合法性都不由它决定。
     *
     * ⚠️ 已知限制（诚实标注）：当前是**同步阻塞**实现，会占用调用线程数秒到
     *   数十秒（取决于文件大小与网速）。若由沙箱程序在 cpet_main 任务
     *   （栈 8 KB，同时跑生命系统心跳）里调用，会造成可感知卡顿。
     *   正解 = 下载任务 + 状态查询（异步化），登记为 ML-0190b。
     *   在异步化之前，**建议只从 REPL 或专用低优先任务调用**。
     * ══════════════════════════════════════════════════════════════════════ */

  /* ══════════════════════════════════════════════════════════════════════
   * MIG(ML-0294)：`show_meme` 的设备侧实现 —— 把索引、解码、贴图真正接起来。
   *
   * 为什么现在能写了：v0.8.35/36 记下的两条阻塞都已闭合 ——
   *   ① 画布实例：`UICore` 本来就是 `ui_render_t` 的持有者（上一轮我看漏了），
   *      并在 v0.8.36 补上了 `set_image()`（图片层，跨状态变化存活）；
   *   ② 按路径取字节：`media_path_parse()` + `media_store_read()`（本文件上面）。
   *
   * 为什么走 `meme_render` 而不自己解码贴图：那层的接缝（坏一张换下一张、
   * 两种"全失败"区分、按目标尺寸解码）已在 T29 端到端断言过。这里只用它。
   *
   * ⚠️ 素材文件目前**尚未随固件发布**，所以真机上会走 `all_unreadable`
   *    （明确报"取不到字节"），而**不是**假装成功——这是诚实的失败。
   *
   * ✅ v0.8.62 起**这句话已经过期**：卡上已有 17 张内置表情 JPEG
   *    （`30_sdcard/media/image/`），所以真机上这条路走的是 **JPEG 解码**。
   *    我把它留着而不是删掉，因为它记录的正是"能力齐了、素材没到"那一段，
   *    而那一段持续了很多轮 —— 删掉会让后来者以为素材问题从未存在过。
   *
   * 仍然会失败的情形，且**每一种都如实报告**：
   *    · 卡不在 / 文件被删    -> `all_unreadable`（部署缺口：查卡）
   *    · 文件坏 / 缓冲不够    -> `all_undecodable`（部署缺口：查文件/内存）
   *    · 该情绪+标签下没有图  -> `no_candidate`（**内容**缺口：补素材）
   *    前两种在 `sandbox_vm` 里映射为 `FAULT_NO_PROVIDER`，第三种为 `FAULT_NO_MATCH`。
   * ══════════════════════════════════════════════════════════════════════ */
  int meme_show(int mode, int mood, uint16_t tag_mask, int builtin_only,
                int* out_status) override {
    /* 🔴 `hardware_hal.h` 的 `MEME_SHOW_STATUS_*` 与 `meme_render.h` 的
     *    `meme_show_status_t` **取值必须一一对应**。HAL 不依赖表情库的枚举
     *    （见那里接口处的说明），所以两者的对应关系只能在这里钉住 ——
     *    而这里两个头文件都可见，于是"悄悄漂开"是**编译错误**而不是运行时的错报。 */
    static_assert((int)MEME_SHOW_STATUS_OK                  == (int)MEME_SHOW_OK, "");
    static_assert((int)MEME_SHOW_STATUS_ERR_NO_CANDIDATE    == (int)MEME_SHOW_ERR_NO_CANDIDATE, "");
    static_assert((int)MEME_SHOW_STATUS_ERR_NO_PROVIDER     == (int)MEME_SHOW_ERR_NO_PROVIDER, "");
    static_assert((int)MEME_SHOW_STATUS_ERR_ALL_UNREADABLE  == (int)MEME_SHOW_ERR_ALL_UNREADABLE, "");
    static_assert((int)MEME_SHOW_STATUS_ERR_ALL_UNDECODABLE == (int)MEME_SHOW_ERR_ALL_UNDECODABLE, "");
    static_assert((int)MEME_SHOW_STATUS_ERR_NO_CANVAS       == (int)MEME_SHOW_ERR_NO_CANVAS, "");

    /* 每个失败分支都必须**写清原因**，否则调用方只能靠默认值猜。
     * 用一个小 lambda 把"报告原因"与"返回失败"绑在一起，
     * 免得将来有人加了一条 return 0 却忘了写 out_status。 */
    auto fail = [&](int why) -> int {
      if (out_status) *out_status = why;
      return 0;
    };

    if (mode != 0) {
      /* 模式 0 = 按情绪；其余模式**预留给以后**（见 OP_SHOW_MEME）。
       * 明确拒绝而不是当成 0 —— 免得"不认识的模式"被静默当成默认行为。
       * 这是**请求本身不成立**：既不是内容缺口也不是部署缺口，
       * 按"现在给不了"归到 no_match（内容侧），与 VM 里的越界情绪同一处理。 */
      printf("[Meme] 拒绝：未知 mode=%d\n", mode);
      return fail(MEME_SHOW_STATUS_ERR_NO_CANDIDATE);
    }
    if (!s_ui_canvas) {            /* hal_ui_begin() 未成功（无 PSRAM 等） */
      printf("[Meme] 拒绝：UI 画布未就绪\n");
      return fail(MEME_SHOW_STATUS_ERR_NO_CANVAS);
    }
    ui_render_t* r = ui_engine.renderer_ptr();
    if (!r) { printf("[Meme] 拒绝：渲染器为空\n"); return fail(MEME_SHOW_STATUS_ERR_NO_CANVAS); }

    meme_show_req_t req;
    memset(&req, 0, sizeof(req));
    req.mood = (meme_mood_t)mood;
    req.want_tags = tag_mask;
    req.builtin_only = builtin_only;
    /* 毫秒时钟当种子：既让"同 seed 同结果"在设备侧成立，
     * 又让不同时刻能换到不同的图（不会永远发同一张）。 */
    req.seed = hal_now_ms();
    req.provider = hal_meme_provider;
    req.user = nullptr;
    req.scratch = s_meme_px;
    req.scratch_pixels = sizeof(s_meme_px) / sizeof(s_meme_px[0]);
    req.max_w = UICore::UI_IMG_MAX_W;
    req.max_h = UICore::UI_IMG_MAX_H;
    req.transparent = UI_TRANSPARENT_NONE;
    /* v0.8.60：JPEG 的中间平面缓冲。拿不到就留 nullptr ——
     * `meme_render` 会明确跳过 JPEG 候选，BMP 照常。 */
    hal_meme_ensure_jpeg_scratch();
    req.jpeg_scratch = s_meme_jpeg_scratch;
    req.jpeg_scratch_bytes = s_meme_jpeg_scratch ? MEME_JPEG_SCRATCH_BYTES : 0;

    meme_show_result_t res;
    const meme_show_status_t st = meme_render_show(r, &req, &res);
    if (st != MEME_SHOW_OK) {
      printf("[Meme] 未显示：%s（试了 %d 张，跳过 %d）\n",
             meme_show_status_name(st), res.attempts, res.skipped);
      /* 🔴 v0.8.63：把**细分原因**如实传出去，而不是只回一个 0。
       *    调用方（沙盒）要靠它区分"内容缺口"与"部署缺口" ——
       *    见 `sandbox_vm.h` 里两个 fault 的说明。 */
      return fail((int)st);
    }

    /* 🔴 必须把结果**交给 UICore 的图片层**，而不是留在画布上。
     *    `meme_render_show()` 画在画布上，而 UICore 在**状态一变**
     *    （set_text/set_face/set_page）就重画 ⇒ 直接留在画布上的图
     *    会在下一次任何状态变化时被抹掉（用户看到"表情闪一下就没了"）。
     *    `set_image()` 把像素复制进图片层，之后每帧重新合成。 */
    if (!ui_engine.set_image(req.scratch, res.placed_w, res.placed_h,
                             UICore::UI_IMG_CENTER, UICore::UI_IMG_CENTER)) {
      printf("[Meme] 已解码但图片层拒绝（%dx%d 超上限？）\n",
             res.placed_w, res.placed_h);
      /* 解出来了却放不上去：这是**画布/配置**问题，不是内容缺失。 */
      return fail(MEME_SHOW_STATUS_ERR_NO_CANVAS);
    }
    printf("[Meme] 显示 %s（%dx%d，跳过 %d）\n",
           res.shown ? res.shown->id : "?", res.placed_w, res.placed_h, res.skipped);
    return 1;
  }
/* ── 🔴 v0.8.70：把"下载一个热梗"接到索引上 ─────────────────────────────
 *
 * 到 v0.8.69 为止这条链路**每一段都在**，而**中间缺一根线**：
 *   `download` 动词 → `media_fetch` → `media_downloader` → 卡
 *   `meme_render`  → `provider(entry->file)` → 卡
 * 而索引里那几条热梗条目（`media/image/100_trend1.jpg`，`builtin = 0`）
 * **规定了文件名**，却**没有任何代码**要求下载落到那个名字上 ——
 * 全仓库搜 `trend_hot` 只能搜到索引表自己。
 *
 * ⇒ 后果：AI 得**自己猜出 `100_trend1.jpg` 这个内部编号**才可能让它显示出来，
 *    而提示词里没有、也不该有这个约定。
 *    结果是**下载能成功、图却永远显示不出来，且没有任何地方报错**。
 *
 * ✅ 现在 `name_hint` 支持一种**选择器**形式：
 *
 *      `trend:<情绪>[:<标签>]`      例如 `trend:excited:funny`
 *
 * 命中时路径**从索引取**（`meme_fetch_resolve`），所以 AI 只需要说
 * "我要 excited 情绪下的热梗"，不必知道卡上叫什么名字。
 * 不以此前缀开头时**行为完全不变**（仍是普通文件名建议），
 * 所以老 blob 与内置素材的用法都不受影响。
 *
 * ⚠️ 只解析 `builtin = 0` 的条目：内置素材被网络内容覆盖是**不可逆**的。
 * ⚠️ 选择器写对了但解析不出（该情绪下没有可下载条目 / 名字拼错）时，
 *    **明确拒绝并打印可用名字**，而不是退化成"用这个名字当文件名" ——
 *    后者会往卡上写一个索引不认识的文件，成为**永远显示不出来的垃圾**。 */
/* ── 🔴 v0.8.72：卡上的出站白名单 ────────────────────────────────────────
 *
 * 位置：`media/text/net.json`（**用已有的文本类型**，所以不需要新的目录机制；
 * 这也让用户能用与文本素材同一套办法把它拷上卡）。
 *
 * 形态：`{ "enforce": true, "allow_hosts": ["cdn.images.io"] }`
 *
 * ⚠️ 为什么放在 `media/text/` 而不是 `settings/`：
 *    `media_store` 的路径是由 `media_type_t` 决定的（`kDir[]`），
 *    加一个新目录意味着**动那条被 static_assert 守着的一致性约束**。
 *    而配置文本本质上就是一份文本素材 —— 借它是**最小改动**。
 *
 * 🔴 **读失败 = 不启用**（保持 v0.8.71 的行为），**绝不放宽**。
 *    没有配置文件时策略仍然是"结构校验 + 拒内网/IP/明文" ——
 *    也就是**默认就有一层边界**，白名单只是把它收紧。 */


static bool resolve_trend_hint(const char* hint, char* out, size_t cap) {
  if (!hint || strncmp(hint, "trend:", 6) != 0) return false;

  /* 切出情绪与可选标签：`trend:excited` / `trend:excited:funny` */
  char mood_name[32] = {0};
  char tag_name[64] = {0};
  /* 🔴 v0.10.13：**切分**已抽到 `trend_hint`（T76，39 项）。
   * 抽出的判据是"可判定但不可观测"—— 原来它把三种完全不同的失败
   * 混成同一个 `false`：语法不对 / 名字不认识 / 索引里没条目，
   * 而**该改的东西完全不同**。现在前两种有自己的码。
   * ⚠️ 标签超长时**必须知道被截断**：截断后的串可能**恰好**是另一个合法标签名，
   *    不报就会**静默下错类别的图**（T76 §5 专门钉这一条）。 */
  trend_hint_t th;
  const trend_hint_status_t hs = trend_hint_parse(hint, &th);
  if (hs == TREND_HINT_NO_PREFIX) return false;
  if (hs != TREND_HINT_OK) {
    printf("[Media] trend 选择器语法错误：%s（\"%s\"）\n", trend_hint_status_name(hs), hint);
    return false;
  }
  snprintf(mood_name, sizeof(mood_name), "%s", th.mood);
  if (th.has_tag) snprintf(tag_name, sizeof(tag_name), "%s", th.tag);
  if (th.tag_truncated) {
    /* ⚠️ 不静默：截断后的标签可能**恰好**是另一个合法名字。
     *    这里选择**拒绝**（而不是拿截断后的名字去查）——
     *    因为"下错类别的图"比"这条选择器不生效"糟得多。 */
    printf("[Media] trend 选择器的标签过长被截断 -> **拒绝**"
           "（截断后的名字可能恰好是另一个标签，会静默下错类别的图）\n");
    return false;
  }

  const int mood = meme_mood_from_name(mood_name);
  if (mood < 0) {
    printf("[Media] trend 选择器的情绪未知：\"%s\"\n", mood_name);
    return false;
  }
  uint16_t tags = 0;
  if (tag_name[0]) {
    tags = meme_tag_from_name(tag_name);
    if (tags == 0) {
      printf("[Media] trend 选择器的标签未知：\"%s\"\n", tag_name);
      return false;
    }
  }

  /* 种子：让同一个选择器**可复现**。用情绪号即可 —— 这里不需要随机性，
   * 需要的是"同一句话下到同一张"，否则同一规则每次下不同的图会越存越多。 */
  const meme_entry_t* e = nullptr;
  const meme_fetch_status_t st =
      meme_fetch_resolve((meme_mood_t)mood, tags, (uint32_t)mood, out, cap, &e);
  if (st != MEME_FETCH_OK) {
    printf("[Media] trend 选择器 \"%s\" 解析失败：%s（该情绪下没有可下载的热梗？）\n",
           hint, meme_fetch_status_name(st));
    return false;
  }
  printf("[Media] trend 选择器 \"%s\" -> %s（条目 %s）\n",
         hint, out, (e && e->id) ? e->id : "?");
  return true;
}

/* ── 🔴 v0.8.74：热梗清单（`media/text/trends.json`）────────────────────
 *
 * v0.8.73 做完了"清单值不值得信"的全部判据（`trend_manifest`），
 * 本段把它**接上通路**：下载前先查清单，清单里有的路径就用**清单给的 URL**。
 *
 * 为什么这一步很重要 —— 它改变的是**URL 的来源**：
 *   接之前：URL 由 AI 现编。它不知道最近有什么梗，只能猜；
 *           而猜出来的东西**我们无法审计**。
 *   接之后：URL 来自一份**可以被审阅、被更新、被限制**的数据。
 *           AI 仍然可以给 URL（选择器以外的老用法不变），
 *           但热梗这条路上，**URL 不再由它决定**。
 *
 * ⚠️ 清单与白名单是**两层不同的东西**，都需要：
 *   · 清单管"哪个文件从哪个 URL 下"（数据层的收敛）；
 *   · `net.json` 管"允许对哪些主机说话"（网络层的边界）。
 *   清单里的 URL 在**解析时**就过了一次 `url_policy`（v0.8.73），
 *   下载时还会再过一次（这一段的策略检查）。
 *   所以如果用户开了 `enforce` 却忘了把图床加进 `net.json`，
 *   清单条目会被**下载时的策略**挡掉 —— 这是**有意的**：
 *   白名单是用户的最终否决权，任何来源都不该绕过它。
 *
 * 🔴 **清单缺失或坏掉 = 退回老行为，而不是拒绝下载。**
 *    理由：清单是**增强**（让来源可控），不是**前提**。
 *    把它变成硬前提会让"没网时下不了清单"顺带把整条下载能力废掉。
 *    而"清单坏了"这件事**会打印出来**，所以不会被静默忽略。 */

  bool media_fetch(const char* url, uint8_t type, const char* name_hint) override {
        if (sd_card_is_via_msc() || !sd_card_mounted()) {
            printf("[Media] 拒绝：U盘模式或 TF 卡未挂载\n");
            return false;
        }
        /* ── ① 先解出**要下到哪**（`trend:` 选择器 -> 索引里的路径）──
         *
         * ⚠️ 顺序很重要：解析必须在**策略检查之前**，因为 v0.8.74 之后
         *    URL 可能**不是调用方给的那个**（清单会覆盖它）。
         *    先查策略会把一个**即将被丢弃的** URL 当成错误报出来，
         *    于是"清单里明明有正确的 URL"却因为 AI 编的那条不合法而整个失败。 */
        if (type >= MEDIA_TYPE_COUNT) {
            printf("[Media] 拒绝：类型非法（%u）\n", (unsigned)type);
            return false;
        }
        if (!url) url = "";

        const char* nm = (name_hint && name_hint[0]) ? name_hint : "fetch";
        char resolved[96];
        const bool is_trend = resolve_trend_hint(name_hint, resolved, sizeof(resolved));
        if (is_trend) nm = resolved;

        /* ── ② 🔴 v0.10.7：**决定用哪个 URL 的逻辑已抽到 `dl_source`** ──────
         *
         * 原来是就地写在这段里的（清单覆盖调用方 + 缺失退回调用方）。
         * 抽出去的理由不是"它太长"，而是它**可判定但不可观测**：
         * 写错了不会崩、不会报错，只会下错东西或放行本不该放的 URL ——
         * 而本函数在 **main 侧，宿主编不到 ⇒ 从来没有断言**。
         *
         * 现在 `dl_source_resolve()` 由 **T73（36 项）** 守着，
         * 且已做 perturbation：清单不覆盖 ⇒ 红 8；清单缺失就拒绝 ⇒ 红 9；
         * 超长 URL 静默截断 ⇒ 红 4；不标记遮蔽 ⇒ 红 1。
         *
         * ⚠️ 清单查找仍留在**这里**（`trend_manifest_lookup` 需要已载入的配置），
         *    查好之后作为参数传进去 —— 这样 `dl_source` **不依赖**文件系统，
         *    才能纯逻辑测试。 */
        card_cfg_load_into(&s_card_cfg, &s_card_cfg_view, 0);
        const char* from_manifest = nullptr;
        if (is_trend) {
            from_manifest = trend_manifest_lookup(&s_card_cfg.trends, nm);
            if (!from_manifest || !from_manifest[0]) {
                from_manifest = nullptr;
                if (s_card_cfg.trends.count > 0)
                    printf("[Trend] 清单里没有 %s -> 用调用方给的 URL\n", nm);
            }
        }

        dl_source_t src;
        if (!dl_source_resolve(url, name_hint, from_manifest, &src)) {
            printf("[Media] 拒绝：没有可用的 URL（调用方没给，清单也没有）\n");
            return false;
        }
        const char* use_url = src.url;
        nm = src.name;
        /* ⚠️ 分歧要打印：它可能意味着清单过期，也可能意味着**有人在试着让它去别处**。
         *    两种都值得看见。 */
        if (src.caller_url_would_be_shadowed) {
            printf("[Trend] ⚠️ 调用方给的 URL 与清单不同，**以清单为准**\n");
            printf("[Trend]    调用方: %s\n", url);
            printf("[Trend]    清单  : %s\n", from_manifest ? from_manifest : "(?)");
        }
        (void)is_trend;

        /* ── ③ 出站 URL 策略（v0.8.71）─────────────────────────────────
         *
         * 这是本设备**唯一**由 AI 完全控制的出站口：URL 由 AI 生成，
         * 一路经 sandbox -> 这里 -> PICO -> `esp_http_client` -> **用户的网络**。
         * 在 v0.8.70 之前这条路上**没有任何一处校验**（全仓库搜不到），
         * 于是：AI 可以把 `mem_rd` 读到的内容拼进 URL 外发；
         * 可以拿宠物当内网探测器（`http://192.168.1.1/`）；
         * 也可以走明文 `http://` 让内容在中途被改。
         *
         * ⚠️ 这与"AI 能不能自己写程序"**不冲突**：沙盒给的是**能力面**，
         *    "能对哪里说话"是**边界**。一个连宿主网络边界都不设的自编程
         *    系统，等于把用户的网络当成了自己的。
         *
         * ⚠️ 拒绝时**打印具体原因**（`url_policy_status_name`）——
         *    "不是 https"与"是内网地址"要让人做的改动完全不同。
         *
         * ⚠️ 这一段对**清单来的 URL 同样生效**（`use_url` 而不是 `url`）：
         *    白名单是**用户的最终否决权**，任何来源都不该绕过它。
         *    用户开了 `enforce` 却忘了把图床加进去 -> 这里挡住，这是有意的。 */
        /* ⚠️ 这里原有一句 `if (!use_url || !use_url[0]) return false;`。
         *    v0.10.7 起它**不可达**：`dl_source_resolve()` 返回 1 就保证
         *    `src.url` 非空（那条不变量由 T73 守着）。
         *    留着它不会出错，但会让人以为"解析成功也可能没有 URL" ——
         *    所以删掉，并把**为什么可以删**写在这里。 */
        {
            char host[URL_POLICY_MAX_HOST + 1];
            const url_policy_status_t ur = url_policy_check(
                use_url, s_card_cfg_view.ptrs, s_card_cfg_view.count, host, sizeof(host));
            if (ur != URL_OK) {
                printf("[Media] ❌ URL 被策略拒绝：%s（%s）\n",
                       url_policy_status_name(ur), use_url);
                return false;
            }
            printf("[Media] URL 通过策略：主机 %s\n", host);
        }

        if (!media_store_ready()) {
            printf("[Media] 拒绝：媒体库未就绪（TF 卡未挂载？）\n");
            return false;
        }

        printf("[Media] AI 请求下载：type=%s name=%s url=%s%s\n",
               media_type_name((media_type_t)type), nm, use_url,
               (use_url != url) ? "（来自清单）" : "");

        media_dl_result_t r;
        bool ok = media_download(use_url, (media_type_t)type, 0, nm, 0, 20000, &r);
        if (ok) {
            printf("[Media] ✅ 已落卡：%s（%u B / %u 块）\n",
                   r.path, (unsigned)r.bytes, (unsigned)r.chunks);
        } else {
            printf("[Media] ❌ 失败：%s（累计 %u B，HTTP %d）\n",
                   r.err, (unsigned)r.bytes, r.http_status);
        }
        return ok;
    }

    /* ── HID（BLE，经 PICO）── */
    void hid_mouse_move(int16_t dx, int16_t dy) override {
        char j[64];
        snprintf(j, sizeof(j), "{\"do\":\"mouse_move\",\"dx\":%d,\"dy\":%d}", dx, dy);
        hspi_write_hid_json(j);
    }
    void hid_mouse_click(uint8_t button) override {
        char j[48];
        snprintf(j, sizeof(j), "{\"do\":\"mouse_click\",\"button\":%u}", button);
        hspi_write_hid_json(j);
    }
    void hid_keyboard(uint8_t keycode, uint8_t press) override {
        char j[64];
        snprintf(j, sizeof(j), "{\"do\":\"keyboard\",\"keycode\":%u,\"press\":%u}",
                 keycode, press);
        hspi_write_hid_json(j);
    }

    /* 低电量滞回阈值（百分比）。见 poll_system_events 的说明。 */
    static constexpr int32_t kLowBatTriggerPct = 20;
    static constexpr int32_t kLowBatRearmPct   = 25;

    /* 系统事件状态（MIG(ML-0277)） */
    bool    sys_boot_fired_  = false;
    uint8_t sys_chg_last_    = 0;      /* 0xFF 之外都可；首次会因 chg != 0 而派发 */
    bool    sys_lowbat_armed_ = true;

    /* ── 主循环调用：定时器到期 + **系统事件**派发 ──
     *
     * MIG(ML-0277)：`system_event` 触发器此前**从来没有任何地方派发** ——
     * 而 `io_engine` 有 `SYS_EVENT_NAMES` 表、提示词也列着
     * `boot/sleep/wake/charge_start/charge_stop/low_battery`。
     * 于是 `when.type="system_event"` 的规则**永远是死的**，
     * 且不报任何错（与 key_press 在 v0.8.9 之前一模一样）。
     *
     * 这些事件**天生是边沿**（充上电、电量掉下去），所以放在这里轮询最自然：
     * 记录上一状态，只在**跳变**时派发。 */
    void poll(uint32_t now_ms) {
        /* v0.10.9：到期判定交给模块（**有符号差值**，回绕安全）。
         * ⚠️ 一次可能到期多个：逐个派发，且**先消费再派发**（模块已消费），
         *    所以不会因为派发过程里又调了 timer_set 而重复触发。 */
        char fired[TIMER_SLOT_COUNT][TIMER_NAME_CAP];
        const int n = timer_take_expired(&timers_, now_ms, fired, TIMER_SLOT_COUNT);
        for (int i = 0; i < n && i < TIMER_SLOT_COUNT; ++i) {
            printf("[Timer] fire '%s'\n", fired[i]);
            IoRuleEngine::Event ev;
            ev.type = IoRuleEngine::TriggerType::TIMER;
            io_engine.dispatch(ev);
        }
        poll_system_events(now_ms);
        poll_sensor_thresholds(now_ms);
    }

    /* 传感器阈值求值（MIG(ML-0278)）。
     * 节奏取 500ms：阈值判据是"温度/气压/电量"这类**慢变量**，500ms 足够及时，
     * 又不会把主循环的时间花在无意义的重复读数上。边沿语义本身就保证了
     * "条件持续成立时只触发一次"，所以这里不需要再叠一层节流。 */
    void poll_sensor_thresholds(uint32_t now_ms) {
        static constexpr uint32_t kPeriodMs = 500;
        if (now_ms - sensor_eval_ms_ < kPeriodMs) return;
        sensor_eval_ms_ = now_ms;

        /* 要看的传感器：与 io_engine 的 SENSOR_NAMES 里"适合做阈值"的那些对应。
         * 陀螺仪/加速度刻意**不在**这里 —— 它们是高频量，真正的用法是 DSL 里
         * 循环采样（`sensor(gyro_x)`），而不是"超过某值"的一次性判据。 */
        static const SensorId kWatched[] = {
            SensorId::TEMPERATURE, SensorId::PRESSURE, SensorId::HUMIDITY,
            SensorId::IMU_SHAKE,   SensorId::BATTERY,  SensorId::STEPS,
            SensorId::TOUCH_DOWN,
        };
        io_engine.evaluate_sensors(kWatched,
                                   (int)(sizeof(kWatched) / sizeof(kWatched[0])));
    }

    uint32_t sensor_eval_ms_ = 0;

    /* 系统事件：boot 一次 + 充电开始/结束 + 低电量 */
    void poll_system_events(uint32_t now_ms) {
        /* ① boot：**首个 poll** 时派发一次。
         *    放在这里而不是 cpet_app_begin()，是为了让"开机自启的程序已经点火"
         *    与"boot 规则触发"有确定的先后 —— 启动流程里规则集是后装的，
         *    若在 cpet_app_begin 里派发，boot 规则很可能还没装载。 */
        if (!sys_boot_fired_) {
            sys_boot_fired_ = true;
            dispatch_system_event(IoRuleEngine::SYS_EV_BOOT);
        }

        /* ② 充电状态跳变 */
        const uint8_t chg = hal_charging_status();
        if (chg != sys_chg_last_) {
            sys_chg_last_ = chg;
            /* 🔴 MIG(ML-0277) 实测事故：这里原来写的是字面量
             *   `(chg & 1) ? 3 : 4`，注释标着"3=charge_start"。
             *   而引擎的 `SYS_EVENT_NAMES` 顺序是
             *   boot/sleep/wake/charge_start/charge_stop/low_battery
             *   ⇒ 3 其实是 `wake`，4 才是 `charge_start`。
             *   现象：**插上电触发的是 wake 规则**，拔电触发 charge_start ——
             *   不报错，只是规则响在错误的事件上。
             *   现在引用枚举，编号只在一处定义。 */
            dispatch_system_event((chg & 0x01u) ? IoRuleEngine::SYS_EV_CHARGE_START
                                                : IoRuleEngine::SYS_EV_CHARGE_STOP);
        }

        /* ③ 低电量：带**滞回**，否则电量在阈值附近抖动会反复触发。
         *    低于 20% 触发一次，回到 25% 以上才重新武装。 */
        const int32_t batt = sensor_read(SensorId::BATTERY);
        if (batt > 0) {
            if (!sys_lowbat_armed_ && batt >= kLowBatRearmPct) {
                sys_lowbat_armed_ = true;
            } else if (sys_lowbat_armed_ && batt <= kLowBatTriggerPct) {
                sys_lowbat_armed_ = false;          /* 已报过，等回到 25% 再武装 */
                dispatch_system_event(IoRuleEngine::SYS_EV_LOW_BATTERY);
            }
        } else {
            /* 读不到电量（没接电池/传感器未就绪）时保持武装，
             * 免得因为一次读失败就永久不再报低电量。 */
            sys_lowbat_armed_ = true;
        }
    }

    void dispatch_system_event(int code) {
        IoRuleEngine::Event ev;
        ev.type  = IoRuleEngine::TriggerType::SYSTEM_EVENT;
        ev.value = code;                 /* 与 io_engine 的 SYS_EVENT_NAMES 编号一致（1 基）*/
        io_engine.dispatch(ev);
    }

    /* ── 触摸轮询（主循环 20ms 调）────────────────────────────────────────
     * 把 CST820 的状态刷进缓存，并在**状态跳变**时向 io_engine 派发事件，
     * 使 DSL 规则能响应触摸（`trigger: touch`）。
     * ⚠️ 只在跳变时派发 —— 否则按住不放会每 20ms 触发一次规则。*/
    void poll_touch() {
        if (!cst820_present()) return;

        cst820_point_t pts[1];
        uint8_t n = 0;
        cst820_event_t ev = cst820_read(pts, 1, &n);

        switch (ev) {
            case CST820_EV_DOWN:
                if (n == 0 || pts[0].x >= UI_W || pts[0].y >= UI_H) {
                    if (s_tp_down) {
                        s_tp_down = false;
                        ui_lvgl_port_feed_touch(false,
                                                 (int16_t)map_touch_coord(s_tp_x, UI_W),
                                                 (int16_t)map_touch_coord(s_tp_y, UI_H));
                        touch_feed(2 /*UP*/, (uint16_t)s_tp_x, (uint16_t)s_tp_y);
                    }
                    break;
                }
                s_tp_down = true;
                /* MIG(ML-0302)：触摸 -> 在场状态。此前 `user_present` 是常量。 */
                if (presence_t* pr = cpet_presence()) {
                    presence_note_touch(pr, hal_now_ms(), 1);
                }
                s_tp_x = pts[0].x;
                s_tp_y = pts[0].y;
                ui_lvgl_port_feed_touch(true,
                                         (int16_t)map_touch_coord(s_tp_x, UI_W),
                                         (int16_t)map_touch_coord(s_tp_y, UI_H));
                printf("[Touch] DOWN (%u,%u) p=%u\n",
                       pts[0].x, pts[0].y, pts[0].pressure);
                touch_feed(1 /*DOWN*/, pts[0].x, pts[0].y);
                break;
            case CST820_EV_MOVE:
                if (n == 0 || pts[0].x >= UI_W || pts[0].y >= UI_H) {
                    break;
                }
                s_tp_x = pts[0].x;
                s_tp_y = pts[0].y;
                ui_lvgl_port_feed_touch(true,
                                         (int16_t)map_touch_coord(s_tp_x, UI_W),
                                         (int16_t)map_touch_coord(s_tp_y, UI_H));
                touch_feed(3 /*MOVE*/, pts[0].x, pts[0].y);   /* 只更新坐标，不派发 */
                break;
            case CST820_EV_UP:
                s_tp_down = false;
                /* MIG(ML-0302)：触摸 -> 在场状态。此前 `user_present` 是常量。 */
                if (presence_t* pr = cpet_presence()) {
                    presence_note_touch(pr, hal_now_ms(), 0);
                }
                ui_lvgl_port_feed_touch(false,
                                         (int16_t)map_touch_coord(s_tp_x, UI_W),
                                         (int16_t)map_touch_coord(s_tp_y, UI_H));
                printf("[Touch] UP\n");
                /* MIG(ML-0282)：抬起时才定案 tap / swipe。 */
                touch_feed(2 /*UP*/, (uint16_t)s_tp_x, (uint16_t)s_tp_y);
                break;
            default:
                break;
        }
    }

    /* ── MIG(ML-0282)：触摸手势归类 ────────────────────────────────────────
     * 实测缺口：原来派发的是**不带任何字段**的事件（`e.key`/`e.value` 都是 0），
     * 而 `match()` 里 `r.key == 0 || r.key == ev.key` 比的是**规则自己**
     * 有没有限定 —— 所以 `gesture:"swipe"` / `region:3` 的规则
     * **永远不触发**（死规则），且不报任何错。
     *
     * ⚠️ 我最初把后果猜反了（以为"任何触摸都会触发所有手势规则"）。
     *    真实方向是"死规则"而非"误报" —— 已由宿主用例钉住（见 test_touch_gesture.cpp）。
     *
     * 现在由 `app_touch_gesture`（纯逻辑、45 项宿主用例）算出**手势码与区域**，
     * 两个字段都填上，规则才真的能按手势/区域筛。
     * 手势码与 `io_engine` 的 `GESTURE_NAMES` 编号由契约测试钉住。 */
    void touch_feed(int ev_code, uint16_t x, uint16_t y) {
        if (!tp_tm_ready_) { tp_tm_ = app_touch_timing_default(); tp_tm_ready_ = true; }
        const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
        app_touch_gesture_t g = APP_TOUCH_GESTURE_ANY;
        uint8_t region = APP_TOUCH_REGION_ANY;
        if (app_touch_feed(&tp_st_, ev_code, x, y, now, &tp_tm_, &g, &region)) {
            dispatch_touch(g, region);
        }
    }

    /** 主循环周期调用：按住不放超过 long_ms ⇒ LONG_PRESS（不等抬起）。 */
    void touch_tick() {
        if (!tp_tm_ready_) { tp_tm_ = app_touch_timing_default(); tp_tm_ready_ = true; }
        const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
        app_touch_gesture_t g = APP_TOUCH_GESTURE_ANY;
        uint8_t region = APP_TOUCH_REGION_ANY;
        if (app_touch_poll(&tp_st_, now, &tp_tm_, &g, &region)) {
            dispatch_touch(g, region);
        }
    }

    static int map_touch_coord(int32_t raw, int max_px) {
        if (raw < 0) return 0;
        /* 若 CST820 报 12-bit 满量程 (>600) 则线性映射到像素；否则按 1:1 像素坐标夹紧 */
        if (raw > 600) {
            raw = (raw * max_px) / (APP_TOUCH_COORD_MAX + 1);
        }
        if (raw >= max_px) raw = max_px - 1;
        return (int)raw;
    }

    void dispatch_touch(app_touch_gesture_t g, uint8_t region) {
        const int px = map_touch_coord(s_tp_x, UI_W);
        const int py = map_touch_coord(s_tp_y, UI_H);
        const app_touch_swipe_dir_t dir = (g == APP_TOUCH_GESTURE_SWIPE)
                                              ? app_touch_swipe_dir(&tp_st_)
                                              : TOUCH_SWIPE_NONE;
        const bool locked_before = cpet_app_is_locked();
        cpet_on_touch_gesture_dir(0, px, py, (int)g, (int)dir);
        if (locked_before) {
            /* 锁屏态拦截桌面规则引擎，防误触发 AI 规则 */
            return;
        }
        IoRuleEngine::Event e;
        e.type  = IoRuleEngine::TriggerType::TOUCH;
        e.key   = region;                  /* 区域：1..4（0=任意，仅内部用） */
        e.value = (int32_t)g;              /* 手势码，与 GESTURE_NAMES 对齐 */
        printf("[Touch] gesture=%s dir=%s (%d,%d) region=%u\n",
               app_touch_gesture_name(g), app_touch_swipe_dir_name(dir), px, py, (unsigned)region);
        io_engine.dispatch(e);
    }

private:
    /* v0.10.9：定时器状态改用 `timer_slots`（T75，43 项）。
     * 原来的 `PendingTimer { char name[24]; ... } timers_[8]` 自带了三条静默失败：
     *   ① 槽位满时 `timer_set` **静默丢弃**（返回 void，第 9 个请求消失）；
     *   ② 名字超长**静默截断**（前缀相同的长名字会变成同一个）；
     *   ③ 🔴 到期判定用**绝对比较** `now >= deadline` —— 32 位毫秒回绕时
     *      （约 49.7 天）会**变假**，定时器卡住直到时钟绕过一整圈。
     * 现在三条都由模块处理并被断言；`timer_set` 仍是 void（HAL 接口不变），
     * 但**槽位满会打日志**，不再无声无息。 */
    timer_table_t timers_;

    /* 触摸缓存 */
    int32_t s_tp_x = 0;
    int32_t s_tp_y = 0;
    bool    s_tp_down = false;

    /* MIG(ML-0282)：手势归类状态（纯逻辑，见 app_touch_gesture.h） */
    app_touch_state_t  tp_st_ = {};
    app_touch_timing_t tp_tm_ = {};
    bool               tp_tm_ready_ = false;
};

/* v0.8.75: the reload entry the REPL calls through a registered hook.
 *
 * It lives OUTSIDE the class. My first attempt put it inside the class body,
 * where `extern "C"` is not allowed, and the compiler replied "expected
 * unqualified-id before string constant" -- about the least obvious way to say
 * "you are inside a class". A free function is also the right shape: it needs
 * no instance state beyond the file-static config above.
 *
 * Reload is deliberately not a HardwareHal virtual, which keeps it out of the
 * capability surface: reloading config is an operations action, not something
 * the pet should be able to program. See the hook comment in serial_repl.cpp. */
extern "C" void cpet_card_cfg_reload(void) {
    if (sd_card_is_via_msc() || !sd_card_mounted()) return;
    card_cfg_load_into(&s_card_cfg, &s_card_cfg_view, 1);
}

/* ══════════════════════════════════════════════════════════════════════════
 * 全局单例（供 main.c 通过 C 接口访问）
 * ══════════════════════════════════════════════════════════════════════════ */
static S3HalIdf s_hal;

extern "C" HardwareHal* cpet_hal(void) { return &s_hal; }

/* ══════════════════════════════════════════════════════════════════════════
 * MIG(ML-0278)：`sensor_threshold` 现在**真的会被求值**（v0.8.13）
 *
 * v0.8.12 定位到这个触发器从未被派发，并刻意没做，理由是不能照抄系统事件：
 * 系统事件是**边沿**，传感器阈值是**水平** —— 若每轮读数都派发，条件成立期间
 * 会每秒触发十几次。正确的边沿语义现在由 `IoRuleEngine::evaluate_sensors()`
 * 实现（每条规则 1 位"上轮是否为真"）。
 *
 * 这里只负责**按节奏调用**它，并给出要看的传感器列表。
 * ══════════════════════════════════════════════════════════════════════════ */
/* ══════════════════════════════════════════════════════════════════════════
 * MIG(ML-0299)：把**真实的充电状态**接进资源仲裁器 + 沙盒
 *
 * 缺口实测：`HardwareHal::charging_status()` 在整个工程里**零调用者** ——
 * 于是"用 USB 主机模式就不能充电"这条保护在真机上是**瞎的**：
 * 仲裁器只知道"没人申请过充电"，不知道"现在正在充电"。
 *
 * 为什么需要**进程级**的仲裁器（`cpet_arbiter()`）：
 *   · 沙盒执行 `download` / `show_meme` / `app_invoke` 时都要过它；
 *   · 探针必须与沙盒用的是**同一个**仲裁器，否则探测结果落不到判定上。
 *   在此之前仲裁器**只存在于宿主用例里** —— 也就是说设备侧根本没有仲裁器，
 *   "资源准入"在真机上一直是无处可依的。这个访问器把它补上。
 * ══════════════════════════════════════════════════════════════════════════ */
static resource_arbiter_t s_arbiter;

/** 只读探测：把"硬件正占着"翻译成仲裁器能懂的事实。
 *  目前只有充电需要它 —— 其余资源（卡/音频/USB 主机）都是**软件显式申请**的。 */
static int hw_probe(resource_id_t r, void* user) {
  HardwareHal* hal = (HardwareHal*)user;
  if (!hal) return 0;
  if (r != RES_CHARGING) return 0;
  const uint8_t st = hal->charging_status();
  /* bit0 = 充电中，bit1 = 已充满 —— 两者都算"充电资源正被硬件占着"：
   * 充满之后仍然插着线，此时开 USB 主机同样会让状态变化，用户预期是"保持充满"。 */
  return (st & 0x03) ? 1 : 0;
}

/** 进程级仲裁器（设备侧唯一一份）。 */
extern "C" resource_arbiter_t* cpet_arbiter(void) {
  return &s_arbiter;
}

/** 装上真实充电探测。**在 cpet_hal_init 之后调用**（那时才有真实引脚/PMIC 状态）。 */
extern "C" void cpet_arbiter_begin(void) {
  resource_arbiter_init(&s_arbiter);
  resource_arbiter_set_probe(&s_arbiter, hw_probe, (void*)&s_hal);
  printf("[Res] 资源仲裁器就绪；充电状态由硬件探测提供\n");
}
extern "C" void cpet_hal_poll(uint32_t now_ms) { s_hal.poll(now_ms); }
/** 触摸轮询（主循环调；内部会按需向 io_engine 派发 TOUCH 事件）*/
extern "C" void cpet_hal_poll_touch(void) {
    s_hal.poll_touch();
    /* MIG(ML-0282)：长按要在**抬起之前**就有反应 —— 单独推一下超时路径。
     * （tap/swipe 在抬起时定案，那条路径已在 poll_touch 内处理。） */
    s_hal.touch_tick();
}

/* ══════════════════════════════════════════════════════════════════════════
 * MIG(ML-0274/ML-0275)：把**真实按键跳变**接进规则引擎
 *
 * 实测缺口（ML-0274）：`hal_poll_keys()` 原来只更新按键快照并打印一句
 * "占位：接 io_engine"。于是规则引擎的 `key_press` 触发器**永远收不到事件** ——
 * AI 写的"按 KEY1 闪灯"规则在真机上**永远不会触发**，而且不报任何错。
 * 而 DSL 程序能用 `input(KEY1)` 轮询，所以在设备上表现为
 * "同一个需求，用 DSL 做有效、用规则做没反应"，用户完全无从判断。
 *
 * 实测缺口（ML-0275）：只派发 `SINGLE` 是不够的 —— 驱动层只报"按下/抬起"两个
 * 边沿，而 `long`/`double` 需要**时间信息**。提示词里列着这两种模式，
 * AI 会照着写，而它们**必然是死的**。现在由 `app_key_gesture` 按时间归类。
 * ══════════════════════════════════════════════════════════════════════════ */
static app_key_state_t s_key_st[APP_KEY_COUNT];
static app_key_timing_t s_key_tm;
static bool s_key_tm_ready = false;

extern "C" void cpet_on_key_gesture(uint8_t key_index, int gesture_code);

static void key_dispatch_gesture(uint8_t key_index, app_key_gesture_t g) {
  if (g == APP_KEY_GESTURE_NONE) return;
  if (key_index >= APP_KEY_COUNT) return;

  cpet_on_key_gesture(key_index, (int)g);

  IoRuleEngine::Event ev;
  ev.type  = IoRuleEngine::TriggerType::KEY_PRESS;
  ev.key   = (uint8_t)(key_index + 1);          /* 0~3 -> KEY1..KEY4 => 1..4 */
  switch (g) {
    case APP_KEY_GESTURE_LONG:   ev.mode = IoRuleEngine::KeyMode::LONG;   break;
    case APP_KEY_GESTURE_DOUBLE: ev.mode = IoRuleEngine::KeyMode::DOUBLE; break;
    case APP_KEY_GESTURE_SINGLE:
    default:                     ev.mode = IoRuleEngine::KeyMode::SINGLE; break;
  }
  ev.value = 1;
  io_engine.dispatch(ev);
}

static void hal_key_event_bridge(uint8_t key_index, uint8_t pressed) {
  if (key_index >= APP_KEY_COUNT) return;
  if (!s_key_tm_ready) { s_key_tm = app_key_timing_default(); s_key_tm_ready = true; }
  const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
  app_key_gesture_t g = app_key_feed(&s_key_st[key_index], pressed ? 1 : 0, now, &s_key_tm);
  key_dispatch_gesture(key_index, g);
}

/** 主循环周期调用：处理**没有后续边沿**的超时。
 * 两个用途：① 短按后双击窗口超时 ⇒ SINGLE（否则单击永远不报）
 *           ② 按住超过 long_ms 且一直不抬 ⇒ LONG（长按不放也该有反应） */
extern "C" void cpet_hal_poll_keys(void) {
  if (!s_key_tm_ready) { s_key_tm = app_key_timing_default(); s_key_tm_ready = true; }
  const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
  for (uint8_t i = 0; i < APP_KEY_COUNT; ++i) {
    app_key_gesture_t g = app_key_poll(&s_key_st[i], now, &s_key_tm);
    key_dispatch_gesture(i, g);
  }
}

extern "C" void cpet_hal_key_hook_install(void) {
  hal_set_key_event_hook(hal_key_event_bridge);
}

/* 传感器缓存（HSPI 事件更新用）*/
extern "C" volatile int32_t g_gyro[3]  = {0, 0, 0};
extern "C" volatile int32_t g_accel[3] = {0, 0, 0};
