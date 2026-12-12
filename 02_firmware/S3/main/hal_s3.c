/**
 * @file hal_s3.c
 * @brief S3 主脑 HAL 实现（ESP-IDF 版 · v29 / TG28-ESP）
 *
 * v27 → v29 变更（本文件已同步）：
 *   · **TCA9534 由 2 颗合并为 1 颗**（U15 @ 0x20）
 *   · **按键全在 U15**：P0~P3 = KEY1~KEY4（按下=0）
 *   · **`status_leds()` 删除**（v29 取消 S1~S4）
 *   · **震动/手电改由 PMIC I²C 控制**（不占 GPIO、无独立 MOS）
 *   · **`charging_status()` 改读 PMIC IRQ**（v27 的 TP4056 开漏已废）
 *   · **`usb_host_mode()` 经 HSPI 转发**（信号在 PICO IO7）
 *   · **`TP_RST` 由 TCA9534.P4 直控**（原 PICO IO2）
 *   · **没有 `MCU_EN` 电源自锁**（GPIO45 现为 TCA_INT 输入）
 */

#include "hal_s3.h"
#include "cpet_pins.h"
#include "cpet_i2c.h"
#include "tca9534.h"
#include "pmic_tg28.h"
#include "power_mgr.h"
#include "hspi_master.h"
#include "amoled_co5300.h"
#include "es7210.h"
#include "i2s_in.h"     /* v0.8.80: 采集通道由 HAL 起（在 es7210 之后） */
#include "cst820.h"
#include "sd_card.h"
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char* TAG = "HAL";

/* 按键状态缓存（0=松开, 1=按下）*/
static volatile uint8_t s_keys[4] = { 0, 0, 0, 0 };
static uint8_t  s_keys_last = 0;
static int64_t  s_keys_ms   = 0;
static uint8_t  s_bl_saved  = 128;

/* ══════════════ PowerHooks 实现 ══════════════ */

/* ① 传感器待机/恢复：四颗挂在 **PICO 的 DPS_I2C** 上，S3 无法直连
 *    ⇒ 必须经 HSPI 请 PICO 执行（协议 `HSPI_CMD_WRITE_POWER`）*/
bool hal_sensors_standby(void) {
    bool ready = false;
    esp_err_t e = hspi_power_sync(true, &ready);
    if (e != ESP_OK) ESP_LOGW(TAG, "⚠️ 传感器待机请求失败");
    return (e == ESP_OK);
}
bool hal_sensors_active(void) {
    bool ready = false;
    return hspi_power_sync(false, &ready) == ESP_OK;
}

/* ② 屏 SLPIN/SLPOUT（**保留 VCI_EN/ALDO4** —— 手表功能要显示）
 *    硬性时序（SLPOUT 后 ≥120ms）已在 `amoled_sleep()` 内保证 */
bool hal_panel_sleep(bool on) { return amoled_sleep(on) == ESP_OK; }

/* ③ 背光（CO5300 亮度命令 0x51）
 *    ⚠️ 本屏 AM213Q410502LK 由 **BV6802** 面板电源 IC 驱动，亮度经 CO5300 的
 *       `0x51`（Write Display Brightness）控制，参数 0x00~0xFF。
 *       0 = 最暗（**非关断**，关屏请用 SLPIN）；255 = 最亮。
 *       `0x53`（Write CTRL Display）的 BCTRL 位控制是否启用该亮度 —— 已在
 *       `amoled_init_sequence()` 中置位。
 *    🔴 不能用「关 VCI_EN/ALDO4」来省电 —— 那会同时关掉屏内 I²C 域，
 *       与 TP_I2C 的常开上拉冲突（倒灌）。省电一律走 SLPIN + 亮度=0。*/
void hal_panel_backlight(uint8_t level) {
    s_bl_saved = level;
    if (!amoled_ready()) return;
    amoled_set_brightness(level);
}

/* ④ ES7210 软件 power-down
 *    🔴 **不断 BLDO2** —— ES7210 挂 TP_I2C，上拉在 VCC_3V3_SYS（常开）
 *    ⇒ 关 BLDO2 会被灌 1.18mA/线（双线 2.36mA），破坏 L3 的 <1mA 目标 */
bool hal_audio_standby(bool on) {
    return (on ? es7210_standby() : es7210_wake()) == ESP_OK;
}

/* 触摸唤醒（v0.10.6）—— `hal_before_poweroff()` 里 `cst820_sleep()` 的**另一半**。
 *
 * 🔴 为什么要有：`cst820_sleep()` **有**调用者（就在本文件上面），它
 *    `gpio_intr_disable` 掉触摸 INT；而唯一能打开的 `cst820_wake()`
 *    **曾零调用者** ⇒ **触摸睡下去就不会再醒**，且不报任何错。
 *
 * ⚠️ 幂等：`cst820_wake()` 只做 `gpio_intr_enable`，重复调用无害。
 * ⚠️ 芯片不存在时它返回 `ESP_ERR_INVALID_STATE`，此处**只记日志不当作错误** ——
 *    没装触摸的板子也应该能正常上电。 */
