#ifndef CPET_PET_SPRITE_H
#define CPET_PET_SPRITE_H

/**
 * @file pet_sprite.h
 * @brief 桌面像素小猫：自主活动、戳一戳反应、甩动头晕、倾斜滑动、情绪表情与绘制。
 *
 * 设计要点：
 *   · 纯逻辑 + 绘制，不碰硬件。输入是时间、IMU 读数和触摸，输出是状态与像素。
 *     真机胶水与 PC 仿真器调用同一份代码。
 *   · 猫是独立个体：被连续戳会烦，烦了会走开、不理你的召唤；睡着被戳醒会有起床气。
 *   · 发生过的事会留下一句话（pet_sprite_describe），注入对话上下文，
 *     所以云端的猫知道"刚才被甩晕了""被戳了 5 下"。
 *   · 随机数用自带 LCG，给定种子行为可复现，便于宿主断言。
 *
 * IMU 单位与 hardware_hal.h 的 SensorId 一致：加速度 milli-g，角速度 milli-dps。
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "ui_render.h"
#include "ui_theme.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PET_ACT_IDLE = 0, PET_ACT_WALK, PET_ACT_SIT, PET_ACT_SLEEP, PET_ACT_JUMP,
    PET_ACT_DIZZY, PET_ACT_REACT, PET_ACT_GROOM, PET_ACT_SLIDE, PET_ACT__COUNT
} pet_action_t;

typedef enum {
    PET_EXP_NORMAL = 0, PET_EXP_HAPPY, PET_EXP_SAD, PET_EXP_ANGRY, PET_EXP_SLEEPY,
    PET_EXP_SURPRISED, PET_EXP_DIZZY, PET_EXP_CURIOUS, PET_EXP_CONTENT, PET_EXP__COUNT
} pet_expr_t;

typedef enum {
    PET_FX_NONE = 0, PET_FX_HEART, PET_FX_BANG, PET_FX_QUESTION, PET_FX_ZZZ,
    PET_FX_SWEAT, PET_FX_ANGER, PET_FX_SPIRAL, PET_FX_NOTE, PET_FX__COUNT
} pet_fx_t;

/** 触摸手势码与 app_touch_gesture_t 一致：1=单击 2=滑动 3=长按。 */
#define PET_TOUCH_TAP   1
#define PET_TOUCH_SWIPE 2
#define PET_TOUCH_LONG  3

/** pet_sprite_touch 的结果。 */
typedef enum {
    PET_TOUCH_MISS = 0,      /* 没碰到猫，也不在活动区 */
    PET_TOUCH_POKED,         /* 戳到猫 */
    PET_TOUCH_STROKED,       /* 长按 = 摸摸 */
    PET_TOUCH_CALLED,        /* 点了活动区空地，猫走过来 */
    PET_TOUCH_IGNORED        /* 点了空地，但猫正在生气/睡觉，不理你 */
} pet_touch_result_t;

typedef struct {
    int32_t accel_mg[3];
    int32_t gyro_mdps[3];
    bool    valid;
} pet_motion_t;

typedef struct {
    /* 活动区（由桌面布局决定，局部坐标原点在左上角） */
    int      stage_w, stage_h;
    uint8_t  scale;
    /* 位置与运动：x 为猫中心，jump_h 为离地高度（像素，向上为正） */
    float    x, vx, target_x, jump_h, jump_v;
    int8_t   facing;          /* 1 朝右，-1 朝左 */
    uint8_t  action;          /* pet_action_t */
    uint32_t action_until;
    uint8_t  mood_expr;       /* 由对话情绪决定的底色表情 */
    uint8_t  expr;            /* 临时表情（反应），expr_until 后回到 mood_expr */
    uint32_t expr_until;
    uint32_t next_blink, blink_until;
    float    dizzy;           /* 0..100 */
    float    annoy;           /* 0..100，被戳越多越高，随时间消退 */
    uint8_t  poke_count;      /* 3 秒窗口内的戳数 */
    uint32_t last_poke_ms;
    uint32_t total_pokes, total_strokes, dizzy_times;
    uint8_t  fx;              /* pet_fx_t */
    uint32_t fx_start, fx_until;
    uint32_t last_tick_ms, anim_ms;
    uint32_t rng;
    float    tilt_g;          /* 最近一次横向倾斜（g） */
    uint32_t freefall_ms;
    char     last_event[96];
    uint32_t last_event_ms;
    bool     started;
} pet_sprite_t;

void pet_sprite_init(pet_sprite_t* p, uint32_t seed);
/** 设置活动区尺寸与放大倍数（布局或主题变化时调用；位置会被夹进新区域）。 */
void pet_sprite_set_stage(pet_sprite_t* p, int stage_w, int stage_h, uint8_t scale);
/** 对话情绪 -> 底色表情。face 取 hardware_hal.h 的 Face：HAPPY=0 SAD=1 TIRED=2 ANGRY=3 SLEEP=4 IDLE=5。 */
void pet_sprite_set_mood_face(pet_sprite_t* p, uint8_t face, uint32_t now_ms);
/** 推进一帧。motion 可为 NULL（无 IMU 数据）。 */
void pet_sprite_tick(pet_sprite_t* p, uint32_t now_ms, const pet_motion_t* motion);
/** 活动区内的触摸（局部坐标）。gesture 见 PET_TOUCH_*。 */
pet_touch_result_t pet_sprite_touch(pet_sprite_t* p, uint32_t now_ms, int lx, int ly, int gesture);
/** 猫当前的包围盒（局部坐标），用于命中判断与测试。 */
void pet_sprite_bounds(const pet_sprite_t* p, int* x0, int* y0, int* x1, int* y1);
/** 当前应显示的表情。 */
pet_expr_t pet_sprite_expr(const pet_sprite_t* p, uint32_t now_ms);
/** 画到活动区（屏幕坐标原点 sx, sy）。 */
void pet_sprite_render(ui_render_t* r, const ui_theme_t* t, const pet_sprite_t* p,
                       int sx, int sy, uint32_t now_ms);
/** 给云端猫看的近况一句话（"刚被甩晕了""被连续戳了 5 下，有点烦"）。 */
size_t pet_sprite_describe(const pet_sprite_t* p, uint32_t now_ms, char* out, size_t cap);

const char* pet_sprite_action_name(uint8_t a);
const char* pet_sprite_expr_name(uint8_t e);

#ifdef __cplusplus
}
#endif

#endif /* CPET_PET_SPRITE_H */
