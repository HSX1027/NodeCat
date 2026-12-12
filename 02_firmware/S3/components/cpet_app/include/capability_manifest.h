/**
 * @file capability_manifest.h
 * @brief **能力清单**：把"这台设备对 AI 开放什么"变成**数据**，而不是散在提示词与测试里。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 它解决的是哪一类问题
 * ══════════════════════════════════════════════════════════════════════════
 * 本项目有三张能力表面（HAL 动词 / 规则引擎动作 / DSL 操作码），
 * 而"AI 能用哪些"这件事此前只存在于两个地方：
 *   · `ai_prompts.h` 里的**中文散文**（模型读的）；
 *   · 各测试文件里**各自写死**的清单（T10 T13 T14…）。
 *
 * ⇒ 于是"新加了一个动作，但忘了写进提示词"这件事**没有任何东西会发现**：
 *    测试各自维护自己的清单，提示词是一段字符串，两者之间没有链接。
 *
 * 本模块把这件事**收敛成一份数据**，并配三条判据：
 *   ① **完备性**：每一个对 AI 开放的能力，都必须在提示词里出现
 *      （否则 AI 不知道自己有这个能力）；
 *   ② **真实性**：不许出现对 AI 不开放的能力（否则 AI 会写出**必然被拒**的程序，
 *      而那正是 `ai_prompts.h` 里记着的那类缺陷）；
 *   ③ **镜像一致**：本清单必须与 `IoRuleEngine` / `SandboxVM` **真的枚举**
 *      逐名一致 —— 由测试比对，所以它是**被测试的镜像**，不是"另一份真理"。
 *
 * ⚠️ 判据 ② 里最重要的两个是 **`system` 与 `timer_set`**：
 *    它们**故意不对 AI 开放**（AI 产物不该能关机、也不该参与基座调度）。
 *    这条取舍此前只写在 `test_capability_surface.cpp` 的注释里 ——
 *    也就是说**只对 DSL 表面生效**。若有人把它们写进**规则模式**的提示词，
 *    模型就会照写，而**没有任何东西会红**。本清单把这条取舍提升为数据。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么还要一个"生成文本"的接口
 * ══════════════════════════════════════════════════════════════════════════
 * 提示词是**常量**（编译期字符串），运行时拼不出来；但"能力清单"可以在
 * **运行时**生成一段文本，用于：
 *   · 串口 `REPL` 的 `CAPS` 命令（用户/调试能问"它到底会什么"）；
 *   · 将来把清单作为**工具描述**发给模型（而不是让它去读散文）。
 * 两者同源，所以不会一个说 A、一个说 B。
 */
#ifndef CAPABILITY_MANIFEST_H
#define CAPABILITY_MANIFEST_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 一个能力（动作 / 触发 / DSL 动词）在清单里的记录。 */
typedef struct {
  const char* name;      /**< 名字（必须与引擎导出的字符串**逐字符**相同）*/
  uint8_t     for_ai;    /**< 1 = 对 AI 开放；0 = **基座专属**，不得出现在提示词里 */
  const char* reason;    /**< `for_ai == 0` 时**必须**给出理由；否则为 nullptr */
} cap_item_t;

/** 清单的一"类"（动作 / 触发 / DSL 动词…）。 */
typedef struct {
  const char*        label;   /**< 给日志看的类别名 */
  const cap_item_t*  items;
  int                count;
} cap_group_t;

/** 规则引擎动作那一组（镜像 `ACTION_NAMES`）。 */
const cap_group_t* cap_actions(void);
/** 规则引擎触发类型那一组（镜像 `TRIGGER_NAMES`）。 */
const cap_group_t* cap_triggers(void);
/** DSL 动词那一组（镜像 `kDslOps`）。 */
const cap_group_t* cap_dsl_ops(void);

/** 组内按名字查一项；找不到返回 nullptr。 */
const cap_item_t* cap_find(const cap_group_t* g, const char* name);

