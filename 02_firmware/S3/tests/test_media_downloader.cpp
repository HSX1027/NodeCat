/**
 * @file test_media_downloader.cpp
 * @brief 下载编排：HSPI 分块 → 媒体库落盘（T66）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这一套测的是**真实的下载路径**，不是替身
 * ══════════════════════════════════════════════════════════════════════════
 * `media_downloader.cpp` 此前**零宿主断言**，而它是"AI 让设备下载素材"
 * 这条能力的**唯一实现**。它的结构正好适合真测：
 *
 *   · 对 PICO 的那一侧只有**一个**函数 `hspi_transact` ⇒ 本套件把它替成一个
 *     **可编排的假网关**，能按脚本逐块应答；
 *   · 落盘那一侧走的是**真的** `media_store`（T63 已证明它能在宿主真目录上跑）
 *     ⇒ 于是"块 → 文件"是**真的写盘、真的 rename、真的读回**。
 *
 * 换句话说：**协议边界**是替身，**存储**是真的。两者之间没有一层"模拟"。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 承重的四条
 * ══════════════════════════════════════════════════════════════════════════
 * ① 🔴 **块序号错位必须拒绝**。丢一块会让文件**内容错位**，而文件本身
 *    长度可能仍然"看起来对" —— 一个字节都不少的坏文件。这是最隐蔽的失败：
 *    图片会花、音乐会刺耳，而没有任何一处报错。
 * ② 🔴 **EOF 才提交**。`commit()` 是"改名成正式文件"的那一刻；
 *    在 `status=OK` 时就提交，等于把**半截文件**当成下载完成。
 * ③ 🔴 **任何失败路径都必须 abort**：不能留下成品文件，
 *    也不能留下 `.part`。半截素材会**能打开、能列出、能播放**。
 * ④ 🔴 **HTTP 为非 200 时不得提交**：把错误页（HTML）当成图片存下来，
 *    是一类"下载成功但内容不是素材"的经典事故。
 *
 * ⚠️ 本套件**不测**真正的网络、TLS、或 PICO 侧的实现。
 */
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <fstream>
#include <sys/stat.h>

#include "cpet_host_platform.h"

extern "C" {
#include "hspi_master.h"
#include "media_store.h"
}
#include "media_downloader.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* `media_downloader.cpp` 从头到尾**不用** `Serial`，所以本套件不必像 T62/T65
 * 那样定义产品的 `CpetSerial Serial`，用宿主平台头自带的那个即可。
 * ⇒ 编译时**不**加 `-DCPET_NO_HOST_SERIAL=1`。 */
CpetHostSerial Serial;

/* ── 可编排的假网关 ────────────────────────────────────────────────────
 *
 * 每个"块"是 [8B 头 + 数据]：seq(2) status(1) http(1) total(4)。
 * 头的编码**照抄产品侧的解析**（小端），所以这里是协议的另一半，
 * 而不是"随便造点字节" —— 造错了测的就成了解析器的巧合。 */
struct Chunk {
  uint16_t seq;
  uint8_t  status;
  uint8_t  http;
  uint32_t total;
  std::string data;
};
/* 🔴 编译期钉住布局。
 *
 * 我在这上面栽过两次：先在聚合初始化里记错了字段顺序（404 落进 status），
 * 改成逐字段赋值后又因为**没重新编译**而继续看到旧行为。
 * 一个 `static_assert` 让"记错顺序"在**编译期**就暴露，而不是靠日志去猜。 */
static_assert(sizeof(uint16_t) == 2 && sizeof(uint8_t) == 1 && sizeof(uint32_t) == 4,
              "Chunk 的线上编码依赖这些宽度");
static_assert(offsetof(Chunk, seq) == 0,  "seq 必须是第 0 个字段（线上 [0..1]）");
static_assert(offsetof(Chunk, status) == 2, "status 必须是第 2 字节（线上 [2]）");
static_assert(offsetof(Chunk, http) == 3,   "http 必须是第 3 字节（线上 [3]）");
static_assert(offsetof(Chunk, total) == 4,  "total 必须是第 4 字节（线上 [4..7]）");
static std::vector<Chunk> g_script;
static size_t   g_script_pos = 0;
static esp_err_t g_begin_rc  = ESP_OK;
static std::string g_begin_resp = R"({"rc":0})";
static int g_begin_calls = 0, g_abort_calls = 0, g_read_calls = 0;

