#ifndef CPET_UI_PAGES_H
#define CPET_UI_PAGES_H

/**
 * @file ui_pages.h
 * @brief 5 页桌面与交互界面体系（Desktop / Chat / Skills / Settings / Dreams）
 *
 * 页面定义（410×502 AMOLED 屏幕）：
 *   - 顶部常驻状态栏（`y = 0..31`）：显示宠物自称（“猫”或用户所取名）、心情、Wi-Fi、蓝牙 A2DP、电量与页码指示点。
 *   - `UI_PAGE_DESKTOP` (0)：赛博猫大表情 + 气泡台词 (`say`) + 当前前台运行技能迷你卡片 + 底部快捷提示。
 *   - `UI_PAGE_CHAT`    (1)：最近 6 轮对话流（`人:` vs `<猫名>:`）+ 底部语音/触屏打字/建技能按钮栏。
 *   - `UI_PAGE_SKILLS`  (2)：已安装 AI 技能列表（运行/停止、回滚上一版、导出 `.cpskill`、请猫写新技能）。
 *   - `UI_PAGE_SETTINGS`(3)：Pet ID、宠物名字 (`[改名]`)、对用户称呼 (`人` 锁定)、配网、API Key、蓝牙耳机、亮度、身份备份。
 *   - `UI_PAGE_DREAMS`  (4)：白日梦日记 (`daydream`) 与关于“人”的核心记忆卡片 (`core.json`)。
 *
 * 导航约定：
 *   - 左滑 (`SWIPE_LEFT`) 或单击 `KEY1`：下一页 `(page + 1) % 5`
 *   - 右滑 (`SWIPE_RIGHT`)：上一页 `(page + 4) % 5`
 *   - 任意非桌面页单击 `KEY4`：一键返回 `UI_PAGE_DESKTOP`
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "ui_render.h"
#include "ui_theme.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UI_PAGE_MAX_CHAT_TURNS   6
#define UI_PAGE_MAX_SKILLS       8
#define UI_PAGE_MAX_DREAMS       4
#define UI_PAGE_MAX_MUSIC_ROWS   6
#define UI_STATUS_BAR_H          32

typedef enum {
    UI_PAGE_DESKTOP  = 0,
    UI_PAGE_MUSIC    = 1,
    UI_PAGE_CHAT     = 2,
    UI_PAGE_SKILLS   = 3,
    UI_PAGE_SETTINGS = 4,
    UI_PAGE_DREAMS   = 5,
    UI_PAGE_COUNT    = 6
} ui_page_id_t;

typedef enum {
    UI_NAV_NONE = 0,
    UI_NAV_SWIPE_LEFT,
    UI_NAV_SWIPE_RIGHT,
    UI_NAV_KEY1_CLICK,   /* 循环切页 */
    UI_NAV_KEY4_CLICK    /* 返回桌面 */
} ui_nav_event_t;

typedef struct {
    bool is_user;        /* true = "人", false = 宠物自称 ("猫" 或用户所取名) */
    char text[128];
} ui_chat_turn_t;

typedef struct {
    char    app_id[24];
    int     version;
    bool    running;
    bool    crashed;
} ui_skill_item_t;

