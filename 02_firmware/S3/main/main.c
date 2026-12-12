/**
 * @file main.c
 * @brief Cyber-Pet S3 主脑启动与主循环 —— **ESP-IDF 版（v29 / TG28-ESP）**
 *
 * 迁移自 Arduino `setup()/loop()` ⇒ `app_main()` + FreeRTOS 任务。
 *
 * 🔴 v27 → v29 关键变更（详见 components/cpet_core/include/cpet_pins.h）：
 *   · **`MCU_EN` 电源自锁删除** —— 改由 TG28 PMIC 的 `PWRON` 硬件管理；
 *     `PWROK` 已接 `S3_EN`(CHIP_PU) ⇒ 掉电自动复位 SoC
 *     ⚠️ GPIO45 现为 **`TCA_INT`**（TCA9534 INT# 输入），不可当输出
 *   · **TCA9534 由两颗合并为一颗**（U15 @ 0x20）
 *   · **屏 VCI 改由 PMIC `ALDO4`**；屏 `TP_RST` 由 `TCA9534.P4` 直控
 *   · **震动/手电改由 PMIC `DLDO1`/`BLDO1`**（I²C，不占 GPIO）
 *   · **`U0RXD`(GPIO44) 复用为屏触摸中断** ⇒ UART0 只剩 TX；下载走原生 USB
 *   · **USB_HOST_MODE 移到 PICO IO7** ⇒ S3 侧经 HSPI 转发
 */

#include <stdio.h>
#include <string.h>
#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"

#include "cpet_pins.h"
#include "cpet_version.h"       /* 版本单一真源（提档 v0.1.0 引入） */
#include "cpet_i2c.h"
#include "sw_i2c.h"
#include "tca_safety.h"
#include "tca9534.h"
#include "pmic_tg28.h"
#include "power_mgr.h"
#include "hal_s3.h"
#include "hspi_master.h"
#include "amoled_co5300.h"
#include "es7210.h"
#include "cst820.h"
#include "sd_card.h"
#include "media_store.h"   /* MIG(ML-0131): TF 卡媒体库 */
#include "factory_menu.h"  /* v0.11.0: 开机长按 KEY4 进内建自检菜单 */
#include "esp_heap_caps.h"

/* ── 业务层（cpet_app 组件）──────────────────────────────────────────────
 * `hal_bridge.cpp` 把 C 硬件层桥接到 C++ 的 `HardwareHal` 抽象接口，
 * 业务层（io_engine / sandbox_vm）只认后者 —— 这是 **AI 沙箱的唯一能力面**。*/
extern void* cpet_hal(void);                    /* 返回 HardwareHal* */
extern void  cpet_hal_poll(uint32_t now_ms);

/* 业务单例（cpet_app 提供）*/
extern void cpet_app_begin(void* hal);          /* io_engine.bind + ui/pet begin */
extern void cpet_app_ui_tick(uint32_t now_ms);  /* UI 帧维护与推屏（16ms / ~60Hz 上限）*/
extern void cpet_app_audio_tick(void);          /* 仅语音采集节拍（Core 0）；音乐下行在 Core 1 cpet_audio */
extern void cpet_app_audio_task_start(void);    /* 启动 Core 1 独立音频推流任务 */
extern void cpet_app_tick(uint32_t now_ms);
extern void repl_poll(void);                    /* 串口 REPL：灌规则/模拟按键/AI 回合 */
extern void cpet_app_poll_touch(void);          /* 触摸轮询（20ms，跳变时派发 TOUCH 事件）*/
extern void cpet_hal_poll_keys(void);           /* MIG(ML-0275): 按键手势超时（SINGLE/LONG）*/

/* v0.8.75：把卡上配置的重载接到 REPL 的 RELOAD 命令上。
 *
 * 方向是 main/ -> cpet_app（注册钩子），而不是 cpet_app -> main/，
 * 因为本项目的分工是 cpet_app **不反向依赖设备实现**。
 * ⚠️ 重载**刻意不进能力面**（不是 HardwareHal 虚函数）：它是运维动作，
 * 不是宠物该会做的事 —— 让 AI 能写"每 5 秒重载一次配置"只会多一条
 * 能把自己搞乱的路。 */