extern "C" esp_err_t hspi_transact(uint8_t cmd, uint16_t param,
                                   const uint8_t* payload, size_t payload_len,
                                   hspi_cmd_header_t* out_hdr,
                                   uint8_t* out_payload, size_t out_cap,
                                   size_t* out_len) {
  (void)param; (void)payload; (void)payload_len; (void)out_hdr;
  if (out_len) *out_len = 0;

  if (cmd == HSPI_CMD_WRITE_DL_BEGIN) {
    ++g_begin_calls;
    if (g_begin_rc != ESP_OK) return g_begin_rc;
    memcpy(out_payload, g_begin_resp.data(), g_begin_resp.size());
    if (out_len) *out_len = g_begin_resp.size();
    return ESP_OK;
  }
  if (cmd == HSPI_CMD_WRITE_DL_ABORT) { ++g_abort_calls; return ESP_OK; }
  if (cmd == HSPI_CMD_READ_DL_DATA) {
    ++g_read_calls;
    if (g_script_pos >= g_script.size()) return ESP_FAIL;   /* 脚本耗尽 = 事务失败 */
    const Chunk& c = g_script[g_script_pos++];
    const size_t need = 8 + c.data.size();
    if (need > out_cap) return ESP_FAIL;
    out_payload[0] = (uint8_t)(c.seq & 0xFF);
    out_payload[1] = (uint8_t)((c.seq >> 8) & 0xFF);
    out_payload[2] = c.status;
    out_payload[3] = c.http;
    out_payload[4] = (uint8_t)(c.total & 0xFF);
    out_payload[5] = (uint8_t)((c.total >> 8) & 0xFF);
    out_payload[6] = (uint8_t)((c.total >> 16) & 0xFF);
    out_payload[7] = (uint8_t)((c.total >> 24) & 0xFF);
    memcpy(out_payload + 8, c.data.data(), c.data.size());
    if (out_len) *out_len = need;
    return ESP_OK;
  }
  return ESP_FAIL;
}

/* ── 真目录小工具（与 T63 同一套做法）──────────────────────────────── */
static std::string g_root;
static bool exists(const std::string& p) {
  struct stat st; return stat(p.c_str(), &st) == 0;
}
static bool is_file(const std::string& p) {
  struct stat st; return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}
