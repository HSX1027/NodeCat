/**
 * @file ui_pages.cpp
 * @brief 5 页桌面与交互界面渲染实现（Desktop / Chat / Skills / Settings / Dreams）
 *
 * v0.21.0：颜色、形状、图案、字号与桌面布局全部读 ui_theme_active()，
 *          不再有写死的颜色常量。桌面上半部分留给像素猫活动（由 ui_shell 叠加绘制）。
 */

#include "ui_pages.h"
#include "font_cjk.h"
#include "wallpaper.h"
#include <stdio.h>
#include <string.h>

#define C(rgb) ui_theme_565(rgb)

const char* ui_page_title(ui_page_id_t page) {
    switch (page) {
        case UI_PAGE_DESKTOP:  return "桌面 · 猫";
        case UI_PAGE_MUSIC:    return "音乐 · 蓝牙播放";
        case UI_PAGE_CHAT:     return "对话 · 人与猫";
        case UI_PAGE_SKILLS:   return "技能与沙箱程序";
        case UI_PAGE_SETTINGS: return "系统设置与身份";
        case UI_PAGE_DREAMS:   return "白日梦与核心记忆";
        default:               return "?";
    }
}

ui_page_id_t ui_pages_navigate(ui_page_id_t current, ui_nav_event_t ev) {
    int p = (int)current;
    if (p < 0 || p >= (int)UI_PAGE_COUNT) p = 0;
    switch (ev) {
        case UI_NAV_SWIPE_LEFT:
        case UI_NAV_KEY1_CLICK:
            return (ui_page_id_t)((p + 1) % (int)UI_PAGE_COUNT);
        case UI_NAV_SWIPE_RIGHT:
            return (ui_page_id_t)((p + (int)UI_PAGE_COUNT - 1) % (int)UI_PAGE_COUNT);
        case UI_NAV_KEY4_CLICK:
            return UI_PAGE_DESKTOP;
        case UI_NAV_NONE:
        default:
            return (ui_page_id_t)p;
    }
}

void ui_pages_model_init(ui_pages_model_t* m) {
    if (!m) return;
    memset(m, 0, sizeof(*m));
    snprintf(m->pet_id, sizeof(m->pet_id), "CP-UNSET");
    m->pet_name[0] = '\0'; /* 默认空 -> 显示为“猫” */
    m->face = 5;           /* IDLE */
    snprintf(m->mood_label, sizeof(m->mood_label), "CALM");
    snprintf(m->bubble_text, sizeof(m->bubble_text), "人，今天想一起写个什么小功能？");
    m->battery_pct = 100;
    m->tts_enabled = true;
    m->brightness  = 200;
}

void ui_pages_push_chat(ui_pages_model_t* m, bool is_user, const char* text) {
    if (!m || !text) return;
    if (m->chat_count >= UI_PAGE_MAX_CHAT_TURNS) {
        for (size_t i = 1; i < UI_PAGE_MAX_CHAT_TURNS; i++) {
            m->chat[i - 1] = m->chat[i];
        }
        m->chat_count = UI_PAGE_MAX_CHAT_TURNS - 1;
    }
    ui_chat_turn_t* t = &m->chat[m->chat_count++];
    t->is_user = is_user;
    snprintf(t->text, sizeof(t->text), "%s", text);
}

static const char* eff_cat_name(const ui_pages_model_t* m) {
    if (!m || m->pet_name[0] == '\0') return "猫";
    return m->pet_name;
}

static const char* eff_owner_call(const ui_pages_model_t* m) {
    if (!m || m->owner_call[0] == '\0') return "人";
    return m->owner_call;
}

/* 状态栏底色：在背景与面板之间，和正文区有区分 */
static uint32_t bar_color(const ui_theme_t* t) { return ui_theme_mix(t->bg, t->panel, 200); }

/* 页面标题行（y=40），左侧一条强调色竖线 */
static void draw_title(ui_render_t* r, const ui_theme_t* t, const char* title) {
    ui_render_fill_rect(r, 12, 41, 3, 16, C(t->accent));
    font_cjk_draw_text(r, 20, 41, title, C(t->accent2), C(t->bg), 16);
}

static void draw_hint(ui_render_t* r, const ui_theme_t* t, const char* hint) {
    if (!t->hint) return;
    font_cjk_draw_centered(r, UI_THEME_HINT_Y, hint, C(t->text_dim), C(t->bg), 16);
}