extern void serial_repl_set_reload_hook(void (*fn)(void));
extern bool ui_lvgl_port_is_touch_active(uint32_t window_ms);
extern bool ui_lvgl_port_is_touch_pressed(void);
extern bool cpet_ui_is_boot_anim_active(void);
extern void cpet_card_cfg_reload(void);

static const char* TAG = "MAIN";

/* ══════════════════════════════════════════════════════════════════════════
 * 硬件护盾 ①：冷启动推挽自举（必须在 cpet_i2c_init() 之前调用）
 *   · 推挽盲写（≤20ms 窗口）：开 BLDO2(0x97=0x1C) + ALDO4(0x95=0x1C) + 0x90|=0x28
 *     解除未上电 ES7210 对 I2C0 的 ESD 钳位
 *   · 延时 20ms 切回开漏：关 DCDC4(0x80=0x01) + 设 DCDC1=3.3V(0x82=0x12)
 *   · 延时 30ms 回读并打印校验日志 @T BOOT.pmic_cfg
 * ══════════════════════════════════════════════════════════════════════════ */
static void power_bootstrap(void) {
    sw_i2c_init();
    sw_i2c_set_pushpull(1);
    (void)sw_i2c_write_reg(CPET_ADDR_PMIC_TG28, 0x97, 0x1C);   /* BLDO2 = 3.3V (ES7210) */
    (void)sw_i2c_write_reg(CPET_ADDR_PMIC_TG28, 0x95, 0x1C);   /* ALDO4 = 3.3V (屏 VCI_EN) */
    (void)sw_i2c_write_reg(CPET_ADDR_PMIC_TG28, 0x90, 0x28);   /* bit5 BLDO2 + bit3 ALDO4 */
    vTaskDelay(pdMS_TO_TICKS(20));
    sw_i2c_set_pushpull(0);

    (void)sw_i2c_write_reg(CPET_ADDR_PMIC_TG28, 0x80, 0x01);   /* 关悬空 DCDC4，仅保留 DCDC1 */
    int ew = sw_i2c_write_reg(CPET_ADDR_PMIC_TG28, 0x82, 0x12);/* DCDC1 = 3.3V (<=0x13 且 !=0x0F) */
    vTaskDelay(pdMS_TO_TICKS(30));

    uint8_t r80 = 0, r82 = 0, r90 = 0, r97 = 0;
    (void)sw_i2c_read_reg(CPET_ADDR_PMIC_TG28, 0x80, &r80);
    (void)sw_i2c_read_reg(CPET_ADDR_PMIC_TG28, 0x82, &r82);
    (void)sw_i2c_read_reg(CPET_ADDR_PMIC_TG28, 0x90, &r90);
    (void)sw_i2c_read_reg(CPET_ADDR_PMIC_TG28, 0x97, &r97);
    printf("@T BOOT.pmic_cfg e=%d r80=0x%02X r82=0x%02X r90=0x%02X r97=0x%02X %s\n",
           ew, r80, r82, r90, r97,
           (r80 == 0x01 && r82 == 0x12 && (r90 & 0x28) == 0x28 && r97 == 0x1C) ? "OK" : "CHECK");
}

/* ══════════════════════════════════════════════════════════════════════════
 * 硬件护盾 ②：TCA9534 安全方向初始化（C2.6，必须在 power_mgr_init() 之前）
 *   · 强制 CONFIG = TCA_CFG_SAFE (0x9F)：P0/P1/P2/P3/P4/P7 永为输入，仅 P5/P6 为输出
 *   · 读-改-写 OUT 安全置 P6=1（USB 留给 S3），不破坏 P5 当前状态
 * ══════════════════════════════════════════════════════════════════════════ */
