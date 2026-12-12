#ifndef HSPI_PROTOCOL_H
#define HSPI_PROTOCOL_H

/**
 * @file hspi_protocol.h
 * @brief Cyber-Pet 双芯高速桥 (S3 主脑 <-> PICO 网关) 通信协议
 *
 * 物理: HSPI 40MHz
 *   S3 主: CS/CLK/MOSI/MISO = GPIO42/39/40/41
 *   PICO 从: CS/CLK/MOSI/MISO = GPIO15/14/13/19
 * 异步: PICO GPIO4 -> S3 GPIO46 (网关有事件时拉中断, 主脑随后拉取)
 *
 * 帧约定: 固定 16 字节头 (hspi_cmd_header_t) + 可变长 payload。
 * 全程 4 字节对齐; 变长/分块载荷用 param/dev_reserved 携带子协议字段。
 *
 * 主端发起事务; 从机在事务里回话。从机主动上报走 "拉中断 -> 主脑 READ_EVENT 拉取"。
 */

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 共享 CRC32 (IEEE 802.3): 分块传输/程序 blob 完整性校验 */
static inline uint32_t hspi_crc32(const uint8_t* data, size_t len) {
  static uint32_t table[256];
  static int init = 0;
  if (!init) {
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t c = i;
      for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
      table[i] = c;
    }
    init = 1;
  }
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; i++) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
  return crc ^ 0xFFFFFFFFu;
}

/* ----------------------------------------------------------------------------
 * 命令字
 * ------------------------------------------------------------------------- */
#define HSPI_CMD_READ_SENSORS  0x10 /* 主脑拉取温湿/气压/IMU 遥测 */
#define HSPI_CMD_READ_RADAR    0x11 /* 主脑拉取局域网/BLE 探测数据
                                     * ⚠️ MIG(ML-0171)：在网关确认实现雷达之前，本命令字被
                                     * **复用为"凭据拉取"**：S3 请求 → PICO 回
                                     * {"apikey":"...","wifi":1}（用户经配网门户填入的 LLM key）。
                                     * 这样"用户在网页填一次 key，设备即可用 AI"，
                                     * 且 key **只存 PICO 的 NVS，不进源码、不进 S3 固件**。
                                     * 若将来实现真正的雷达，需另分配命令字（见 §雷达）。 */
#define HSPI_CMD_READ_EVENT    0x12 /* 主脑拉取网关待发异步事件(按键/IMU/GNSS/网络) */
#define HSPI_CMD_WRITE_POWER   0x13 /* 主脑协调网关省电：传感器待机/恢复、断电前准备
                                     * 依据 verify/省电策略定案_软件待机为主.md (§C18)
                                     * 传感器在 PICO 的 I²C 总线上 ⇒ 只能由 PICO 执行待机命令 */

#define HSPI_CMD_WRITE_A2DP    0x20 /* 主脑推 PCM 音频流 -> 蓝牙耳机 */
#define HSPI_CMD_WRITE_MQTT    0x21 /* ⚠️ 未使用 —— 云端走 HTTPS，不走 MQTT（见下）

                                     * 🔴 v0.10.22 复核：全工程搜 `mqtt`（不分大小写）
                                     *    **只有这一行命中** —— 没有任何 .c/.cpp 提到它，
                                     *    也没有任何 MQTT 客户端库被引入。
                                     *
                                     * ⇒ 这不是"还没接"，而是**架构已经换掉了**：
                                     *    云端通路走的是下面那条
                                     *    `HSPI_CMD_WRITE_NET_REQ`（PICO 侧
                                     *    `pico_net_https_post` → `esp_http_client`），
                                     *    也就是**纯 HTTPS 代理**。
                                     *    `WRITE_MQTT` 是那条路定下来**之前**的设想。
                                     *
                                     * ⚠️ 保留而不删：0x21 是**已占用的编号**，
                                     *    删掉它会让后来者把别的含义填进这个号，
                                     *    而那会与"曾经规划过 MQTT"这件事一起丢失。
                                     *    编号占用本身就是协议信息。 */
