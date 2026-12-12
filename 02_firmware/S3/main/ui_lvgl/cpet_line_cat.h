/**
 * @file cpet_line_cat.h
 * @brief CyberPet 糯米团子线稿小猫组件（LVGL 8.4 纯矢量程序化绘制 · 二阶弹簧物理 · 多毛色涂装）
 *
 * 设计规范：
 * - 日系软糯糯米团子（Card C 冠军版）轮廓：圆润 Q 弹、藏爪揣手、豆豆眼/月牙笑、珊瑚红晕 ///
 * - 标志性特征：头顶随情绪与惯性摇摆的极简发光小呆毛（可开关）+ 精致耳内微光折线
 * - 二阶弹簧阻尼物理（Spring-Damper：pos/vel/stiffness/damping）驱动 Squash & Stretch 与滞后惯性
 * - 纯程序化矢量绘制（零位图、零 malloc、零大静态数组，sizeof(cpet_line_cat_t) <= 3 KB）
 * - 双轨 AI 控制：10 组高频预设动作 + PetAI 细粒度局部掩码/单部位/指令解析 API
 * - 支持 5 套高颜值内置涂装 + 自定义 RGB 配色
 */
#ifndef CPET_LINE_CAT_H
#define CPET_LINE_CAT_H

#ifdef __cplusplus
extern "C" {
#endif

#include "lvgl.h"
#include <stdbool.h>
#include <stdint.h>

/** 线稿小猫 10 种预设复合动作状态（快轨） */
typedef enum {
    CPET_CAT_IDLE_LOAF = 0, /* 揣手待机：软糯扁团子揣手 + 慢呼吸 + 眨眼 + 呆毛轻晃 */
    CPET_CAT_HAPPY     = 1, /* 开心 Q 弹跳：纵向拉伸起跳/横向压扁回弹 + 月牙笑 + 四角星光 */
    CPET_CAT_LISTEN    = 2, /* 专注倾听：双耳竖直前倾 + 微微歪头 + 侧边声波弧线 */
    CPET_CAT_THINK     = 3, /* 思考探索：歪头 + 小爪托腮 + 呆毛转圈 + 头顶思考环/? */
    CPET_CAT_SLEEP     = 4, /* 压扁摊睡：极度软糯压扁摊平 + 闭眼慢呼吸 + 漂浮 z Z */
    CPET_CAT_WAVE      = 5, /* 挥爪招呼：抬右爪左右挥手 + 歪头微笑 + 尾巴轻摇 */
    CPET_CAT_MUSIC     = 6, /* 音乐律动：戴极简线条耳机 + 随节拍 Q 弹摇摆 + 漂浮音符 */
    CPET_CAT_POKE      = 7, /* 轻戳回弹：二阶弹簧压扁弹跳 + 飞机耳 + > < 眼 + 珊瑚脸红 */
    CPET_CAT_SHY       = 8, /* 害羞捂脸：双小爪捂脸 + > < 眼 + 浓密红晕 /// */
    CPET_CAT_CHEER     = 9, /* 举爪加油：高举双爪欢呼 + 弹性跳跃 + 双侧星光 */
    CPET_CAT_STATE_COUNT
} cpet_cat_state_t;

#define CPET_CAT_IDLE CPET_CAT_IDLE_LOAF

/** 内置毛色涂装方案枚举 */
typedef enum {
    CPET_CAT_PAL_MIDNIGHT = 0, /* 极夜黑猫：纯黑底 + 亮白粗线 + 冰青微光 */
    CPET_CAT_PAL_CREAM    = 1, /* 奶油白猫：奶白 #F5F0E6 身体 + 深炭 #1E293B 描边 + 珊瑚粉 */
    CPET_CAT_PAL_ORANGE   = 2, /* 芝士橘猫：暖杏橘 #F5B971 身体 + 焦糖棕 #3B2314 描边 + 额头三道虎纹 */
    CPET_CAT_PAL_MIST     = 3, /* 雾霾蓝灰：蓝灰 #64748B 身体 + 银白 #E2E8F0 描边 + 冰青微光 */
    CPET_CAT_PAL_NEON     = 4, /* 赛博霓虹：纯黑底 + 电光青 #38BDF8 线稿 + 霓虹紫耳尖 */
    CPET_CAT_PAL_CUSTOM   = 5, /* 用户自定义三色方案 */
    CPET_CAT_PAL_COUNT
} cpet_cat_palette_id_t;

/** 涂装配色结构体 */
typedef struct {
    uint32_t body_hex;    /* 团子身体填充色 */
    uint32_t stroke_hex;  /* 外部圆头粗描边 & 五官主色 */
    uint32_t accent_hex;  /* 耳内微光 / 呆毛发光尖 / 尾尖 / 特效点缀色 */
    uint32_t blush_hex;   /* 珊瑚腮红 /// 色 */
    uint32_t stripe_hex;  /* 虎纹额头斑纹色（has_stripes 为 true 时启用） */
    bool     has_stripes; /* 是否绘制额头三道小虎纹 */
    bool     neon_eartip; /* 是否在耳尖叠加霓虹点缀色 */
} cpet_cat_palette_t;

/** 眼部形态枚举 */
typedef enum {
    CPET_CAT_EYE_NORMAL  = 0, /* 实心豆豆圆眼 */
    CPET_CAT_EYE_HAPPY   = 1, /* 月牙笑 ^ ^ */
    CPET_CAT_EYE_HALF    = 2, /* 困倦半闭 */
    CPET_CAT_EYE_FOCUS   = 3, /* 专注微眯 */
    CPET_CAT_EYE_CURIOUS = 4, /* 好奇大小眼 */
    CPET_CAT_EYE_CLOSED  = 5, /* 闭眼向下弧 */
    CPET_CAT_EYE_SHY     = 6, /* 害羞/被戳挤眼 > < */
    CPET_CAT_EYE_COUNT
} cpet_cat_eye_t;

/** 嘴部形态枚举 */
typedef enum {
    CPET_CAT_MOUTH_W     = 0, /* 默认软萌 ω 猫嘴 */
    CPET_CAT_MOUTH_SMILE = 1, /* 微笑加深 ω */
    CPET_CAT_MOUTH_TALK  = 2, /* 张嘴说话（随节拍开合） */
    CPET_CAT_MOUTH_POUT  = 3, /* 嘟嘴委屈 */
    CPET_CAT_MOUTH_YAWN  = 4, /* 打哈欠圆嘴 */
    CPET_CAT_MOUTH_COUNT
} cpet_cat_mouth_t;

/** 氛围线稿特效枚举 */
typedef enum {
    CPET_CAT_FX_NONE       = 0,
    CPET_CAT_FX_BLUSH      = 1, /* 加强珊瑚红晕 /// */
    CPET_CAT_FX_SPARKLE    = 2, /* 暖琥珀四角星光 */
    CPET_CAT_FX_NOTE       = 3, /* 极简线条耳机 + 漂浮音符 */
    CPET_CAT_FX_WAVE       = 4, /* 侧边冰青声波弧线 */
    CPET_CAT_FX_ZZZ        = 5, /* 漂浮 z Z 睡眠符 */
    CPET_CAT_FX_THINK_RING = 6, /* 思考微环 + ? */
    CPET_CAT_FX_CHEER      = 7, /* 双侧加油星光与跃动光点 */
    CPET_CAT_FX_COUNT
} cpet_cat_fx_t;

/** 肢体自由度掩码位（用于 cpet_line_cat_set_pose 部分字段增量覆盖） */
enum {
    CPET_POSE_HEAD_TILT   = (1u << 0),
    CPET_POSE_BODY_OFFSET = (1u << 1),
    CPET_POSE_BREATH_RATE = (1u << 2),
    CPET_POSE_EAR_L       = (1u << 3),
    CPET_POSE_EAR_R       = (1u << 4),
    CPET_POSE_EYE_SHAPE   = (1u << 5),
    CPET_POSE_EYE_OPEN    = (1u << 6),
    CPET_POSE_GAZE        = (1u << 7),
    CPET_POSE_MOUTH_SHAPE = (1u << 8),
    CPET_POSE_TAIL        = (1u << 9),
    CPET_POSE_PAW_R       = (1u << 10),
    CPET_POSE_PAW_L       = (1u << 11),
    CPET_POSE_FX          = (1u << 12),
    CPET_POSE_SQUASH      = (1u << 13),
    CPET_POSE_AHOGE       = (1u << 14),
    CPET_POSE_ALL         = 0x7FFFu
};

/** 面向 PetAI 的独立肢体自由度结构体（支持 mask 局部增量覆盖） */
typedef struct {
    uint32_t         mask;           /* 需覆盖字段掩码，见 CPET_POSE_* */
    float            head_tilt_deg;  /* 歪头角度（度，负=向左歪，正=向右歪） */
    float            body_offset_y;  /* 身体垂直偏移（负=上弹，正=下压蜷缩） */
    float            breath_rate;    /* 呼吸频率（rad/s，默认约 2.1） */
    float            ear_l_deg;      /* 左耳独立角度（负=外撇飞机耳，正=竖直前倾） */
    float            ear_r_deg;      /* 右耳独立角度（正=外撇飞机耳，负=竖直前倾） */
    cpet_cat_eye_t   eye_shape;      /* 眼部形态 */
    float            eye_open;       /* 睁眼程度 0.0~1.0 */
    float            gaze_x;         /* 视线水平方向 -1.0~1.0 */
    float            gaze_y;         /* 视线垂直方向 -1.0~1.0 */
    cpet_cat_mouth_t mouth_shape;    /* 嘴部形态 */
    float            tail_lift;      /* 尾巴抬起高度 0.0~1.0 */
    float            tail_wag_amp;   /* 尾巴摆动幅度 */
    float            tail_wag_freq;  /* 尾巴摆动频率（rad/s） */
    float            paw_r_lift;     /* 右爪抬起高度 0.0~1.0（0.65=托腮, 1.0=挥手/高举） */
    float            paw_r_wave;     /* 右爪挥动幅度 0.0~1.0 */
    float            paw_l_lift;     /* 左爪抬起/内缩 0.0~1.0 */
    cpet_cat_fx_t    fx_type;        /* 氛围线稿特效 */
    float            squash_x;       /* 水平挤压比例（默认 1.0，>1 压扁变宽） */
    float            squash_y;       /* 垂直拉伸比例（默认 1.0，>1 纵向拉长） */
    bool             ahoge_enabled;  /* 头顶发光小呆毛开关 */
} cpet_cat_pose_t;

/** 二阶弹簧阻尼物理振子 */
typedef struct {
    float pos;
    float vel;
    float target;
    float stiffness;
    float damping;
} cpet_cat_spring_t;

/** 内部连续渲染姿态（私有平滑插值层） */
typedef struct {
    float head_dx;
    float head_dy;
    float ear_l_deg;
    float ear_r_deg;
    float breath_rate;
    float tail_lift;
    float tail_amp;
    float tail_freq;
    float eye_open_l;
    float eye_open_r;
    float eye_scale_l;
    float eye_scale_r;
    float eye_crescent;  /* 0=豆豆眼, +1=月牙^ ^, -1=闭眼弧 */
    float eye_shy;       /* 0..1 挤眼 > < 权重 */
    float look_x;
    float look_y;
    float mouth_smile;
    float mouth_open;
    float paw_r_lift;
    float paw_r_wave;
    float paw_l_lift;
    float paw_shy;       /* 0..1 小爪捂脸内收权重 */
    float loaf_t;        /* 0=站立/Q弹团子, 1=揣手扁团子 */
    float blush_opa;     /* 0..1 腮红强度 */
    float ahoge_spin;    /* 0..1 呆毛思考转圈强度 */
} cpet_cat_render_t;

/** 浮点二维点（仅用于程序化轮廓缓存） */
typedef struct {
    float x;
    float y;
} cpet_cat_fpt_t;

/** 糯米团子线稿小猫组件实例（零 malloc，固定紧凑缓冲，<= 3 KB） */
typedef struct {
    lv_obj_t *root;

    /* 配色方案 */
    cpet_cat_palette_id_t palette_id;
    cpet_cat_palette_t    palette;

    /* 状态机、PetAI 自由度目标与连续渲染状态 */
    cpet_cat_state_t  state;
    cpet_cat_pose_t   target_pose;
    cpet_cat_fx_t     fx_cur;
    cpet_cat_render_t cur;
    cpet_cat_render_t target;

    /* 二阶弹簧阻尼物理组（驱动 Q 弹挤压拉伸、弹跳、歪头、呆毛与侧摆惯性） */
    cpet_cat_spring_t sp_squash_x;
    cpet_cat_spring_t sp_squash_y;
    cpet_cat_spring_t sp_bounce_y;
    cpet_cat_spring_t sp_head_tilt;
    cpet_cat_spring_t sp_ahoge_ang;
    cpet_cat_spring_t sp_sway_x;

    /* 时序与自主微动作计数器 */
    float time_sec;
    float tail_phase;
    float jump_phase;
    float blink_timer;
    float blink_amt;
    float ear_twitch_timer;
    float ear_twitch_amt;
    float damp_rate;
    float fx_alpha;
    bool  ahoge_enabled;

    /* 预计算局部坐标轮廓（供 LV_EVENT_DRAW_MAIN 零拷贝高质量绘制） */
    cpet_cat_fpt_t poly_body[28];
    uint16_t       poly_body_cnt;
    cpet_cat_fpt_t poly_head[44];
    uint16_t       poly_head_cnt;
    cpet_cat_fpt_t tail_pts[18];
    uint16_t       tail_cnt;

    lv_coord_t w;
    lv_coord_t h;
    float      scale;
    float      cx;
    float      cy;
    bool       initialized;
} cpet_line_cat_t;

/**
 * @brief 在指定父容器中初始化糯米团子线稿小猫（零 malloc）
 */
void cpet_line_cat_init(cpet_line_cat_t *cat, lv_obj_t *parent, lv_coord_t w, lv_coord_t h);

/**
 * @brief 动态创建糯米团子线稿小猫组件（内部调用 cpet_line_cat_init）
 */
cpet_line_cat_t *cpet_line_cat_create(lv_obj_t *parent, lv_coord_t w, lv_coord_t h);

/**
 * @brief 释放根容器
 */
void cpet_line_cat_deinit(cpet_line_cat_t *cat);

/**
 * @brief 销毁由 cpet_line_cat_create 创建的实例并释放内存
 */
void cpet_line_cat_destroy(cpet_line_cat_t *cat);

/* ── 涂装与毛色定制 API ── */

/** 切换 5 套高颜值内置猫毛色之一 */
void cpet_line_cat_set_palette(cpet_line_cat_t *cat, cpet_cat_palette_id_t palette_id);

/** 自定义三色涂装（身体填充色 / 描边与五官主色 / 耳内微光与呆毛点缀色） */
void cpet_line_cat_set_custom_colors(cpet_line_cat_t *cat,
                                     uint32_t body_hex,
                                     uint32_t stroke_hex,
                                     uint32_t accent_hex);

/** 获取当前涂装配置 */
void cpet_line_cat_get_palette(const cpet_line_cat_t *cat, cpet_cat_palette_t *out_pal);

/** 获取内置涂装名称 */
const char *cpet_line_cat_palette_name(cpet_cat_palette_id_t palette_id);

/* ── 预设复合动作快捷入口（快轨） ── */

/** 切换 10 种预设动作之一（通过二阶弹簧物理与阻尼平滑过渡，不跳变） */
void cpet_line_cat_set_state(cpet_line_cat_t *cat, cpet_cat_state_t state);

/** 获取当前预设动作状态 */
cpet_cat_state_t cpet_line_cat_get_state(const cpet_line_cat_t *cat);

/** 触发一次轻戳互动冲击（切到 CPET_CAT_POKE 并向弹簧注入 Q 弹压扁速度脉冲） */
void cpet_line_cat_poke(cpet_line_cat_t *cat);

/* ── 面向 PetAI 的细粒度肢体自由度控制 API（精轨） ── */

/**
 * @brief 增量覆盖指定肢体自由度并平滑阻尼过渡
 */
void cpet_line_cat_set_pose(cpet_line_cat_t *cat, const cpet_cat_pose_t *pose, uint32_t transition_ms);

/** 获取当前目标肢体参数快照 */
void cpet_line_cat_get_pose(const cpet_line_cat_t *cat, cpet_cat_pose_t *out_pose);

/** 单部位便捷控制：头部歪头与视线方向（gaze_x/y: -1.0~1.0） */
void cpet_line_cat_set_head(cpet_line_cat_t *cat, float tilt_deg, float gaze_x, float gaze_y);

/** 单部位便捷控制：左右耳独立角度 */
void cpet_line_cat_set_ears(cpet_line_cat_t *cat, float l_deg, float r_deg);

/** 单部位便捷控制：眼部形态与睁眼度（0.0~1.0） */
void cpet_line_cat_set_eyes(cpet_line_cat_t *cat, cpet_cat_eye_t shape, float open_amt);

/** 单部位便捷控制：嘴部形态 */
void cpet_line_cat_set_mouth(cpet_line_cat_t *cat, cpet_cat_mouth_t shape);

/** 单部位便捷控制：尾巴高度（0.0~1.0）、摆幅与频率 */
void cpet_line_cat_set_tail(cpet_line_cat_t *cat, float lift, float amp, float freq);

/** 单部位便捷控制：右爪抬起高度（0.0~1.0）与挥动幅度（0.0~1.0） */
void cpet_line_cat_set_paw(cpet_line_cat_t *cat, float right_lift, float wave_amp);

/** 单部位便捷控制：双爪独立高度与右爪挥动 */
void cpet_line_cat_set_paws(cpet_line_cat_t *cat, float left_lift, float right_lift, float right_wave);

/** 单部位便捷控制：直接设置 Q 弹挤压与拉伸目标比例 */
void cpet_line_cat_set_squash(cpet_line_cat_t *cat, float sx, float sy);

/** 单部位便捷控制：开关头顶发光小呆毛 */
void cpet_line_cat_set_ahoge(cpet_line_cat_t *cat, bool enabled);

/** 单部位便捷控制：切换氛围线稿特效 */
void cpet_line_cat_set_fx(cpet_line_cat_t *cat, cpet_cat_fx_t fx_type);

/**
 * @brief 极轻量无依赖指令解析器（支持 KV 分号串或简单 JSON）
 * 新增支持：color=cream|orange|mist|neon|midnight, squash=1.2,0.8, ahoge=1|0
 */
bool cpet_line_cat_apply_cmd(cpet_line_cat_t *cat, const char *kv_or_json);

/* ── 动画驱动与辅助 ── */

/** 推进二阶弹簧物理、阻尼插值与几何缓存一帧，并触发局部重绘 */
void cpet_line_cat_tick(cpet_line_cat_t *cat, uint32_t dt_ms);

/** 设置组件左上角坐标 */
void cpet_line_cat_set_pos(cpet_line_cat_t *cat, lv_coord_t x, lv_coord_t y);

/** 获取根容器对象 */
lv_obj_t *cpet_line_cat_get_root(const cpet_line_cat_t *cat);

/** 获取预设状态可读名称 */
const char *cpet_line_cat_state_name(cpet_cat_state_t state);

#ifdef __cplusplus
}
#endif

#endif /* CPET_LINE_CAT_H */
