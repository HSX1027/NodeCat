/**
 * @file repl_cmd_parse.h
 * @brief REPL 里"多段命令"的**纯解析**：`CREATE` / `REFINE` 这类
 *        `命令 <id> <类型> <自然语言需求>` 的拆段与校验。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么值得单独抽出来
 * ══════════════════════════════════════════════════════════════════════════
 * 这段解析原本**内联在 `serial_repl.cpp` 的 `repl_poll()` 里**，
 * 而 `repl_poll()` 依赖 `Serial` / `String` 兼容层 ⇒ **宿主测试完全调不到**。
 * 于是它**从上线起就有一个静默的数据丢失**（见下），而没有任何东西能发现。
 *
 * 抽成纯函数之后：
 *   · 宿主可以直接断言每一种输入（T56）；
 *   · `serial_repl` 只负责"把结果拿去用"，不再自己拆字符串。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 原来的缺陷：`CREATE myapp rule` 会把类型吞掉
 * ══════════════════════════════════════════════════════════════════════════
 * 原代码：
 *
 * ```c
 * int sp  = rest.indexOf(' ');
 * String rest2 = sp < 0 ? "" : rest.substring(sp + 1);
 * int sp2 = rest2.indexOf(' ');
 * String type = sp2 < 0 ? "dsl" : rest2.substring(0, sp2);
 * ```
 *
 * ⚠️ 当 `rest2` 里**没有第二个空格**时（即用户只写到类型、还没写需求），
 * 它**无条件**把 `type` 当成 `"dsl"` —— 于是：
 *
 * | 输入 | 期望 | 实际 |
 * |---|---|---|
 * | `CREATE myapp rule` | id=myapp, type=rule, msg="" | **type=dsl**、msg="" |
 * | `CREATE myapp bt`   | id=myapp, type=bt,   msg="" | **type=dsl**、msg="" |
 *
 * ⇒ 用户明确要求的类型被**换成了 dsl**，而**不报任何错**：
 * `CREATE myapp rule` 会去建一个 DSL 会话并请求一段 DSL 程序。
 * 用户以为自己在建规则，实际在建程序 —— 而两条路径的产出物完全不同。
 *
 * ⚠️ 这个缺陷在 `serial_repl.cpp` 里**无法被任何宿主测试发现**
 *    （整个文件宿主都编不到），这正是"把纯逻辑与 I/O 混在一起"的代价。
 *    抽出来之后，上表那两行就是两条断言。
 *
 * ⚠️ 判定"有没有第二个空格"不能只看 `sp2 < 0`：还要要求类型段
 *    **非空**（`CREATE myapp  rule` 有连续空格时，类型段是空串，
 *    那是**格式错误**，不该悄悄当成 dsl）。
 */
#ifndef REPL_CMD_PARSE_H
#define REPL_CMD_PARSE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 解析结果的三个片段（都是 `tail` 里的**区间**，不拷贝；调用方须保证 `tail` 生命期覆盖对 `out` 的使用）。 */
typedef struct {
  const char* app_id;   size_t app_id_len;
  const char* type;     size_t type_len;
  const char* message;  size_t message_len;
} repl_cmd_parts_t;

typedef enum {
  REPL_CMD_OK = 0,
  REPL_CMD_ERR_NO_ID,        /**< 连 id 都没有 */
  REPL_CMD_ERR_BAD_ID,       /**< id 不合法（见 `repl_cmd_id_ok`）*/
  REPL_CMD_ERR_BAD_TYPE,     /**< 类型段为空（连续空格）或类型不在白名单 */
  REPL_CMD_ERR_EMPTY_MESSAGE /**< 类型后面没有需求文本 */
} repl_cmd_status_t;

const char* repl_cmd_status_name(repl_cmd_status_t s);

/**
 * @brief `id` 是否合法 —— **与 `AppSessionStore::create()` 的规则逐条一致**。
 *
 * 规则：非空、长度 < 24、只含 `[A-Za-z0-9_-]`。
 *
 * ⚠️ 为什么这里要**重复实现**一次规则、而不是让解析器去调 `app_sessions`：
 *    解析器要能在宿主上被测，而 `app_sessions` 依赖 LittleFS。
 *    ⇒ 重复是**有代价**的，所以 T56 里有一条断言**把两边的规则并排比对**
 *      （合法/非法的边界样本在两个实现上必须给出一致结论），
 *      让"两份规则漂移"能被测试发现，而不是靠人记得同步。
 */
int repl_cmd_id_ok(const char* id, size_t len);

/**
 * @brief 解析 `CREATE` / `REFINE` 尾部（命令字之后、去掉前导空格的整段）。
 *
 * @param tail  命令字之后的文本（**不是**整行）
 * @param out   拆出的三段（可为 nullptr = 只校验）
 *
 * 判据（每一条都对应一条断言）：
 *   · 第一段是 id，必须合法；
 *   · 第二段是类型，必须**非空**且属于 `rule|dsl|bt`；
 *   · 第三段是需求文本，必须非空（否则 `ai_turn_build` 会发一条空请求）。
 *
 * ⚠️ 类型段**缺失**（整个 tail 只有一个词）时报 `ERR_BAD_TYPE`，
 *    而**不是**默认成 `dsl` —— "默认值"在这里正是那个静默换类型的缺陷。
 *    要默认也该由调用方显式决定，不该藏在解析里。
 */
repl_cmd_status_t repl_cmd_parse(const char* tail, repl_cmd_parts_t* out);

/**
 * @brief 解析 `REFINE` 尾部（**两段**：`<id> <需求>`）。
 *
 * ⚠️ `REFINE` 与 `CREATE` 的形状**不同**：它**不收类型** ——
 *    类型从既有会话里读（`doc["system_type"]`），因为改类型等于换一种产出物，
 *    那不是"精修"，是"另建一个"。所以硬用 `repl_cmd_parse()` 会把用户的
 *    需求第一个词当成类型，然后报 `BAD_TYPE` —— 看起来像"格式错"，
 *    实际是**用错了解析器**。
 *
 * ⇒ 单独一个函数，`type` 段恒为空（调用方从会话取）。
 */
repl_cmd_status_t repl_cmd_parse_refine(const char* tail, repl_cmd_parts_t* out);

#ifdef __cplusplus
}
#endif

#endif /* REPL_CMD_PARSE_H */