/* 估算一段文字在给定宽度下要几行（与 font_cjk_draw_wrapped 的折行规则一致） */
static int count_lines(const char* utf8, int max_w, uint8_t px) {
    if (!utf8 || !utf8[0] || max_w <= 0) return 0;
    int lines = 1, cur = 0;
    bool has = false;
    const char* p = utf8;
    uint32_t cp;
    while ((cp = font_utf8_next(&p)) != 0) {
        if (cp == '\r') continue;
        if (cp == '\n') { lines++; cur = 0; has = false; continue; }
        const int adv = font_cjk_glyph_advance(cp, px);
        if (cur + adv > max_w && has) { lines++; cur = 0; }
        cur += adv;
        has = true;
    }
    return lines;
}

void ui_pages_desktop_stage(const ui_theme_t* t, int* x, int* y, int* w, int* h) {
    ui_desk_layout_t lay;
    if (!t) t = ui_theme_active();
    ui_theme_desk_layout(t, &lay);
    if (x) *x = 8;
    if (y) *y = lay.stage_y;
    if (w) *w = UI_W - 16;
    if (h) *h = lay.stage_h;
}

void ui_pages_render_status_bar(ui_render_t* r, ui_page_id_t page, const ui_pages_model_t* m) {
    if (!r || !m) return;
    const ui_theme_t* t = ui_theme_active();
    const uint32_t bar = bar_color(t);
    ui_render_fill_rect(r, 0, 0, UI_W, UI_STATUS_BAR_H, C(bar));
    ui_render_fill_rect(r, 0, UI_STATUS_BAR_H - 1, UI_W, 1, C(t->edge));

    /* 左侧：宠物名字（默认“猫”）+ 心情 */
    char left_buf[64];
    snprintf(left_buf, sizeof(left_buf), "%s [%s]", eff_cat_name(m),
             m->mood_label[0] ? m->mood_label : "CALM");
    font_cjk_draw_text(r, 10, 8, left_buf, C(t->accent), C(bar), 16);

    /* 中部：页码指示点（自动居中适配 6 页） */
    const int dots_w = (int)UI_PAGE_COUNT * 12 - 4;
    const int dots_x0 = (UI_W - dots_w) / 2;
    for (int i = 0; i < (int)UI_PAGE_COUNT; i++) {
        const bool on = (i == (int)page);
        ui_render_fill_rect(r, dots_x0 + i * 12, on ? 12 : 13, on ? 8 : 6, on ? 8 : 6,
                            C(on ? t->accent2 : t->text_dim));
    }

    /* 右侧：Wi-Fi / 蓝牙耳机 / 电量 */
    char right_buf[48];
    const char* w_tag = (m->wifi_state == 2) ? "W:OK" : (m->wifi_state == 1 ? "W:.." : "W:--");
    const char* b_tag = (m->bt_connected || m->a2dp_connected) ? "BT" : "--";
    snprintf(right_buf, sizeof(right_buf), "%s %s %u%%%s",
             w_tag, b_tag, (unsigned)m->battery_pct, m->charging ? "+" : "");
    int rw = font_cjk_measure_text(right_buf, 16);
    font_cjk_draw_text(r, UI_W - rw - 8, 8, right_buf,
                       C((m->battery_pct <= 15) ? t->bad : t->text), C(bar), 16);
}