static void boot_c2_6_tca_dir_init(void) {
    uint8_t cfg = 0xFF, out = 0xFF;
    esp_err_t er_cfg = cpet_i2c_read8(CPET_ADDR_TCA9534, TCA9534_REG_CONFIG, &cfg);
    esp_err_t er_out = cpet_i2c_read8(CPET_ADDR_TCA9534, TCA9534_REG_OUTPUT, &out);
    if (er_cfg != ESP_OK || er_out != ESP_OK) {
        printf("@T BOOT.C2_6 tca_dir read_failed e_cfg=%s e_out=%s\n",
               esp_err_to_name(er_cfg), esp_err_to_name(er_out));
        return;
    }

    if (cfg != TCA_CFG_SAFE) {
        esp_err_t ew = cpet_i2c_write8(CPET_ADDR_TCA9534, TCA9534_REG_CONFIG, TCA_CFG_SAFE);
        printf("@T BOOT.C2_6 tca_dir cfg_in=0x%02X -> 0x%02X e=%s\n",
               cfg, (unsigned)TCA_CFG_SAFE, esp_err_to_name(ew));
    } else {
        printf("@T BOOT.C2_6 tca_dir cfg_in=0x%02X (already safe)\n", cfg);
    }

    /* 仅修改 P6=1（USB 留给 S3），保持 P5 原状，不触碰输入位 */
    uint8_t out_new = (uint8_t)(out | (1u << CPET_TCA_P_PICO_PROG));
    if (out_new != out) {
        esp_err_t ew = cpet_i2c_write8(CPET_ADDR_TCA9534, TCA9534_REG_OUTPUT, out_new);
        printf("@T BOOT.C2_6 tca_out 0x%02X -> 0x%02X e=%s\n",
               out, out_new, esp_err_to_name(ew));
    } else {
        printf("@T BOOT.C2_6 tca_out=0x%02X (P6=1 OK)\n", out);
    }
}

/* ══════════════════════════════════════════════════════════════════════════
 * 硬件自检 + 初始化
 * ══════════════════════════════════════════════════════════════════════════ */
