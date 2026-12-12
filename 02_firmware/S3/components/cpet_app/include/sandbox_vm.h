#ifndef SANDBOX_VM_H
#define SANDBOX_VM_H

/**
 * @file sandbox_vm.h
 * @brief v2 受限 DSL 沙盒 VM (栈机)。
 *
 * 安全红线 (结构保证, 非提示词):
 *  1. 无指针/无地址: 只有只读字节码 + 定长值栈 + 定长寄存器 + 字符串表 + 调用栈 + app 私有 KV;
 *  2. 时间有界: 指令预算 (INSN_BUDGET) + 每指令固定成本;
 *     ⚠️ MIG(ML-0263) 更正：`WAIT` 现在把时长记进 `Resume::elapsed_ms`，语义上
 *     是"这段程序总共打算等多久"，而不是 `pc++` 的空操作。原注释写"WAIT 不计预算"
 *     ⇒ 但**实测那会让 `wait; jmp` 永不终止**（测试 ③ 发现的）：既不结束、
 *     又不耗预算，连切片循环都退不出来。**现在 WAIT 一律计入预算**（它就是
 *     一条被执行的指令），"有界但带等待"与"无界"因此仍可区分。
 *     要跑得久，就写有界循环 —— 这与 v0.7.1 修正后的提示词一致。
 *  3. 内存有界: 栈≤STACK_SIZE, 寄存器≤REGS, 调用深≤CALL_DEPTH, 字符串≤MAX_STRINGS×STRING_LEN;
 *  4. 无网络: opcode 表无任何射频指令; IO 全部经 HardwareHal (能力面, 无人格/记忆写入);
 *  5. 失败关闭: 编译期全量校验, 运行期越界/除零/超预算 -> fault 码。
 *
 * 纯逻辑: 不依赖 Arduino.h (仅 ArduinoJson + hardware_hal), 可宿主机单元测试。
 * 与 仿真测试环境/ai_integration_sim.py::sandbox_run 栈机语义兼容
 * (load/dup/mul/mulc/add/addc/store/out/wait/beep)。
 */

#include <stdint.h>
#include "resource_arbiter.h"
#include "mcp_tool_policy.h"   /* MIG(ML-0290): RunCtl.arbiter */
#include <ArduinoJson.h>
#include "hardware_hal.h"

class SandboxVM {
public:
  /* ---------------- 容量上限 ---------------- */
  static constexpr int MAX_CODE = 1024;
  static constexpr int STACK_SIZE = 64;
  static constexpr int REGS = 32;
  static constexpr int CALL_DEPTH = 8;
  static constexpr int MAX_STRINGS = 64;
  static constexpr int STRING_LEN = 64;
  static constexpr int VM_MEM_SIZE = 64;    /* app 私有 KV: 64 个 int32 */
  static constexpr uint32_t INSN_BUDGET = 100000;
  /* MIG(ML-0287)：震动的**硬上限**。
   * 感觉类能力必须有上限，否则 AI 能写"一直震"，体验与功耗都不可接受。
   * 上限放在编译/执行层，而**不是**靠提示词约束 ——
   * **提示词是约定，clamp 才是保证**。2 秒足够表达"抖一下 / 急促提醒"，
   * 又不会让人担心马达。 */
  static constexpr uint16_t VIBRATE_MS_MAX = 2000;