static void render_desktop(ui_render_t* r, const ui_theme_t* t, const ui_pages_model_t* m) {
    ui_desk_layout_t lay;
    ui_theme_desk_layout(t, &lay);
    const int px = t->font_px;

    /* 活动区：只画 HUD 角标和一条地面线，猫由 ui_shell 叠加 */
    ui_theme_hud_corners(r, t, 8, lay.stage_y, UI_W - 16, lay.stage_h, t->accent);
    ui_render_fill_rect(r, 20, lay.stage_y + lay.stage_h - 10, UI_W - 40, 1,
                        C(ui_theme_mix(t->bg, t->edge, 200)));

    /* 对话气泡 */
    ui_theme_panel(r, t, 14, lay.bubble_y, UI_W - 28, lay.bubble_h, t->bubble_cat, UI_THEME_EDGE_DEFAULT);
    char header[96];
    snprintf(header, sizeof(header), "%s 对 %s 说：", eff_cat_name(m), eff_owner_call(m));
    font_cjk_draw_text(r, 28, lay.bubble_y + 10, header, C(t->accent2), C(t->bubble_cat), 16);
    const int line_h = px + 6;
    const int max_lines = (lay.bubble_h - 40) / line_h;
    font_cjk_draw_wrapped(r, 28, lay.bubble_y + 34, UI_W - 56, line_h, max_lines > 0 ? max_lines : 1,
                          m->bubble_text[0] ? m->bubble_text : "我在。",
                          C(t->text), C(t->bubble_cat), (uint8_t)px);

    /* 前台技能条 */
    if (lay.skill_h > 0) {
        ui_theme_panel(r, t, 14, lay.skill_y, UI_W - 28, lay.skill_h, t->panel, UI_THEME_EDGE_DEFAULT);
        char skill_line[96];
        if (m->fg_skill_id[0]) {
            snprintf(skill_line, sizeof(skill_line), "运行中: %s（长按 KEY3 停止）", m->fg_skill_id);
        } else {
            snprintf(skill_line, sizeof(skill_line), "没有在跑的技能 · 想要什么功能直接告诉猫");
        }
        font_cjk_draw_text(r, 28, lay.skill_y + 12, skill_line,
                           C(m->fg_skill_id[0] ? t->ok : t->text_dim), C(t->panel), 16);
    }

    draw_hint(r, t, "KEY1 切页 · 按住 KEY2 说话 · 戳猫试试");
}

/* ── 音乐播放页几何常量（410×502，避开 R=32px 圆角与顶部 32px 状态栏） ── */
#define MUSIC_LIST_X        14
#define MUSIC_LIST_W        (UI_W - 28)
#define MUSIC_LIST_Y0       114
#define MUSIC_LIST_ROW_H    36
#define MUSIC_LIST_STEP     40

#define MUSIC_BTN_X0        18
#define MUSIC_BTN_W         118
#define MUSIC_BTN_GAP_X     10
#define MUSIC_BTN_Y0        366
#define MUSIC_BTN_H         42
#define MUSIC_BTN_GAP_Y     8

ui_music_hit_t ui_pages_music_hit_test(int x, int y, int* out_row) {
    if (out_row) *out_row = -1;
    /* 1. 中部曲目列表（y=114..354） */
    if (x >= MUSIC_LIST_X && x < MUSIC_LIST_X + MUSIC_LIST_W &&
        y >= MUSIC_LIST_Y0 && y < MUSIC_LIST_Y0 + UI_PAGE_MAX_MUSIC_ROWS * MUSIC_LIST_STEP) {
        const int dy = y - MUSIC_LIST_Y0;
        const int row = dy / MUSIC_LIST_STEP;
        if (row >= 0 && row < UI_PAGE_MAX_MUSIC_ROWS && (dy % MUSIC_LIST_STEP) < MUSIC_LIST_ROW_H) {
            if (out_row) *out_row = row;
            return UI_MUSIC_HIT_ROW;
        }
    }
    /* 2. 底部 2x3 控制按钮区（y=366..458） */
    const int step_x = MUSIC_BTN_W + MUSIC_BTN_GAP_X;
    const int step_y = MUSIC_BTN_H + MUSIC_BTN_GAP_Y;
    if (x >= MUSIC_BTN_X0 && y >= MUSIC_BTN_Y0 && y < MUSIC_BTN_Y0 + 2 * step_y) {
        const int dx = x - MUSIC_BTN_X0;
        const int dy = y - MUSIC_BTN_Y0;
        const int col = dx / step_x;
        const int row = dy / step_y;
        if (col >= 0 && col < 3 && (dx % step_x) < MUSIC_BTN_W &&
            row >= 0 && row < 2 && (dy % step_y) < MUSIC_BTN_H) {
            if (row == 0) {
                if (col == 0) return UI_MUSIC_HIT_PREV;
                if (col == 1) return UI_MUSIC_HIT_PLAY_PAUSE;
                return UI_MUSIC_HIT_NEXT;
            } else {
                if (col == 0) return UI_MUSIC_HIT_VOL_DOWN;
                if (col == 1) return UI_MUSIC_HIT_RESCAN;
                return UI_MUSIC_HIT_VOL_UP;
            }
        }
    }
    return UI_MUSIC_HIT_NONE;
}