void hal_touch_resume(void) {
    const esp_err_t e = cst820_wake();
    if (e != ESP_OK) {
        ESP_LOGD(TAG, "触摸唤醒跳过（未检测到 CST820）: %s", esp_err_to_name(e));
    }
}

/* 关机 / 进入深度省电前的收尾
 * 顺序有讲究：先让**外设静默并落盘**，再交给 power_mgr 做断轨/关 PICO。*/
void hal_before_poweroff(void) {
    ESP_LOGI(TAG, "关机前处理：外设静默 → 落盘 → 通知 PICO");

    /* ① 触摸：**不断电**，只关 INT 中断
     *    （TP_I2C 上拉在常开的 VCC_3V3_SYS 上，断轨会倒灌 1.18mA/线）*/
    cst820_sleep();

    /* ② TF 卡：卸载（挂载态仍耗 0.2~1mA，且必须先 sync 再断）
     *    ⚠️ 必须同步返回后才可断 SD 供电，否则 FAT 元数据可能损坏 */
    if (sd_card_mounted()) {
        sd_card_unmount();
    }

    /* ③ 音频 / 屏：交给 power_mgr 的 hooks（audio_standby / panel_sleep）*/

    /* ④ 通知 PICO 保存其状态（占位：经 HSPI WRITE_POWER）
     *    ⚠️ 真正的关 PICO 由 power_mgr 在**把 S3 侧 HSPI×4 + PICO_INT 置高阻
     *       并延时 1ms 之后**执行 —— 见 power_mgr.c 的 L3 严格时序 */
    ESP_LOGI(TAG, "外设已静默，可安全断电");
}