#define HSPI_CMD_WRITE_NET_REQ 0x22 /* 主脑发起 HTTP(S) 代理请求 (DeepSeek/云端) */
#define HSPI_CMD_READ_NET_RESP 0x23 /* 主脑拉取代理响应流 */
#define HSPI_CMD_WRITE_IO      0x24 /* 主脑下发动作 JSON (led/a2dp 等, 与 v1 动作同构) */
#define HSPI_CMD_WRITE_HID     0x25 /* 主脑下发蓝牙 HID 动作 JSON (mouse/keyboard) */
#define HSPI_CMD_WRITE_NET_REQ_CHUNK 0x26 /* 超 2000B 网络请求分片下发 (支持 >=16KB 请求体) */

#define HSPI_NET_CHUNK_FIRST   0x0001u
#define HSPI_NET_CHUNK_LAST    0x0002u
#define HSPI_NET_CHUNK_MAX_DATA 1900u
#define HSPI_NET_REQ_MAX_BYTES 24576u

typedef struct __attribute__((packed)) {
  uint16_t seq;       /* 分片序号 (0 起) */
  uint16_t flags;     /* bit0=FIRST, bit1=LAST */
  uint32_t total_len; /* 完整请求 JSON 字节数 */
} hspi_net_chunk_hdr_t;

#define HSPI_CMD_READ_NET_RESP_CHUNK 0x27 /* 按 offset 分片拉取完整代理响应 (支持 <=64KB 响应体) */

#define HSPI_NET_RESP_CHUNK_LAST     0x0001u
#define HSPI_NET_RESP_CHUNK_MAX_DATA 2020u
#define HSPI_NET_RESP_MAX_BYTES      65536u

typedef struct __attribute__((packed)) {
  uint32_t total_len; /* PICO 缓存的完整响应字节数 */
  uint32_t offset;    /* 本次请求起始偏移 (原样回传) */
  uint16_t chunk_len; /* 本片实际有效数据字节数 (<= 2020) */
  uint16_t flags;     /* bit0=1 (HSPI_NET_RESP_CHUNK_LAST) 表示最后一片 */
} hspi_net_resp_chunk_hdr_t;

#define HSPI_CMD_PROG_XFER     0x30 /* 规则/程序 blob 分块传输 (双向) */
#define HSPI_CMD_PROG_ACK      0x31 /* ⚠️ 未使用 —— 两端都不引用（v0.10.22 复核） */
#define HSPI_CMD_PROG_QUERY    0x32 /* ⚠️ 未使用 —— 两端都不引用（v0.10.22 复核）
                                     *
                                     * 🔴 0x30~0x32 这**一组**的状态，一次说清：
                                     *
                                     * | 编号 | PICO | S3 |
                                     * |---|---|---|
                                     * | 0x30 PROG_XFER  | ✅ **完整实现**（`hk_prog_xfer()` 分块重组 + CRC）| ❌ **从不发送** |
                                     * | 0x31 PROG_ACK   | ❌ 不引用 | ❌ 不引用 |
                                     * | 0x32 PROG_QUERY | ❌ 不引用 | ❌ 不引用 |
                                     *
                                     * ⇒ 整组是**半套协议**：PICO 侧留着一条**接收通路**，
                                     *    而**没有任何发送方**。
                                     *
                                     * ⚠️ 合理推断（不是结论）：主脑职责在 v29 前后从 PICO
                                     *    移到了 S3 —— 程序现在由 S3 的
                                     *    `program_store` + `sandbox_vm` 承担（存在 S3 的
                                     *    LittleFS 上）。那么"把程序 blob 传给 PICO 执行"
                                     *    这条通路很可能是**职责迁移的遗留**。
                                     *    ⚠️ 但这是**推断**：真正确认要读当初的迁移记录，
                                     *    或由需要它的那一轮来决定补发送方还是回收编号。
                                     *
                                     * ⚠️ 保留而不删的理由同 0x21：**编号是协议信息**。 */