static void render_music(ui_render_t* r, const ui_theme_t* t, const ui_pages_model_t* m) {
    /* 顶部状态卡（y=42..106，避开状态栏与圆角） */
    const bool bt_on = (m->bt_connected || m->a2dp_connected);
    ui_theme_panel(r, t, 14, 42, UI_W - 28, 64, t->panel, UI_THEME_EDGE_DEFAULT);

    char st_line[96];
    snprintf(st_line, sizeof(st_line), "蓝牙:%s · 缓冲:%u%% · 音量:%u%%",
             bt_on ? "已连接" : "未连接",
             (unsigned)m->a2dp_buf_pct,
             (unsigned)m->music_vol);
    font_cjk_draw_text(r, 24, 50, st_line, C(bt_on ? t->ok : t->text_dim), C(t->panel), 16);

    char now_line[96];
    if (m->music_count == 0) {
        snprintf(now_line, sizeof(now_line), "无MP3，去设置开U盘拷歌");
        font_cjk_draw_text(r, 24, 76, now_line, C(t->accent), C(t->panel), 16);
    } else {
        const char* state_str = m->music_playing
                                    ? (m->music_paused ? "[暂停]" : "[播放]")
                                    : "[停止]";
        snprintf(now_line, sizeof(now_line), "%s %s",
                 state_str, m->music_title[0] ? m->music_title : "(未选曲目)");
        font_cjk_draw_text(r, 24, 76, now_line, C(t->text), C(t->panel), 16);
    }

    /* 中部曲目列表（y=114..354，最多 6 行，每行高 36px，步进 40px） */
    if (m->music_list_n == 0) {
        ui_theme_panel(r, t, MUSIC_LIST_X, MUSIC_LIST_Y0, MUSIC_LIST_W, 92,
                       t->panel, UI_THEME_EDGE_DEFAULT);
        font_cjk_draw_text(r, MUSIC_LIST_X + 14, MUSIC_LIST_Y0 + 18,
                           "曲目列表为空", C(t->text), C(t->panel), 16);
        font_cjk_draw_wrapped(r, MUSIC_LIST_X + 14, MUSIC_LIST_Y0 + 44,
                              MUSIC_LIST_W - 28, 22, 2,
                              "请到设置页开启 USB U 盘拷入 MP3，或点下方[刷新列表]",
                              C(t->text_dim), C(t->panel), 16);
    } else {
        int rows = (int)m->music_list_n;
        if (rows > UI_PAGE_MAX_MUSIC_ROWS) rows = UI_PAGE_MAX_MUSIC_ROWS;
        for (int i = 0; i < rows; i++) {
            const int ry = MUSIC_LIST_Y0 + i * MUSIC_LIST_STEP;
            const uint16_t abs_idx = (uint16_t)(m->music_list_base + (uint16_t)i);
            const bool sel = (m->music_count > 0 && abs_idx == m->music_index);
            const uint32_t bg = sel ? t->bubble_cat : t->panel;
            ui_theme_panel(r, t, MUSIC_LIST_X, ry, MUSIC_LIST_W, MUSIC_LIST_ROW_H,
                           bg, UI_THEME_EDGE_DEFAULT);
            if (sel) {
                /* 选中行 2px 高亮边框 */
                const uint16_t bd = C(t->accent);
                ui_render_fill_rect(r, MUSIC_LIST_X, ry, MUSIC_LIST_W, 2, bd);
                ui_render_fill_rect(r, MUSIC_LIST_X, ry + MUSIC_LIST_ROW_H - 2, MUSIC_LIST_W, 2, bd);
                ui_render_fill_rect(r, MUSIC_LIST_X, ry, 2, MUSIC_LIST_ROW_H, bd);
                ui_render_fill_rect(r, MUSIC_LIST_X + MUSIC_LIST_W - 2, ry, 2, MUSIC_LIST_ROW_H, bd);
            }
            char item[64];
            const char* pfx = sel ? ((m->music_playing && !m->music_paused) ? "> " : "* ") : "  ";
            snprintf(item, sizeof(item), "%s%u. %s",
                     pfx, (unsigned)(abs_idx + 1u),
                     m->music_list[i][0] ? m->music_list[i] : "track.mp3");
            font_cjk_draw_text(r, MUSIC_LIST_X + 12, ry + 10, item,
                               C(sel ? t->accent2 : t->text), C(bg), 16);
        }
    }

    /* 底部 2x3 控制按钮区（y=366..458，大热区防误触） */
    const char* play_lbl = (m->music_playing && !m->music_paused) ? "暂停" : "播放";
    const char* labels[2][3] = {
        { "上一首", play_lbl, "下一首" },
        { "音量 -", "刷新列表", "音量 +" }
    };
    const int step_x = MUSIC_BTN_W + MUSIC_BTN_GAP_X;
    const int step_y = MUSIC_BTN_H + MUSIC_BTN_GAP_Y;
    for (int row = 0; row < 2; row++) {
        for (int col = 0; col < 3; col++) {
            const int bx = MUSIC_BTN_X0 + col * step_x;
            const int by = MUSIC_BTN_Y0 + row * step_y;
            const bool primary = (row == 0 && col == 1);
            const uint32_t bg = primary ? t->bubble_cat : t->panel;
            const uint32_t fg = primary ? t->accent : t->text;
            ui_theme_panel(r, t, bx, by, MUSIC_BTN_W, MUSIC_BTN_H, bg, UI_THEME_EDGE_DEFAULT);
            const int tw = font_cjk_measure_text(labels[row][col], 16);
            font_cjk_draw_text(r, bx + (MUSIC_BTN_W - tw) / 2, by + 13,
                               labels[row][col], C(fg), C(bg), 16);
        }
    }

    draw_hint(r, t, "KEY2上一首 · KEY3播/停 · KEY4回桌面");
}