/* ══════════════ 初始化 ══════════════ */
esp_err_t hal_init(void) {
    esp_err_t e;

    /* I²C 总线 */
    if ((e = cpet_i2c_init()) != ESP_OK) return e;

    /* TCA9534（U15 @0x20）—— 含 PICO 电源脚与 USB 路由默认电平；读一次端口清零上电 INT# */
    if ((e = tca9534_init_default()) != ESP_OK) {
        ESP_LOGW(TAG, "⚠️ TCA9534 初始化失败: %s", esp_err_to_name(e));
    } else {
        uint8_t init_port = 0;
        (void)tca9534_read_port(&init_port);
    }

    /* S3_WAKE (GPIO21 ← PICO IO8)：RTC 唤醒输入，配内部上拉防浮空误触发 */
    gpio_config_t wake_io = {
        .pin_bit_mask = (1ULL << CPET_S3_WAKE_GPIO),
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&wake_io);

    /* PMIC 安全默认 + 建轨（**必须在任何省电动作之前**）*/
    if ((e = tg28_init()) != ESP_OK) {
        ESP_LOGW(TAG, "⚠️ PMIC 初始化失败: %s", esp_err_to_name(e));
    }

    /* HSPI 链路（PICO 网关）*/
    hspi_master_init();

    /* 音频
     *
     * 🔴 v0.8.80：**这里以前只调了 `es7210_init()`（那只是个 I²C 探测）**，
     *    而真正写寄存器的 `es7210_config_48k_2ch()` **从来没有被调用过**。
     *    也就是说：ES7210 一直没被配置（从模式、LRCK/MCLK 分频、通道使能、
     *    麦克风偏置全都没写），而**没有任何一处报错** ——
     *    它只是安静地不工作。
     *
     * ⚠️ 顺序也是有讲究的，写反了症状一模一样（"没有数据"）：
     *      ① `es7210_init()`            —— 探测芯片在不在
     *      ② `es7210_config_48k_2ch()`  —— 写寄存器（从模式：**等 S3 给时钟**）
     *      ③ `i2s_in_start()`           —— S3 作为主模式开始给 BCLK/LRCK/MCLK
     *    若先 ③ 后 ②，通道已经在跑而 codec 还没被配置 ⇒ 读到的是空/噪声，
     *    而两处都会报"成功"。
     *
     * ⚠️ 采集流水线的绑定在 `cpet_app_begin()`（那在 `cpet_hal_begin()` 之后），
     *    所以这里 `i2s_in_poll()` 即使被调到也只会返回 0（没有流水线就丢弃）——
     *    **不会崩**，但头几拍的数据会白读。真机上表现为"启动后头 20ms 没声音"，
     *    不影响功能。 */
    if (es7210_init() == ESP_OK) {
        es7210_config_48k_2ch();
        if (!i2s_in_start()) {
            ESP_LOGW(TAG, "⚠️ I2S 采集未启动（音频输入不可用；**其它功能不受影响**）");
        }
    } else {
        ESP_LOGW(TAG, "⚠️ ES7210 不在总线上 -> 跳过 I2S 采集启动");
    }

    /* 屏：电源 → 复位 → 初始化序列 */
    if (tg28_present()) {
        amoled_power(true);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (amoled_init() == ESP_OK) {
        amoled_init_sequence();
    }

    ESP_LOGI(TAG, "HAL 初始化完成");
    return ESP_OK;
}

/* ══════════════ 按键 ══════════════ */

/* MIG(ML-0274)：按下/抬起**跳变**的上报挂点（见 hal_s3.h 的说明）。
 * 不在这里直接调 io_engine：本文件是 C，io_engine 属业务层 C++，
 * 驱动层反向依赖业务层会把能力面边界搅乱。挂点由上层注入。 */
static hal_key_event_fn s_key_event_hook = NULL;

void hal_set_key_event_hook(hal_key_event_fn fn) { s_key_event_hook = fn; }

void hal_poll_keys(void) {
    uint8_t cur = (uint8_t)(s_keys_last & 0x0Fu);

    uint8_t irq49 = 0;
    bool k1_pressed = false;
    if (tg28_present() && pmic_tg28_poll_pwron(&irq49, &k1_pressed) == ESP_OK) {
        cur = (uint8_t)((cur & ~0x01u) | (k1_pressed ? 0x01u : 0x00u));
    }

    uint8_t port = 0;
    if (tca9534_read_port(&port) == ESP_OK) {
        for (int i = 1; i < 4; i++) {
            cur = (uint8_t)((cur & ~(1u << i)) | ((((port >> i) & 1u) ? 0u : 1u) << i)); /* 低有效 ⇒ 取反 */
        }
    }

    int64_t now = esp_timer_get_time() / 1000;
    if (cur != s_keys_last && (now - s_keys_ms) >= 20) {       /* 去抖 20ms */
        uint8_t prev = s_keys_last;
        s_keys_ms   = now;
        s_keys_last = cur;
        for (int i = 0; i < 4; i++) {
            uint8_t pressed = (cur >> i) & 1u;
            s_keys[i] = pressed;
            /* 只在**跳变**时上报（上面的 `cur != s_keys_last` 与边沿掩码已保证，
             * 且 20ms 去抖挡掉了抖动）—— 否则按住不放会每 20ms 触发一次规则。 */
            if (s_key_event_hook && (((prev ^ cur) >> i) & 1u)) {
                s_key_event_hook((uint8_t)i, pressed);
            }
        }
    }
}

int32_t hal_input_read(uint8_t key_idx) {
    return (key_idx < 4) ? (s_keys[key_idx] ? 1 : 0) : 0;
}

/* 充电状态：v29 读 PMIC IRQ 寄存器（v27 的 TP4056 开漏已废）
 * bit0=充电中 bit1=已充满 —— 语义与旧版保持兼容 */
uint8_t hal_charging_status(void) {
    return tg28_charging_status();
}

void hal_poll(uint32_t now_ms) {
    (void)now_ms;
    power_mgr_tick();     /* 震动超时关断（PMIC DLDO1）*/
}

/* ══════════════ 上层动作 ══════════════ */

/* 🔴 AI 可调用的系统动作 —— **最多到 L3（断网省电），绝不到 L4 关机**
 *    理由：用户要求「禁止长于 1s 长按（关机）的编程能力」 */
esp_err_t hal_system_action_deep_sleep(void) {
    ESP_LOGI(TAG, "deep_sleep ⇒ L3 深度待机（屏睡眠，PICO 保持连接）");
    return power_mgr_enter(PWR_L3_SUPER);
}

esp_err_t hal_backlight(uint8_t level) { hal_panel_backlight(level); return ESP_OK; }

esp_err_t hal_vibrate(uint32_t ms) { return power_vibrate(ms); }

esp_err_t hal_vibrate_set_level(uint8_t level) {
    return power_vibrate_set_level(level);
}

esp_err_t hal_vibrate_pattern(uint8_t pattern, uint8_t level) {
    return power_vibrate_pattern(pattern, level);
}

esp_err_t hal_flashlight(bool on) { return power_flashlight(on); }

esp_err_t hal_flashlight_level(uint8_t pct) { return power_flashlight_level(pct); }

/* v29：USB host 模式信号在 **PICO IO7** ⇒ 经 HSPI 转发 */
esp_err_t hal_usb_host_mode(bool host) {
    char json[64];
    snprintf(json, sizeof(json), "{\"do\":\"usb_host_mode\",\"on\":%s}", host ? "true" : "false");
    return hspi_write_io_json(json);
}