  /* ---------------- opcode 白名单 ---------------- */
  enum Op : uint8_t {
    OP_HALT = 0x00, OP_NOP = 0x01,
    OP_LOADC = 0x02, OP_LOAD = 0x03, OP_STORE = 0x04,
    OP_DUP = 0x05, OP_DROP = 0x06, OP_SWAP = 0x07,
    OP_ADD = 0x10, OP_SUB = 0x11, OP_MUL = 0x12, OP_DIV = 0x13, OP_MOD = 0x14,
    OP_NEG = 0x15, OP_ADDC = 0x16, OP_MULC = 0x17,
    OP_EQ = 0x20, OP_NE = 0x21, OP_LT = 0x22, OP_GT = 0x23,
    OP_LE = 0x24, OP_GE = 0x25, OP_AND = 0x26, OP_OR = 0x27, OP_NOT = 0x28,
    OP_JMP = 0x30, OP_JZ = 0x31, OP_JNZ = 0x32, OP_CALL = 0x33, OP_RET = 0x34,
    OP_WAIT = 0x40, OP_TICKS = 0x41, OP_RAND = 0x42,
    OP_LED_SET = 0x50, OP_LED_FLASH = 0x51, OP_BEEP = 0x52, OP_TEXT = 0x53,
    OP_PAGE = 0x54, OP_FACE = 0x55, OP_A2DP_VOL = 0x56, OP_MP3_CTRL = 0x57,
    OP_SENSOR = 0x58, OP_INPUT = 0x59, OP_MEM_WR = 0x5A, OP_MEM_RD = 0x5B,
    OP_NOTIFY = 0x5C, OP_HID_MOVE = 0x5D, OP_HID_CLICK = 0x5E, OP_HID_KEY = 0x5F,
    OP_OUT = 0x60,
    /* MIG(ML-0287)：`vibrate` 动词 —— 硬件早就有（PMIC DLDO1，见 power_vibrate），
     * 但沙盒里**一直没有动词** ⇒ AI 写不出"抖一下"。
     * 这是本项目第 10 次同类缺陷（能力在、AI 不知道），也是 T1 缺口清单里的一条。
     * 编号接在 IO 段之后，保持整段连续。 */
    OP_VIBRATE = 0x62,
    /* MIG(ML-0288)：补齐"规则能做、DSL 做不到"的三个动词。
     *
     * 判据是**表面不对称**：`io_engine` 的 `ACTION_NAMES` 里有 `led_pulse` /
     * `a2dp_mute` / `backlight`，而 DSL 的操作表里**没有**它们 ——
     * 于是 AI 写规则能做这三件事，写 DSL 程序却做不了。这是本项目
     * 反复出现的"能力在、某个表面不知道"的第 11 次，只是这次是**两个表面之间**的差。
     *
     * 编号继续接在 IO 段之后，保持整段连续。 */
    OP_LED_PULSE = 0x63,
    OP_A2DP_MUTE = 0x64,
    OP_BACKLIGHT = 0x65,

    /* MIG(ML-0292)：`show_meme` —— 让 AI 产物能**主动发一张图**。
     *
     * 为什么是现在：到 v0.8.34，表情包索引（检索）、解码、贴图、端到端粘合
     * 都已经独立测过并且**串起来了**，但**沙盒里没有任何动词能触达它** ——
     * 于是"AI 在合适的时候发张图"这件事在真机上做不到。
     * 这是本项目第 12 次同类缺陷（能力在、已实现、**没有人调用**）。
     *
     * ── 数据模型（**本动词的 blob 决策**）──────────────────────────────
     * 四个操作数走**栈**（与 `text`/`led_set` 同形，因为它们含字符串）：
     *   压栈顺序（先压的在栈底）：
     *     ① 字符串索引 = **标签名**（`"funny"` / `"funny|cheer"` / 空串＝不限）
     *     ② 立即数 = `builtin_only`（1 = 只要内置，没网时用）
     *     ③ 立即数 = **情绪索引**（`meme_mood_t`，编译期由名字解析而来）
     *     ④ 立即数 = 模式（0 = 显示该情绪下的一张图）
     *
     * **为什么情绪用"编译期解析成索引"而不是把名字压栈**：
     * 名字写错可以在**编译期**报错（AI 能立刻看到并改），
     * 而放到运行期就变成一次静默的"没找到合适的图"。
     * 标签同理走 `meme_tag_from_name()` —— 不认识的名字编不过。
     *
     * **为什么标签是位掩码而不是索引**：检索语义本来就是"命中任一即可"，
     * 而组合写法（`"funny|cheer"`）让一次调用表达"搞笑或打气"。
     *
     * 模式字段留在这里是为了**以后加"按 id 显示"时不必再改格式** ——
     * 同一个动词的扩展靠模式值，而不是新增操作码。 */
    OP_SHOW_MEME = 0x66,
    OP_APP_INVOKE = 0x67,
    OP_CV_TEXT = 0x68,
    OP_CV_VAL = 0x69,
    OP_CV_COLOR = 0x6A,