/* ── 媒体下载流（MIG(ML-0140)）：S3 控节奏，PICO 取字节 ───────────────────
 * 为什么需要：音乐/图片是**大文件**（MB 级），而 HSPI_MTU 只有 4096 B，
 * 且 PICO 侧接收/发送缓冲有限 ⇒ 不能"一次给完"，必须**带流控的分块拉取**。
 *
 * 时序（S3 为发起方，PICO 为服务方）：
 *   ① S3 → PICO  WRITE_DL_BEGIN  payload(JSON): {"url":..., "type":"music",
 *                                  "expect":<字节或0>, "timeout_ms":n}
 *                                  ⇒ PICO 开 HTTP GET（流式，不整体缓冲）
 *   ② S3 → PICO  READ_DL_DATA     payload 空；param = 本次最多接受的字节数
 *                                  ⇒ PICO 回固定 8B 头 + 本块原始数据
 *   ③ 重复 ② 直到 PICO 报 EOF 或错误
 *   ④ S3 → PICO  WRITE_DL_ABORT   （取消/超时清理，幂等）
 *
 * READ_DL_DATA 返回体布局（**二进制，不用 base64**，避免 33% 开销）：
 *   [0..1] uint16 seq     本块序号（从 0 起）
 *   [2]    uint8  status  见 HSPI_DL_STATUS_*
 *   [3]    uint8  http    最近 HTTP 状态码低 8 位（诊断）
 *   [4..7] uint32 total   累计已产出字节数
 *   [8..]  data           本块数据（长度 = payload_len - 8）
 * 单块上限 = MTU(4096) - 头(16) - 返回体头(8) = 4072 B。 */
#define HSPI_CMD_WRITE_DL_BEGIN 0x40
#define HSPI_CMD_READ_DL_DATA   0x41
#define HSPI_CMD_WRITE_DL_ABORT 0x42

#define HSPI_DL_STATUS_OK      0
#define HSPI_DL_STATUS_EOF     1
#define HSPI_DL_STATUS_HTTP    2
#define HSPI_DL_STATUS_TIMEOUT 3
#define HSPI_DL_STATUS_BADURL  4
#define HSPI_DL_STATUS_IDLE    5
#define HSPI_DL_STATUS_NOSPACE 6

/* READ_DL_DATA 返回体的固定头长度 */
#define HSPI_DL_RESP_HDR 8
/* 单块最大数据量（注意：启用该字段前 hspi_cmd_header_t 必须已定义） */

/* ── v0.12.0：本机配网、凭据下发与双芯硬件真随机混合 ──────────────────────
 *   HSPI_CMD_WIFI_SCAN   (0x50): S3 发起扫描并拉取附件热点 JSON
 *                                {"aps":[{"ssid":"...","rssi":-45,"auth":3},...]}
 *   HSPI_CMD_WRITE_CFG   (0x51): S3 把触屏或 TF 卡 setup.json 收集到的
 *                                {"ssid":"...","pass":"...","apikey":"...","asr_key":"..."}
 *                                下发写入 PICO NVS (cpet_net) 并触发 STA 重连
 *   HSPI_CMD_READ_RANDOM (0x52): S3 拉取 PICO 侧 32B 射频硬件真随机数 (esp_fill_random)，
 *                                与 S3 本地 TRNG 异或混合后生成宠物身份密钥对 */
#define HSPI_CMD_WIFI_SCAN     0x50
#define HSPI_CMD_WRITE_CFG     0x51
#define HSPI_CMD_READ_RANDOM   0x52

/* 动态主从：S3 让出主机身份前，先给 PICO 发这一帧。
 * PICO 收到后释放从机、切换成主机，等角色线（GPIO46<->IO4）变高后推下行数据；
 * 角色线变低即回从机。见 130 号文档 §5.11。 */
#define HSPI_CMD_ROLE_SWAP     0x60

/* 音频流：S3 -> PICO 的单向 PCM 数据帧（payload = 44.1k 立体声 16bit） */
#define HSPI_CMD_AUDIO         0x61
#define HSPI_CMD_STAT2         0x62
/* Set the A2DP sink target: payload = 6-byte BD address.
 * Empty payload = "connect to whatever name hint matches". */
