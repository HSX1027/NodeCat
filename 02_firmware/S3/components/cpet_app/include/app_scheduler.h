/**
 * @file app_scheduler.h
 * @brief AI 沙箱多槽调度器（1 前台交互技能 + 3 后台触发技能 + 系统保留键保护 + 持久化 pmem/画布扩展）
 *
 * 架构约束：
 *   1. 1 个前台技能槽（独占卡片画布与 KEY3 短按/双击、触屏手势）。
 *   2. 3 个后台触发技能槽（由定时器、传感器阈值或系统事件唤醒切片执行）。
 *   3. 系统保留按键铁律：
 *      - KEY1（短按/长按）：系统切页 / 快捷叠加层，严禁被技能劫持
 *      - KEY2（长按）：系统按住说话（PTT），严禁被技能劫持
 *      - KEY3（长按）：系统紧急强杀当前前台技能（一键退出防死锁）
 *      - KEY4（短按/长按）：系统返回桌面 / 开机工程菜单
 *   4. 每技能独立 64 槽持久化键值存储 (`pmem_wr` / `pmem_rd`，落盘 `/ailib/apps/<id>/pmem.json`)
 *      与沙箱画布原语 (`cv_clear` / `cv_rect` / `cv_text`)。
 */

#ifndef CPET_APP_SCHEDULER_H
#define CPET_APP_SCHEDULER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "ui_render.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SCHED_BG_SLOTS_MAX    3
#define SCHED_APP_ID_MAX      24
#define SCHED_PMEM_SLOTS      64

typedef enum {
    SCHED_KEY1 = 1,
    SCHED_KEY2 = 2,
    SCHED_KEY3 = 3,
    SCHED_KEY4 = 4,
} sched_key_id_t;

typedef enum {
    SCHED_KEY_MODE_SINGLE = 0,
    SCHED_KEY_MODE_LONG   = 1,
    SCHED_KEY_MODE_DOUBLE = 2,
} sched_key_mode_t;

typedef enum {
    SCHED_KEY_PASS_TO_APP   = 0,  /**< 允许派发给当前技能 */
    SCHED_KEY_INTERCEPT_SYS = 1,  /**< 系统保留按键，拦截并交基座处理 */
    SCHED_KEY_KILL_FG_APP   = 2,  /**< KEY3 长按：系统紧急强杀当前前台技能 */
} sched_key_policy_t;

typedef enum {
    SCHED_TRIG_NONE             = 0,
    SCHED_TRIG_TIMER_SEC        = 1,  /**< 每 N 秒触发一次 */
    SCHED_TRIG_SENSOR_GT        = 2,  /**< 传感器值 > threshold */
    SCHED_TRIG_SENSOR_LT        = 3,  /**< 传感器值 < threshold */
    SCHED_TRIG_SYSTEM_EVENT     = 4,  /**< 系统事件（如充电/低电） */
} sched_trig_type_t;

typedef struct {
    bool              active;
    char              app_id[SCHED_APP_ID_MAX];
    sched_trig_type_t trig_type;
    uint8_t           sensor_id;
    int32_t           threshold;
    uint32_t          period_sec;
    uint32_t          last_fire_sec;
    uint32_t          fire_count;
} sched_bg_slot_t;

#define SCHED_WEB_SLOTS_MAX 4

typedef struct {
    bool     active;
    char     service_id[24];
    char     query_or_prompt[160];
    uint32_t trigger_count;
} sched_web_slot_t;

typedef struct {
    bool             fg_running;
    char             fg_app_id[SCHED_APP_ID_MAX];
    uint32_t         fg_Kill_count;
    sched_bg_slot_t  bg[SCHED_BG_SLOTS_MAX];
    sched_web_slot_t web_slots[SCHED_WEB_SLOTS_MAX];
    int32_t          pmem[SCHED_PMEM_SLOTS];
    bool             pmem_dirty;
} app_scheduler_t;

void app_scheduler_init(app_scheduler_t* s);

/**
 * @brief 判定按键手势是否属于系统保留按键，若为 KEY3 长按则自动强杀前台技能。
 */
sched_key_policy_t app_scheduler_filter_key(app_scheduler_t* s,
                                            sched_key_id_t key,
                                            sched_key_mode_t mode);

bool app_scheduler_start_fg(app_scheduler_t* s, const char* app_id);
void app_scheduler_stop_fg(app_scheduler_t* s);

/**
 * @brief 注册或更新一个后台触发技能（最多 3 个并发后台槽）。
 */
bool app_scheduler_register_bg(app_scheduler_t* s, const char* app_id,
                               sched_trig_type_t trig_type,
                               uint8_t sensor_id, int32_t threshold,
                               uint32_t period_sec);

bool app_scheduler_unregister_bg(app_scheduler_t* s, const char* app_id);

/**
 * @brief 轮询后台触发槽，返回本轮命中的后台技能 ID 列表（最多 3 个）。
 */
size_t app_scheduler_poll_bg(app_scheduler_t* s, uint32_t now_sec,
                             uint8_t changed_sensor_id, int32_t sensor_val,
                             const char** out_triggered_ids, size_t max_out);

/**
 * @brief 技能持久化 KV (`pmem_wr` / `pmem_rd`) 与 JSON 序列化（落盘 `/ailib/apps/<id>/pmem.json`）。
 */
bool    app_scheduler_pmem_write(app_scheduler_t* s, uint8_t key, int32_t val);
int32_t app_scheduler_pmem_read(const app_scheduler_t* s, uint8_t key, int32_t def_val);
bool    app_scheduler_pmem_to_json(const app_scheduler_t* s, char* out, size_t cap);
bool    app_scheduler_pmem_from_json(app_scheduler_t* s, const char* json, size_t len);

/**
 * @brief 沙箱扩展画布原语 (`cv_clear` / `cv_rect` / `cv_line` / `cv_circle` / `cv_text`) 与时间格式化 (`fmt_time`)。
 */
void app_scheduler_cv_clear(ui_render_t* r, uint16_t rgb565);
void app_scheduler_cv_rect(ui_render_t* r, int x, int y, int w, int h, uint16_t rgb565);
void app_scheduler_cv_line(ui_render_t* r, int x0, int y0, int x1, int y1, uint16_t rgb565);
void app_scheduler_cv_circle(ui_render_t* r, int cx, int cy, int radius, uint16_t rgb565, bool fill);
void app_scheduler_cv_text(ui_render_t* r, int x, int y, const char* text, uint16_t fg, uint16_t bg);
size_t app_scheduler_fmt_value(const char* label, int32_t val, const char* unit, char* out, size_t cap);

/**
 * @brief v0.16.0：沙箱网络工具/AI绘图槽绑定与触发（绕过 SandboxVM 64 字节字符串限制）。
 */
bool app_scheduler_bind_web_slot(app_scheduler_t* s, uint8_t slot_idx,
                                 const char* service_id, const char* query_or_prompt);
const sched_web_slot_t* app_scheduler_trigger_web_slot(app_scheduler_t* s, uint8_t slot_idx);

#ifdef __cplusplus
}
#endif

#endif /* CPET_APP_SCHEDULER_H */