    /* ── IO 段的**边界符号**（MIG(ML-0289)）──────────────────────────────
     * "IO 段" = 触达硬件/外设的动词，`0x50` 起到这里为止。
     *
     * 为什么要一个显式的边界：契约测试要遍历"IO 段的每个动词"，
     * 而它此前把上界写成**上一个动词的名字**（先是 `0x61`，后来是 `OP_VIBRATE`）。
     * 于是每加一个动词，测试的扫描范围就**落后一格** ——
     * v0.8.27 加完三个动词后，T10 的那条"上界之后不得还有具名动词"立刻报红，
     * 正是这个原因（**是它该做的，但每加一次都要人改一处是没必要的摩擦**）。
     *
     * 现在两处测试都引用 `OP_IO_LAST`：加动词只需把它下移，
     * 而"上界之后不得还有具名动词"那条断言会保证**没人忘记下移**。 */
    OP_IO_LAST = 0x6A,
    /* MIG(ML-0180)：媒体获取 —— 让 AI 产物也能"下内容"。
     * 操作数 = **strings 表索引**（与 jmp/字符串统一用 a 字段），紧跟立即数表示类型
     * （0=image 1=music 2=text）。
     * 语义：请求下载并落 TF 卡。**只给这一个动词** —— 不暴露任意路径或文件写入，
     * 目录/扩展名/容量/原子性全部由 media_download_core + media_store 强制。 */
    OP_DOWNLOAD = 0x61
  };

  /* ---------------- 故障码 ---------------- */
  enum Fault : uint8_t {
    FAULT_OK = 0, FAULT_STACK_U = 1, FAULT_STACK_O = 2, FAULT_DIV0 = 3,
    FAULT_BAD_OP = 4, FAULT_CALL = 5, FAULT_BUDGET = 6, FAULT_JUMP = 7,
    FAULT_BAD_REG = 8, FAULT_MEM = 9, FAULT_BAD_STR = 10,
    /* MIG(ML-0290)：所需硬件资源当前不可用。
     *
     * 为什么需要**单独的 fault**而不是复用别的：这个 fault 的语义是
     * "程序没错，是现在不能用"（例如卡被别的占用者拿着），
     * 而其它 fault 都是"程序有问题"。
     *
     * 🔴 因此它**不应触发回滚**：把"资源忙"当成崩溃，
     *    会让一个完全正确的 AI 程序因为一次并发访问被**回滚并拉黑**
     *    —— 与本项目在配额上定下的原则一致（配额耗尽也是**正常结束**）。 */
    FAULT_RESOURCE_BUSY = 11,

    /* MIG(ML-0292)：两个"设备现在给不了"的 fault。
     *
     * 与 `FAULT_RESOURCE_BUSY` 同族：**都是可解释的失败，不是程序写错了**。
     * 所以 `program_store` 必须把它们当**正常结束**（不回滚、不记 crashed、
     * 不拉黑开机自启）—— 否则一个完全正确的 AI 程序会因为"这台机器还没有
     * 显示通路"而**永久消失**，而用户看到的是"我的程序突然没了"。
     *
     * 为什么分两个而不是合并：
     *   · `FAULT_NO_PROVIDER` 是**部署缺口**（固件没接取字节的通路）⇒ 刷固件解决；
     *   · `FAULT_NO_MATCH` 是**内容缺口**（该情绪+标签下一张图都没有）⇒ 补素材解决。
     * 合并成一个的话，日志里分不清该去补素材还是该去修固件。 */
    FAULT_NO_PROVIDER = 12,
    FAULT_NO_MATCH = 13,

    /* MIG(ML-0295)：调用被**白名单**拒绝。
     *
     * 与 `FAULT_NO_MATCH` 同族：**可解释的失败，不是程序写错了**。
     * 但两者要分开 —— 白名单是**权限**问题（这件事本来就不该做），
     * 内容缺口是**资源**问题（该做但现在没有）。
     * 混在一起的话，日志里分不清该去改代码还是该去补素材。
     *
     * ⚠️ 正常情况下**编译期**就会拦住未授权的组合（见 OP_APP_INVOKE），
     *    所以这条 fault 只会在"编译产物比当前白名单旧"（blob 是持久化的）时出现。
     *    留着它是为了那种情况**有明确说法**，而不是落到泛泛的 bad_opcode。 */
    FAULT_NOT_AUTHORIZED = 14,