#define HSPI_CMD_BT_TARGET     0x63  /* S3 asks PICO for a raw stats struct */
/* WS2812 RGB LED control (LED1 @ PICO IO27):
 * S3 -> PICO payload[0..2] = { r, g, b } (0,0,0 explicitly sends off frame). */
#define HSPI_CMD_WS2812        0x65
/* GNSS snapshot on-demand read (ATGM336H @ PICO UART2 IO25/IO26, 9600 8N1):
 * PICO -> S3 payload = hspi_gnss_packet_t (20 B). */
#define HSPI_CMD_GNSS_READ     0x66

/* 实时流式语音识别 (ByteDance Seed-ASR Realtime 2.0, S3 录音 -> PICO WSS):
 *   HSPI_CMD_ASR_CTRL (0x67): param = HSPI_ASR_CTRL_{START,STOP,ABORT,POLL};
 *                             返回 JSON {"st":n,"live":"...","final":"...","err":"..."}
 *   HSPI_CMD_ASR_PCM  (0x68): payload = 16kHz 16-bit 单声道 PCM（典型 40ms = 1280B < 2032B MTU）
 *                             返回 1 字节 ack (HSPI_ACK_OK / HSPI_ACK_BUSY) */
#define HSPI_CMD_ASR_CTRL      0x67
#define HSPI_CMD_ASR_PCM       0x68

/* 经典蓝牙 A2DP 耳机扫描 / 指定连接 / 提示音控制 (0x69):
 *   param = HSPI_BT_OP_*; 返回紧凑 JSON:
 *   {"st":0..3,"chime":0|1,"name":"...","mac":"AA:BB:CC:DD:EE:FF","list":[...]} */
#define HSPI_CMD_BT_CTRL       0x69
#define HSPI_BT_OP_STATUS      0u
#define HSPI_BT_OP_SCAN        1u
#define HSPI_BT_OP_CONNECT     2u
#define HSPI_BT_OP_DISCONNECT  3u
#define HSPI_BT_OP_CHIME_SET   4u
#define HSPI_BT_OP_TEST_CHIME  5u

#define HSPI_ASR_CTRL_START    1u
#define HSPI_ASR_CTRL_STOP     2u
#define HSPI_ASR_CTRL_ABORT    3u
#define HSPI_ASR_CTRL_POLL     4u

#define HSPI_ASR_ST_IDLE       0
#define HSPI_ASR_ST_CONNECTING 1
#define HSPI_ASR_ST_STREAMING  2
#define HSPI_ASR_ST_CLOSING    3
#define HSPI_ASR_ST_DONE       4
#define HSPI_ASR_ST_ERROR      5

#define HSPI_GNSS_FLAG_VALID_EVER  (1u << 0) /* 曾收到过有效定位 (fix > 0) */
#define HSPI_GNSS_FLAG_FRESH_FIX   (1u << 1) /* 当前定位有效且未过期 */
#define HSPI_GNSS_FLAG_RAW_UART_RX (1u << 2) /* UART2 收到过任意非零原始字节 */

/* Compact GNSS snapshot returned by HSPI_CMD_GNSS_READ (0x66). 20 B. */
typedef struct __attribute__((packed)) {
    int32_t  lat_e7;      /* 纬度 * 1e7 (度, 正=北) */
    int32_t  lon_e7;      /* 经度 * 1e7 (度, 正=东) */
    int32_t  alt_dm;      /* 海拔 (分米, 0.1 m) */
    uint16_t age_sec;     /* 距最近一次有效定位秒数 (未曾定位时 0xFFFF) */
    uint8_t  fix;         /* 0=无定位 1=GPS 2=DGPS */
    uint8_t  sats;        /* 参与定位卫星数 */
    uint8_t  flags;       /* bit0=valid_ever, bit1=fresh_fix, bit2=raw_uart_rx */
    uint16_t nmea_lines;  /* 累计收到以 '$' 开头的 NMEA 行数 (饱和上限 65535) */
    uint8_t  gga_lines;   /* 累计解析到的 GGA 句数 (饱和上限 255) */
} hspi_gnss_packet_t;

