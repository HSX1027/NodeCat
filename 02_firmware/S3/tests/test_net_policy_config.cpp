/**
 * @file test_net_policy_config.cpp
 * @brief 出站白名单配置解析的宿主机测试（T48）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这个解析器决定**一条安全策略是开着还是关着**，所以用例主体是"坏配置"
 * ══════════════════════════════════════════════════════════════════════════
 * 正常配置只占很小一部分。真正要钉住的是：
 *
 * ① **"没配" 与 "配了但坏了" 必须能区分。**
 *    两者在效果上都等于"不限定主机"，但用户要采取的行动**相反** ——
 *    前者是什么都不用做，后者是"你的文件有个字符写错了"。
 *    如果解析器把坏配置静默当成空配置，用户会**以为白名单生效了而其实没有**。
 *    这是本组最重要的一条。
 *
 * ② **非法主机名逐条丢弃，不牵连其他条。**
 *    写错一个主机不该让用户其他配置失效 —— 但**必须报出是哪一条**。
 *
 * ③ **`enforce=true` 而主机全被丢弃 -> 不启用**（不是空名单）。
 *    空名单的语义是"谁都不许"，会让下载功能整个失效，
 *    而用户的本意显然不是那个。
 *
 * ④ **解析器只返回数据，绝不"出错就放行"。**
 *    是否启用由调用方按 `enabled` 决定，没有"解析失败则跳过校验"这条路径。
 */
#include <cstdio>
#include <cstring>
#include <string>

#include "net_policy_config.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static net_policy_config_t parse(const char* json) {
  net_policy_config_t c;
  const net_cfg_status_t st = net_policy_config_parse(json, strlen(json), &c);
  if (st != NET_CFG_OK) {
    printf("       [diag] parse(%s) -> %s\n",
           json ? json : "(null)", net_cfg_status_name(st));
  }
  return c;
}
static net_cfg_status_t parse_st(const char* json, net_policy_config_t* c) {
  return net_policy_config_parse(json, strlen(json), c);
}

