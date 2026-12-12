#ifndef CPET_UI_THEME_SCHEMA_H
#define CPET_UI_THEME_SCHEMA_H

/**
 * @file ui_theme_schema.h
 * @brief 给猫看的"界面可改项"说明。零依赖，供 ai_prompts.h 与 ui_theme.cpp 共用。
 *
 * 这里列出的键必须与 ui_theme.cpp 的 apply_fields() 完全一致；
 * T108 会逐个键实际提交一次，任何一边漏改都会变红。
 */

#define UI_THEME_SCHEMA_TEXT \
    "界面可改项（ui 对象里只能出现这些键）：" \
    "preset=tech|cute|minimal|retro（先套预设再叠加其它键）；name=主题名(<=7个汉字)；" \
    "颜色键（\"#RRGGBB\"）bg/panel/edge/accent/accent2/text/text_dim/bubble_user/bubble_cat/ok/warn/bad/pattern_color；" \
    "shape=cut|round|square；corner=0..16；border=0..3；" \
    "pattern=none|grid|scan|dots|hearts|stars|circuit|stripes；pattern_gap=8..48；" \
    "font=16|24（桌面气泡与对话页正文）；hud=true|false；" \
    "布局 stage_h=140..320（桌面像素猫活动区高度）；bubble=top|bottom；skill_bar=true|false；hint=true|false；chat=split|full；" \
    "像素猫 pet_body/pet_outline/pet_light/pet_eye/pet_nose/pet_acc（颜色）；pet_scale=3..6；" \
    "pet_accessory=none|visor|antenna|bow|headphones|scarf；" \
    "sprite=16个长16的字符串组成的像素画（. 透明 o 描边 b 身体 l 浅色 e 眼睛 n 鼻子 a 配件 w 高光），\"default\" 恢复内置猫形。" \
    "系统会检查可读性（正文与背景/面板/气泡对比度>=4.5，猫与背景>=3）和布局能否放下，不合格整体拒绝并在下一轮告诉你原因。" \
    "回退用字符串 \"revert\" 或 \"revert:2\"，恢复出厂科技风用 \"reset\"。"

#endif /* CPET_UI_THEME_SCHEMA_H */