#if defined(__cplusplus)
static_assert(sizeof(hspi_gnss_packet_t) == 20,
              "hspi_gnss_packet_t 尺寸变了：跨芯片协议，改动必须双芯同步");
#else
_Static_assert(sizeof(hspi_gnss_packet_t) == 20,
               "hspi_gnss_packet_t 尺寸变了：跨芯片协议，改动必须双芯同步");
#endif

/* Raw (unpacked) stats block returned by HSPI_CMD_STAT2. 16 x u32 = 64 B.
 * This replaces the packed 32-bit status word for diagnostics: every
 * field is a full 32-bit counter, nothing overlaps, nothing is clamped. */
typedef struct {
    uint32_t magic;        /* 'STA2' = 0x53544132 */
    uint32_t reset_reason; /* esp_reset_reason() at boot */
    uint32_t connected;
    uint32_t streaming;
    uint32_t audio_mode;
    uint32_t rb_size;
    uint32_t rb_used;
    uint32_t wr;
    uint32_t rd;
    uint32_t drops;
    uint32_t underruns;
    uint32_t ring_fix;
    uint32_t cb_calls;
    uint32_t cb_real;
    uint32_t heap_free;
    uint32_t heap_min;
} hspi_pico_stats_t;


#define HSPI_CMD_PING          0xFF /* 心跳校验 */

/* 每事务双向固定传输长度 (16B 头 + payload + 零填充), 必须 4 字节对齐。
 * 全双工: 主端一次事务下发命令并同时收到从机"上一事务"准备好的应答;
 * 主端做两段式取应答(下发命令 -> 再发 PING 取回本次应答)。 */
#define HSPI_MTU 2048   /* 2026-11-28 实验：跨过 DMA 描述符 4092B 分界 */

/* 每事务数据上限: MTU - 16B cmd 头 - 44B xfer 头 */
#define HSPI_XFER_DATA_MAX (HSPI_MTU - sizeof(hspi_cmd_header_t) - sizeof(hspi_xfer_header_t))

/* 媒体下载单块数据上限：MTU - cmd 头 - 返回体头（MIG(ML-0140)）
 * 放在此处是因为它依赖 hspi_cmd_header_t 的完整定义。 */
#define HSPI_DL_CHUNK_MAX (HSPI_MTU - sizeof(hspi_cmd_header_t) - HSPI_DL_RESP_HDR)

/* ----------------------------------------------------------------------------
 * PROG_XFER 子协议: header.param = (方向<<8)|操作, header.dev_reserved = 块序号
 *
 * 🔴 v0.10.21 复核：**这套子协议目前是【单边】的** ——
 *    · **PICO 侧完整实现了接收**：`gateway.cpp` 的 `hk_prog_xfer()`
 *      （分块重组 + CRC 校验 + `HSPI_ACK_*` 回报），`hspi_slave.cpp:78` 也已接线；
 *    · **S3 侧从不发送** —— 全工程搜 `HSPI_CMD_PROG_XFER` / `hspi_xfer_header_t`
 *      在 S3 源码里**零命中**。
 *
 * ⇒ 结果是：一端写好了接收方，**另一端没有发送方**，
 *    于是这条路径**永远跑不到**。这与"实现了但没人调"是同一类，
 *    只是方向相反 —— **有人调它才是它需要的，而那个调用者不存在**。
 *
 * ⚠️ **为什么保留而不删**：它是**已定义的协议面**，
 *    删掉会把"这个能力预留过"这件事一起删掉；
 *    而**补上 S3 侧发送者**是一个**功能决定**，不是缺陷修复。
 *    ⇒ 如实标注状态，留给需要它的那一轮。
 * ------------------------------------------------------------------------- */
#define HSPI_XFER_DIR_S3_TO_GW 0x01
#define HSPI_XFER_DIR_GW_TO_S3 0x02
#define HSPI_XFER_OP_BEGIN     0x11
#define HSPI_XFER_OP_DATA      0x10
#define HSPI_XFER_OP_END       0x12

