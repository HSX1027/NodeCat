/**
 * @file test_app_session.cpp
 * @brief 会话持久化（T57）—— `create / append / get / list / count / remove / exists`。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么这一套此前**不存在**
 * ══════════════════════════════════════════════════════════════════════════
 * `app_session.cpp` 用 `File::openNextFile()` 遍历 `sessions/`，
 * 而**宿主的内存文件系统 shim 没有这个方法** ⇒ 它**在宿主上编不过** ⇒
 * 整个模块**零宿主用例**（v0.8.85 记账时发现的）。
 *
 * 同一个 shim **也没有目录概念**：`LittleFS.open("sessions","r")` 在真机上成功、
 * 在宿主上必然失败 ⇒ 就算补上 `openNextFile()`，`list()`/`count()`
 * 也永远走不到遍历分支。两处都补了（见 `cpet_fs_host.*` 的 v0.8.86 说明）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 承重的那条：**turns 超长时丢最旧的**
 * ══════════════════════════════════════════════════════════════════════════
 * `append()` 里有 `if (turns.size() >= MAX_TURNS) turns.remove(0);`。
 * 这条直接决定**上下文新鲜度**：写错方向（丢最新的）会让 AI 永远记得
 * 最早那几句、而忘掉刚说的 —— 表现为"它怎么又绕回去了"，
 * 而**没有任何一处报错**。
 *
 * ⇒ 断言"丢的是**最旧**的那条"，并且**反复 append 之后**第一句确实不见了、
 *    最后一句确实在。只看长度是抓不到方向错的。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * ⚠️ 一条**没能验证**的疑点，如实记账
 * ══════════════════════════════════════════════════════════════════════════
 * `list()` 用 `name.substring(0, name.length() - 5)` 当 **app_id** 去 `load()`。
 * 若 `name()` 给的是**含目录的路径**（Arduino/LittleFS 的语义就是如此），
 * 那它会拿 `"sessions/a"` 去 load —— **永远失败** ⇒ `list()` 返回空表，
 * 而 `count()` 正常（它只数后缀）⇒ **两者不一致**。
 *
 * 但这条**在宿主上复现不出来**：主机的 `name()` 语义是**本次实现**决定的
 * （我按 Arduino 语义写成完整路径，于是这里确实会失败；
 * 假若写成基名，它就会成功）。⇒ 无法用宿主测试判定真机行为。
 * 所以下面只**记录**这个疑点，并断言"`list()` 与 `count()` 的口径必须一致"
 * 作为一个**不会说谎**的不变量；真机行为**未验证**。
 */
#include <cstdio>
#include <cstring>
#include <string>

#include "app_session.h"
#include "cpet_fs_host.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static AppSessionStore g_store;

static void fresh() {
  cpet_fs_host::fs_reset();
  g_store.begin();
}

/* 取某会话的 turns 数组 */
static JsonArrayConst turns_of(const char* id) {
  static JsonDocument doc;
  doc.clear();
  g_store.get(id, doc);
  return doc["turns"].as<JsonArrayConst>();
}