static void render_chat(ui_render_t* r, const ui_theme_t* t, const ui_pages_model_t* m) {
    draw_title(r, t, ui_page_title(UI_PAGE_CHAT));
    const uint8_t px = t->font_px;
    const int line_h = px + 4;
    const int top = 66, bottom = 436;

    if (m->chat_count == 0) {
        font_cjk_draw_centered(r, 200, "还没有对话，按住 KEY2 或点下方打字", C(t->text_dim), C(t->bg), 16);
    } else {
        /* 从最新一条往上排，放不下的旧消息不画 */
        int heights[UI_PAGE_MAX_CHAT_TURNS];
        int widths[UI_PAGE_MAX_CHAT_TURNS];
        const int full_w = UI_W - 32;
        const int split_w = (UI_W * 3) / 4;
        for (size_t i = 0; i < m->chat_count; i++) {
            const ui_chat_turn_t* c = &m->chat[i];
            const int bw = t->chat_split ? split_w : full_w;
            const int text_w = bw - 20;
            const int text_px = font_cjk_measure_text(c->text, px);
            int lines = count_lines(c->text, text_w, px);
            if (lines < 1) lines = 1;
            if (lines > 4) lines = 4;
            heights[i] = 26 + lines * line_h;
            widths[i] = t->chat_split ? (text_px + 20 < bw ? (text_px + 20 > 120 ? text_px + 20 : 120) : bw) : full_w;
        }
        int y = bottom;
        int first = (int)m->chat_count;
        for (int i = (int)m->chat_count - 1; i >= 0; i--) {
            if (y - heights[i] < top) break;
            y -= heights[i] + 8;
            first = i;
        }
        y += 8;
        for (size_t i = (size_t)first; i < m->chat_count; i++) {
            const ui_chat_turn_t* c = &m->chat[i];
            const uint32_t bg = c->is_user ? t->bubble_user : t->bubble_cat;
            const int bw = widths[i];
            const int bx = (t->chat_split && c->is_user) ? (UI_W - 16 - bw) : 16;
            ui_theme_panel(r, t, bx, y, bw, heights[i], bg, UI_THEME_EDGE_DEFAULT);
            font_cjk_draw_text(r, bx + 10, y + 5, c->is_user ? eff_owner_call(m) : eff_cat_name(m),
                               C(c->is_user ? t->accent : t->accent2), C(bg), 16);
            font_cjk_draw_wrapped(r, bx + 10, y + 24, bw - 20, line_h, 4, c->text,
                                  C(t->text), C(bg), px);
            y += heights[i] + 8;
        }
    }

    /* 底部操作栏 */
    static const char* kBtn[3] = {"按住KEY2说话", "点这里打字", "请猫写技能"};
    const uint32_t col[3] = {t->accent, t->accent2, t->ok};
    for (int i = 0; i < 3; i++) {
        const int bx = 12 + i * 131;
        ui_theme_panel(r, t, bx, 444, 124, 40, t->panel, UI_THEME_EDGE_DEFAULT);
        const int tw = font_cjk_measure_text(kBtn[i], 16);
        font_cjk_draw_text(r, bx + (124 - tw) / 2, 456, kBtn[i], C(col[i]), C(t->panel), 16);
    }
}