typedef struct {
    char     pet_id[20];          /* "CP-XXXX-XXXX-XXXX" */
    char     pet_name[32];        /* 为空时自动显示为 "猫" */
    char     owner_call[24];      /* 猫对用户的称呼，为空时显示为 "人" */
    uint8_t  face;                /* 0..5 对应 Face 枚举 */
    char     mood_label[16];      /* 如 "HAPPY" / "CURIOUS" */
    char     bubble_text[160];    /* 桌面气泡台词 */
    char     fg_skill_id[24];     /* 当前前台运行的技能名（空表示无） */
    int      wifi_state;          /* 0=未配, 1=连接中, 2=在线 */
    bool     a2dp_connected;      /* 蓝牙耳机是否已连接 */
    uint8_t  battery_pct;         /* 0..100 */
    bool     charging;
    bool     tts_enabled;
    uint8_t  brightness;

    size_t          chat_count;
    ui_chat_turn_t  chat[UI_PAGE_MAX_CHAT_TURNS];

    size_t          skill_count;
    ui_skill_item_t skills[UI_PAGE_MAX_SKILLS];

    size_t          dream_count;
    char            dreams[UI_PAGE_MAX_DREAMS][128];
    char            core_memory_summary[160];
    char            theme_line[96];   /* 设置页显示的当前主题一行（由 ui_shell 填） */
    uint32_t        now_ms;           /* 渲染时刻（图案动画用） */

    /* 设置页锁屏与壁纸交互状态（由 ui_shell 同步） */
    bool            lock_enabled;
    bool            pin_enabled;
    uint16_t        screen_off_sec;
    uint16_t        aod_timeout_sec;
    uint8_t         wallpaper_id;
    uint8_t         settings_cursor;  /* 0..6 当前选中设置项 */
    char            settings_msg[48]; /* 设置操作反馈 */

    /* 音乐播放页与 USB U 盘模式状态（零初始化向后兼容） */
    bool            bt_connected;     /* 蓝牙耳机是否已连接 */
    uint8_t         a2dp_buf_pct;     /* 音频缓冲百分比 0..100 */
    bool            music_playing;
    bool            music_paused;
    uint8_t         music_vol;        /* 0..100 */
    uint16_t        music_count;      /* 曲库总数 */
    uint16_t        music_index;      /* 当前选中/播放索引 */
    char            music_title[48];  /* 当前曲名 */
    uint8_t         music_list_n;     /* 当前页可见条数 0..6 */
    char            music_list[UI_PAGE_MAX_MUSIC_ROWS][36];
    uint16_t        music_list_base;  /* 当前页起始索引 */
    bool            usb_msc_active;   /* U 盘模式是否开启 */
    char            usb_msc_hint[48]; /* 状态提示 */
} ui_pages_model_t;

#define UI_SETTINGS_ITEM_COUNT 7

typedef enum {
    UI_MUSIC_HIT_NONE = 0,
    UI_MUSIC_HIT_ROW,        /* 命中曲目行：*out_row = 0..5 */
    UI_MUSIC_HIT_PREV,
    UI_MUSIC_HIT_PLAY_PAUSE,
    UI_MUSIC_HIT_NEXT,
    UI_MUSIC_HIT_VOL_DOWN,
    UI_MUSIC_HIT_RESCAN,
    UI_MUSIC_HIT_VOL_UP
} ui_music_hit_t;

/** 音乐页触摸命中检测 */
ui_music_hit_t ui_pages_music_hit_test(int x, int y, int* out_row);

/** 设置页 7 张卡片触摸命中检测：返回 0..6，未命中返回 -1 */
int ui_pages_settings_hit_test(int x, int y);

/** 返回设置页第 idx 项卡片的垂直中心 y 坐标（越界返回 -1） */
int ui_pages_settings_item_y(int idx);

/** 使页面渲染缓存失效（锁屏解锁/软键盘关闭后强制整屏重绘一次） */
void ui_pages_render_invalidate(void);

/** 页面英文/中文标题 */
const char* ui_page_title(ui_page_id_t page);

/** 纯函数：处理导航事件并返回切换后的页面 ID */
ui_page_id_t ui_pages_navigate(ui_page_id_t current, ui_nav_event_t ev);

/** 初始化页面数据模型默认值 */
void ui_pages_model_init(ui_pages_model_t* m);

/** 追加一条对话记录（超出 6 条时自动滚动保留最新 6 条） */
void ui_pages_push_chat(ui_pages_model_t* m, bool is_user, const char* text);

/** 渲染顶部 32px 常驻状态栏 */
void ui_pages_render_status_bar(ui_render_t* r, ui_page_id_t page, const ui_pages_model_t* m);

/** 桌面像素猫活动区（屏幕坐标），由当前主题布局决定。 */
void ui_pages_desktop_stage(const ui_theme_t* t, int* x, int* y, int* w, int* h);

/** 渲染指定页面到 410×502 画布。颜色、形状、图案、布局全部读 ui_theme_active()；桌面像素猫由 ui_shell 叠加。 */
void ui_pages_render(ui_render_t* r, ui_page_id_t page, const ui_pages_model_t* m);

#ifdef __cplusplus
}
#endif

#endif /* CPET_UI_PAGES_H */