    /* v0.10.45：**读一个从未写过的内存槽**。
     *
     * 与 `FAULT_MEM`（下标越界）分开，因为诊断价值完全不同：
     *   · `FAULT_MEM`      = 程序把 0~63 之外的数字当槽号用；
     *   · `FAULT_MEM_UNINIT` = 槽号合法，但那个槽**还没被写过**。
     * 后者是 AI 程序里**真实的、常见的一类错**：把"上一帧状态"存在某槽里，
     * 却忘了在循环之前初始化（实测：触控板程序就是这样）。
     *
     * 🔴 为什么**不**让它静默读到 0：那样程序照跑，只是第一帧的位移错得离谱，
     *    表现为"鼠标猛地一跳"。现象与原因相距极远 —— 而把它变成一个**带槽号**
     *    的 fault，上层就能写进纠偏提示，模型下一轮自己就补上了。
     *
     * ⚠️ 它属于"程序写错了"（不是"现在不能用"），所以**不**进
     *    `fault_is_normal_end()`：该回滚就回滚。 */
    FAULT_MEM_UNINIT = 15
  };

  /* 固定 8 字节指令: op + flags + a(i16) + b(i32); 跳转偏移以"指令"为单位 */
  struct Insn { uint8_t op; uint8_t flags; int16_t a; int32_t b; };

  /* MIG(ML-0303)：**本固件认识的 DSL 版本上限**。
   *
   * 背景：`"version"` 这个字段一直**被静默忽略**（实测 `sandbox_vm.cpp` 里
   * 完全没有读它）。而它就在提示词的 schema 里（`"version":2`），
   * 所以 AI 会认真填 —— 一个"认真写但被无视"的字段比没有更糟：
   * 它让人以为版本兼容性有人管。
   *
   * 今天不出事的原因很具体：`install()` **一定先 compile()**，
   * 所以"未来版本的 blob"里那些新 opcode 会在编译期被拒（`FAULT_BAD_OP`），
   * 不会有"静默按错语义执行"的问题。
   *
   * 但那条防线是**间接**的：它拦的是"不认识的 opcode"，
   * 而不是"已知 opcode 在新版本里改了语义"。后者一旦发生，
   * 旧固件会**把新 blob 按旧语义跑完，且不报任何错**。
   *
   * ⇒ 这里把版本变成一个**真正被检查的上界**：
   *    高于它的 blob 一律拒绝，并说明原因。
   *    代价是"未来版本的程序在旧固件上跑不了" —— 那本来就是事实，
   *    只是从**静默跑错**变成**明确拒绝**。 */
  static constexpr int CPET_DSL_VERSION = 2;

  struct Program {
    char app_id[24] = {0};
    char name[32] = {0};
    uint16_t code_len = 0;
    uint16_t string_count = 0;
    uint8_t input_count = 0;
    int32_t input_defaults[REGS] = {0};
    char var_names[REGS][16] = {{0}};
    char strings[MAX_STRINGS][STRING_LEN];
    Insn code[MAX_CODE];
  };

  struct RunResult {
    bool ok = false;
    int32_t result = 0;
    uint8_t fault = FAULT_OK;
    uint32_t insns = 0;
    /* 累计的 WAIT 时长（毫秒）。仅统计语义，不真的阻塞 —— 见 step() 说明。 */
    uint32_t elapsed_ms = 0;
  };

  /* 编译: AI 输出的 JSON 程序 -> 字节码。err 返回错误描述。 */
  bool compile(const char* json, size_t len, Program& out, char* err, size_t elen);
  bool compile_mode(const char* json, size_t len, Program& out,
                    uint8_t ai_perm_mode, char* err, size_t elen);

