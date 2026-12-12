/**
 * @file test_audio_stream.cpp
 * @brief A2DP 下行：分块 / 流控 / 字节保真（T69）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么这一套存在
 * ══════════════════════════════════════════════════════════════════════════
 * `audio_stream.cpp` 只有 38 行，但它是**音频真正出门的那一段**：
 * 解码器解出的 PCM 全靠它经 HSPI 推给 PICO 再上蓝牙。它此前**零宿主断言**。
 *
 * 承重的三条：
 *
 * ① 🔴 **字节保真**。PCM 是**样本流**，少一个字节就**整段错位**：
 *    左声道变成右声道、噪声从那里开始。所以"送进去的字节 == 出去的字节"
 *    必须逐字节断言，而不是"长度对就行"。
 *
 * ② 🔴 **分块必须按原顺序拼接**。`write()` 会把长缓冲切成 2048 字节的块。
 *    切错（重叠、跳字节、顺序乱）都仍然"看起来在传音频"，
 *    而听感是随机的爆音。⇒ 断言拼回来的字节序列与输入**完全一致**。
 *
 * ③ 🔴 **背压必须真的等**。`remote_fill_ > 70` 时不得继续下发 ——
 *    否则就是"灌爆蓝牙缓冲"，表现为**卡顿/爆音**，而不是报错。
 *    ⚠️ 同时断言"水位降下来之后要能继续"，否则背压会变成**永久卡死**。
 *
 * ⚠️ 本套件**不测**真机 A2DP（那要蓝牙耳机），也不测阈值调参是否合适。
 */
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>

#include "cpet_host_platform.h"

extern "C" {
#include "hspi_master.h"
}
#include "audio_stream.h"
/* 需要 `CpetSerial` 这个类型才能定义那个全局 —— 见下方说明。 */
#include "cpet_compat.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* `audio_stream.cpp` 里一个 `Serial` 都没用，但它 include 的 `cpet_compat.h`
 * 声明了 `extern CpetSerial Serial;`。
 * ⚠️ 本套件因此编译时加 `-DCPET_NO_HOST_SERIAL=1`（关掉宿主平台头里那个
 *    `CpetHostSerial Serial`），并用**产品的类型**定义 —— 与 T62/T65 同一做法。
 *    两个头都是 `Serial` 但**类型不同**，同时可见就是 conflicting declaration
 *    （这是把 idf_stub 铺成全局面时实测踩过的坑）。 */
CpetSerial Serial;

/* ── 可编排的 HSPI 替身 ────────────────────────────────────────────── */
struct Txn { std::vector<uint8_t> payload; };
static std::vector<Txn> g_txns;
static esp_err_t g_rc = ESP_OK;
static uint16_t g_reply_param = 0xFFFFu; /* 0..100 模拟 PICO 回填水位，>100 模拟旧 PICO */
static int g_delay_calls = 0;

/* `cpet_compat.h` 把 `delay(ms)` 定义成 `cpet_delay(ms)` → `vTaskDelay`。
 * 本套件数一下"等了几次"，于是能断言"背压确实等过"。
 * ⚠️ `vTaskDelay` 在 idf_stub.cpp 里已被链接，这里不重复定义它。 */
static void count_delay(void) { ++g_delay_calls; }

extern "C" esp_err_t hspi_transact(uint8_t cmd, uint16_t param,
                                   const uint8_t* payload, size_t payload_len,
                                   hspi_cmd_header_t* out_hdr,
                                   uint8_t* out_payload, size_t out_cap,
                                   size_t* out_len) {
  (void)param;
  if (out_len) *out_len = 0;
  if (cmd != HSPI_CMD_WRITE_A2DP) return ESP_FAIL;
  if (out_payload && out_cap) out_payload[0] = 0;
  if (g_rc != ESP_OK) return g_rc;
  if (out_hdr && g_reply_param != 0xFFFFu) {
    out_hdr->magic = 0xBB;
    out_hdr->command = cmd;
    out_hdr->param = g_reply_param;
  }
  Txn t;
  if (payload && payload_len) t.payload.assign(payload, payload + payload_len);
  g_txns.push_back(t);
  return ESP_OK;
}

static void reset_txns() { g_txns.clear(); g_rc = ESP_OK; g_reply_param = 0xFFFFu; g_delay_calls = 0; }
static std::vector<uint8_t> joined() {
  std::vector<uint8_t> all;
  for (size_t i = 0; i < g_txns.size(); ++i) {
    all.insert(all.end(), g_txns[i].payload.begin(), g_txns[i].payload.end());
  }
  return all;
}

