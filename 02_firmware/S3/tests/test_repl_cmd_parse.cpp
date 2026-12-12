/**
 * @file test_repl_cmd_parse.cpp
 * @brief REPL 多段命令解析（T56）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这一套是为了**证明一个此前无法被证明的缺陷已修**
 * ══════════════════════════════════════════════════════════════════════════
 * 原解析内联在 `serial_repl.cpp` 的 `repl_poll()` 里，而那个文件宿主**编不到**
 * （依赖 `Serial`/`String` 兼容层）⇒ 它从上线起就有一个**静默的类型替换**
 * （`CREATE myapp rule` 把 `rule` 换成 `dsl`），**没有任何测试能发现**。
 *
 * ⇒ 下面第一条断言就是那个缺陷本身，而它现在**是一条可运行的断言**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * ⚠️ 一条**没能做到**的事，如实记账
 * ══════════════════════════════════════════════════════════════════════════
 * `repl_cmd_id_ok()` **重复实现**了 `AppSessionStore` 里 `valid_id()` 的规则
 * （解析器要能宿主测试，而 `app_sessions` 依赖 LittleFS）。
 *
 * 重复是有代价的：两份规则会各自漂移。我本想在这里**把真实的 `app_sessions`
 * 拉进来并排比对**，但实测**做不到** ——
 * `app_session.cpp` 在宿主上**编不过**（`File` 兼容层缺 `openNextFile`，
 * 见 L83/96/118/123），而且它**不在任何宿主测试套件里**。
 *
 * ⇒ 所以下面只断言**本实现自己的边界**，并**明确记下**：
 *    "两份规则是否一致"**没有**被自动比对，只能靠人对照 `app_session.cpp:17-22`。
 *    把它写成"已防漂移"是**过度声称**。
 *
 * ⚠️ 顺带记下：`app_session.cpp`（会话持久化：create/append/get/list/remove）
 *    **至今零宿主用例** —— 与 `media_store.cpp` 同一类"孤岛模块"。
 *    这是本轮**发现**的缺口，不是本轮修的。
 */
#include <cstdio>
#include <cstring>
#include <string>

#include "repl_cmd_parse.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static std::string seg(const char* p, size_t n) { return std::string(p, n); }

static repl_cmd_status_t P(const char* tail, std::string* id, std::string* ty,
                           std::string* msg) {
  repl_cmd_parts_t o;
  const repl_cmd_status_t s = repl_cmd_parse(tail, &o);
  if (s == REPL_CMD_OK) {
    if (id)  *id  = seg(o.app_id, o.app_id_len);
    if (ty)  *ty  = seg(o.type, o.type_len);
    if (msg) *msg = seg(o.message, o.message_len);
  }
  return s;
}