int main() {
  printf("=== 会话持久化（T57）===\n\n");

  /* ---- 1. create / exists / get ---- */
  printf("[1] create / exists / get\n");
  {
    fresh();
    check(g_store.create("app1", "rule"), "create 成功");
    check(g_store.exists("app1"), "**exists 立刻为真**（create 落盘）");
    check(!g_store.exists("nope"), "不存在的会话 exists 为假");

    JsonDocument doc;
    check(g_store.get("app1", doc), "get 成功");
    check(std::string(doc["app_id"] | "") == "app1", "app_id 正确");
    check(std::string(doc["system_type"] | "") == "rule",
          "**system_type 被记住**（REFINE 靠它决定请求哪种产出物）");
    check(doc["turns"].as<JsonArrayConst>().size() == 0, "新会话 turns 为空");

    /* ⚠️ 类型缺失时默认 dsl */
    check(g_store.create("app2", nullptr), "create(type=nullptr) 成功");
    doc.clear();
    g_store.get("app2", doc);
    check(std::string(doc["system_type"] | "") == "dsl", "**类型缺失 -> 默认 dsl**");
  }

  /* ---- 2. append 的顺序与角色 ---- */
  printf("\n[2] append\n");
  {
    fresh();
    g_store.create("a", "dsl");
    check(g_store.append("a", "user", "第一句"), "append user");
    check(g_store.append("a", "assistant", "第二句"), "append assistant");
    JsonArrayConst t = turns_of("a");
    check(t.size() == 2, "两条都在");
    check(std::string(t[0]["role"] | "") == "user" &&
          std::string(t[0]["content"] | "") == "第一句", "**顺序是插入序**（第 0 条是最早的）");
    check(std::string(t[1]["role"] | "") == "assistant", "角色正确");
    /* 角色缺失时默认 user */
    check(g_store.append("a", nullptr, "x"), "append(role=nullptr) 成功");
    t = turns_of("a");
    check(std::string(t[2]["role"] | "") == "user", "**角色缺失 -> 默认 user**");
    /* 内容缺失时给空串（不是崩） */
    check(g_store.append("a", "user", nullptr), "append(content=nullptr) 成功");
    t = turns_of("a");
    check(std::string(t[3]["content"] | "MISSING") == "", "**内容缺失 -> 空串**");
    /* 不存在的会话 append 失败 */
    check(!g_store.append("nope", "user", "x"), "**不存在的会话 append 失败**");
  }

  /* ---- 3. 🔴 承重：turns 超长丢**最旧**的 ---- */
  printf("\n[3] 🔴 上下文裁剪方向\n");
  {
    fresh();
    g_store.create("c", "dsl");
    /* 灌到超过上限 */
    char buf[32];
    const int kFeed = 40;
    for (int i = 0; i < kFeed; ++i) {
      snprintf(buf, sizeof(buf), "m%d", i);
      check(g_store.append("c", "user", buf) || i == 0, "append 不失败");
    }
    JsonArrayConst t = turns_of("c");
    printf("       [info] 灌了 %d 条，实际留下 %u 条\n", kFeed, (unsigned)t.size());
    check(t.size() <= AppSessionStore::MAX_TURNS, "**长度被限制在 AppSessionStore::MAX_TURNS 以内**");
    check(t.size() == AppSessionStore::MAX_TURNS, "而且**灌满之后稳定在 AppSessionStore::MAX_TURNS**（不是越删越少）");
    /* 🔴 方向：最后一条必须是最新的那一条 */
    const std::string last = t[t.size() - 1]["content"] | "";
    snprintf(buf, sizeof(buf), "m%d", kFeed - 1);
    printf("       [info] 最后一条=%s（期望 %s）\n", last.c_str(), buf);
    check(last == buf, "**最后一条是最新的**（没把最新的丢掉）");
    /* 🔴 而且最早的那些确实被丢了 */
    const std::string first = t[0]["content"] | "";
    printf("       [info] 第一条=%s\n", first.c_str());
    check(first != "m0", "**最早的那条已经被丢掉**（丢的是最旧，不是最新）");
    /* 留下的必须是最近的 AppSessionStore::MAX_TURNS 条，且**连续** */
    bool contiguous = true;
    for (unsigned i = 0; i < t.size(); ++i) {
      char want[32];
      snprintf(want, sizeof(want), "m%d", kFeed - (int)t.size() + (int)i);
      if (std::string(t[i]["content"] | "") != want) {
        contiguous = false;
        printf("       [diag] 第 %u 条=%s 期望 %s\n", i, (const char*)(t[i]["content"] | ""), want);
        break;
      }
    }
    check(contiguous, "**留下的正好是最近 AppSessionStore::MAX_TURNS 条、且连续**");
  }

  /* ---- 4. remove / list / count 的口径一致 ---- */
  printf("\n[4] remove / list / count\n");
  {
    fresh();
    g_store.create("one", "rule");
    g_store.create("two", "dsl");
    g_store.create("three", "bt");
    printf("       [info] count=%d\n", g_store.count());
    check(g_store.count() == 3, "count 数到 3 个会话");

    JsonDocument doc;
    check(g_store.list(doc), "list 成功");
    const unsigned n_listed = doc["apps"].as<JsonArrayConst>().size();
    printf("       [info] list 列出 %u 个\n", n_listed);
    /* 🔴 这条是**不会说谎**的不变量：两个函数数同一批文件，口径必须一致。
     * ⚠️ 它**不能**证明真机上 list 是对的（见文件头那个疑点），
     *    但能抓住"一个改了另一个没改"。 */
    check((int)n_listed == g_store.count(),
          "**list 与 count 口径一致**（同一批文件，两个函数不能各数各的）");

    check(g_store.remove("two"), "remove 成功");
    check(!g_store.exists("two"), "**remove 之后 exists 为假**");
    check(g_store.count() == 2, "count 跟着变 2");
    check(!g_store.remove("two"), "重复 remove 返回假（不崩）");

    /* remove 不存在的 id 不崩 */
    check(!g_store.remove("ghost"), "remove 不存在的返回假");
  }

  /* ---- 5. 会话**跨 create 持久化**（模拟重启后还能 REFINE）---- */
  printf("\n[5] 跨实例持久化\n");
  {
    fresh();
    g_store.create("persist", "bt");
    g_store.append("persist", "user", "记住我");
    /* 新建一个 store 实例读同一份内存盘 —— 相当于"重启后再读" */
    AppSessionStore other;
    other.begin();
    JsonDocument doc;
    check(other.get("persist", doc), "**另一个实例能读到**（数据真落盘了）");
    check(std::string(doc["system_type"] | "") == "bt", "类型被持久化");
    JsonArrayConst t = doc["turns"].as<JsonArrayConst>();
    check(t.size() == 1 && std::string(t[0]["content"] | "") == "记住我",
          "**轮次也被持久化**（REFINE 靠它拿上下文）");
  }

  /* ---- 6. 非法 id 与会话表规模 ---- */
  printf("\n[6] 边界\n");
  {
    fresh();
    check(!g_store.create("bad.id", "dsl"), "**非法 id（含 `.`）create 失败**");
    check(!g_store.create("", "dsl"), "空 id 失败");
    check(!g_store.create(nullptr, "dsl"), "nullptr id 失败（不崩）");
    check(g_store.count() == 0, "失败的 create 不留垃圾");
    check(!g_store.exists(nullptr), "exists(nullptr) 为假（不崩）");
    /* 会话表上限（若实现了）—— 只断言"不崩且不超过上限" */
    /* 🔴 v0.8.87：会话个数**有上限**了（此前实测 64 个全部成功）。
     * ⚠️ 断言的是"到上限就拒绝"，而**不是**某个具体数字 ——
     *    上限值属于产品取舍，会变；**行为**（拒绝而不是静默继续）才是契约。 */
    int made = 0;
    char id[32];
    for (int i = 0; i < 64; ++i) {
      snprintf(id, sizeof(id), "s%d", i);
      if (g_store.create(id, "dsl")) ++made;
    }
    printf("       [info] 连续 create 成功 %d 次，count=%d，上限=%d\n",
           made, g_store.count(), AppSessionStore::MAX_SESSIONS);
    check(made > 0, "**连续 create 不崩**");
    check(made == AppSessionStore::MAX_SESSIONS,
          "**成功数恰好等于上限**（到上限就拒绝，不再无限增长）");
    check(g_store.count() == AppSessionStore::MAX_SESSIONS, "count 停在上限");
    /* 🔴 上限生效之后，**已存在的 id 仍然可以进**（否则用户被自己锁在门外） */
    check(g_store.create("s0", "dsl"),
          "**表满时用一个已存在的 id 仍然成功**（存在=续用，不该被上限挡住）");
    check(g_store.count() == AppSessionStore::MAX_SESSIONS,
          "续用已存在 id 不会把表撑过上限");
    /* 失败必须能说清"删哪个"——否则用户不知道 RMAPP 后面写什么 */
    {
      char why[256] = {0};
      const bool ok = g_store.create("brand_new", "dsl", why, sizeof(why));
      printf("       [info] 表满时新建 -> ok=%d reason=\"%s\"\n", (int)ok, why);
      check(!ok, "**表满时新建被拒绝**");
      /* ⚠️ 我第一版写的是"含 RMAPP **或** 满"，而那条**太弱**：
       *    把 `first_session_id()` 的结果强行置空之后它**照样绿** ——
       *    因为兜底文案里也有"满"。而"只说满了、不说删哪个"
       *    正是这条设计要避免的（用户不知道 RMAPP 后面写什么）。
       * ⇒ 必须**具体到"给出了一个可删的真实 id"**。 */
      check(strstr(why, "RMAPP") != nullptr,
            "**拒绝原因里指出怎么腾地方（含 RMAPP）**");
      check(strstr(why, "s0") != nullptr || strstr(why, "s1") != nullptr,
            "**而且点名了一个真实存在的 id**（否则用户不知道该删哪个）");
    }
    /* any_id：给用户一个可以删的 id */
    {
      char victim[32] = {0};
      check(g_store.any_id(victim, sizeof(victim)), "**any_id 能给出一个可用 id**");
      printf("       [info] any_id -> \"%s\"\n", victim);
      check(victim[0] != 0 && g_store.exists(victim),
            "给出的 id 确实存在（否则 RMAPP 会失败）");
      check(g_store.remove(victim), "按它删掉成功");
      check(g_store.count() == AppSessionStore::MAX_SESSIONS - 1, "删掉之后腾出一个位置");
      check(g_store.create("brand_new", "dsl"), "**腾出位置后能新建**");
    }
    /* 🔴 v0.8.87 发现并**如实记账**：`create()` **没有任何会话数上限** ——
     *    实测连续建 64 个全部成功（`count=64`）。会话各占一个文件，
     *    而"每个应用一个会话"在正常使用下不会到几十个 ⇒
     *    这是**低危但真实**的：反复 `CREATE` 不同 id 会把 flash 慢慢吃掉，
     *    而**没有任何一处会提醒**。
     *    （`MAX_TURNS` 只管**每个会话内部**的轮次，不管会话**个数**。）
     *    本轮**只记录、不修** —— 加不加上限涉及产品取舍（该丢最旧的还是拒绝新建？），
     *    不该在一个"补测试"的轮次里顺手改掉。 */
    check(g_store.count() <= made, "count 不超过成功创建数");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