  /* ==========================================================================
   * MIG(ML-0263)：**可切片的执行**（Resume）—— 让 AI 程序不再"一跑就独占主循环"   *
   * 背景（两条已实测的缺口，互为因果）：
   *   · **A2**：`run()` 是同步跑到结束的。一次 `run_active` 期间主循环
   *     （按键/触摸/UI/音频下行）全停；程序越长，用户越像"死机"。
   *   · **A1**：`OP_WAIT` 此前是 `pc++; break;` —— **不消耗时间**。于是提示词里
   *     `wait 15; jmp 循环` 这种"边等边循环"会瞬间烧完指令预算，被判
   *     `FAULT_BUDGET`，而 `run_active` 把任何 fault 都当崩溃 ⇒ **回滚 + 记
   *     crashed + 进启动黑名单**。即"按提示词写的常驻程序"必定被判死。
   *
   * 本结构把"执行到一半的状态"显式化，于是两件事同时成立：
   *   1. 调用方可以**只跑 N 条指令**就交还控制权（`run_slice`），主循环于是
   *      还能响应按键 —— A2 有了落点；
   *   2. `WAIT` 有了**语义**（累计 `elapsed_ms`）而不必消耗指令预算，
   *      "等一会儿再做一次"可以被区分于"死循环" —— A1 有了落点。
   *
   * ⚠️ 容量：`stack`/`regs`/`mem`/`call_stack` 合计 ≈ 1.2 KB。**不要放在栈上
   *    递归调用**（本工程已因 9.4 KB 的 `Program` 局部变量踩过一次栈溢出）。
   *    设备侧一律 static 驻留，由单一任务串行驱动。
   * ========================================================================== */
  struct Resume {
    int32_t  stack[STACK_SIZE] = {0};
    int32_t  regs[REGS] = {0};
    uint16_t call_stack[CALL_DEPTH] = {0};
    int32_t  mem[VM_MEM_SIZE] = {0};
    /* v0.10.45：哪些内存槽**被写过**。
     *
     * 为什么需要它：`mem[]` 是零初始化的，而"读一个从未写过的槽"在
     * **AI 程序里是常见的真错误**（实测：触控板程序把"上一帧坐标"存 k:2/k:3，
     * 却忘了在循环之前初始化 ⇒ 第一圈读空槽）。
     * 若不区分，读到的是 0，程序照跑，只是第一帧算出一个假位移 ——
     * 表现为"鼠标猛地一跳"，而现象与原因相距极远。
     * ⇒ 标记它，读未写过的槽走 `FAULT_MEM_UNINIT`。 */
    uint8_t  mem_ready[VM_MEM_SIZE] = {0};
    /* 出 `FAULT_MEM_UNINIT` 时是哪个槽（-1 = 不适用）。让上层能把它写进
     * 纠偏提示，模型下一轮就知道该初始化哪个槽。 */
    int16_t  fault_slot = -1;
    int32_t  sp = 0;
    int32_t  cp = 0;
    int32_t  pc = 0;
    uint32_t insns = 0;        /* 本次执行累计指令数（切片之间保留） */
    uint32_t budget = INSN_BUDGET;
    uint32_t elapsed_ms = 0;   /* 累计 WAIT 时长 */
    uint32_t rng = 0x12345678u;
    uint8_t  fault = FAULT_OK;
    bool     started = false;  /* 首次 step 时装入 inputs/clock */
    bool     ended = false;    /* 已到 out/halt 或自然结束 */
    int32_t  result = 0;       /* out/halt 时的结果（或自然结束时的栈顶） */

    /* MIG(ML-0265)：**长驻程序**模式。
     *
     * 置 true 后，step() **不再**因总预算耗尽而判 FAULT_BUDGET；停止执行的
     * 责任完全交给调用方（切片调度方每次只给固定条数，然后让出）。
     *
     * 为什么必须区分这两种模式（而不是简单调大预算）：
     *   · **同步入口** `run()` 是"跑到结束拿结果"的契约。它必须有总上限，
     *     否则一个死循环会把调用它的任务永久卡住。默认 unlimited=false。
     *   · **调度入口** `run_slice()` 的契约是"每次推进一点点"。一个
     *     `wait(1000)` 后重复的常驻程序**在语义上是合法的**（它每次都让出），
     *     可工作总量必然超过任何固定预算 —— 把它判成故障会让装载层
     *     "回滚 + 记 crashed + 拉黑"，即**把正常的长驻程序当崩溃**。
     *
     * 红线仍在：不含 WAIT 的紧循环永远不主动让出，它会在**单片内**耗尽
     * 切片额度，于是调用方每次都只能推进固定步数而毫无进展 —— 由调度方
     * 依 `elapsed_ms` 是否增长来判定，见 ProgramStore::tick()。 */
    bool     unlimited = false;
  };