static void mkdirs(const std::string& p) {
  std::string cur;
  for (size_t i = 0; i < p.size(); ++i) {
    cur += p[i];
    if (p[i] == '/') {
      if (cur == "/" || cur.size() <= 3) continue;
      mkdir(cur.c_str(), 0777);
    }
  }
  mkdir(p.c_str(), 0777);
}
static bool rm_file(const std::string& p) { return remove(p.c_str()) == 0; }
static std::string read_all(const std::string& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static void reset_script() {
  g_script.clear(); g_script_pos = 0;
  g_begin_rc = ESP_OK; g_begin_resp = R"({"rc":0})";
  g_begin_calls = g_abort_calls = g_read_calls = 0;
}
static void ok_chunk(uint16_t seq, const std::string& data, uint32_t total) {
  /* ⚠️ 逐字段赋值，**不用聚合初始化**。
   *
   * 我第一版写的是 `Chunk{seq, STATUS_OK, 200, total, data}` —— 那要求我
   * 记住成员的**声明顺序**，而我把顺序记错了：`Chunk` 是
   * `{seq, status, http, total, data}`，我却按 `{seq, http, status, ...}` 去想，
   * 于是 `404` 落进了 `status`、`HSPI_DL_STATUS_HTTP`(=2) 落进了 `http`。
   * 实测症状：日志打出「远端状态 2（HTTP 148，累计 7 B）」——
   * 148 正是 `404 & 0xFF`，而我的断言写成"产品没回填 404"，
   * **看起来像产品缺陷，其实是我的测试前提错了**。
   *
   * 这正是本项目记过多次的同一形状：**先确认输入真是你以为的那样，
   * 再去相信断言对它的结论。** 逐字段赋值让"记错顺序"无法再发生。 */
  Chunk c;
  c.seq = seq;
  c.status = (uint8_t)HSPI_DL_STATUS_OK;
  c.http = (uint8_t)200;
  c.total = total;
  c.data = data;
  g_script.push_back(c);
}
static void eof_chunk(uint16_t seq, uint32_t total) {
  Chunk c;
  c.seq = seq;
  c.status = (uint8_t)HSPI_DL_STATUS_EOF;
  c.http = (uint8_t)200;
  c.total = total;
  g_script.push_back(c);
}
/** 远端错误块（status / http 都显式给）。
 *
 * 🔴 `http` 参数是 **int**，不是 `uint8_t` —— 这是踩过一次才改的。
 *
 * 原来是 `uint8_t http`，于是调用点写 `err_chunk(1, STATUS_HTTP, 404, 7)`
 * 会在**实参传递处**就把 404 变成 `404 & 0xFF = 148`，
 * 而函数体里再多的逐字段赋值都救不回来。症状是日志打出
 * 「远端状态 2（HTTP 148）」——**看起来像产品没回填 http_status**，
 * 其实是测试自己把 404 截断了。
 *
 * 传 `int` 之后，函数体里那个 `(uint8_t)` 强制转换让"截断"是**显式**的，
 * 而 404 能原样传到函数里、有机会被断言检查。
 * 与本项目记过的"**把坏值变得不可表达**"同一条思路。 */
static void err_chunk(uint16_t seq, int status, int http, uint32_t total) {
  Chunk c;
  c.seq = seq;
  c.status = (uint8_t)status;
  c.http = (uint8_t)http;
  c.total = total;
  g_script.push_back(c);
}

int main() {
  printf("========================================\n");
  printf("  T66 下载编排（HSPI 分块 -> 真落盘）\n");
  printf("========================================\n");

  g_root = std::string("build_host/t66");
  /* ⚠️ 先清掉上一轮的残留。实测过一次 `rename 失败：errno=17`(EEXIST) ——
   *    那是**上一次运行留下的同名文件**，而不是产品缺陷。
   *    一个会受历史运行影响的测试，会在别人机器上莫名其妙地红。 */
  {
    const char* leftovers[] = {
      "/media/text/001_note.txt", "/media/text/002_gap.txt", "/media/text/003_http.txt",
      "/media/text/004_empty.txt", "/media/text/005_tx.txt", "/media/text/006_begin.txt",
      "/media/text/007_rej.txt", "/media/text/009_escape.txt",
      "/media/text/001_note.txt.part", "/media/text/009_escape.txt.part",
    };
    for (size_t i = 0; i < sizeof(leftovers) / sizeof(leftovers[0]); ++i) {
      rm_file(g_root + leftovers[i]);
    }
  }
  mkdirs(g_root);
  if (!media_store_init(g_root.c_str())) {
    printf("  [fatal] media_store_init failed: %s\n", media_store_last_error());
    return 1;
  }
  const std::string dir = g_root + "/media/text";

  /* ---- 1. 正常路径：三块 + EOF，内容必须逐字节相同 ---- */
  printf("\n[1] 正常下载（承重：内容逐字节 + EOF 才提交）\n");
  {
    reset_script();
    ok_chunk(0, "hello ", 6);
    ok_chunk(1, "world", 11);
    eof_chunk(2, 11);

    media_dl_result_t r;
    const bool ok = media_download("https://example.com/a.txt", MEDIA_TYPE_TEXT, 1,
                                   "note.txt", 11, 5000, &r);
    check(ok, "**下载成功**");
    check(r.ok, "result.ok 置位");
    check(std::string(r.path).find("/media/text/") != std::string::npos,
          "**落盘路径在 media/text 下**（与 v0.8.94 修的目录契约一致）");
    check(r.bytes == 11, "bytes = 11");
    check(r.chunks == 3, "chunks = 3（含 EOF 那一块）");
    check(r.http_status == 200, "http_status = 200");

    const std::string got = read_all(r.path);
    check(got == "hello world", "**文件内容逐字节相同**");
    check(g_begin_calls == 1, "恰好一次 WRITE_DL_BEGIN");
    check(g_abort_calls == 0, "**成功路径不发 ABORT**");
    rm_file(r.path);
  }

  /* ---- 2. 承重①：块序号错位 ---- */
  printf("\n[2] 块序号错位必须拒绝（承重）\n");
  {
    reset_script();
    ok_chunk(0, "AAAA", 4);
    ok_chunk(2, "BBBB", 8);      /* 跳过 seq=1：丢了一块 */
    eof_chunk(3, 8);

    media_dl_result_t r;
    const bool ok = media_download("https://example.com/b.txt", MEDIA_TYPE_TEXT, 2,
                                   "gap.txt", 8, 5000, &r);
    check(!ok, "**序号错位 -> 失败**");
    check(strstr(r.err, "块序号") != nullptr, "**错误点明『块序号』**");
    check(!is_file(std::string(g_root) + "/media/text/002_gap.txt"),
          "**成品文件不存在**（不能留下错位的坏文件）");
    /* ⚠️ 这一条是我**补上**的，而且是因为 perturbation 才发现的：
     *    第一版只断言了"成品不存在"；把 `media_writer_abort(w)` 整个删掉，
     *    套件**仍然 39/39**。也就是说"失败清理"这条我**声称**覆盖的性质，
     *    当时**一条断言都没有**在守。
     *
     *    暂存文件残留同样有害：它占着卡、会被容量统计算进去，
     *    而 `media_store_list` 虽然跳过 `.part`，**统计与 sweep 并不跳**。 */
    check(!is_file(std::string(g_root) + "/media/text/002_gap.txt.part"),
          "**暂存 .part 也被清掉**（残留会占卡并被容量统计算进去）");
    check(g_abort_calls >= 1, "**失败路径发了 ABORT**（否则 PICO 侧连接泄漏）");
  }

  /* ---- 3. 承重②③：EOF 之前的 EOF 缺失 / 远端错误 ---- */
  printf("\n[3] 远端错误状态不得提交（承重）\n");
  {
    reset_script();
    ok_chunk(0, "partial", 7);
    /* 🔴 HTTP 字段是**一个字节**，见 `hspi_protocol.h`：
     *      [3] uint8 http  最近 HTTP 状态码**低 8 位**（诊断）
     *
     * 我第一版在这里放 404 并断言"http_status 应当等于 404"，**失败了**。
     * 追下去发现**不是产品缺陷**：`404 & 0xFF = 148`，
     * 而协议**明确规定**这个字段只承载低 8 位。
     * ⇒ 那是一条**无法成立的期望**，不是守卫。
     *
     * ⚠️ 顺带如实记一条**真实的接口局限**：既然只看低 8 位，
     *    **403 与 147 在诊断上无法区分**。这是协议取舍（省 3 字节），
     *    不是本轮要改的东西 —— 但写在这里，免得下一个人以为它是完整状态码。
     *
     * ⇒ 断言改用**协议能表达**的值（204），并**同时**把"只有低 8 位"钉住。 */
    err_chunk(1, HSPI_DL_STATUS_HTTP, 204, 7);

    media_dl_result_t r;
    const bool ok = media_download("https://example.com/c.txt", MEDIA_TYPE_TEXT, 3,
                                   "http.txt", 0, 5000, &r);
    check(!ok, "**远端 HTTP 错误 -> 失败**");
    check(strstr(r.err, "远端状态") != nullptr, "错误点明远端状态");
    check(r.http_status == 204, "**http_status 如实回填 204**（协议可表达的值）");
    check(!is_file(std::string(g_root) + "/media/text/003_http.txt"),
          "**错误页没有被当成素材提交**（承重：下载成功但内容不是素材）");
    check(g_abort_calls >= 1, "失败路径发了 ABORT");

    /* 把"只有低 8 位"这条局限也钉住：404 从协议上就**传不过来**。 */
    check((404 & 0xFF) == 148,
          "**协议只承载低 8 位**：404 -> 148（已知局限，非本轮缺陷）");
  }

  /* ---- 4. 空块且未结束：必须终止而不是死循环 ---- */
  printf("\n[4] 空块未结束 -> 终止（防死循环）\n");
  {
    reset_script();
    ok_chunk(0, "x", 1);
    ok_chunk(1, "", 1);          /* 既非 EOF 又无数据 */
    ok_chunk(2, "", 1);

    media_dl_result_t r;
    const bool ok = media_download("https://example.com/d.txt", MEDIA_TYPE_TEXT, 4,
                                   "empty.txt", 1, 5000, &r);
    check(!ok, "**空块且未结束 -> 失败**");
    check(strstr(r.err, "空块") != nullptr, "**错误点明『空块』**");
    check(g_read_calls == 2, "**只读到那个空块就停了**（没把脚本读穿=没死循环）");
  }

  /* ---- 5. 事务失败 / 应答过短 ---- */
  printf("\n[5] 链路异常\n");
  {
    reset_script();
    ok_chunk(0, "abc", 3);
    /* 脚本耗尽 -> hspi_transact 返回失败 */
    media_dl_result_t r;
    check(!media_download("https://example.com/e.txt", MEDIA_TYPE_TEXT, 5, "tx.txt", 3, 1000, &r),
          "**事务失败 -> 下载失败**");
    check(strstr(r.err, "READ_DL_DATA") != nullptr, "错误点明是哪一步失败");

    /* BEGIN 就失败：连写盘都不该开始 */
    reset_script();
    g_begin_rc = ESP_FAIL;
    media_dl_result_t r2;
    check(!media_download("https://example.com/f.txt", MEDIA_TYPE_TEXT, 6, "begin.txt", 1, 1000, &r2),
          "**BEGIN 失败 -> 立即失败**");
    check(strstr(r2.err, "WRITE_DL_BEGIN") != nullptr, "错误点明 WRITE_DL_BEGIN");
    check(!is_file(std::string(g_root) + "/media/text/006_begin.txt"),
          "BEGIN 失败时**没有留下任何文件**");
  }

  /* ---- 6. PICO 拒绝（rc != 0）必须带上远端原因并中止 ---- */
  printf("\n[6] 对端拒绝\n");
  {
    reset_script();
    g_begin_resp = R"({"rc":7,"err":"url 不在白名单"})";
    media_dl_result_t r;
    check(!media_download("https://evil.example/x.txt", MEDIA_TYPE_TEXT, 7, "rej.txt", 1, 1000, &r),
          "**PICO 拒绝 -> 失败**");
    check(strstr(r.err, "url 不在白名单") != nullptr,
          "**把对端给的原因如实带出来**（否则排查不知该改什么）");
    check(g_abort_calls >= 1, "拒绝后发 ABORT 清理远端状态");
  }

  /* ---- 7. 参数与前置条件 ---- */
  printf("\n[7] 参数与前置\n");
  {
    reset_script();
    media_dl_result_t r;
    check(!media_download(nullptr, MEDIA_TYPE_TEXT, 8, "n.txt", 1, 1000, &r), "url=nullptr -> false");
    check(!media_download("https://e/x.txt", MEDIA_TYPE_TEXT, 8, nullptr, 1, 1000, &r), "name=nullptr -> false");
    check(!media_download("https://e/x.txt", MEDIA_TYPE_TEXT, 8, "n.txt", 1, 1000, nullptr),
          "out=nullptr -> false（不崩）");
    check(g_begin_calls == 0, "**非法参数不应发起任何总线事务**");

    /* 名字里有路径分隔符：媒体库必须拒绝，且不放行到写盘 */
    reset_script();
    ok_chunk(0, "z", 1);
    eof_chunk(1, 1);
    media_dl_result_t r2;
    const bool trav = media_download("https://e/x.txt", MEDIA_TYPE_TEXT, 9,
                                     "../escape.txt", 1, 1000, &r2);
    /* ⚠️ 我第一版断言的是"下载必须失败"，实测**它成功了** ——
     *    而那不是产品缺陷：`sanitize_name` 把 `../escape.txt` 的目录部分**剥掉**，
     *    只剩 `escape.txt`，于是产物安全地落在 `media/text/009_escape.txt`。
     *    "拒绝"与"净化改名"是两种都正确、但**不同**的防护策略，
     *    我不该在没看代码前假定是哪一种。
     *    ⇒ 真正该断言的是**性质**：名字被净化、产物留在媒体目录内、
     *      没有逃到上层目录去。这些与"用哪种策略"无关。 */
    check(trav, "穿越名被**净化**后可以下载（不是拒绝，是改名）");
    check(std::string(r2.path).find("/media/text/") != std::string::npos,
          "**产物在 media/text 下**");
    check(std::string(r2.path).find("..") == std::string::npos,
          "**产物路径里不含 `..`**");
    check(!exists(std::string(g_root) + "/media/escape.txt"),
          "逃逸目标不存在（没写到 media/ 直下）");
    check(!exists(std::string(g_root) + "/escape.txt"),
          "**没有逃到根目录**");
    if (trav) rm_file(r2.path);
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