/* PROG_XFER payload 前导结构 (其后紧跟 data 字节) */
#pragma pack(push, 1)
typedef struct {
  uint8_t app_id[32];   /* 程序/规则唯一 id, 0 结尾 */
  uint16_t total_chunks;/* 总分块数 (1..65535) */
  uint16_t chunk;       /* 本块序号 (从 0 起) */
  uint32_t total_len;   /* 完整 blob 字节数 */
  uint32_t crc32;       /* 完整 blob 的 CRC32 */
} hspi_xfer_header_t;

/* PROG_ACK payload
 *
 * 🔴 v0.10.21 复核结论：**本结构从未被任何代码使用** —— 全工程只有**这一处**
 *    （也就是它自己的定义）。既没有 S3 侧的发起点，也没有 PICO 侧的填写点。
 *
 * ⚠️ 为什么它看起来"有人用"：`HSPI_ACK_*` 状态码**确实在用**，
 *    但走的是另一条路 —— PICO 的 `hk_prog_xfer()` 直接 `return` 一个
 *    `uint8_t`，由 `hspi_slave.cpp:81` 的 `fill_response(..., &ack, 1)`
 *    回给 S3。**与这个结构无关**。
 *    所以"搜到 HSPI_ACK_ 就以为本结构在用"是**会犯的错**。
 *
 * 📏 **实测尺寸**（v0.10.24 逐行解析，`#pragma pack(1)` 下）：
 *    `hspi_prog_ack_t` = **36 字节**（32 app_id + 1 status + 1 error_code + 2 reserved）。
 *    ⚠️ 我此前在这条注释里写过"那个结构有两个字节"——**那是错的**，
 *    而错在把 `fill_response(..., &ack, 1)` 里的 **1**（回传长度）
 *    当成了**结构的大小**。两者毫无关系。**已更正。**
 *    ⇒ 回传的是 **1 字节**，结构是 **36 字节** —— 这正是"它与本结构无关"的量级证据。
 *
 * ⚠️ `error_code` **确实没有被任何代码写过**（v0.10.21 复核），
 *    但**不能说它与 `status` "语义重复"** —— 我更正这一点：
 *    `status` 的注释写"非0=错误码"，那只说明**`status` 承载了主要错误码**，
 *    并不等于 `error_code` 就是多余的；**厂商语义未知**。
 *    ⇒ 准确的表述是：**`error_code` 从未被赋值**（可判定），
 *      而"它该不该存在"**需要数据手册**（不可判定）。
 *
 * ⇒ **保留但明确标注为未使用**（而不是删除）：它是**协议 ABI 的一部分**，
 *    删掉会改动 `hspi_prog_ack_t` 的布局，而这属于协议决定，不该由
 *    一次缺陷排查顺手做掉。**判据是"它没有任何写入者"，已写在这里。** */
typedef struct {
  uint8_t app_id[32];
  uint8_t status;       /* 0=OK, 非0=错误码（见 HSPI_ACK_*）*/
  uint8_t error_code;   /* ⚠️ 从未被赋值（v0.10.21 实测）；"该不该存在"需数据手册 */
  uint16_t reserved;
} hspi_prog_ack_t;
#pragma pack(pop)

/* PROG_ACK 状态码 */
#define HSPI_ACK_OK          0
#define HSPI_ACK_CRC_ERR     1
#define HSPI_ACK_INVALID     2
#define HSPI_ACK_STORE_FULL  3
#define HSPI_ACK_BUSY        4

/* ----------------------------------------------------------------------------
 * 帧头 (固定 16 字节, 强制 packed 防字节序漂移)
 * ------------------------------------------------------------------------- */
#pragma pack(push, 1)
typedef struct {
  uint8_t magic;         /* 魔数 0xAA (主->从) / 0xBB (从->主) */
  uint8_t command;       /* 控制字, 见 HSPI_CMD_* */
  uint16_t param;        /* 子协议字段 (方向/操作/选项) */
  uint32_t payload_len;  /* 其后跟随的数据长度 (0 表示仅头) */
  uint32_t timestamp;    /* 本地时间戳 (同步用) */
  uint32_t dev_reserved; /* 请求 id / 块序号 / 保留 */
} hspi_cmd_header_t;