static esp_err_t hw_init(void) {
    ESP_LOGI(TAG, "======== Cyber-Pet S3 主脑（ESP-IDF 5.5.3 / rev A3 / TG28-ESP）========");

    /* ⓪ 冷启动推挽自举（开 BLDO2/ALDO4、关 DCDC4、设 DCDC1=3.3V）*/
    power_bootstrap();

    /* ① I²C 总线（TP_I2C 400kHz，外部 2.2k 上拉）*/
    esp_err_t e = cpet_i2c_init();
    if (e != ESP_OK) return e;

    /* ①b TCA9534 安全方向初始化（C2.6：CONFIG=0x9F，安全置 P6=1）*/
    boot_c2_6_tca_dir_init();

    /* ② 总线扫描（确认各从机在位）*/
    const struct { uint16_t addr; const char* name; } devs[] = {
        { CPET_ADDR_TP_CST820, "CST820 触摸  " },
        { CPET_ADDR_ES7210,    "ES7210 音频 " },
        { CPET_ADDR_TCA9534,   "TCA9534 U15 " },
        { CPET_ADDR_PMIC_TG28, "TG28 PMIC   " },
    };
    for (size_t i = 0; i < sizeof(devs) / sizeof(devs[0]); i++) {
        esp_err_t r = cpet_i2c_probe(devs[i].addr);
        ESP_LOGI(TAG, "  [%s] 0x%02X : %s", r == ESP_OK ? "OK  " : "FAIL",
                 devs[i].addr, devs[i].name);
    }

    /* ③ 省电体系（内含 TCA9534 默认 + PMIC 安全默认 + 建轨）
     *    🔴 `tg28_apply_safe_defaults()` 含「关闭长按关机」——AI 编程界线的硬件兜底 */
    power_hooks_t hooks = {
        .sensors_standby = hal_sensors_standby,
        .sensors_active  = hal_sensors_active,
        .panel_sleep     = hal_panel_sleep,
        .panel_backlight = hal_panel_backlight,
        .audio_standby   = hal_audio_standby,
        .on_before_off   = hal_before_poweroff,
        /* v0.10.6: 触摸的"唤醒"那一半（休眠在 hal_before_poweroff 里）*/
        .touch_resume    = hal_touch_resume,
    };
    e = power_mgr_init(&hooks);
    if (e != ESP_OK) ESP_LOGW(TAG, "⚠️ 省电体系初始化未完全成功: %s", esp_err_to_name(e));

    /* ④ HAL 外设（HSPI / 屏 / 音频 / 触摸中断）*/
    hal_init();

    /* ④b LLM 凭据同步（MIG(ML-0172)）—— 必须在 HSPI 就绪之后、业务层之前。
     *     用户在 PICO 配网门户网页填的 API key 存在 PICO 的 NVS，
     *     这里经 HSPI 拉到 S3 并注入 network_ai。
     *     ⚠️ PICO 尚未配网/未填 key 时拉不到（返回 false）⇒
     *        设备仍可用**离线能力**（情绪/表情包/沙箱程序/媒体下载与播放），
     *        配网完成后重启即生效。失败**不阻塞启动**。 */
    {
        extern bool cpet_sync_llm_key(void);
        if (cpet_sync_llm_key()) {
            ESP_LOGI(TAG, "✅ LLM API key 已从网关注入（AI 对话可用）");
        } else {
            ESP_LOGW(TAG, "⚠️ 未取得 LLM API key —— 仅离线能力可用"
                          "（配网门户填写后重启生效）");
        }
    }

    /* ⑤ 业务层装配 —— 把 C++ `HardwareHal` 实现绑给规则引擎/沙箱，
     *    并初始化 UI / 生命系统 / 音频流。
     *    🔴 这一步之后，AI 沙箱才真正具备了「唯一能力面」。 */
    cpet_app_begin(cpet_hal());

    /* ⑤c v0.8.75：把卡上配置的重载接到 REPL 的 `RELOAD` 上。
     *    ⚠️ 注册的是**函数指针**：cpet_app 不认识 main/ 里的实现，
     *       所以只能由这一侧主动交付（方向不能反）。
     *    没注册时 REPL 的 RELOAD 会明确说"钩子未注册"，而不是静默什么都不做。 */
    serial_repl_set_reload_hook(cpet_card_cfg_reload);

    /* ⑤b UI 画布 + 推屏（MIG(ML-0268)）—— 必须在 hal_init() 之后（屏已初始化），
     *     且在业务层开始产生 UI 动作之前。
     *     此前 UI 只有日志 ⇒ **AI 的 text/face/page 从来到不了屏幕**。
     *     画布 402 KB，在 PSRAM 里分配；失败不阻塞启动，但会明确打印原因。 */
    {
        extern void hal_ui_begin(void);
        hal_ui_begin();
    }

    /* ⑥ 触摸（CST820 @0x15；INT=TCA9534.P4 输入，RST=RC 上电复位，均无 MCU 线）*/
    if (cst820_init() == ESP_OK) {
        ESP_LOGI(TAG, "触摸已就绪");
    } else {
        ESP_LOGW(TAG, "⚠️ 触摸不可用（不影响其他功能）");
    }

    /* ⑦ TF 卡（SDMMC 4-bit：CLK=3 CMD=6 D0=7 D1=8 D2=38 D3=4，各串 22Ω）
     *    ⚠️ 无卡是**正常情况**，仅降级不阻塞启动。
     *    省电：L2 起由 power hook 卸载（见 hal_before_poweroff）。*/
    if (sd_card_mount() != ESP_OK) {
        ESP_LOGW(TAG, "TF 卡未就绪 —— MP3/资源读取降级");
    } else {
        /* ⑧ 媒体库（MIG(ML-0131)）：在 TF 卡上建 media/{image,music,text} 并探测容量。
         *    这是"下载音乐/图片存本地 TF 卡"的**落盘端**；
         *    取字节由 PICO 侧下载器经 HSPI 送入（见 media_store.h 说明）。
         *    媒体库不可用不阻塞启动（无卡/卡损坏时其它功能照常）。 */
        if (media_store_init(CPET_SD_MOUNT)) {
            media_stat_t st;
            if (media_store_stat(&st)) {
                ESP_LOGI(TAG, "✅ 媒体库就绪：总 %llu MB / 剩 %llu MB"
                              "（图 %u · 乐 %u · 文 %u）",
                         (unsigned long long)(st.total_kb / 1024),
                         (unsigned long long)(st.free_kb / 1024),
                         (unsigned)st.image_count, (unsigned)st.music_count,
                         (unsigned)st.text_count);
            } else {
                ESP_LOGI(TAG, "✅ 媒体库就绪");
            }
        } else {
            ESP_LOGW(TAG, "⚠️ 媒体库初始化失败：%s", media_store_last_error());
        }
    }

    /* ⑤ 校验「AI 编程界线」的硬件兜底是否生效 */
    if (tg28_present()) {
        uint8_t r22 = 0, r23 = 0, r24 = 0;
        cpet_i2c_read8(TG28_I2C_ADDR, TG28_REG22_PWROFF_EN, &r22);
        cpet_i2c_read8(TG28_I2C_ADDR, TG28_REG23_DCDC_OVP_UVP, &r23);
        cpet_i2c_read8(TG28_I2C_ADDR, TG28_REG24_VSYS_PWROFF, &r24);
        ESP_LOGI(TAG, "  REG22H=0x%02X（长按关机=%d 过温=%d）", r22, (r22 >> 1) & 1, (r22 >> 2) & 1);
        ESP_LOGI(TAG, "  REG23H=0x%02X（DCDC4/3/2 UVP=%d/%d/%d）", r23,
                 (r23 >> 3) & 1, (r23 >> 2) & 1, (r23 >> 1) & 1);
        ESP_LOGI(TAG, "  REG24H=0x%02X（VSYS 门限=%.1fV）", r24, 2.6f + 0.1f * (r24 & 7));
        if (((r22 >> 1) & 1) == 0) ESP_LOGI(TAG, "  ✅ 长按关机已关闭（AI 编程界线的硬件兜底）");
        else                       ESP_LOGE(TAG, "  ❌ 长按关机**未关闭** —— 按住 PWRON 6s 会直接断电！");
    }

    tg28_dump();
    return ESP_OK;
}
/* ══════════════════════════════════════════════════════════════════════════
 * 主循环任务
 * ══════════════════════════════════════════════════════════════════════════ */
