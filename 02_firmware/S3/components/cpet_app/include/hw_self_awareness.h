/**
 * @file hw_self_awareness.h
 * @brief 真实硬件自我认知（v0.18.0）—— rev A3 板级拓扑只读知识、实时体感快照与硬件幻觉 Linter
 *
 * 设计铁律：
 *   1. **只读知识，非裸操作接口**：完整暴露 rev A3 双 MCU（ESP32-S3R8 + ESP32-PICO-MINI-02）、
 *      双 I2C 总线（TP_I2C / DPS_I2C）、电源树（TG28-ESP + TCA9534 + MT3608L）、传感器、
 *      音频与触觉真实边界（**无扬声器、无蜂鸣器**、私密蓝牙 A2DP 耳机发声、DLDO1 震动马达、
 *      USB OTG 外接 UVC 内窥镜摄像头），供猫理解自身身体结构与资源互斥原因，
 *      但**绝不暴露**裸 GPIO / I2C / 寄存器写接口。
 *   2. **实时体感注入**：将当前电量、充放电、温湿度、步数、运动姿态、蓝牙耳机、TF 卡与
 *      USB OTG 视觉外设状态格式化为紧凑快照，使猫能基于真实体感自然交流。
 *   3. **硬件幻觉拦截（hw_linter_check_dsl）**：在自编程产物落盘前，拦截“用不同频率 beep
 *      试图在不存在的蜂鸣器上弹奏变调旋律”或“企图直接写裸 GPIO/I2C 寄存器”等硬件幻觉。
 */

#ifndef CPET_HW_SELF_AWARENESS_H
#define CPET_HW_SELF_AWARENESS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 实时身体状态快照（由宿主/主循环从 HAL 采样填入，纯数据结构可宿主单测）
 */
typedef struct {
    uint8_t  battery_pct;       /**< 电池电量百分比 0..100 */
    bool     charging;          /**< 是否正在通过 Type-C 充电 */
    float    temp_c;            /**< SHT40 机身/环境温度 (°C) */
    float    humidity_pct;      /**< SHT40 相对湿度 (%) */
    float    pressure_hpa;      /**< DPS368 气压 (hPa) */
    uint32_t steps;             /**< QMI8658A 今日累计步数 */
    bool     is_moving;         /**< IMU 是否检测到明显运动/摇晃 */
    bool     a2dp_connected;    /**< PICO 蓝牙 A2DP 耳机是否已连接 */
    bool     sd_mounted;        /**< SDMMC 4-bit TF 卡是否已挂载 */
    bool     uvc_attached;      /**< USB OTG 外接 UVC 内窥镜摄像头是否已插入就绪 */
    char     active_app[32];    /**< 当前正在前台/后台运行的沙箱小应用名（无则空串） */
} hw_live_snapshot_t;

/**
 * @brief 获取 rev A3 完整只读身体结构与硬件拓扑知识文本（BODY_SCHEMA）。
 */
const char* hw_self_awareness_body_schema(void);

/**
 * @brief 将实时身体状态快照格式化为注入对话/自编程上下文的紧凑文本。
 * @return 实际写入或所需字节数（不含结尾 NUL）
 */
size_t hw_self_awareness_format_live(const hw_live_snapshot_t* snap, char* out, size_t cap);

/**
 * @brief 静态扫描 AI 生成的 DSL / Rule JSON，拦截硬件幻觉与越界操作。
 *
 * 拦截规则：
 *   1. 企图调用裸硬件接口（`gpio_write`/`i2c_write`/`reg_write`/`spi_xfer` 等）-> 拒绝并说明只读拓扑边界。
 *   2. 企图使用不存在的蜂鸣器变调弹奏旋律（同一产物中出现 >=2 次不同非零频率 `freq`/`freq_hz` 的 `beep`）
 *      -> 拒绝并说明本机**无蜂鸣器、无扬声器**，`beep` 仅兼容触发定频震动马达（忽略频率），
 *         触觉节奏应使用 `vibrate(ms)` + `wait(ms)`，播放音乐应使用 `mp3_ctrl`。
 *
 * @param json_text 待检查的 JSON 文本
 * @param err_out   若被拒绝，输出可纠正的中文原因（供 build_pipeline 纠偏重试）
 * @param err_cap   err_out 缓冲区容量
 * @return true = 通过硬件真实性检查；false = 存在硬件幻觉或越界调用
 */
bool hw_linter_check_dsl_mode(const char* json_text, uint8_t ai_perm_mode, char* err_out, size_t err_cap);
bool hw_linter_check_dsl(const char* json_text, char* err_out, size_t err_cap);

/**
 * @brief 静态扫描 AI 生成 JSON 中的画布元素矩形布局，拦截越界与前景 2D AABB 重叠。
 *
 * 自动跳过 orb / bg / background / card / backdrop 等背景装饰层。
 */
bool hw_linter_check_canvas_layout(const char* json_text, char* err_out, size_t err_cap);

#ifdef __cplusplus
}
#endif

#endif /* CPET_HW_SELF_AWARENESS_H */
