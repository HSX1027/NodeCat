/**
 * @file ui_lvgl_app.h
 * @brief CyberPet OS 2.0 LVGL 8.4 统一产品 UI 主入口
 */
#ifndef UI_LVGL_APP_H
#define UI_LVGL_APP_H

#ifdef __cplusplus
extern "C" {
#endif

#include "lvgl.h"
#include "ui_lvgl_model.h"
#include "overlay_skill_stage.h"

/**
 * @brief 初始化 CyberPet OS 2.0 LVGL UI（双主屏 Tileview + 应用全屏层 + 欢迎页 + 全屏浮层）
 * @param parent 根屏幕对象（传 NULL 则使用 lv_scr_act()）
 * @param initial_model 初始数据模型（可为 NULL，使用默认空状态）
 * @param callbacks 事件回调表（可为 NULL）
 */
void cpet_ui_init(lv_obj_t *parent,
                  const cpet_ui_model_t *initial_model,
                  const cpet_ui_callbacks_t *callbacks);

/**
 * @brief 便捷入口：在默认根屏幕上初始化 CyberPet LVGL 8.4 产品 UI
 */
void ui_lvgl_app_init(const cpet_ui_model_t *initial_model,
                      const cpet_ui_callbacks_t *callbacks);

/**
 * @brief 使用最新数据快照刷新所有可见组件与状态
 */
void cpet_ui_refresh(const cpet_ui_model_t *model);

/**
 * @brief 真机兼容 API：切换到指定页面（会自动关闭应用浮层或打开对应应用）
 */
void cpet_ui_set_page(cpet_page_id_t page, bool anim);

/**
 * @brief 真机兼容 API：获取当前页面索引
 */
cpet_page_id_t cpet_ui_get_page(void);

/**
 * @brief OS 2.0 导航 API：切换到指定主屏或全屏应用视图
 */
void cpet_ui_set_os_view(cpet_os_view_t view, bool anim);

/**
 * @brief OS 2.0 导航 API：获取当前 OS 视图
 */
cpet_os_view_t cpet_ui_get_os_view(void);

/**
 * @brief 主动触发播放 30s 电影级冷启动动画（first_setup=true 进向导，false 进锁屏）
 */
void cpet_ui_trigger_boot_anim(bool first_setup);

/**
 * @brief 重播 OOBE 开机向导（播放开机动画后进入网络配置向导 page_welcome）
 */
void cpet_ui_replay_oobe(void);

/**
 * @brief 查询当前开机动画是否正在播放（供主循环切换 1ms 高帧率节拍）
 */
bool cpet_ui_is_boot_anim_active(void);

/**
 * @brief 触发全局拍一拍弹窗浮层（4 秒后自动隐藏，任意页面/锁屏可见）
 */
void cpet_ui_show_poke_overlay(const char *sender_name,
                                uint8_t screen_style,
                                uint32_t accent_rgb,
                                const char *custom_text);

/**
 * @brief 更新实验微技能运行舞台浮层（控制显示/文本/情绪/AI绘图画布）
 */
void cpet_ui_update_skill_stage(const cpet_skill_stage_state_t *state);

/**
 * @brief 隐藏实验微技能运行舞台浮层
 */
void cpet_ui_hide_skill_stage(void);

#ifdef __cplusplus
}
#endif

#endif /* UI_LVGL_APP_H */