int main() {
  printf("=== REPL 多段命令解析（T56）===\n\n");

  /* ---- 1. 🔴 承重：曾经的静默类型替换 ---- */
  printf("[1] 🔴 类型不得被默认成 dsl（原来的缺陷）\n");
  {
    std::string id, ty, msg;
    repl_cmd_status_t s = P("myapp rule", &id, &ty, &msg);
    printf("       [info] \"myapp rule\" -> %s (id=%s type=%s msg=%s)\n",
           repl_cmd_status_name(s), id.c_str(), ty.c_str(), msg.c_str());
    check(s == REPL_CMD_ERR_EMPTY_MESSAGE,
          "**\"myapp rule\"（缺需求）报 EMPTY_MESSAGE，而不是换成 dsl**");
    s = P("myapp bt", &id, &ty, &msg);
    check(s == REPL_CMD_ERR_EMPTY_MESSAGE, "\"myapp bt\" 同理（不换成 dsl）");

    s = P("myapp rule 让它闪灯", &id, &ty, &msg);
    check(s == REPL_CMD_OK && ty == "rule",
          "**\"myapp rule 让它闪灯\" -> type=rule**（不被打成 dsl）");
    check(id == "myapp" && msg == "让它闪灯", "id 与需求都正确");
    s = P("myapp bt 做个鼠标", &id, &ty, &msg);
    check(s == REPL_CMD_OK && ty == "bt", "\"myapp bt 做个鼠标\" -> type=bt");
    s = P("myapp dsl 闪三下", &id, &ty, &msg);
    check(s == REPL_CMD_OK && ty == "dsl", "\"myapp dsl 闪三下\" -> type=dsl");

    s = P("demo_rule rule 当温度高于25度时闪一下蓝灯", &id, &ty, &msg);
    check(s == REPL_CMD_OK && id == "demo_rule" && ty == "rule" &&
          msg == "当温度高于25度时闪一下蓝灯",
          "回归：demo_rule rule 中文条件需求解析完整且 id 合法");
    check(repl_cmd_id_ok("demo_rule", 9) == 1, "demo_rule (9 字符含下划线) 合法");
  }

  /* ---- 2. 类型白名单 ---- */
  printf("\n[2] 类型白名单\n");
  {
    std::string id, ty, msg;
    check(P("a bogus 需求", &id, &ty, &msg) == REPL_CMD_ERR_BAD_TYPE,
          "**未知类型 -> BAD_TYPE**（不静默当成 dsl）");
    check(P("a RULE 需求", &id, &ty, &msg) == REPL_CMD_ERR_BAD_TYPE,
          "大小写敏感（RULE 不接受）");
    check(P("a 需求", &id, &ty, &msg) == REPL_CMD_ERR_BAD_TYPE,
          "**只有 id + 一个词时，那个词是类型、不是需求** -> 缺类型报 BAD_TYPE");
    check(P("a dsl", &id, &ty, &msg) == REPL_CMD_ERR_EMPTY_MESSAGE,
          "`a dsl`（类型对但没需求）-> EMPTY_MESSAGE（两种错误要能分辨）");
  }

  /* ---- 3. 连续空格与前后空白 ---- */
  printf("\n[3] 空白\n");
  {
    std::string id, ty, msg;
    /* ⚠️ 我第一版这里写的是"连续空格 -> BAD_TYPE"，**那是错的**：
     *    `skip_spaces` 会跳过 id 与类型之间的**任意多个**空格，
     *    所以 `a  rule 需求` 是**合法的**（类型段是 `rule`，不是空串）。
     *    实测报 OK，而实现是对的 —— 又一次"断言写反了"。 */
    check(P("a  rule 需求", &id, &ty, &msg) == REPL_CMD_OK && ty == "rule",
          "**id 与类型之间多空格是合法的**（不是空类型段）");
    /* 真正"类型段为空"的情形：类型与需求之间多空格、而类型本身缺失——
     * 即 `a  dsl 需求` 是合法的；要造空类型段只能靠连续空格**紧跟 id**
     * 之后立刻再一个空格……即 id 后面直接是空格+空格+类型，
     * 而这仍会被 skip_spaces 跳过。⇒ **空类型段实际上造不出来**，
     * 因为分隔符是空格、而空格的重复会被跳过。
     * 真正会被 BAD_TYPE 拦住的是"类型不是那三个词"。 */
    check(P("a bogus 需求", &id, &ty, &msg) == REPL_CMD_ERR_BAD_TYPE,
          "类型不在白名单 -> BAD_TYPE（这才是这条判据真正的用途）");
    check(P("   a dsl 需求", &id, &ty, &msg) == REPL_CMD_OK && id == "a",
          "前导空格被跳过");
    P("a dsl 让 它 闪 灯", &id, &ty, &msg);
    check(msg == "让 它 闪 灯", "**需求内部的空格原样保留**（否则自然语言被切碎）");
    P("a dsl    闪灯", &id, &ty, &msg);
    check(msg == "闪灯", "需求前的多空格被跳过（不进内容）");
  }

  /* ---- 4. id 合法性 ---- */
  printf("\n[4] id 合法性\n");
  {
    std::string id, ty, msg;
    check(P("bad.id dsl 需求", &id, &ty, &msg) == REPL_CMD_ERR_BAD_ID,
          "**含 `.` 的 id 被拒**");
    check(P("bad/id dsl 需求", &id, &ty, &msg) == REPL_CMD_ERR_BAD_ID, "含 `/` 被拒");
        /* ⚠️ `bad id dsl 需求`：id 段是 `bad`（**合法**），
     *    于是 `id` 落在**类型段**上 ⇒ 报 BAD_TYPE，而不是 BAD_ID。
     *    我第一版期望 BAD_ID，是把"这一行有空格"当成了"id 非法"。
     *    ⇒ 含空格的 id 在本语法下**根本表达不出来**（空格就是分隔符），
     *      所以不存在"id 里含空格"这一种错误输入。 */
    check(P("bad id dsl 需求", &id, &ty, &msg) == REPL_CMD_ERR_BAD_TYPE,
          "`bad id dsl 需求` -> id=`bad` 合法，`id` 成了类型 -> BAD_TYPE");
    check(P("ok-id_1 dsl 需求", &id, &ty, &msg) == REPL_CMD_OK,
          "`[A-Za-z0-9_-]` 都接受");
    check(P("", &id, &ty, &msg) == REPL_CMD_ERR_NO_ID, "空串 -> NO_ID");
    check(repl_cmd_parse(nullptr, nullptr) == REPL_CMD_ERR_NO_ID, "nullptr -> NO_ID（不崩）");
    {
      const std::string id23(23, 'a'), id24(24, 'a');
      check(repl_cmd_id_ok(id23.c_str(), id23.size()) == 1, "23 字符 id 合法");
      check(repl_cmd_id_ok(id24.c_str(), id24.size()) == 0, "**24 字符 id 非法**");
      check(repl_cmd_id_ok("", 0) == 0, "空 id 非法");
      check(repl_cmd_id_ok(nullptr, 3) == 0, "nullptr 非法");
    }
  }

  /* ---- 5. ⚠️ 与 AppSessionStore 的规则对照（**手工对照，未自动比对**）---- */
  printf("\n[5] 与 app_session 的规则对照\n");
  {
    /* ⚠️ 这里**只断言本实现**。原本想拉进真实的 `app_sessions` 并排比对，
     *    但 `app_session.cpp` 宿主编不过（`File` 缺 `openNextFile`），
     *    而且不在任何宿主套件里 ⇒ 自动比对**做不到**。
     *
     * 手工对照 `app_session.cpp:17-22` 的规则：
     *   `!id || !id[0] || strlen(id) >= 24` -> 拒
     *   只允许 `isalnum || '_' || '-'`
     * 下面这些断言就是按那份规则写的 —— 若将来那份规则改了而这里没改，
     * **不会有任何东西报警**。这是**已知的、记下来的**弱点。 */
    check(repl_cmd_id_ok("abc", 3) == 1, "字母合法");
    check(repl_cmd_id_ok("A1_b-c", 6) == 1, "字母/数字/下划线/连字符合法");
    check(repl_cmd_id_ok("a.b", 3) == 0, "点号非法（与 valid_id 一致）");
    check(repl_cmd_id_ok("a b", 3) == 0, "空格非法");
    check(repl_cmd_id_ok("a\x01", 2) == 0, "控制字符非法");
    printf("       [info] 已知弱点：两份规则**未自动比对**，仅手工对照\n");
  }
  /* ---- 5b. 🔴 REFINE 的**形状不同**（两段，不收类型） ---- */
  printf("\n[5b] REFINE 两段式\n");
  {
    /* ⚠️ 这一节的存在理由：`REFINE` 与 `CREATE` **形状不同** ——
     *    它不收类型（类型从既有会话读）。若硬用三段解析，
     *    用户需求的**第一个词会被当成类型**，然后报 `BAD_TYPE`：
     *    症状像"格式错"，实为**用错了解析器**。 */
    repl_cmd_parts_t o;
    /* REFINE 后面接自然语言，第一个词**不是**类型 ——
     * 三段解析会在这里报 BAD_TYPE，两段解析必须成功。 */
    repl_cmd_status_t s = repl_cmd_parse_refine("myapp 再亮一点", &o);
    printf("       [info] refine \"myapp 再亮一点\" -> %s (type_len=%u)\n",
           repl_cmd_status_name(s), (unsigned)o.type_len);
    check(s == REPL_CMD_OK, "**中文需求不被当成类型**（这正是三段解析会错的地方）");
    check(o.type_len == 0 && o.type == nullptr, "**REFINE 的结果里 type 恒为空**（从会话取）");
    check(seg(o.app_id, o.app_id_len) == "myapp", "id 正确");
    check(seg(o.message, o.message_len) == "再亮一点", "需求原样");

    /* 同一个输入用三段解析必然失败 —— 这条把"两个解析器不可互换"钉住 */
    check(repl_cmd_parse("myapp 再亮一点", nullptr) == REPL_CMD_ERR_BAD_TYPE,
          "**同一输入用 repl_cmd_parse（三段）会报 BAD_TYPE**（两器不可互换）");

    check(repl_cmd_parse_refine("myapp", &o) == REPL_CMD_ERR_EMPTY_MESSAGE,
          "只有 id -> EMPTY_MESSAGE");
    check(repl_cmd_parse_refine("bad.id 需求", &o) == REPL_CMD_ERR_BAD_ID, "非法 id 被拒");
    check(repl_cmd_parse_refine("", &o) == REPL_CMD_ERR_NO_ID, "空串 -> NO_ID");
    check(repl_cmd_parse_refine(nullptr, nullptr) == REPL_CMD_ERR_NO_ID, "nullptr 不崩");
    check(repl_cmd_parse_refine("  myapp   需求", &o) == REPL_CMD_OK, "前后多空格容忍");
  }


  /* ---- 6. 每个状态都有名字 ---- */
  printf("\n[6] 状态名\n");
  {
    int unnamed = 0;
    for (int i = 0; i <= (int)REPL_CMD_ERR_EMPTY_MESSAGE; ++i) {
      if (strcmp(repl_cmd_status_name((repl_cmd_status_t)i), "?") == 0) {
        ++unnamed;
        printf("       [diag] 状态 %d 没有名字\n", i);
      }
    }
    check(unnamed == 0, "每个失败状态都有可读原因（否则日志只说\"失败\"）");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