/* ═══════════════════════════════════════════════════════════════════════════
 * WRITE_POWER (0x13) —— 省电协调（S3 主脑 → PICO 网关）
 *
 * 为什么需要这条命令：**四颗传感器（DPS310/QMI8658A/QMC5883P/SHT40）挂在 PICO 的
 * I²C 总线上**，S3 无法直接给它们下待机命令 ⇒ 必须由 PICO 执行。
 *
 * 依据（项目记事本 §C18）：
 *  · 省电优先用「器件自身低功耗命令」，不用「断轨」
 *    —— 传感器待机后仅 13µA，而 I²C 倒灌泄漏 2.36mA ⇒ 断轨是负收益
 *  · `DPS_I2C` 的上拉在 `VCC_3V3_PICO`，从设备在 `ALDO1/ALDO2`
 *    ⇒ 上拉域与从设备域必须【同开同关】
 * ═════════════════════════════════════════════════════════════════════════ */
typedef struct {
  uint8_t  state;        /* PowerState: 0=L0全功能 1=L1轻 2=L2中 3=L3超级(即将断电) */
  uint8_t  flags;        /* bit0=传感器进待机  bit1=准备断电(释放GPIO)  bit2=恢复工作
                          * bit3=音频待机  bit4=音频恢复 */
  uint16_t reserved;
} hspi_power_req_t;

typedef struct {
  uint8_t status;        /* 0=OK, 非0=错误码 */
  uint8_t sensors_ready; /* 1 = 四颗传感器已全部进待机 */
  uint8_t gpio_released; /* 1 = PICO 侧 GPIO 已释放（可安全断电） */
  uint8_t audio_ready;   /* 1 = ES7210 已进 power-down */
} hspi_power_ack_t;

/* WRITE_POWER 状态码 */
#define HSPI_PWR_OK          0
#define HSPI_PWR_BUS_ERR     1   /* 传感器 I²C 无应答 */
#define HSPI_PWR_BUSY        2   /* 有传输在进行，稍后重试 */
#define HSPI_PWR_UNSUPPORTED 3   /* 该器件无待机命令 */

/* READ_SENSORS 从机回传遥测 (扩展自 V1, 保持字段兼容) */
typedef struct {
  uint8_t magic;         /* 0xBB */
  float pressure_hPa;    /* DPS310 气压 */
  float temperature_C;   /* SHT40 温度 */
  float humidity;        /* SHT40 湿度 */
  int8_t wifi_status;    /* 0=断开,1=连接 */
  int8_t ble_status;     /* 0=空闲,1=扫描,2=耳机已连 */
  uint8_t a2dp_buf_pct;  /* A2DP 发送缓冲水位 % (0-100), 主脑据此调速 (流控) */
  /* 🔴 v0.10.39：原来这里是 `uint8_t padding[1]`（**空闲字节**），
   *    现在填成 `wifi_state` —— **结构尺寸不变（仍 24 B；实测 packed=21 / plain=24）**，无需兼容处理。
   *
   * 为什么需要它：`wifi_status` 只能表达"连上/没连上"，
   * 而**首次上电的用户需要知道的是"还没配"还是"配了连不上"** ——
   * 两者要给的引导完全不同（前者让他去连 SoftAP，后者让他检查密码/信号）。
   * 只靠 `wifi_status=0` 时，S3 **无法区分**，只能笼统显示"未联网"。
   *
   * 取值见 `HSPI_WIFI_ST_*`。这是**首次使用引导**能被驱动起来的前提。 */
  uint8_t wifi_state;    /* HSPI_WIFI_ST_* （0=未配置,1=已配置未连上,2=已联网） */
  uint32_t msg_flag;     /* 云端是否下发了新离线流 */
} hspi_telemetry_packet_t;

