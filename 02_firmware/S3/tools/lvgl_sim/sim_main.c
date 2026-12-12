/**
 * @file sim_main.c
 * @brief CyberPet OS 2.0 LVGL 8.4 宿主机无头渲染器：导出 12 帧 410x502 RGB565 帧缓冲
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lvgl.h"
#include "ui_lvgl_app.h"

#define SIM_W CPET_SCREEN_W
#define SIM_H CPET_SCREEN_H

static uint16_t s_fb[SIM_W * SIM_H];
static lv_color_t s_draw_buf1[SIM_W * 64];
static lv_disp_draw_buf_t s_disp_buf;
static lv_disp_drv_t s_disp_drv;

static void sim_flush_cb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_p)
{
    int32_t x, y;
    for (y = area->y1; y <= area->y2; y++) {
        if (y < 0 || y >= SIM_H) continue;
        for (x = area->x1; x <= area->x2; x++) {
            if (x >= 0 && x < SIM_W) {
                s_fb[y * SIM_W + x] = color_p->full;
            }
            color_p++;
        }
    }
    lv_disp_flush_ready(drv);
}

static void render_and_dump(const char *out_dir, const char *filename)
{
    lv_tick_inc(50);
    lv_timer_handler();
    lv_obj_invalidate(lv_scr_act());
    lv_refr_now(NULL);

    char path[512];
    snprintf(path, sizeof(path), "%s/%s", out_dir, filename);
    FILE *fp = fopen(path, "wb");
    if (!fp) {
        fprintf(stderr, "ERROR: cannot open %s for writing\n", path);
        exit(1);
    }
    fwrite(s_fb, sizeof(uint16_t), SIM_W * SIM_H, fp);
    fclose(fp);
    printf("Rendered %s (%dx%d RGB565)\n", path, SIM_W, SIM_H);
}

static void fill_os2_demo_model(cpet_ui_model_t *m)
{
    memset(m, 0, sizeof(*m));

    m->show_welcome = false;

    snprintf(m->time_str, sizeof(m->time_str), "17:30");
    snprintf(m->date_str, sizeof(m->date_str), "12月06日 星期日");
    m->battery_pct = 86;
    m->battery_mv  = 3980;
    m->charging    = false;
    m->wifi_connected = true;
    snprintf(m->wifi_ssid, sizeof(m->wifi_ssid), "Campus-5G");
    m->bt_connected = true;
    snprintf(m->bt_device, sizeof(m->bt_device), "AirPods Pro");

    /* 宠物空间 */
    m->mood = CPET_MOOD_HAPPY;
    snprintf(m->pet_name, sizeof(m->pet_name), "猫");
    snprintf(m->mood_label, sizeof(m->mood_label), "心情愉悦");
    snprintf(m->energy_label, sizeof(m->energy_label), "活力 92%%");
    snprintf(m->pet_bubble, sizeof(m->pet_bubble), "晚自习加油！要不要开启 25 分钟番茄钟？");

    /* 陪伴对话 + 共享记忆 */
    m->memory_synced = true;
    m->companion_msg_count = 4;
    m->companion_msgs[0].is_user = true;
    snprintf(m->companion_msgs[0].text, 140, "晚上想专心写会儿高数作业");
    m->companion_msgs[1].is_user = false;
    snprintf(m->companion_msgs[1].text, 140,
             "记得你习惯 25 分钟番茄钟，已记住，需要我帮你调一下桌面上的番茄钟吗？");
    m->companion_msgs[2].is_user = true;
    snprintf(m->companion_msgs[2].text, 140, "好呀，顺便帮我准备点白噪音");
    m->companion_msgs[3].is_user = false;
    snprintf(m->companion_msgs[3].text, 140,
             "已备好「雨天白噪音」，点桌面番茄钟或音乐即可开始。");

    m->typing_mode = false;
    snprintf(m->typing_pinyin, sizeof(m->typing_pinyin), "fan qie");
    snprintf(m->typing_candidates[0], 16, "1 番茄");
    snprintf(m->typing_candidates[1], 16, "2 番茄钟");
    snprintf(m->typing_candidates[2], 16, "3 返校");
    snprintf(m->typing_candidates[3], 16, "4 繁星");

    /* 蓝牙音乐 */
    m->music_playing = true;
    m->music_volume = 75;
    m->music_buffer_pct = 92;
    m->music_track_idx = 1;
    m->music_track_count = 6;
    m->music_elapsed_sec = 134;

    snprintf(m->tracks[0].title, 48, "夜空中最亮的星");
    snprintf(m->tracks[0].artist, 36, "逃跑计划");
    m->tracks[0].duration_sec = 252;

    snprintf(m->tracks[1].title, 48, "晴天 (Live)");
    snprintf(m->tracks[1].artist, 36, "周杰伦 · 收藏歌单");
    m->tracks[1].duration_sec = 269;

    snprintf(m->tracks[2].title, 48, "起风了");
    snprintf(m->tracks[2].artist, 36, "买辣椒也用券");
    m->tracks[2].duration_sec = 325;

    snprintf(m->tracks[3].title, 48, "稻香");
    snprintf(m->tracks[3].artist, 36, "周杰伦");
    m->tracks[3].duration_sec = 223;

    snprintf(m->tracks[4].title, 48, "海阔天空");
    snprintf(m->tracks[4].artist, 36, "Beyond");
    m->tracks[4].duration_sec = 326;

    snprintf(m->tracks[5].title, 48, "雨天白噪音");
    snprintf(m->tracks[5].artist, 36, "自习专注频道");
    m->tracks[5].duration_sec = 600;

    /* AI 工坊 / VibeCoding IDE */
    m->ai_online = true;
    snprintf(m->ai_model, sizeof(m->ai_model), "DeepSeek");
    snprintf(m->ai_user_msg, sizeof(m->ai_user_msg), "帮我写个 25 分钟番茄钟技能");
    snprintf(m->ai_reply_msg, sizeof(m->ai_reply_msg),
             "已生成本地技能「番茄钟」，支持息屏倒计时与休息护眼提醒。");

    m->skill_count = 3;
    snprintf(m->skills[0].name, 32, "番茄钟");
    snprintf(m->skills[0].summary, 64, "25分钟专注 · 深蓝高对比");
    m->skills[0].running = true;
    snprintf(m->skills[1].name, 32, "背单词");
    snprintf(m->skills[1].summary, 64, "今日20词 · 四级闪卡");
    m->skills[1].running = false;
    snprintf(m->skills[2].name, 32, "快捷计时");
    snprintf(m->skills[2].summary, 64, "课间 5 分钟倒计时");
    m->skills[2].running = false;

    m->ide_session_count = 3;
    snprintf(m->ide_sessions[0].app_name, 32, "番茄钟");
    m->ide_sessions[0].version = 2;
    m->ide_sessions[0].running = true;
    snprintf(m->ide_sessions[0].summary, 64, "25分钟");

    snprintf(m->ide_sessions[1].app_name, 32, "背单词");
    m->ide_sessions[1].version = 1;
    m->ide_sessions[1].running = false;
    snprintf(m->ide_sessions[1].summary, 64, "今日20词");

    snprintf(m->ide_sessions[2].app_name, 32, "快捷计时");
    m->ide_sessions[2].version = 1;
    m->ide_sessions[2].running = false;
    snprintf(m->ide_sessions[2].summary, 64, "5分钟倒计时");

    m->ide_active_idx = 0;
    m->ide_debug_view = false;
    m->ide_debug_count = 3;
    m->ide_debug_msgs[0].is_user = true;
    snprintf(m->ide_debug_msgs[0].text, 140, "帮我把番茄钟改成 25 分钟，用深蓝高对比界面");
    m->ide_debug_msgs[1].is_user = false;
    snprintf(m->ide_debug_msgs[1].text, 140,
             "已更新至 v2：调整为 25 分钟专注倒计时，并优化 OLED 深蓝高对比。");
    m->ide_debug_msgs[2].is_user = true;
    snprintf(m->ide_debug_msgs[2].text, 140, "加上息屏护眼休息提醒");

    snprintf(m->ide_build_status, sizeof(m->ide_build_status), "构建通过 · v2 已就绪");
    snprintf(m->ide_memory_hint, sizeof(m->ide_memory_hint), "已应用共享记忆：深蓝高对比 · 25分钟");

    /* 设置与壁纸 */
    m->lock_enabled = true;
    m->pin_configured = true;
    m->pin_length = 4;
    snprintf(m->screen_off_label, sizeof(m->screen_off_label), "30 秒");
    snprintf(m->aod_dur_label, sizeof(m->aod_dur_label), "5 分钟");
    m->wallpaper_idx = 0;
    snprintf(m->wallpaper_name, sizeof(m->wallpaper_name), "星夜.jpg");
    snprintf(m->ap_ssid, sizeof(m->ap_ssid), "CyberPet-Setup");

    m->wallpaper_dual_set = true;
    m->desktop_wallpaper_idx = 0; /* 星夜.jpg */
    m->lock_wallpaper_idx = 1;    /* 极光山脉.jpg */
    m->wallpaper_picker_sel = 0;

    /* 设备状态 */
    snprintf(m->fw_version, sizeof(m->fw_version), "v2.0.0-S3");
    snprintf(m->arch_name, sizeof(m->arch_name), "ESP32-S3 + ESP32-PICO");
    snprintf(m->device_id, sizeof(m->device_id), "CP-A301-8F2C");
    m->tf_mounted = true;
    m->tf_free_mb = 115;
    m->tf_total_mb = 256;
    snprintf(m->sensor_status, sizeof(m->sensor_status), "未装配");

    m->overlay = CPET_OVERLAY_NONE;
    m->pin_entered_digits = 2;
    m->pin_error_hint = false;
    snprintf(m->lock_notif, sizeof(m->lock_notif), "晴天 (Live) · 番茄钟专注中");
}

