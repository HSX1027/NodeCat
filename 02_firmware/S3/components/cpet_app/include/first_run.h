/**
 * @file first_run.h
 * @brief **初次使用引导**的决策逻辑 —— 纯函数，宿主可逐分支断言。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么把它单独抽出来（本会话第 6 次用同一条判据）
 * ══════════════════════════════════════════════════════════════════════════
 * `AI能力报告.md` 的核心结论之一是：**显示与触摸驱动完全没有宿主断言**，
 * 而"首用引导"若只写成"在屏上画几行字"，就会落进同一个坑 ——
 * 分支对不对只能靠插上板子用眼睛看。
 *
 * 而"**这个状态下该给用户看什么**"是**可判定但不可观测**的纯逻辑：
 * 给同样的状态，答案唯一；而它错了**不会崩、不会报错，只是用户被引到错的地方**。
 * ⇒ 抽成纯函数，用宿主断言把每个分支钉住（并有 perturbation 验收）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 它覆盖的**真实首次使用流程**
 * ══════════════════════════════════════════════════════════════════════════
 *   ① 上电、屏亮 ⇒ **没有凭据** ⇒ 告诉用户：手机连哪个 AP、开哪个地址、填什么
 *   ② 用户填完 SSID/密码/API Key ⇒ PICO 重启进 STA ⇒ **已配置、正在连**
 *   ③ 连上 ⇒ **有网但没 Key** ⇒ 告诉用户去补 API Key（**这一步容易漏：没 Key 就聊不了**）
 *   ④ 有网有 Key ⇒ 进 AI 对话
 *   ⑤ 配了但连不上 ⇒ **别再叫他重配**，让他查密码/信号
 *
 * 🔴 第 ③ 条是本模块存在的一个具体理由：`wifi_state` 只说"配没配、连没连"，
 *    **完全没说"有没有 API Key"**。而"连上了网但没填 Key"是一个**真实且常见**的中间态 ——
 *    若不给它单独一屏，用户会看到"已联网"却怎么都聊不上，**没有任何提示**。
 */
#ifndef CPET_FIRST_RUN_H
#define CPET_FIRST_RUN_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 引导阶段（顺序即真实流程顺序） */
typedef enum {
  FR_ONBOARD_AP = 0,   /* ① 未配置：给出 AP 名与配置页地址 */
  FR_CONNECTING,       /* ② 已配置、正在连 */
  FR_NEED_API_KEY,     /* ③ 有网、无 Key：去补 Key */
  FR_READY,            /* ④ 有网有 Key：可以对话 */
  FR_CONNECT_FAILED,   /* ⑤ 配了但连不上：查密码/信号 */
  FR_OFFLINE,          /* ⑥ 曾在线过、现在断了（与"连不上"区分） */
  FR_COUNT
} first_run_stage_t;

/** 渲染所需的一屏内容（**指针指向静态串**，调用方不要释放） */
typedef struct {
  first_run_stage_t stage;
  const char* title;      /* 大字号标题 */
  const char* line1;      /* 正文第一行（可空） */
  const char* line2;      /* 正文第二行（可空） */
  const char* line3;      /* 正文第三行（可空） */
  bool        show_ap;    /* true = 需要突出显示 AP 名与配置页地址 */
} first_run_view_t;

/**
 * @brief 由**已观测到的事实**决定该显示哪一屏。
 *
 * @param wifi_state    `HSPI_WIFI_ST_*`（0=未配置 1=已配置未连 2=已联网）
 * @param has_api_key   是否已从网关同步到 LLM API Key
 * @param ever_online   本次开机后**是否曾经连上过**
 *                      （用于把"一直连不上"与"连上又断了"分开：两者的排查方向不同）
 * @return 该显示的视图；`stage` 越界输入按最保守的一屏处理（见实现）
 *
 * ⚠️ **纯函数**：不读全局、不碰硬件、无副作用 ⇒ 宿主可穷举断言。
 */
first_run_view_t first_run_view(int wifi_state, bool has_api_key, bool ever_online);