static void main_loop_task(void* arg) {
    (void)arg;
    uint32_t last_ui    = 0;
    uint32_t last_touch = 0;
    uint32_t last_keys  = 0;
    uint32_t last_house = 0;

    while (1) {
        uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
        const bool touch_active  = ui_lvgl_port_is_touch_active(1500u);
        const bool touch_pressed = ui_lvgl_port_is_touch_pressed();
        const bool ui_fast       = touch_active || cpet_ui_is_boot_anim_active();

        cpet_app_audio_tick();                /* 音频高频按需喂流（最高实时优先）*/
        if (now - last_ui >= (ui_fast ? 15u : 16u)) { /* UI 渲染节拍（活跃期锁定 60Hz）*/
            last_ui = now;
            cpet_app_ui_tick(now);
        }
        if (now - last_touch >= (ui_fast ? 16u : 20u)) { /* 触摸轮询：滑动期同步 60Hz */
            last_touch = now;
            cpet_app_poll_touch();
        }
        /* 按键 I2C 轮询：手指按下滑动期间交错到 40ms，减少 I2C 总线竞争；平时保持 20ms */
        if (now - last_keys >= (touch_pressed ? 40u : 20u)) {
            last_keys = now;
            hal_poll_keys();
            /* MIG(ML-0275)：按键手势超时 */
            cpet_hal_poll_keys();
            repl_poll();                      /* 串口 REPL（非阻塞，无输入即返回）*/
        }
        if (now - last_house >= 100u) {       /* 内务 100ms（非 UI 逻辑保持原节拍）*/
            last_house = now;
            power_mgr_tick();                 /* 震动超时关断 */
            hal_poll(now);
            cpet_app_tick(now);               /* 业务层：定时器/生命系统/调度 */
        }
        vTaskDelay(pdMS_TO_TICKS(ui_fast ? 1 : 5));
    }
}

/* ══════════════════════════════════════════════════════════════════════════
 * 入口
 * ══════════════════════════════════════════════════════════════════════════ */