/** 该名字是否**对 AI 开放**（不在清单里 = 不开放）。 */
int cap_is_for_ai(const cap_group_t* g, const char* name);

/**
 * @brief 检查：组里**每一个对 AI 开放的能力**都出现在 `text` 里。
 *
 * @param missing 可选，指出第一个缺失的名字（便于报错时直接说是谁）
 * @return 缺失的个数
 *
 * ⚠️ 用**子串**查找，与提示词的散文性质相符（`led_flash` 出现在
 *    `led_flash(color[r,g,b])` 里）。子串匹配的代价是可能漏判
 *    （`text` 里恰好有别的词包含它），所以调用方还应配合"真实性"那条。
 */
int cap_check_documented(const cap_group_t* g, const char* text, const char** missing);

/**
 * @brief 检查：`text` 里**不得**出现任何"不对 AI 开放"的能力名。
 *
 * @param offender 可选，指出第一个违规的名字
 * @return 违规的个数
 *
 * 🔴 这是**安全边界**那一条：`system` / `timer_set` 出现在提示词里，
 *    模型就会照写，而规则引擎**会接受**它们 —— 于是 AI 产物能关机、
 *    能改基座调度，而用户不知道为什么。
 */
int cap_check_not_leaked(const cap_group_t* g, const char* text, const char** offender);

/**
 * @brief 把整份清单渲染成一段文本（供 `REPL: CAPS` 与将来的工具描述用）。
 *
 * @param buf 输出缓冲；`cap` 为 0 时返回**需要的字节数**（含结尾 0）
 * @return 写入的字节数（不含结尾 0）；缓冲不够时返回所需字节数
 *
 * ⚠️ 截断时**返回所需长度而不是"写了一半"** —— 调用方据此知道要多大缓冲。
 *    直接写半段会让"能力清单"缺项，而缺项正是本模块要防的事。
 */
size_t cap_render(char* buf, size_t cap);

/** 清单规模（诊断用）。 */
int cap_total_items(void);
int cap_total_for_ai(void);

/**
 * @brief v0.18.0 沙箱能力权限分级（P0..P6）
 *   - P0: 纯算术/控制流/私有变量（mem_rd/mem_wr）
 *   - P1: 只读传感器与按键（sensor/input）
 *   - P2: 视觉显示与情绪（text/page/face/show_meme/backlight/notify）
 *   - P3: 机身灯光与触觉震动（led_set/led_flash/led_pulse/vibrate/beep）
 *   - P4: 外部网络请求与下载（download）—— **安装/首次执行需“人”确认**
 *   - P5: 蓝牙 HID 键鼠注入与 A2DP 音频控制（hid_move/hid_click/hid_key/a2dp_vol/mp3_ctrl/app_invoke）—— **安装/首次执行需“人”确认**
 *   - P6: 基座专属系统控制（system/timer_set）—— **严禁对 AI 开放**
 */
typedef enum {
  CAP_PERM_P0_COMPUTE = 0,
  CAP_PERM_P1_SENSOR  = 1,
  CAP_PERM_P2_UI      = 2,
  CAP_PERM_P3_ACTUATOR = 3,
  CAP_PERM_P4_NETWORK = 4,
  CAP_PERM_P5_HID_AUDIO = 5,
  CAP_PERM_P6_SYSTEM  = 6,
} cap_perm_level_t;

/** 查询某个动作或 DSL 动词的权限等级（P0..P6）。 */
cap_perm_level_t cap_get_perm_level(const char* name);

/** 该权限等级在安装/首次激活前是否必须经过“人”确认（P4 网络与 P5 HID/音频返回 1）。 */
int cap_perm_requires_user_confirm(cap_perm_level_t perm);

/** 扫描一段 DSL 或 Rule JSON，返回其触发的最高权限等级；若包含 P4/P5 能力则置 `*out_need_confirm = 1`。 */
cap_perm_level_t cap_scan_json_perm(const char* json_text, int* out_need_confirm);

#ifdef __cplusplus
}
#endif

#endif /* CAPABILITY_MANIFEST_H */