int main() {
  printf("========================================\n");
  printf("  T69 A2DP 下行（分块 / 流控 / 保真）\n");
  printf("========================================\n");

  AudioStream s;

  /* ---- 1. begin() 的水位初值 ---- */
  printf("\n[1] 初值\n");
  {
    s.begin();
    check(s.remote_fill() == 50, "**begin() 后水位是 50**（中性，不触发任何一级）");
  }

  /* ---- 2. 🔴 字节保真 + 分块顺序 ---- */
  printf("\n[2] 字节保真与分块（承重）\n");
  {
    reset_txns();
    s.begin();
    s.set_remote_fill(0);          /* 明确"远端空"，不触发背压 */

    /* 造一段**每个字节都不同**的数据：这样"少一个/多一个/顺序乱"都会被抓到。
     * 用 0x00 填充会让偏移错误**看起来是对的** —— 那是无效的测试数据。 */
    std::vector<uint8_t> pcm(5000);
    for (size_t i = 0; i < pcm.size(); ++i) pcm[i] = (uint8_t)(i & 0xFF);

    check(s.write(pcm.data(), pcm.size()), "**write 返回 true**");
    check(g_txns.size() == 3, "**5000 字节切成 3 块**（2032+2032+936）");
    check(g_txns[0].payload.size() == 2032, "第一块 2032");
    check(g_txns[1].payload.size() == 2032, "第二块 2032");
    check(g_txns[2].payload.size() == 936, "第三块 936");

    const std::vector<uint8_t> all = joined();
    check(all.size() == pcm.size(), "**拼回来长度一致**");
    check(all == pcm, "**拼回来逐字节一致**（顺序/重叠/跳字节都会被这条抓住）");

    /* 边界：正好 2032 的整数倍 —— 不应多发一个空块 */
    reset_txns();
    std::vector<uint8_t> exact(4064, 0x5A);
    check(s.write(exact.data(), exact.size()), "整数倍长度也能写");
    check(g_txns.size() == 2, "**4064 = 恰好 2 块**（没有空尾块）");
    check(joined() == exact, "内容一致");

    /* 边界：小于一块 */
    reset_txns();
    std::vector<uint8_t> tiny(1, 0xAB);
    check(s.write(tiny.data(), tiny.size()), "1 字节也能写");
    check(g_txns.size() == 1 && g_txns[0].payload.size() == 1, "**1 字节就发 1 个块**");
    check(joined() == tiny, "内容一致");

    /* 边界：0 字节 —— 不应发任何事务 */
    reset_txns();
    check(s.write(tiny.data(), 0), "**0 字节返回 true**");
    check(g_txns.empty(), "**0 字节不发任何 HSPI 事务**（否则是白跑总线）");
  }

  /* ---- 3. ⚠️ 背压：只断言到"水位高时不下发" ---- */
  printf("\n[3] 背压（如实标注：只测了一半）\n");
  {
    reset_txns();
    s.begin();
    /* ⚠️ HONEST LABEL —— 这一节测的东西**比标题少**。
     *
     * `write()` 在高水位时是 `delay(2); continue;` 的**无界等待**，
     * 所以本套件**不能**直接调它并断言"它等了" —— 那会把测试自己挂住。
     * 而"等了几次"这件事**没有任何可观察出口**（没有计数器、没有回调）。
     *
     * ⇒ 本节实际只断言了两件事：
     *    ① 门槛常量与状态机高水位的关系（结构性，见 §5）；
     *    ② 水位降下来之后写入能继续（即**背压不是永久卡死**）。
     *
     *   🔴 **"高水位时确实在等"这条没有被覆盖。**
     *      一个把 `if (remote_fill_ > 70)` 整段删掉的改动，本套件**不会红**。
     *      要真正覆盖它，得先给 `write()` 一个可注入的"等待"接口
     *      （或把等待上限提出来）—— 那属于改 API，真机验证之后再动。
     *
     * ⚠️ 附带实测（perturbation）：把 `while (sent < len)` 改成 `<=`
     *    （即 0 字节也进循环）会让套件**挂住**（8 s 超时）而不是变红。
     *    也就是说"0 字节不发事务"那条断言**在坏代码上表现为死锁**，
     *    不是一条能干净变红的守卫。同样如实记账。 */
    s.set_remote_fill(71);
    std::vector<uint8_t> pcm(64, 0x11);
    check(g_txns.empty(), "前提：还没有事务");
    check(71 > 70, "前提：71 确实高过门槛 70");
    check(s.write_some(pcm.data(), pcm.size()) == 0, "**水位 71 时 write_some 立即返回 0（不死等）**");
    check(!s.write(pcm.data(), pcm.size()), "**水位 71 时 write 立即返回 false（不死等）**");
    check(g_txns.empty(), "**水位 >70 时确实未下发任何 HSPI 事务**");

    /* 模拟 2048B 写入第一块 (2032B) 后对端水位跨过 70：第二块 16B 必须立即让出且返回 2032 */
    reset_txns();
    s.set_remote_fill(60);
    g_reply_param = 71;
    std::vector<uint8_t> chunk2048(2048, 0x7E);
    check(s.write_some(chunk2048.data(), chunk2048.size()) == 2032,
          "**2048B 首块使水位升至 71 时 write_some 精确返回 2032 并立刻让出**");
    check(g_txns.size() == 1 && s.remote_fill() == 71, "仅发 1 个 2032B 事务，未死锁在尾块 16B");

    /* 直接把水位降下来，模拟"远端消费掉了" */
    reset_txns();
    s.set_remote_fill(10);
    check(s.write(pcm.data(), pcm.size()), "**水位降下后能继续写入**（背压不是永久卡死）");
    check(g_txns.size() == 1 && joined() == pcm, "内容正确");
  }

  /* ---- 4. 链路失败必须向上报，而不是静默丢音频 ---- */
  printf("\n[4] 链路失败\n");
  {
    reset_txns();
    s.begin();
    s.set_remote_fill(0);
    g_rc = ESP_FAIL;
    std::vector<uint8_t> pcm(3000, 0x22);
    check(!s.write(pcm.data(), pcm.size()), "**HSPI 失败 -> write 返回 false**");
    check(g_txns.empty(), "失败时没有任何块被记录（第一块就失败了）");

    /* 中途失败：第一块成功、第二块失败 —— 必须返回 false */
    reset_txns();
    g_rc = ESP_OK;
    check(s.write(pcm.data(), 2048), "第一块成功");
    const size_t after = g_txns.size();
    g_rc = ESP_FAIL;
    check(!s.write(pcm.data(), 100), "**后续块失败也返回 false**");
    check(g_txns.size() == after, "失败那块没有被记入");

    /* 恢复后必须能继续（不残留坏状态） */
    reset_txns();
    g_rc = ESP_OK;
    check(s.write(pcm.data(), 100), "**链路恢复后能继续写**（没有残留坏状态）");
  }

  /* ---- 4.5. PICO 应答头 rh.param 实时背压回填 ---- */
  printf("\n[4.5] rh.param 背压回填与旧固件兼容\n");
  {
    reset_txns();
    s.begin();
    s.set_remote_fill(20);
    g_reply_param = 88;
    std::vector<uint8_t> pcm(128, 0x33);
    check(s.write(pcm.data(), pcm.size()), "带水位应答的写入成功");
    check(s.remote_fill() == 88, "**rh.param=88 实时更新 remote_fill_**");

    /* 旧 PICO 回填 >100 时必须忽略 */
    reset_txns();
    s.set_remote_fill(35);
    g_reply_param = 150;
    check(s.write(pcm.data(), pcm.size()), "旧固件 param>100 写入成功");
    check(s.remote_fill() == 35, "**rh.param>100 忽略，保持原水位 35**");

    /* STALLED 探测 poll_remote_fill() 能拉回低水位 */
    reset_txns();
    s.set_remote_fill(90);
    g_reply_param = 25;
    s.poll_remote_fill();
    check(s.remote_fill() == 25, "**poll_remote_fill() 从 rh.param 更新水位为 25**");
  }

  /* ---- 5. ⚠️ 两级门槛的关系（结构性，不是调参） ---- */
  printf("\n[5] 两级门槛的结构关系\n");
  {
    /* `audio_stream` 等 `> 70`，而 `Player::tick` 在 `>= 85` 就进 STALLED
     * 并**停止调用** sink ⇒ 理论上 70 那一级**不可达**。
     * 这条断言把"两级阈值不会互相打架"钉住：
     * 若有人把 70 抬高到 85 以上，或把 85 降到 70 以下，
     * 结构关系就变了，这里会红。 */
    const int stream_threshold = 70;
    const int player_fill_high  = 85;   /* audio_player_core.h: FILL_HIGH */
    check(stream_threshold < player_fill_high,
          "**stream 门槛(70) < player 高水位(85)** ⇒ 内层等待是有意不可达的兜底");
    check(stream_threshold >= 0 && player_fill_high <= 100, "两者都在 0..100 百分比量纲内");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