static void render_skills(ui_render_t* r, const ui_theme_t* t, const ui_pages_model_t* m) {
    draw_title(r, t, ui_page_title(UI_PAGE_SKILLS));
    int y = 70;
    if (m->skill_count == 0) {
        ui_theme_panel(r, t, 14, 90, UI_W - 28, 92, t->panel, UI_THEME_EDGE_DEFAULT);
        font_cjk_draw_text(r, 28, 106, "还没有装任何技能", C(t->text), C(t->panel), 16);
        font_cjk_draw_wrapped(r, 28, 132, UI_W - 56, 22, 2,
                              "对猫说“帮我写个番茄钟”之类的需求，它会自己写好装上",
                              C(t->text_dim), C(t->panel), 16);
    } else {
        for (size_t i = 0; i < m->skill_count && y < 420; i++) {
            const ui_skill_item_t* s = &m->skills[i];
            ui_theme_panel(r, t, 14, y, UI_W - 28, 44, t->panel, UI_THEME_EDGE_DEFAULT);
            char row[96];
            const char* st = s->crashed ? "崩溃过" : (s->running ? "运行中" : "就绪");
            snprintf(row, sizeof(row), "%s  v%d  [%s]", s->app_id, s->version, st);
            const uint32_t col = s->crashed ? t->bad : (s->running ? t->ok : t->text);
            font_cjk_draw_text(r, 28, y + 14, row, C(col), C(t->panel), 16);
            y += 50;
        }
    }
    draw_hint(r, t, "点技能: 运行/停止/回滚 · KEY4 回桌面");
}

#define SETTINGS_CARD_X      14
#define SETTINGS_CARD_W      (UI_W - 28)
#define SETTINGS_CARD_Y0     122
#define SETTINGS_CARD_H      42
#define SETTINGS_CARD_STEP   47

int ui_pages_settings_item_y(int idx) {
    if (idx < 0 || idx >= UI_SETTINGS_ITEM_COUNT) return -1;
    return SETTINGS_CARD_Y0 + idx * SETTINGS_CARD_STEP + (SETTINGS_CARD_H / 2);
}

int ui_pages_settings_hit_test(int x, int y) {
    if (x < SETTINGS_CARD_X || x >= SETTINGS_CARD_X + SETTINGS_CARD_W) return -1;
    if (y < SETTINGS_CARD_Y0) return -1;
    const int dy = y - SETTINGS_CARD_Y0;
    const int idx = dy / SETTINGS_CARD_STEP;
    if (idx < 0 || idx >= UI_SETTINGS_ITEM_COUNT) return -1;
    if ((dy % SETTINGS_CARD_STEP) >= SETTINGS_CARD_H) return -1;
    return idx;
}