/** 阶段名（日志与测试用；未知值返回 "?"） */
const char* first_run_stage_name(first_run_stage_t s);

/**
 * @brief 该阶段**是否应当拦截 AI 对话入口**。
 *
 * 🔴 为什么要有这个函数而不是让调用方自己判断：
 *    "没配好就不让聊天"是**产品决定**，必须只有**一处**说它。
 *    否则会出现"有的入口拦、有的不拦"—— 而那种不一致**不会报错**，
 *    只是用户有时能用有时不能用，最难查。
 */
bool first_run_blocks_chat(first_run_stage_t s);

/* ══════════════════════════════════════════════════════════════════════════
 * MIG(ML-0311)：**装置侧状态机**（把已观测到的事实喂进来，取回"该显示什么"）
 * ══════════════════════════════════════════════════════════════════════════
 * `first_run_view()` 是纯函数（上面）。但设备上还需要有人**记住**
 * "有没有 Key""曾经连上过没有"，以及**只在阶段变化时**才去动 UI ——
 * 后者不是优化，是正确性：
 *
 * 🔴 每拍都调 `UICore::set_face()` 会把 `face_generation()` 推高，
 *    而语音（云合成，必然迟到）正是靠这个版本号判断"这句话是不是已经过时"。
 *    版本被无意义地推高 ⇒ 该播的话被**误判为过时**丢掉了，
 *    现象是"宠物越来越不爱说话"，而代码里每一处看起来都对。
 *    （这条坑记在 `ui_core.h` 的 `face_generation()` 说明里。）
 *
 * ⚠️ **并发约定**：`first_run_note_telemetry` / `first_run_note_key` /
 *    `first_run_tick` 三者都由**同一个任务**调用 —— 设备上是主循环任务
 *    （遥测解析在 `serial_repl.cpp::poll_gateway()`，UI 合帧在
 *    `cpet_app_glue.cpp::cpet_app_tick()`，两者都在它里面）。
 *    本模块**不加锁**，这是有意为之：加锁会让"只有一个写者"这条约定
 *    从编译期事实退化成一个运行期协议。
 */

/** 记一次网关遥测。**每次遥测都调**（1 s 一次）。
 * @param wifi_state `HSPI_WIFI_ST_*`（**不是** 旧的 1 比特 wifi_status）*/
void first_run_note_telemetry(int wifi_state);

/** 记一次"手上有没有 Key"的观测（由胶水层问过 `ai_engine` 之后回填）。 */
void first_run_note_key(bool has_api_key);

/** 复位（只给测试用；设备侧不调：真机上没有"重新第一次使用"这回事）。 */
void first_run_reset(void);

/**
 * @brief 周期维护：重算当前阶段，**变化时**把视图交给注入的渲染器。
 *
 * @param now_ms     当前毫秒（由调用方给，便于宿主推进时间）
 * @param render_out 渲染回调；传 NULL 表示"不画，只维护状态"（宿主用）
 * @param user       透传给 `render_out`
 * @return true = **本次这一拍阶段发生了变化**（新装了引导屏，或撤掉了它）
 */
typedef void (*first_run_render_fn)(const first_run_view_t* view, void* user);
bool first_run_tick(uint32_t now_ms, first_run_render_fn render_out, void* user);

/** 当前视图（未调用过 tick 时是"未配置"那一屏，不会返回空指针）。 */
const first_run_view_t* first_run_current_view(void);
/** 当前阶段。 */
first_run_stage_t first_run_current_stage(void);

/**
 * @brief 现在**是否允许开始一次对话**（按当前真实阶段判，不是按最近一次 tick）。
 *
 * 这是"用户想聊天"这件事的**唯一闸门**。刻意做成独立函数：
 * 调用方不该自己 `if (stage == FR_READY)` —— 那样一旦有人放宽了就绪条件，
 * 就会出现"有的入口拦、有的不拦"，而那种不一致不会报错，
 * 只是用户有时能用有时不能用，是最难查的一类。
 */
bool first_run_chat_allowed(void);

#ifdef __cplusplus
}
#endif
#endif /* CPET_FIRST_RUN_H */