/* ══════════════ 配网/联网状态（v0.10.39）══════════════
 * 由 **PICO** 判定（凭据在它的 NVS 里，只有它知道"配没配过"）。
 *
 * | 值 | 含义                     | S3 该给用户的引导 |
 * |----|--------------------------|-------------------|
 * | 0  | **从未配置**（NVS 无 ssid）| "用手机连 `CyberPet-xxxx`，打开 192.168.4.1 填 Wi-Fi 与 API Key" |
 * | 1  | 已配置但**没连上**        | "已配置，正在连接…" / 连不上 ⇒ 检查密码或信号 |
 * | 2  | **已联网**                | 正常进 AI 对话 |
 *
 * ⚠️ 为什么把"配没配过"交给 PICO 判定而不是 S3 猜：
 *    凭据存在 PICO 的 NVS（`cpet_net/ssid`），**S3 没有这份信息的任何副本**
 *    （它连 WiFi 代码都没有，见 `net_proxy.cpp` 与 map 里 `esp_wifi_init`=0 次）。
 *    让 S3 去推断就是制造第二份真源。 */
#define HSPI_WIFI_ST_UNPROVISIONED  0
#define HSPI_WIFI_ST_PROVISIONED    1
#define HSPI_WIFI_ST_ONLINE         2
#pragma pack(pop)

/* ----------------------------------------------------------------------------
 * 变长/JSON 载荷约定 (payload 为 UTF-8 JSON 文本, 双方用 ArduinoJson 解析):
 *   READ_EVENT    -> {"events":[{"type":"key|imu|gnss|net","key":"KEY1", \
 *                     "value":1,"ts":12345}, ...]}
 *   WRITE_NET_REQ -> {"req_id":n,"method":"POST","url":"https://...",
 *                     "headers":{...},"body":"...","timeout_ms":30000}
 *   READ_NET_RESP -> {"req_id":n,"seq":k,"done":1,"status":200,"body":"..."}
 *   PROG_QUERY    -> {"apps":[{"app_id":"...","ver":1,"status":"active",...}]}
 * ------------------------------------------------------------------------- */

/* 🔴 v0.10.39 尺寸守卫：`padding[1]` -> `wifi_state` 是**原地替换**，尺寸必须不变。
 *
 * 📏 **实测值 = 21 B**（`#pragma pack(push,1)` 在 L238，故 1+12+4+4 = 21）。
 * ⚠️ 我先后猜过 32、24，**都被这条断言当场抓住** —— 所以它值得留下：
 *    我原以为"1 字节 padding"意味着总有对齐填充，**pack(1) 下没有**。
 *    这正是"改跨芯片结构"最容易静默出错的点：两芯各按自己的假设解析，**错位且不报错**。
 *
 * ⇒ 谁要改这个结构，编译期就红；改完必须**两芯同时**重新验证。
 */
#if defined(__cplusplus)
static_assert(sizeof(hspi_telemetry_packet_t) == 21,
              "hspi_telemetry_packet_t 尺寸变了：跨芯片协议，改动必须双芯同步");
static_assert(sizeof(hspi_net_resp_chunk_hdr_t) == 12,
              "hspi_net_resp_chunk_hdr_t must be 12 bytes");
static_assert(sizeof(hspi_cmd_header_t) + sizeof(hspi_net_resp_chunk_hdr_t) +
                  HSPI_NET_RESP_CHUNK_MAX_DATA <= HSPI_MTU,
              "READ_NET_RESP_CHUNK exceeds HSPI_MTU");
#else
typedef char hspi_telemetry_size_check[sizeof(hspi_telemetry_packet_t) == 21 ? 1 : -1];
typedef char hspi_net_resp_chunk_hdr_size_check[sizeof(hspi_net_resp_chunk_hdr_t) == 12 ? 1 : -1];
typedef char hspi_net_resp_chunk_mtu_check[
    (sizeof(hspi_cmd_header_t) + sizeof(hspi_net_resp_chunk_hdr_t) +
     HSPI_NET_RESP_CHUNK_MAX_DATA <= HSPI_MTU) ? 1 : -1];
#endif

#ifdef __cplusplus
}
#endif

#endif /* HSPI_PROTOCOL_H */
