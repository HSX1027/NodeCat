/**
 * @file cst820.c
 * @brief CST820 电容触摸驱动实现（ESP-IDF）
 *
 * 寄存器（CST820 标准协议）
 *   0x00  bit7 = 是否有触摸；bit3:0 = 触点数（本屏 1 点）
 *   0x01  bit7 = 手势有效；bit3:0 = 手势码
 *   0x02  触点 1：XH, XL, YH, YL, pressure（共 5 字节）
 *
 * 坐标解析
 *   x = ((XH & 0x0F) << 8) | XL
 *   y = ((YH & 0x0F) << 8) | YL
 */

#include "cst820.h"
#include "amoled_co5300.h"
#include "cpet_pins.h"
#include "cpet_i2c.h"
#include "tca9534.h"
#include "power_mgr.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

static const char* TAG = "CST820";

#define CST820_ADDR       0x15
#define REG_TOUCH_INFO    0x00
#define REG_GESTURE       0x01
#define REG_TP1           0x02

#define CST820_READ_LEN   7      /* 0x00..0x06：info + gesture + XH/XL/YH/YL/P */

static bool     s_inited           = false; /* 驱动已初始化（即使芯片上电处于休眠态也允许周期轮询唤醒） */
static bool     s_awake            = false; /* 0x15 当前是否处于可应答唤醒窗口 */
static bool     s_seen_once        = false; /* 是否至少成功通信过一次（防刷屏日志） */
static bool     s_down             = false; /* 上一轮是否按下（用于判别 DOWN/UP） */
static bool     s_prev_tp_int_low  = false; /* 上一轮 TP_INT (TCA9534.P4) 是否为低 */
static int64_t  s_last_probe_us    = 0;     /* 上次休眠态探测 0x15 的时间戳 */

#define CST820_SLEEP_PROBE_US   200000LL    /* 休眠态无 INT 时的保底探测节流间隔：200ms */
#define CST820_INT_RETRY_US      40000LL    /* INT 持续为低但暂未 ACK 时的重试节流间隔：40ms */

/* ══════════════════════════════════════════════════════════════════════════
 * 上电等待（rev A3：TP_RST 是纯 RC 上电复位 R19+C14，MCU 不再驱动它）
 * CST820 手册：芯片内置上电复位，RST 脚可悬空；上电后初始化时间 Tpor >= 100ms。
 * ══════════════════════════════════════════════════════════════════════════ */
static void wait_power_on(void) {
    ESP_LOGI(TAG, "等待触摸芯片上电初始化 120ms（RST 为 RC 复位，无需 MCU 操作）");
    vTaskDelay(pdMS_TO_TICKS(120));
}

/* ══════════════════════════════════════════════════════════════════════════
 * 初始化
 * ══════════════════════════════════════════════════════════════════════════ */
esp_err_t cst820_init(void) {
    /* ① INT：rev A3 的 TP_INT 接在 TCA9534.P4（输入，低有效），不是 S3 的 GPIO，
     *    触摸由 cpet_app_poll_touch 每 20ms 轮询，休眠时通过 TP_INT=0 或节流 probe 唤醒。
     * ② 复位：rev A3 为 RC 上电复位，等待芯片上电初始化完成。 */
    wait_power_on();

    s_inited          = true;
    s_down            = false;
    s_prev_tp_int_low = false;
    s_last_probe_us   = esp_timer_get_time();

    /* ③ 探测：无手指触摸时 CST820 自动进低功耗休眠并对 0x15 回复 NACK，
     *    绝对不可将 s_inited 置为 false，必须保持待唤醒状态继续轮询。 */
    s_awake = (cpet_i2c_probe(CST820_ADDR) == ESP_OK);
    if (!s_awake) {
        ESP_LOGI(TAG, "CST820 @0x%02X 上电处于休眠态（NACK），已进入待唤醒轮询（TP_INT=TCA.P4）",
                 CST820_ADDR);
        return ESP_OK;
    }

    s_seen_once = true;
    /* ④ 读一次确认协议正常 */
    uint8_t v = 0;
    cpet_i2c_read_reg(CST820_ADDR, REG_TOUCH_INFO, &v, 1);

    ESP_LOGI(TAG, "✅ CST820 就绪 @0x%02X（INT=TCA9534.P4 输入，RST=RC，状态=0x%02X）",
             CST820_ADDR, v);
    return ESP_OK;
}

bool cst820_present(void) { return s_inited; }

/* ══════════════════════════════════════════════════════════════════════════
 * 读取
 * ══════════════════════════════════════════════════════════════════════════ */