int main() {
  printf("=== 出站白名单配置（决定一条安全策略开着还是关着）===\n\n");

  /* ---- 1. 正常配置 ---- */
  printf("[1] 正常配置\n");
  {
    net_policy_config_t c = parse("{\"allow_hosts\":[\"cdn.images.io\",\"api.deepseek.com\"],\"enforce\":true}");
    check(c.enabled == 1, "**enforce=true + 有主机 -> 启用**");
    check(c.host_count == 2, "解析出 2 条主机");
    check(strcmp(c.hosts[0], "cdn.images.io") == 0, "第 1 条保序");
    check(strcmp(c.hosts[1], "api.deepseek.com") == 0, "第 2 条保序");
    check(c.rejects_seen == 0, "没有丢弃项");

    /* 大小写归一 */
    net_policy_config_t c2 = parse("{\"allow_hosts\":[\"CDN.Images.IO\"],\"enforce\":true}");
    check(c2.enabled == 1 && strcmp(c2.hosts[0], "cdn.images.io") == 0,
          "**主机名归一为小写**");
  }

  /* ---- 2. 🔴 "没配" 与 "配了但坏了" 必须区分 ---- */
  printf("\n[2] 没配 vs 配了但坏了\n");
  {
    /* (a) 完全没配：合法 JSON，但没有相关字段 */
    net_policy_config_t a = parse("{}");
    check(a.enabled == 0, "**空对象 -> 不启用**（保持 v0.8.71 行为）");
    check(a.rejects_seen == 0, "空对象：没有\"丢弃\"这回事（用户没配）");

    /* (b) 配了 enforce 但没有主机 -> 不启用 */
    net_policy_config_t b = parse("{\"enforce\":true}");
    check(b.enabled == 0, "**enforce=true 但没给主机 -> 不启用**（不是\"谁都不许\"）");
    check(b.rejects_seen == 0, "这种情况不算\"丢弃\"（名单本来就是空的）");

    /* (c) 🔴 配了主机但全被丢弃 -> 不启用，**且必须报出丢弃** */
    net_policy_config_t c = parse("{\"allow_hosts\":[\"192.168.1.1\",\"router.local\"],\"enforce\":true}");
    check(c.enabled == 0, "**主机全非法 -> 不启用**（空名单会是\"谁都不许\"）");
    check(c.rejects_seen == 2, "**两条都被记为丢弃**（用户才知道自己配了）");
    check(c.rejects_seen > 0 && c.host_count == 0,
          "**\"配了但全不能用\"可由 rejects_seen>0 且 host_count==0 看出**");

    /* (d) 关键对比：a/b 与 c 的 enabled 都是 0，但 rejects_seen 不同 */
    check(a.rejects_seen == 0 && c.rejects_seen == 2,
          "**\"没配\"与\"配坏了\"因此可区分**");

    /* (e) enforce 缺省 = false（不启用），即使主机合法 */
    net_policy_config_t d = parse("{\"allow_hosts\":[\"cdn.images.io\"]}");
    check(d.enabled == 0, "**没写 enforce -> 不启用**（默认宽松，需显式收紧）");
    check(d.host_count == 1, "但主机仍然被解析出来（供日志/界面显示）");
  }

  /* ---- 3. 非法主机逐条丢弃，不牵连其他条 ---- */
  printf("\n[3] 逐条丢弃\n");
  {
    net_policy_config_t c = parse("{\"allow_hosts\":[\"cdn.images.io\",\"192.168.1.1\","
                                  "\"good.net\",\"router.local\",\"bad_host\"],\"enforce\":true}");
    printf("       [info] 合法 %d 条，丢弃 %d 条\n", c.host_count, c.rejects_seen);
    check(c.enabled == 1, "**有合法主机 -> 仍然启用**（一条坏的不牵连全部）");
    check(c.host_count == 2, "只有 2 条合法");
    check(strcmp(c.hosts[0], "cdn.images.io") == 0, "第 1 条合法主机保序在前");
    check(strcmp(c.hosts[1], "good.net") == 0, "第 2 条合法主机保序在后");
    check(c.rejects_seen == 3, "**3 条非法被记下**");
    /* 记下的原因要能区分 */
    int ip_like = 0, internal = 0, shape = 0;
    for (int i = 0; i < c.rejects_recorded; ++i) {
      if (c.rejects[i].reason == NET_CFG_REJECT_SHAPE) ++shape;
      if (c.rejects[i].reason == NET_CFG_REJECT_INTERNAL) ++internal;
      (void)ip_like;
    }
    printf("       [info] 丢弃原因：shape=%d internal=%d\n", shape, internal);
    check(shape >= 2, "**IP 形态与下划线被判为 shape**");
    check(internal >= 1, "**`.local` 被判为 internal**（与\"格式错\"区分开）");
  }

  /* ---- 4. 去重（保序）---- */
  printf("\n[4] 去重\n");
  {
    net_policy_config_t c = parse("{\"allow_hosts\":[\"cdn.images.io\",\"CDN.IMAGES.IO\","
                                  "\"good.net\"],\"enforce\":true}");
    check(c.host_count == 2, "**大小写不同但同一条 -> 去重**");
    check(strcmp(c.hosts[0], "cdn.images.io") == 0, "去重保留**首次出现**的位置");
    check(strcmp(c.hosts[1], "good.net") == 0, "后面的条目顺序不变");
    check(c.rejects_seen == 1, "重复项记入 rejects（用户才知道自己写重了）");
  }

  /* ---- 5. 🔴 坏 JSON：必须报错，绝不当成"空配置" ---- */
  printf("\n[5] 坏 JSON 必须报错\n");
  {
    net_policy_config_t c;
    check(parse_st("not json at all", &c) == NET_CFG_ERR_NOT_OBJECT,
          "**非 JSON -> NOT_OBJECT**（不是\"解析成功但空\"）");
    check(parse_st("[]", &c) == NET_CFG_ERR_NOT_OBJECT, "顶层数组 -> NOT_OBJECT");
    check(parse_st("", &c) == NET_CFG_ERR_NOT_JSON, "空串 -> NOT_JSON");
    /* ⚠️ 必须**直接调**而不是走 `parse_st` 包装：包装里先算 `strlen(json)`，
     *    传 nullptr 会在**进入解析器之前**就崩 —— 那是测试自己的错，
     *    而解析器对 nullptr 的处理是对的（返回 NULL）。
     *    ⇒ 这类"包装掩盖了被测函数的正确行为"的写法，
     *      症状是"解析器崩了"，而真相是"测试崩了"。 */
    check(net_policy_config_parse(nullptr, 0, &c) == NET_CFG_ERR_NULL,
          "nullptr -> NULL");
    check(net_policy_config_parse("{}", 2, nullptr) == NET_CFG_ERR_NULL, "out=nullptr -> NULL");

    /* 字段类型不对：allow_hosts 是字符串而不是数组 */
    check(parse_st("{\"allow_hosts\":\"cdn.images.io\"}", &c) == NET_CFG_ERR_BAD_TYPE,
          "**allow_hosts 不是数组 -> BAD_TYPE**（静默当空 = 策略悄悄关掉）");
    /* 数组里混入非字符串 */
    check(parse_st("{\"allow_hosts\":[\"a.io\",123]}", &c) == NET_CFG_ERR_BAD_TYPE,
          "数组里混入数字 -> BAD_TYPE");
    /* 未闭合的字符串 */
    check(parse_st("{\"allow_hosts\":[\"a.io}", &c) == NET_CFG_ERR_NOT_JSON,
          "未闭合的字符串 -> NOT_JSON");

    /* 超量 */
    {
      std::string many = "{\"allow_hosts\":[";
      for (int i = 0; i < NET_POLICY_MAX_HOSTS + 2; ++i) {
        if (i) many += ",";
        char buf[64];
        snprintf(buf, sizeof(buf), "\"h%d.images.io\"", i);
        many += buf;
      }
      many += "],\"enforce\":true}";
      check(parse_st(many.c_str(), &c) == NET_CFG_ERR_TOO_MANY,
            "**超过上限 -> TOO_MANY**（不是静默截断）");
    }
  }

  /* ---- 6. 空白与格式容忍（但不容忍语义错误）---- */
  printf("\n[6] 空白容忍\n");
  {
    net_policy_config_t c = parse(
        "{\n  \"enforce\" : true ,\n  \"allow_hosts\" : [ \"cdn.images.io\" , "
        "\"good.net\" ]\n}\n");
    check(c.enabled == 1, "**多行 / 空格 / 换行都能解析**");
    check(c.host_count == 2, "两条主机都取到");
    /* 键的顺序不影响 */
    net_policy_config_t c2 = parse("{\"allow_hosts\":[\"good.net\"],\"enforce\":true}");
    check(c2.enabled == 1 && c2.host_count == 1, "键顺序不影响");
  }

  /* ---- 7. `net_cfg_check_host` 单独验（"什么算合法主机名"只有一处定义）---- */
  printf("\n[7] check_host\n");
  {
    check(net_cfg_check_host("cdn.images.io") == NET_CFG_OK, "普通域名合法");
    check(net_cfg_check_host("a-b.c-d.io") == NET_CFG_OK, "连字符合法");
    check(net_cfg_check_host("") == NET_CFG_REJECT_EMPTY, "空串 -> EMPTY");
    check(net_cfg_check_host(nullptr) == NET_CFG_REJECT_EMPTY, "nullptr -> EMPTY");
    check(net_cfg_check_host("192.168.1.1") == NET_CFG_REJECT_SHAPE, "**IP 形态 -> SHAPE**");
    check(net_cfg_check_host("2130706433") == NET_CFG_REJECT_SHAPE, "纯数字 -> SHAPE");
    check(net_cfg_check_host("[::1]") == NET_CFG_REJECT_SHAPE, "IPv6 字面量 -> SHAPE");
    check(net_cfg_check_host("router.local") == NET_CFG_REJECT_INTERNAL,
          "**`.local` -> INTERNAL**（不是 SHAPE：原因不同）");
    check(net_cfg_check_host("localhost") == NET_CFG_REJECT_INTERNAL, "localhost -> INTERNAL");
    check(net_cfg_check_host("x.corp") == NET_CFG_REJECT_INTERNAL, "`.corp` -> INTERNAL");
    check(net_cfg_check_host("router") == NET_CFG_REJECT_SHAPE,
          "**单标签 -> SHAPE**（公网服务不会用单标签）");
    check(net_cfg_check_host("a..b.io") == NET_CFG_REJECT_SHAPE, "空标签 -> SHAPE");
    check(net_cfg_check_host("-a.io") == NET_CFG_REJECT_SHAPE, "连字符开头 -> SHAPE");
    check(net_cfg_check_host("a-.io") == NET_CFG_REJECT_SHAPE, "连字符结尾 -> SHAPE");
    check(net_cfg_check_host("bad_host.io") == NET_CFG_REJECT_SHAPE, "下划线 -> SHAPE");
    check(net_cfg_check_host("a b.io") == NET_CFG_REJECT_SHAPE, "空格 -> SHAPE");
    check(net_cfg_check_host(".io") == NET_CFG_REJECT_SHAPE, "以点开头 -> SHAPE");
    check(net_cfg_check_host("io.") == NET_CFG_REJECT_SHAPE, "以点结尾 -> SHAPE");
  }

  /* ---- 8. 🔴 解析器**不替调用方做决定** ---- */
  printf("\n[8] 解析器不替调用方做决定\n");
  {
    /* 无论配置怎样，解析器返回的数据里 enabled 就是最终答案，
     * 不存在"出错所以不检查"这种第三方状态。 */
    net_policy_config_t c;
    const net_cfg_status_t st = parse_st("{\"enforce\":true,\"allow_hosts\":[\"a.io\"]}", &c);
    check(st == NET_CFG_OK, "合法配置返回 OK");
    check(c.enabled == 1, "OK 时 enabled 可信");
    /* 失败时 out 被清零（不残留上一次的名单） */
    net_policy_config_t d;
    memset(&d, 0xFF, sizeof(d));
    const net_cfg_status_t st2 = parse_st("{ bad", &d);
    check(st2 != NET_CFG_OK, "坏配置返回非 OK");
    check(d.enabled == 0 && d.host_count == 0,
          "**失败时 out 被清零**（不残留上一次的名单 -> 不会\"意外启用\"）");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