  /* step() 的结果：**调用方只需看这个**。故障码在 Resume::fault 里。 */
  enum StepStatus : uint8_t {
    STEP_OK = 0,    /* 执行了一条指令，程序未完（可继续） */
    STEP_WAIT,      /* 刚执行的是 WAIT：不阻塞、不消耗时间，仅累计 elapsed_ms */
    STEP_DONE,      /* 程序已正常结束 */
    STEP_FAULT      /* 出错：读 Resume::fault */
  };

  /* 一次执行的控制参数（把 run() 的裸参数收成一个结构，便于切片调用）。 */
  struct RunCtl {
    const Program* prog = nullptr;
    HardwareHal*   hal = nullptr;
    const int32_t* inputs = nullptr;   /* nullptr ⇒ 用 prog->input_defaults */
    uint8_t        input_count = 0;
    uint32_t (*clock)() = nullptr;

    /* ── MIG(ML-0290)：资源准入（**可选**，默认 nullptr = 不检查）────────
     *
     * 为什么需要：`OP_DOWNLOAD` 是整个 DSL 里**唯一**消耗被仲裁资源的操作
     * （它要写 TF 卡）。在它之前加准入检查，"卡被别的占用者拿着"就会
     * 变成一次可解释的拒绝，而不是一次莫名的失败。
     *
     * 为什么做成**可选指针**而不是必填：
     *   · 既有调用方（`program_store`、各宿主用例）不必改就能继续编译运行；
     *   · 宿主用例想测"不检查"这条路径时也测得到。
     *   ⇒ 默认行为**完全不变**，这是新增能力时的既定做法。
     *
     * ⚠️ 归属者固定是 `OWNER_AI_PROGRAM` —— 沙盒里跑的都是 AI 产物。
     *    这样"AI 产物不能抢走基座正在用的卡"由仲裁表自动成立。 */
    resource_arbiter_t* arbiter = nullptr;

    /* ── v0.8.83：`app_invoke` 的**执行汇点**（可选，默认 nullptr）───────
     *
     * 🔴 为什么需要它：`app_invoke` 此前**只做准入、从不执行** ——
     *    过完 `app_invoke_admit()` 就压 1 入栈、`pc++`，
     *    于是 AI 收到的语义是"**成功**"，而实际上**什么都没发生**。
     *
     *    这正是本项目反复出现的那类缺陷（"能力在、已实现、**没有人调用**"），
     *    而它在本项目自己的注释里就已经自相矛盾：
     *      · `sandbox_vm.h` 说"动作的真正执行归 T2 应用自己"；
     *      · `app_invoke.cpp` 说 `music.pause` 的 `CAP_NONE` 会导致
     *        "**播放资源永远不释放**"。
     *    后者只有在**真的执行过**时才有意义 —— 而它从来没被执行过，
     *    所以那句话"原样成立"（`test_program_store.cpp` 14a2 记的正是这件事）。
     *
     * ✅ 修法沿用本项目已有的模式（`proactive_runtime_set_sink`、
     *    `serial_repl_set_reload_hook`）：**VM 保持纯逻辑，执行交给汇点。**
     *    于是 VM 仍可宿主测试 —— 测试装一个汇点，断言"收到了什么"。
     *
     * ⚠️ `nullptr`（默认）= **不记录请求**。这时准入照旧、资源照旧被占，
     *    但请求没有出口 ⇒ AI 仍然拿到"成功"而什么都没发生。
     *    保留这个默认是为了**既有调用方行为完全不变**（本项目新增能力的既定做法）；
     *    **设备侧必须装上汇点**，否则 `app_invoke` 仍然是空操作。
     *
     * ⚠️ 汇点返回 0 = **有出口但拒绝执行** ⇒ 报 `FAULT_NO_PROVIDER`
     *    （"没有能力提供者"），而**不是**压 1 谎报成功。
     *    它属于**正常终态**（见 `fault_is_normal_end`）：不回滚、不拉黑。 */
    int (*app_invoke_sink)(const char* app, const char* action, void* user) = nullptr;
    void* app_invoke_user = nullptr;
    /* 可选：MCP 工具显式用户确认令牌、AI 权限模式与当前时间（nullptr 表示无用户二次确认） */
    const mcp_user_auth_t* mcp_auth = nullptr;
    uint32_t mcp_now_ms = 0;
    uint8_t  ai_perm_mode = 1u;
  };