cst820_event_t cst820_read(cst820_point_t* pts, uint8_t max, uint8_t* n) {
    if (n) *n = 0;
    if (!s_inited || !pts || max == 0) return CST820_EV_NONE;

    const int64_t now_us = esp_timer_get_time();

    if (!s_awake) {
        /* 休眠态：优先监测 TP_INT (TCA9534.P4 低有效)，下降沿立即唤醒探测；
         * 无 INT 拉低时按 200ms 节流探测 0x15，不刷屏打日志、不阻塞主循环。 */
        bool tp_int_high = true;
        const bool tp_int_low =
            (tca9534_get_pin(CPET_TCA_P_TP_INT, &tp_int_high) == ESP_OK) && !tp_int_high;
        const bool falling_edge = tp_int_low && !s_prev_tp_int_low;
        s_prev_tp_int_low = tp_int_low;

        const int64_t min_interval = tp_int_low ? CST820_INT_RETRY_US : CST820_SLEEP_PROBE_US;
        if (!falling_edge && (now_us - s_last_probe_us) < min_interval) {
            if (s_down) { s_down = false; return CST820_EV_UP; }
            return CST820_EV_NONE;
        }
        s_last_probe_us = now_us;

        if (cpet_i2c_probe(CST820_ADDR) != ESP_OK) {
            if (s_down) { s_down = false; return CST820_EV_UP; }
            return CST820_EV_NONE;
        }

        s_awake = true;
        if (!s_seen_once) {
            s_seen_once = true;
            ESP_LOGI(TAG, "✅ CST820 已被触摸唤醒 @0x%02X", CST820_ADDR);
        }
    } else {
        s_prev_tp_int_low = false;
    }

    uint8_t buf[CST820_READ_LEN] = {0};
    /* 永远从 0x00 起一次读 7 字节 (0x00..0x06):
     *   buf[0]=status  buf[1]=gesture  buf[2]=FingerNum
     *   buf[3]=XH      buf[4]=XL       buf[5]=YH        buf[6]=YL
     * 与官方 esp_lcd_touch_cst820 及 touch_bridge 实测布局严格一致，
     * 避免从 0x02 读造成字节整体错位而将寄存器残值误判为有效触点。 */
    if (cpet_i2c_read_reg(CST820_ADDR, REG_TOUCH_INFO, buf, sizeof(buf)) != ESP_OK) {
        /* 芯片 1~2s 无触摸自动回休眠时会 NACK：切回待唤醒态并节流，绝不永久禁用触摸 */
        s_awake = false;
        s_last_probe_us = now_us;
        memset(buf, 0, sizeof(buf));
        memset(&pts[0], 0, sizeof(pts[0]));
        if (s_down) { s_down = false; return CST820_EV_UP; }
        return CST820_EV_NONE;
    }

    const uint8_t fingers = buf[2] & 0x0Fu;
    const uint8_t ev_flag = (buf[3] >> 6) & 0x03u; /* 0=PressDown, 1=LiftUp, 2=Contact, 3=Reserved */

    /* 触点数必须在 1..2 之间，且事件标志不能为 LiftUp(1) 或 Reserved(3) */
    if (fingers == 0u || fingers > 2u || ev_flag == 1u || ev_flag == 3u) {
        if (s_down) { s_down = false; return CST820_EV_UP; }
        return CST820_EV_NONE;
    }

    /* 严格掩码 XH/YH 高 4 位事件标志，仅保留 12-bit 坐标低 4 位 */
    const uint16_t x = (uint16_t)(((uint16_t)(buf[3] & 0x0Fu) << 8) | buf[4]);
    const uint16_t y = (uint16_t)(((uint16_t)(buf[5] & 0x0Fu) << 8) | buf[6]);

    /* 过滤越界鬼点（如 (1793, 2816)）：本屏物理分辨率 410x502，越界直接丢弃 */
    if (x >= AMOLED_W || y >= AMOLED_H) {
        if (s_down) { s_down = false; return CST820_EV_UP; }
        return CST820_EV_NONE;
    }

    pts[0].x        = x;
    pts[0].y        = y;
    pts[0].pressure = 0;
    if (n) *n = 1;

    cst820_event_t ev = s_down ? CST820_EV_MOVE : CST820_EV_DOWN;
    s_down = true;
    return ev;
}

/* ══════════════════════════════════════════════════════════════════════════
 * 低功耗
 * ══════════════════════════════════════════════════════════════════════════
 * ⚠️ 不做「断 TP 电源」—— 见 cst820.h 头部说明（I²C 上拉域倒灌 1.18mA/线）。
 *    这里只把 INT 中断关掉 + 让芯片自然进入低功耗（无触摸时 CST820 自身
 *    会降频扫描）。若需更省，可写 CST820 的 sleep 寄存器（厂家未公开全表，
 *    保守起见先不写未知寄存器）。*/
esp_err_t cst820_sleep(void) {
    if (!s_inited) return ESP_ERR_INVALID_STATE;
    /* 没有 S3 中断可关（INT 在 TCA9534.P4）；芯片无触摸 2s 后自动进入待机，
     * 典型 10µA。不发休眠命令：休眠态只能靠复位退出，而 RST 是 RC 复位。 */
    s_awake = false;
    ESP_LOGI(TAG, "触摸进入低功耗（芯片保持供电，自动待机）");
    return ESP_OK;
}

esp_err_t cst820_wake(void) {
    if (!s_inited) return ESP_ERR_INVALID_STATE;
    s_last_probe_us = 0;
    ESP_LOGI(TAG, "触摸唤醒（继续轮询）");
    return ESP_OK;
}