static void render_settings(ui_render_t* r, const ui_theme_t* t, const ui_pages_model_t* m) {
    draw_title(r, t, ui_page_title(UI_PAGE_SETTINGS));

    /* 顶部概览卡：身份/网络/蓝牙/亮度/主题（y=60..116） */
    char info1[160], info2[160];
    snprintf(info1, sizeof(info1), "%s(%s) · 称呼:%s · ID:%s",
             eff_cat_name(m), (m->pet_name[0] == '\0') ? "未取名" : "已取名",
             eff_owner_call(m), m->pet_id[0] ? m->pet_id : "UNSET");
    snprintf(info2, sizeof(info2), "Wi-Fi:%s · 蓝牙:%s · 亮度:%u · %s",
             (m->wifi_state == 2) ? "在线" : (m->wifi_state == 1 ? "连中" : "未配"),
             (m->bt_connected || m->a2dp_connected) ? "已连" : "未连",
             (unsigned)m->brightness,
             m->theme_line[0] ? m->theme_line : ui_theme_active()->name);
    ui_theme_panel(r, t, 14, 60, UI_W - 28, 56, t->panel, UI_THEME_EDGE_DEFAULT);
    font_cjk_draw_text(r, 24, 67, info1, C(t->text), C(t->panel), 16);
    font_cjk_draw_text(r, 24, 91, info2, C(t->text_dim), C(t->panel), 16);

    /* 7 张可触摸/可按键操作的系统设置卡（全部落在 y=122..446 安全区内） */
    char rows[UI_SETTINGS_ITEM_COUNT][112];
    char off_buf[16];
    if (m->screen_off_sec == 0) snprintf(off_buf, sizeof(off_buf), "关");
    else                        snprintf(off_buf, sizeof(off_buf), "%us", (unsigned)m->screen_off_sec);

    snprintf(rows[0], sizeof(rows[0]), "自动锁屏    : %s", m->lock_enabled ? "已开启" : "已关闭");
    snprintf(rows[1], sizeof(rows[1]), "数字 PIN    : %s (点设/改 · 长按清除)",
             m->pin_enabled ? "已设置" : "未设置");
    snprintf(rows[2], sizeof(rows[2]), "息屏时间    : %s", off_buf);
    snprintf(rows[3], sizeof(rows[3]), "AOD 时钟    : %us",
             (unsigned)(m->aod_timeout_sec ? m->aod_timeout_sec : 8));
    snprintf(rows[4], sizeof(rows[4]), "动态壁纸    : %s", wallpaper_name(m->wallpaper_id));
    snprintf(rows[5], sizeof(rows[5]), "[ 立即锁屏 ]  (熄屏后轻触亮 AOD)");
    if (m->usb_msc_active) {
        snprintf(rows[6], sizeof(rows[6]), "U 盘模式中（点此安全退出并重启）");
    } else if (m->usb_msc_hint[0]) {
        snprintf(rows[6], sizeof(rows[6]), "USB U盘模式 : 关闭 (%s)", m->usb_msc_hint);
    } else {
        snprintf(rows[6], sizeof(rows[6]), "USB U盘模式 : 关闭 (点此开启拷歌)");
    }

    for (int i = 0; i < UI_SETTINGS_ITEM_COUNT; i++) {
        const int y = SETTINGS_CARD_Y0 + i * SETTINGS_CARD_STEP;
        const bool sel = ((int)m->settings_cursor == i);
        const bool msc_hi = (i == 6 && m->usb_msc_active);
        const uint32_t bg = msc_hi ? t->bubble_cat : (sel ? t->bubble_cat : t->panel);
        const uint32_t fg = msc_hi ? t->ok : ((i == 5) ? t->accent : (sel ? t->accent2 : t->text));
        ui_theme_panel(r, t, SETTINGS_CARD_X, y, SETTINGS_CARD_W, SETTINGS_CARD_H,
                       bg, UI_THEME_EDGE_DEFAULT);
        if (msc_hi) {
            const uint16_t bd = C(t->ok);
            ui_render_fill_rect(r, SETTINGS_CARD_X, y, SETTINGS_CARD_W, 2, bd);
            ui_render_fill_rect(r, SETTINGS_CARD_X, y + SETTINGS_CARD_H - 2, SETTINGS_CARD_W, 2, bd);
            ui_render_fill_rect(r, SETTINGS_CARD_X, y, 2, SETTINGS_CARD_H, bd);
            ui_render_fill_rect(r, SETTINGS_CARD_X + SETTINGS_CARD_W - 2, y, 2, SETTINGS_CARD_H, bd);
        }
        font_cjk_draw_text(r, SETTINGS_CARD_X + 12, y + 13, rows[i], C(fg), C(bg), 16);
    }

    draw_hint(r, t, m->settings_msg[0] ? m->settings_msg : "点击设置项切换 · KEY2选/KEY3确认");
}