  /* 执行: inputs[] 依 JSON inputs 键序装载到 regs[0..n)。clock 供 TICKS(可空)。
   * 语义与历史版本**完全一致**（一路跑到结束），只是内部改为驱动 step()。 */
  RunResult run(const Program& prog, HardwareHal& hal,
                const int32_t* inputs, uint8_t input_count,
                uint32_t (*clock)() = nullptr);

  /* 只推进一条指令。res 首次调用时会自动装入 inputs/clock（res.started）。
   * WAIT 会累计 `res.elapsed_ms`（真实语义），并且**照常计入指令预算** ——
   * 这是测试 ③ 逼出来的：不耗预算会让 `wait; jmp` 永不终止。
   * `res.unlimited == true` 时不判 FAULT_BUDGET（长驻程序模式，见 Resume 说明）。 */
  StepStatus step(Resume& res, const RunCtl& ctl);

  /* 跑一个切片：最多 max_insns 条指令，或直到 WAIT/DONE/FAULT。
   * @return 与 step() 同义；返回 STEP_OK 表示"切片用完了，可再调一次继续"。
   * 这是**主循环该用的入口**：每帧给一点指令预算，程序与按键/UI 交替推进。
   * 调用方可把 res.unlimited 置 true 以允许长驻程序跨切片存活。 */
  StepStatus run_slice(Resume& res, const RunCtl& ctl, uint32_t max_insns);

  /* 把 Resume 的最终状态收成 RunResult（供装载层记录/回滚判断）。 */
  RunResult finish(const Resume& res);

  static const char* op_name(uint8_t op);
  static const char* status_name(uint8_t st);
  static const char* fault_name(uint8_t f);

  /**
   * @brief 这个 fault 是否属于"**程序没错，是现在不能用**"。
   *
   * ══════════════════════════════════════════════════════════════════════════
   * 🔴 v0.8.64：**这是唯一的判据，装载层必须用它，不要自己写条件。**
   * ══════════════════════════════════════════════════════════════════════════
   * 为什么要有这个函数，而不是让装载层直接比较某几个 fault：
   *
   * 上面 `FAULT_RESOURCE_BUSY` / `FAULT_NO_PROVIDER` / `FAULT_NO_MATCH` /
   * `FAULT_NOT_AUTHORIZED` 四处的注释**都写明**了"不应触发回滚"，
   * 但 `program_store.cpp` 里原来**只对 `FAULT_RESOURCE_BUSY` 判了一下**，
   * 另外三个落进了 `else` ⇒ **走回滚 + 记 crashed + 可能拉黑开机自启**。
   *
   * 后果与注释里写的**一字不差**地发生了：一个完全正确的 AI 程序
   * （比如"发张图"）在**没有素材**或**没有显示通路**时，
   * 被当成崩溃回滚掉 —— 用户看到"我的程序突然没了"，且没有任何解释。
   *
   * ⇒ 判据集中到**一处**（这里），装载层只调它。
   *    这样"新增一个正常结束的 fault 却忘了改装载层"就不会再发生：
   *    新 fault 加进这个函数，装载层**自动**跟上。
   *
   * ⚠️ 反过来也重要：这个函数**只列可解释的失败**。
   *    真正的程序错误（栈溢出、除零、坏 opcode、超预算…）**不在**其中，
   *    它们仍然应当走回滚 + 记 crashed。
   */
  static bool fault_is_normal_end(uint8_t f) {
    return f == FAULT_RESOURCE_BUSY
        || f == FAULT_NO_PROVIDER
        || f == FAULT_NO_MATCH
        || f == FAULT_NOT_AUTHORIZED;
  }

private:
  struct Label { char name[16]; int16_t index; };
  struct Sym { char name[16]; int16_t reg; };

  /* 步进机的栈操作。原来是 run() 里的 lambda，迁到成员函数是为了让
   * step() 里那段"一条指令"的派发保持可读（lambda 会与 goto 互相干扰）。 */
  static bool vm_push_(Resume& s, int32_t v);
  static bool vm_pop_(Resume& s, int32_t* v);
};

extern SandboxVM sandbox_vm;

#endif /* SANDBOX_VM_H */
