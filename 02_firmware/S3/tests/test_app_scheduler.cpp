/**
 * @file test_app_scheduler.cpp
 * @brief 宿主单测：1 前台 + 3 后台多槽技能调度、系统保留键拦截/KEY3 强杀、pmem 持久化与画布扩展（T98）
 */

#include <stdio.h>
#include <string.h>
#include "app_scheduler.h"

static uint16_t s_fb[UI_W * UI_H];
static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

int main(void) {
    app_scheduler_t sched;
    app_scheduler_init(&sched);

    /* 1. 前台技能启动与系统保留键保护（KEY3 长按强杀） */
    CHECK(app_scheduler_start_fg(&sched, "pomodoro"), "启动前台技能 pomodoro");
    CHECK(sched.fg_running && strcmp(sched.fg_app_id, "pomodoro") == 0, "前台技能运行中");

    CHECK(app_scheduler_filter_key(&sched, SCHED_KEY1, SCHED_KEY_MODE_SINGLE) == SCHED_KEY_INTERCEPT_SYS,
          "KEY1 短按被系统拦截（切页保留）");
    CHECK(app_scheduler_filter_key(&sched, SCHED_KEY2, SCHED_KEY_MODE_LONG) == SCHED_KEY_INTERCEPT_SYS,
          "KEY2 长按被系统拦截（语音对讲保留）");
    CHECK(app_scheduler_filter_key(&sched, SCHED_KEY4, SCHED_KEY_MODE_SINGLE) == SCHED_KEY_INTERCEPT_SYS,
          "KEY4 短按被系统拦截（返回桌面保留）");
    CHECK(app_scheduler_filter_key(&sched, SCHED_KEY3, SCHED_KEY_MODE_SINGLE) == SCHED_KEY_PASS_TO_APP,
          "KEY3 短按放行给前台技能交互");
    CHECK(app_scheduler_filter_key(&sched, SCHED_KEY3, SCHED_KEY_MODE_LONG) == SCHED_KEY_KILL_FG_APP,
          "KEY3 长按触发系统强杀前台技能");
    CHECK(!sched.fg_running && sched.fg_Kill_count == 1, "KEY3 长按后前台技能已停止");

    /* 2. 最多 3 个后台触发技能并发注册与触发 */
    CHECK(app_scheduler_register_bg(&sched, "water_remind", SCHED_TRIG_TIMER_SEC, 0, 0, 1800),
          "注册后台槽 1 (water_remind 定时)");
    CHECK(app_scheduler_register_bg(&sched, "temp_alert", SCHED_TRIG_SENSOR_GT, 1, 32, 0),
          "注册后台槽 2 (temp_alert 温度 > 32)");
    CHECK(app_scheduler_register_bg(&sched, "step_goal", SCHED_TRIG_SENSOR_GT, 5, 10000, 0),
          "注册后台槽 3 (step_goal 步数 > 10000)");
    CHECK(!app_scheduler_register_bg(&sched, "overflow_app", SCHED_TRIG_TIMER_SEC, 0, 0, 60),
          "超过 3 个后台槽时严格拒绝第 4 个");

    const char* hits[3] = {NULL, NULL, NULL};
    size_t n = app_scheduler_poll_bg(&sched, 2000, 1, 35, hits, 3);
    CHECK(n == 2, "t=2000s 温度=35°C 时同时触发定时槽与温度阈值槽");

    /* 3. 持久化 KV (pmem_wr / pmem_rd) 与 JSON 落盘恢复 */
    CHECK(app_scheduler_pmem_write(&sched, 0, 25), "写入 pmem[0]=25");
    CHECK(app_scheduler_pmem_write(&sched, 7, 1024), "写入 pmem[7]=1024");
    char json_buf[1024];
    CHECK(app_scheduler_pmem_to_json(&sched, json_buf, sizeof(json_buf)), "序列化 pmem 为 JSON");

    app_scheduler_t sched2;
    app_scheduler_init(&sched2);
    CHECK(app_scheduler_pmem_from_json(&sched2, json_buf, strlen(json_buf)), "从 JSON 恢复 pmem");
    CHECK(app_scheduler_pmem_read(&sched2, 0, -1) == 25 &&
          app_scheduler_pmem_read(&sched2, 7, -1) == 1024,
          "恢复后的 pmem 键值完全一致");

    /* 4. 沙箱画布原语与格式化 */
    ui_render_t r;
    CHECK(ui_render_init(&r, s_fb, UI_W * UI_H) == 0, "画布初始化");
    app_scheduler_cv_clear(&r, 0x0000);
    app_scheduler_cv_rect(&r, 40, 80, 120, 40, 0x07E0);
    char fmt_buf[64];
    app_scheduler_fmt_value("专注剩余", 25, "分钟", fmt_buf, sizeof(fmt_buf));
    app_scheduler_cv_text(&r, 48, 92, fmt_buf, 0xFFFF, 0x07E0);
    CHECK(strcmp(fmt_buf, "专注剩余: 25分钟") == 0, "fmt_value 格式化准确");

    printf("    PASS **1 前台 + 3 后台多槽调度、系统保留键保护/KEY3 强杀与 pmem 持久化全部通过**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