static void render_dreams(ui_render_t* r, const ui_theme_t* t, const ui_pages_model_t* m) {
    draw_title(r, t, ui_page_title(UI_PAGE_DREAMS));

    char head[64];
    snprintf(head, sizeof(head), "关于“%s”记住的事：", eff_owner_call(m));
    ui_theme_panel(r, t, 14, 66, UI_W - 28, 96, t->bubble_cat, UI_THEME_EDGE_DEFAULT);
    font_cjk_draw_text(r, 26, 76, head, C(t->accent), C(t->bubble_cat), 16);
    font_cjk_draw_wrapped(r, 26, 100, UI_W - 52, 22, 2,
                          m->core_memory_summary[0] ? m->core_memory_summary : "还在慢慢认识你。",
                          C(t->text), C(t->bubble_cat), 16);

    int y = 174;
    if (m->dream_count == 0) {
        ui_theme_panel(r, t, 14, y, UI_W - 28, 64, t->panel, UI_THEME_EDGE_DEFAULT);
        font_cjk_draw_wrapped(r, 26, y + 12, UI_W - 52, 22, 2,
                              "你不在的时候，猫会在这里记下自己想到的事。",
                              C(t->text_dim), C(t->panel), 16);
    } else {
        for (size_t i = 0; i < m->dream_count && y < 430; i++) {
            ui_theme_panel(r, t, 14, y, UI_W - 28, 56, t->panel, UI_THEME_EDGE_DEFAULT);
            font_cjk_draw_wrapped(r, 26, y + 8, UI_W - 52, 20, 2,
                                  m->dreams[i], C(t->text), C(t->panel), 16);
            y += 64;
        }
    }
    draw_hint(r, t, "KEY1 切页 · KEY4 回桌面");
}

/* ── 页面脏区缓存优化：避免静态页面每帧无意义清全屏标脏 ── */
static bool              s_cache_valid = false;
static const uint16_t*   s_cache_canvas = NULL;
static ui_page_id_t      s_cache_page = UI_PAGE_COUNT;
static const ui_theme_t* s_cache_theme = NULL;
static uint32_t          s_cache_hash = 0;

static uint32_t fnv1a_bytes(uint32_t h, const void* p, size_t n) {
    const uint8_t* b = (const uint8_t*)p;
    for (size_t i = 0; i < n; ++i) {
        h ^= b[i];
        h *= 16777619u;
    }
    return h;
}

static uint32_t model_static_hash(const ui_pages_model_t* m) {
    /* 排除 now_ms，对模型其余可视内容做快速指纹 */
    uint32_t h = 2166136261u;
    const size_t off_now = offsetof(ui_pages_model_t, now_ms);
    h = fnv1a_bytes(h, m, off_now);
    const size_t after_now = off_now + sizeof(m->now_ms);
    if (after_now < sizeof(*m)) {
        h = fnv1a_bytes(h, ((const uint8_t*)m) + after_now, sizeof(*m) - after_now);
    }
    return h;
}

void ui_pages_render_invalidate(void) {
    s_cache_valid = false;
}

void ui_pages_render(ui_render_t* r, ui_page_id_t page, const ui_pages_model_t* m) {
    if (!r || !m) return;
    const ui_theme_t* t = ui_theme_active();
    const uint32_t h = model_static_hash(m);

    /* 静态页面（非桌面动画页）若页面/主题/模型内容均未变化，跳过冗余清全屏与全屏标脏 */
    if (page != UI_PAGE_DESKTOP && s_cache_valid &&
        s_cache_canvas == r->canvas && s_cache_page == page &&
        s_cache_theme == t && s_cache_hash == h) {
        return;
    }

    s_cache_valid  = true;
    s_cache_canvas = r->canvas;
    s_cache_page   = page;
    s_cache_theme  = t;
    s_cache_hash   = h;

    ui_render_clear(r, C(t->bg));
    ui_theme_pattern(r, t, 0, UI_STATUS_BAR_H, UI_W, UI_H - UI_STATUS_BAR_H, m->now_ms);
    ui_pages_render_status_bar(r, page, m);

    switch (page) {
        case UI_PAGE_DESKTOP:  render_desktop(r, t, m);  break;
        case UI_PAGE_MUSIC:    render_music(r, t, m);    break;
        case UI_PAGE_CHAT:     render_chat(r, t, m);     break;
        case UI_PAGE_SKILLS:   render_skills(r, t, m);   break;
        case UI_PAGE_SETTINGS: render_settings(r, t, m); break;
        case UI_PAGE_DREAMS:   render_dreams(r, t, m);   break;
        default:               render_desktop(r, t, m);  break;
    }
}
