/**
 * @file ui_pages.h
 * @brief CyberPet OS 2.0 可插拔页面与全屏浮层模块接口声明
 */
#ifndef UI_PAGES_H
#define UI_PAGES_H

#ifdef __cplusplus
extern "C" {
#endif

#include "lvgl.h"
#include "ui_lvgl_model.h"

/* ── 欢迎页 ── */
typedef struct cpet_page_welcome cpet_page_welcome_t;
cpet_page_welcome_t *cpet_page_welcome_create(lv_obj_t *parent, const cpet_ui_callbacks_t *cbs);
void cpet_page_welcome_update(cpet_page_welcome_t *page, const cpet_ui_model_t *m);
lv_obj_t *cpet_page_welcome_root(cpet_page_welcome_t *page);

/* ── 主屏 1: 陪伴对话 ── */
typedef struct cpet_page_companion cpet_page_companion_t;
cpet_page_companion_t *cpet_page_companion_create(lv_obj_t *parent, const cpet_ui_callbacks_t *cbs);
void cpet_page_companion_update(cpet_page_companion_t *page, const cpet_ui_model_t *m);

/* ── 主屏 2: 2列大卡片应用桌面（含自定义壁纸 + 长按菜单） ── */
typedef void (*cpet_nav_cb_t)(cpet_os_view_t target, int8_t arg, void *ud);

typedef struct cpet_page_desktop cpet_page_desktop_t;
cpet_page_desktop_t *cpet_page_desktop_create(lv_obj_t *parent,
                                              const cpet_ui_callbacks_t *cbs,
                                              cpet_nav_cb_t on_nav,
                                              void *nav_ud);
void cpet_page_desktop_update(cpet_page_desktop_t *page, const cpet_ui_model_t *m);

/* ── 应用: VibeCoding IDE (会话列表 + 单应用调试双视图) ── */
typedef struct cpet_page_ai_lab cpet_page_ai_lab_t;
cpet_page_ai_lab_t *cpet_page_ai_lab_create(lv_obj_t *parent,
                                            const cpet_ui_callbacks_t *cbs,
                                            cpet_nav_cb_t on_nav,
                                            void *nav_ud);
void cpet_page_ai_lab_update(cpet_page_ai_lab_t *page, const cpet_ui_model_t *m);
void cpet_page_ai_lab_set_view(cpet_page_ai_lab_t *page, bool debug_view, uint8_t app_idx);

/* ── 应用: 壁纸库 ── */
typedef struct cpet_page_wallpaper cpet_page_wallpaper_t;
cpet_page_wallpaper_t *cpet_page_wallpaper_create(lv_obj_t *parent,
                                                  const cpet_ui_callbacks_t *cbs,
                                                  cpet_nav_cb_t on_nav,
                                                  void *nav_ud);
void cpet_page_wallpaper_update(cpet_page_wallpaper_t *page, const cpet_ui_model_t *m);

/* ── 应用: 宠物空间（原主桌面精修） ── */
typedef struct cpet_page_home cpet_page_home_t;
cpet_page_home_t *cpet_page_home_create(lv_obj_t *parent,
                                        const cpet_ui_callbacks_t *cbs,
                                        cpet_nav_cb_t on_nav,
                                        void *nav_ud);
void cpet_page_home_update(cpet_page_home_t *page, const cpet_ui_model_t *m);

/* ── 应用: 蓝牙音乐播放器 ── */
typedef struct cpet_page_music cpet_page_music_t;
cpet_page_music_t *cpet_page_music_create(lv_obj_t *parent,
                                          const cpet_ui_callbacks_t *cbs,
                                          cpet_nav_cb_t on_nav,
                                          void *nav_ud);
void cpet_page_music_update(cpet_page_music_t *page, const cpet_ui_model_t *m);

/* ── 应用: 系统设置 ── */
typedef struct cpet_page_settings cpet_page_settings_t;
cpet_page_settings_t *cpet_page_settings_create(lv_obj_t *parent,
                                                const cpet_ui_callbacks_t *cbs,
                                                cpet_nav_cb_t on_nav,
                                                void *nav_ud);
void cpet_page_settings_update(cpet_page_settings_t *page, const cpet_ui_model_t *m);

/* ── 应用: 设备状态 ── */
typedef struct cpet_page_status cpet_page_status_t;
cpet_page_status_t *cpet_page_status_create(lv_obj_t *parent,
                                            const cpet_ui_callbacks_t *cbs,
                                            cpet_nav_cb_t on_nav,
                                            void *nav_ud);
void cpet_page_status_update(cpet_page_status_t *page, const cpet_ui_model_t *m);

/* ── 应用: 寻伴雷达 ── */
typedef struct cpet_page_radar cpet_page_radar_t;
cpet_page_radar_t *cpet_page_radar_create(lv_obj_t *parent,
                                          const cpet_ui_callbacks_t *cbs,
                                          cpet_nav_cb_t on_nav,
                                          void *nav_ud);
void cpet_page_radar_update(cpet_page_radar_t *page, const cpet_ui_model_t *m);

/* ── 四态锁屏与 USB-MSC 全屏浮层 ── */
typedef struct cpet_overlay_lock cpet_overlay_lock_t;
cpet_overlay_lock_t *cpet_overlay_lock_create(lv_obj_t *parent, const cpet_ui_callbacks_t *cbs);
void cpet_overlay_lock_update(cpet_overlay_lock_t *ov, const cpet_ui_model_t *m);

/* ── 全局拍一拍弹窗浮层（任意页面/锁屏可见，4 秒自动隐藏） ── */
typedef struct cpet_overlay_poke cpet_overlay_poke_t;
cpet_overlay_poke_t *cpet_overlay_poke_create(lv_obj_t *parent);
void cpet_overlay_poke_show(cpet_overlay_poke_t *ov,
                            const char *sender_name,
                            uint8_t screen_style,
                            uint32_t accent_rgb,
                            const char *custom_text);
void cpet_overlay_poke_hide(cpet_overlay_poke_t *ov);

#ifdef __cplusplus
}
#endif

#endif /* UI_PAGES_H */