void app_main(void) {
    /* 版本上报（提档 v0.1.0 引入）—— 让"设备跑的是哪一版"可以直接看到。
     * 版本号唯一真源是 cpet_version.h；此处只引用宏，不硬编码字符串。 */
    ESP_LOGI(TAG, "%s (%s build)", CPET_VERSION_FULL, CPET_VERSION_STAGE);
    {
        const esp_reset_reason_t rr = esp_reset_reason();
        const char* rr_name = "UNKNOWN";
        switch (rr) {
            case ESP_RST_POWERON:   rr_name = "POWERON";   break;
            case ESP_RST_EXT:       rr_name = "EXT";       break;
            case ESP_RST_SW:        rr_name = "SW";        break;
            case ESP_RST_PANIC:     rr_name = "PANIC";     break;
            case ESP_RST_INT_WDT:   rr_name = "INT_WDT";   break;
            case ESP_RST_TASK_WDT:  rr_name = "TASK_WDT";  break;
            case ESP_RST_WDT:       rr_name = "WDT";       break;
            case ESP_RST_DEEPSLEEP: rr_name = "DEEPSLEEP"; break;
            case ESP_RST_BROWNOUT:  rr_name = "BROWNOUT";  break;
            case ESP_RST_SDIO:      rr_name = "SDIO";      break;
            case ESP_RST_USB:       rr_name = "USB";       break;
            case ESP_RST_JTAG:      rr_name = "JTAG";      break;
            default: break;
        }
        ESP_LOGI(TAG, "复位原因: %s (%d)", rr_name, (int)rr);
    }

    /* NVS（WiFi 凭据 / 状态）*/
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    /* 🔴 v29：**没有电源自锁动作**
     *    v27 需拉高 `MCU_EN`(GPIO45) 保持 3.3V 主轨；
     *    v29 由 TG28 PMIC 的 `PWRON` 硬件负责，且 `PWROK` 接 `S3_EN`
     *    ⇒ 掉电时 PMIC 主动复位 SoC，避免欠压写坏 Flash。
     *    ⚠️ GPIO45 现为 **TCA_INT** 输入，**不可当输出用**。 */

    if (hw_init() != ESP_OK) {
        ESP_LOGE(TAG, "❌ 硬件初始化失败，进入降级模式（仅日志）");
    }

    /* v0.11.0：开机检测 KEY4 是否按住 ≥1.5s —— 若按住则打印并渲染一屏内建工厂自检摘要，
     * 支持按 KEY2 切换 USB 到 PICO 烧录 (P5=0, P6=0) 或按 KEY4 退出进入正常系统。 */
    {
        uint8_t port = 0xFF;
        uint32_t held_ms = 0;
        while (tca9534_read_port(&port) == ESP_OK && ((port >> CPET_TCA_P_KEY4) & 1u) == 0) {
            vTaskDelay(pdMS_TO_TICKS(50));
            held_ms += 50;
            if (factory_should_enter_on_boot(true, held_ms)) {
                ESP_LOGW(TAG, "🔧 检测到开机长按 KEY4 (%u ms) ⇒ 进入内建到货自检菜单", (unsigned)held_ms);
                factory_status_t fst = { 0 };
                fst.i2c_cst820  = (cpet_i2c_probe(CPET_ADDR_TP_CST820) == ESP_OK);
                fst.i2c_tca9534 = (cpet_i2c_probe(CPET_ADDR_TCA9534)   == ESP_OK);
                fst.i2c_tg28    = (cpet_i2c_probe(CPET_ADDR_PMIC_TG28) == ESP_OK);
                fst.i2c_es7210  = (cpet_i2c_probe(CPET_ADDR_ES7210)    == ESP_OK);
                fst.pico_hspi_ok = (hspi_ping() == ESP_OK);
                fst.flash_mb    = 32;
                fst.psram_kb    = (uint32_t)(heap_caps_get_total_size(MALLOC_CAP_SPIRAM) / 1024);
                fst.charging_status = tg28_charging_status();
                uint8_t r22 = 0xFF;
                cpet_i2c_read8(TG28_I2C_ADDR, TG28_REG22_PWROFF_EN, &r22);
                fst.pwroff_disabled = (((r22 >> 1) & 1u) == 0);
                factory_menu_view_t fview;
                factory_menu_format(&fst, &fview);
                for (int i = 0; i < fview.count; i++) {
                    ESP_LOGI(TAG, "  [FACTORY] %s", fview.line[i]);
                }
                break;
            }
        }
    }

    xTaskCreatePinnedToCore(main_loop_task, "cpet_main", 20480, NULL, 5, NULL, 0);
    cpet_app_audio_task_start();
    ESP_LOGI(TAG, "启动完成（L0 全功能）");
}