int main(int argc, char **argv)
{
    const char *out_dir = (argc >= 2) ? argv[1] : "out_raw";

    lv_init();
    lv_disp_draw_buf_init(&s_disp_buf, s_draw_buf1, NULL, SIM_W * 64);
    lv_disp_drv_init(&s_disp_drv);
    s_disp_drv.hor_res = SIM_W;
    s_disp_drv.ver_res = SIM_H;
    s_disp_drv.flush_cb = sim_flush_cb;
    s_disp_drv.draw_buf = &s_disp_buf;
    lv_disp_drv_register(&s_disp_drv);

    cpet_ui_model_t model;
    fill_os2_demo_model(&model);
    cpet_ui_init(NULL, &model, NULL);

    /* 1. 主屏 1：陪伴对话（常态） */
    cpet_ui_set_os_view(CPET_OS_VIEW_COMPANION, false);
    model.typing_mode = false;
    cpet_ui_refresh(&model);
    render_and_dump(out_dir, "01_companion_chat.rgb565");

    /* 2. 主屏 1：陪伴对话（打字输入态） */
    model.typing_mode = true;
    cpet_ui_refresh(&model);
    render_and_dump(out_dir, "02_companion_typing.rgb565");
    model.typing_mode = false;

    /* 3. 主屏 2：应用桌面（2列大卡片 + 自定义壁纸底图） */
    cpet_ui_set_os_view(CPET_OS_VIEW_DESKTOP, false);
    model.desktop_longpress_open = false;
    cpet_ui_refresh(&model);
    render_and_dump(out_dir, "03_desktop.rgb565");

    /* 4. 主屏 2：长按 AI 卡片磨砂操作菜单 */
    model.desktop_longpress_open = true;
    model.desktop_longpress_idx = 0;
    cpet_ui_refresh(&model);
    render_and_dump(out_dir, "04_desktop_longpress.rgb565");
    model.desktop_longpress_open = false;

    /* 5. VibeCoding IDE 视图 A：会话列表 */
    model.ide_debug_view = false;
    cpet_ui_set_os_view(CPET_OS_VIEW_IDE_SESSIONS, false);
    cpet_ui_refresh(&model);
    render_and_dump(out_dir, "05_ide_sessions.rgb565");

    /* 6. VibeCoding IDE 视图 B：单应用调试会话 */
    model.ide_debug_view = true;
    cpet_ui_set_os_view(CPET_OS_VIEW_IDE_DEBUG, false);
    cpet_ui_refresh(&model);
    render_and_dump(out_dir, "06_ide_debug.rgb565");

    /* 7. 壁纸库 */
    cpet_ui_set_os_view(CPET_OS_VIEW_WALLPAPER, false);
    cpet_ui_refresh(&model);
    render_and_dump(out_dir, "07_wallpaper_picker.rgb565");

    /* 8. 蓝牙音乐播放器 */
    cpet_ui_set_os_view(CPET_OS_VIEW_MUSIC, false);
    cpet_ui_refresh(&model);
    render_and_dump(out_dir, "08_music.rgb565");

    /* 9. 系统设置 */
    cpet_ui_set_os_view(CPET_OS_VIEW_SETTINGS, false);
    cpet_ui_refresh(&model);
    render_and_dump(out_dir, "09_settings.rgb565");

    /* 10. 锁屏壁纸 */
    model.overlay = CPET_OVERLAY_LOCK_WALLPAPER;
    cpet_ui_refresh(&model);
    render_and_dump(out_dir, "10_lock_wallpaper.rgb565");

    /* 11. PIN 密码输入 */
    model.overlay = CPET_OVERLAY_PIN_ENTRY;
    model.pin_entered_digits = 2;
    cpet_ui_refresh(&model);
    render_and_dump(out_dir, "11_lock_pin.rgb565");

    /* 12. 宠物空间 */
    model.overlay = CPET_OVERLAY_NONE;
    cpet_ui_set_os_view(CPET_OS_VIEW_PET_SPACE, false);
    cpet_ui_refresh(&model);
    render_and_dump(out_dir, "12_pet_space.rgb565");

    return 0;
}
