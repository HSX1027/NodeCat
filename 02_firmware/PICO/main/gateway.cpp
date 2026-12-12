/**
 * @file gateway.cpp
 * @brief PICO 网关业务层实现 (v1 骨架, 硬件到位后逐项验证)。
 *
 * 传感器: SHT40 真实读取; DPS310/QMI8658A/QMC5883L 探测+占位(寄存器代码待硬件验证)。
 * 按键: 4 独立 GPIO 低有效, 去抖后入事件环。
 * WS2812: MIG(ML-0266) 起**真实驱动**（RMT）—— 编码部分有宿主机用例，
 *         RMT 发送本身仍需真机（见 ws2812_rmt.h 的边界说明）。
 * A2DP:   仍为占位，音频下行另走 a2dp_source.cpp。
 */
#include "gateway.h"
#include "cpet_version.h"       /* 版本单一真源（提档 v0.1.0 引入） */
#include "cpet_hw_compat.h"
#include "cpet_pins.h"
#include "hspi_protocol.h"
#include "cpet_compat.h"
#include "ws2812_rmt.h"         /* MIG(ML-0266): AI 的 led_* 动作真正落到灯上 */
#include <ArduinoJson.h>
#include "cpet_compat.h"
#include "cpet_net_compat.h"
#include "pico_net.h"          /* 🔴 真实网络栈：esp_wifi + esp_http_client */
#include "pico_prov.h"         /* MIG(ML-0170): 首次配网门户（SoftAP + 配置页） */
#include "pico_asr.h"          /* 实时流式 WSS 语音识别客户端 */
#include "esp_random.h"        /* v0.12.0: PICO 侧射频硬件真随机数 (HSPI_CMD_READ_RANDOM) */
#include "driver/gpio.h"       /* S3_WAKE 开漏控制 (防止异步上下电灌电流) */
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <math.h>
#include <string.h>
#include "gnss_parse.h"
#include <esp_timer.h>
#include "a2dp_source.h"
#include "hid_device.h"
#include "sensors.h"
#include "esp_heap_caps.h"

/* 凭据由 pico_net.c 统一从 NVS(cpet_net) 管理；出厂默认自动连接默认开放网络 Campus-Open */

/* GNSS (ATGM336H, 9600bps, UART2) */
static HardwareSerial GnssSerial(2);
static gnss_fix_t g_fix = {0, 0, 0, 0, 0};
static gnss_fix_t g_gnss_last_valid = {0, 0, 0, 0, 0};
static int64_t g_gnss_last_valid_us = 0; /* esp_timer_get_time() 最近一次有效定位时间 */
static bool g_gnss_valid_ever = false;
static portMUX_TYPE g_gnss_mux = portMUX_INITIALIZER_UNLOCKED;
static char g_nmea[128];
static int g_nmea_len = 0;
static uint32_t g_gnss_uart_bytes = 0;
static bool     g_gnss_raw_nz     = false;
static uint16_t g_gnss_nmea_lines = 0;
static uint8_t  g_gnss_gga_lines  = 0;
static char     g_gnss_sample[73] = {0};

/* ---------------- 共享状态 (mutex 保护跨核) ---------------- */
static SemaphoreHandle_t g_mux = nullptr;

static hspi_telemetry_packet_t g_telemetry;
static uint8_t g_sensor_ok = 0;   /* bit0=SHT40 */
static bool g_dps_ok = false;

/* 事件环: 固定 32 条 × 80B JSON 字符串 */
#define EV_RING 32
#define EV_LEN 80
static char g_ev[EV_RING][EV_LEN];
static volatile int g_ev_head = 0;
static volatile int g_ev_count = 0;

/* 网络代理: 单条待处理请求 + 单条待回传响应 */
static char* g_net_req_buf = nullptr;
static size_t g_net_req_len = 0;
static volatile bool g_net_pending = false;
static char* g_net_resp = nullptr;
static size_t g_net_resp_len = 0;
static volatile bool g_net_resp_ready = false;
static SemaphoreHandle_t g_net_mux = nullptr; /* 保护 g_net_req_buf/g_net_resp 跨核访问 */

static bool ensure_net_resp_buf(void) {
  if (g_net_resp) return true;
  g_net_resp = (char*)heap_caps_malloc(HSPI_NET_RESP_MAX_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!g_net_resp) {
    g_net_resp = (char*)heap_caps_malloc(HSPI_NET_RESP_MAX_BYTES, MALLOC_CAP_8BIT);
  }
  if (g_net_resp) {
    g_net_resp[0] = '\0';
    g_net_resp_len = 0;
    return true;
  }
  return false;
}

/* 配置下发 & WiFi 扫描异步队列（避免在 task_hspi_slave 内阻塞 NVS 写或 2s WiFi 扫描） */
static char g_cfg_ssid[64];
static char g_cfg_pass[64];
static int8_t g_cfg_prio = -1;
static char g_cfg_wifi_del[64];
static char g_cfg_apikey[256];
static char g_cfg_asrkey[256];
static char g_nvs_apikey[256];
static char g_nvs_asrkey[256];
static bool g_nvs_creds_loaded = false;
static bool g_cfg_has_ssid = false;
static bool g_cfg_has_wifi_del = false;
static bool g_cfg_wifi_auto = false;
static bool g_cfg_has_apikey = false;
static bool g_cfg_has_asrkey = false;
static int8_t g_cfg_prov_cmd = -1;
static bool g_cfg_restore_default = false;
static SemaphoreHandle_t g_cfg_mux = nullptr;
static volatile bool g_scan_start_req = false;

static TaskHandle_t s_loop_task = nullptr;
static TaskHandle_t s_net_task  = nullptr;

void gateway_set_loop_task(TaskHandle_t task) {
  s_loop_task = task;
}

void gateway_wake_loop(void) {
  if (s_loop_task) {
    xTaskNotifyGive(s_loop_task);
  }
}

static void gateway_kick_net_task(void) {
  pico_net_notify_net_task();
  if (s_net_task) {
    xTaskNotifyGive(s_net_task);
  }
}

/* 传感器驱动实例（DPS310 气压 / QMI8658A 六轴 / QMC5883P 地磁）
 * ⚠️ v27 → v29：地磁器件型号为 **QMC5883P**（原 `Qmc5883l` 类已更名为 `Qmc5883p`，
 *    模式寄存器修正为 `0x0A`，见 sensors.h 头部说明） */
static Dps310 g_dps;
static Qmi8658a g_qmi;
static Qmc5883p g_qmc;

/* 传感器组当前是否处于待机（由 HSPI_CMD_WRITE_POWER 控制）
 * 待机时 sensors_poll 会跳过读取，避免在器件 suspend 状态下取到脏数据 */
static volatile bool g_sensors_standby = false;

/* 按需 20Hz IMU 摇晃检测状态 (默认 false = 1Hz 节能态) */
static volatile bool s_imu_fast_mode = false;
static uint32_t s_shake_latch_until_ms = 0;
static bool     s_shake_latch_active   = false;
static uint32_t s_shake_hit_ms         = 0;
static bool     s_shake_hit_valid      = false;
static uint32_t s_shake_ev_ms          = 0;
static bool     s_shake_ev_valid       = false;

/* S3 心跳/重启检测 + SNTP 对时事件推送状态 */
static volatile bool    s_s3_hb_seen        = false;
static volatile int64_t s_s3_last_hb_us     = 0;
static volatile bool    s_time_push_pending = false;
static volatile bool    s_time_force_push   = false;

static inline void note_s3_heartbeat(void) {
  int64_t now_us = esp_timer_get_time();
  if (!s_s3_hb_seen || (now_us - s_s3_last_hb_us > 5000000LL)) {
    s_time_push_pending = true;
  }
  s_s3_hb_seen = true;
  s_s3_last_hb_us = now_us;
}

/* 事件环前向声明 (sensors_poll / imu_fast_poll / time_sync_poll 推送事件) */
static void ev_push(const char* type, const char* key, int value);
static void ev_push_imu(const char* key, int32_t value, int sh);
static void ev_push_time(int64_t ts);

/* ---------------- 传感器 ---------------- */
static bool sht40_read(float& t, float& rh) {
  Wire.beginTransmission(SHT40_ADDR);
  Wire.write(0xFD);
  if (Wire.endTransmission() != 0) return false;
  delay(10);
  if (Wire.requestFrom((int)SHT40_ADDR, 6) != 6) return false;
  uint8_t b[6];
  for (int i = 0; i < 6; i++) b[i] = Wire.read();
  uint16_t st = ((uint16_t)b[0] << 8) | b[1];
  uint16_t srh = ((uint16_t)b[3] << 8) | b[4];
  t = -45.0f + 175.0f * st / 65535.0f;
  rh = -6.0f + 125.0f * srh / 65535.0f;
  if (rh > 100) rh = 100; if (rh < 0) rh = 0;
  return true;
}

static bool i2c_probe(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

static volatile bool g_dps_wake_sync = false;

static void sensors_poll() {
  /* 🔴 v29：待机时直接跳过 —— 器件已在 suspend，读回的是脏数据；
   *    且跳过可避免 I²C 事务唤醒传感器（省电关键）。
   *    `g_sensors_standby` 由 `hk_write_power`（HSPI_CMD_WRITE_POWER）设置。 */
  if (g_sensors_standby) {
    g_telemetry.magic = 0xBB;
    return;
  }
  float t, rh;
  if (sht40_read(t, rh)) {
    g_telemetry.temperature_C = t;
    g_telemetry.humidity = rh;
    g_sensor_ok |= 1;
  }
  /* DPS310 气压 (系数补偿 -> hPa)；standby->active 唤醒后在主循环再显式同步一次连续模式 */
  if (g_dps_ok) {
    if (g_dps_wake_sync) {
      g_dps_wake_sync = false;
      g_dps.wake();
    }
    float p = g_dps.read_pressure_hpa();
    if (p > 300.0f && p < 1200.0f) {
      g_telemetry.pressure_hPa = p;
    }
  }
  /* QMI8658A 六轴 -> 事件环 (gyro milli-dps / accel milli-g, 完整 int32_t + sh 锁存标志) */
  int32_t acc[3], gyr[3];
  if (g_qmi.read6(acc, gyr)) {
    uint32_t now_ms = millis();
    if (s_shake_latch_active && (int32_t)(s_shake_latch_until_ms - now_ms) <= 0) {
      s_shake_latch_active = false;
    }
    int sh = s_shake_latch_active ? 1 : 0;
    ev_push_imu("gyro_x",  gyr[0], sh);
    ev_push_imu("gyro_y",  gyr[1], sh);
    ev_push_imu("gyro_z",  gyr[2], sh);
    ev_push_imu("accel_x", acc[0], sh);
    ev_push_imu("accel_y", acc[1], sh);
    ev_push_imu("accel_z", acc[2], sh);
  }
  g_telemetry.magic = 0xBB;
  /* 🔴 v0.10.3 修：这两个字段此前**恒为 0**，而它们的信息**就在手边**。
   *
   * 协议里写得很清楚（见 hspi_protocol.h 的遥测包）：
   *     int8_t wifi_status;  0=断开, 1=连接
   *     int8_t ble_status;   0=空闲, 1=扫描, 2=耳机已连
   * 而这里是 `= 0` 写死，于是**上位机永远看不到联网/耳机状态**。
   *
   * 为什么这是真缺陷而不是"还没做"：查询函数**早就有**
   * （`pico_net_is_connected()` / `a2dp_source_connected()`，
   *  `gateway.cpp` 别处已经在用），只是**没有回填进遥测**。
   * 表现为：设备连不上网时，用户**没有任何地方能看到"未联网"** ——
   * 只有等一次 AI 请求超时几十秒后收到"网络失败"。
   * 这正是本项目记过的"能力存在、实现了、但没人调"的**镜像**：
   * 数据通道在、真相在手边，却发了一个常量出去。
   *
   * ⚠️ `ble_status` 只区分"已连/未连"（0 或 2）。协议里的 `1=扫描` 需要
   *    PICO 侧暴露"正在扫描"的状态，而 `a2dp_source.h` 目前**没有**这个查询，
   *    ⇒ **不编一个**：宁可只报能证实的两种状态，也不报一个猜测的枚举值。
   *    这一条如实记账（见版本记录）。 */
  g_telemetry.wifi_status = pico_net_is_connected() ? 1 : 0;
  g_telemetry.ble_status  = a2dp_source_connected() ? 2 : (a2dp_source_scanning() ? 1 : 0);

  /* ── v0.10.39：首次使用引导所需的**三态** ──────────────────────────────
   *
   * 🔴 为什么 `wifi_status` 不够：它只有"连上/没连上"。
   *    而首次上电的用户需要区分两件**引导方式完全不同**的事：
   *      · **还没配** ⇒ 让他用手机连 SoftAP `CyberPet-xxxx` 去填；
   *      · **配了但没连上** ⇒ 让他检查密码/信号，别再叫他去配一遍。
   *    只报 `wifi_status=0` 时，S3 **无法区分**，只能笼统说"未联网"。
   *
   * ⚠️ 判定依据是 **PICO 自己的 NVS**（`cpet_net/ssid`），也就是**唯一知道
   *    "配没配过"的那一方** —— S3 连 WiFi 代码都没有，让它猜就是造第二份真源。
   *    所以这一位由 PICO 填，S3 只负责显示。 */
  if (pico_net_is_connected()) {
    g_telemetry.wifi_state = HSPI_WIFI_ST_ONLINE;
  } else if (pico_net_has_credentials()) {
    g_telemetry.wifi_state = HSPI_WIFI_ST_PROVISIONED;
  } else {
    g_telemetry.wifi_state = HSPI_WIFI_ST_UNPROVISIONED;
  }
}

/* ---------------- 事件环 ---------------- */
static void ev_push(const char* type, const char* key, int value) {
  if (!g_mux) return;
  if (g_ev_count >= EV_RING) return;  /* 满则丢弃(最老优先于最新? 此处丢弃新事件, 保持简单) */
  xSemaphoreTake(g_mux, portMAX_DELAY);
  if (g_ev_count < EV_RING) {
    int idx = (g_ev_head + g_ev_count) % EV_RING;
    snprintf(g_ev[idx], EV_LEN, "{\"type\":\"%s\",\"key\":\"%s\",\"value\":%d}",
             type, key, value);
    g_ev_count++;
  }
  xSemaphoreGive(g_mux);
}

static void ev_push_time(int64_t ts) {
  if (!g_mux) return;
  if (g_ev_count >= EV_RING) return;
  xSemaphoreTake(g_mux, portMAX_DELAY);
  if (g_ev_count < EV_RING) {
    int idx = (g_ev_head + g_ev_count) % EV_RING;
    snprintf(g_ev[idx], EV_LEN,
             "{\"type\":\"time\",\"key\":\"ts\",\"value\":%lld,\"ts\":%lld}",
             (long long)ts, (long long)ts);
    g_ev_count++;
  }
  xSemaphoreGive(g_mux);
}

static void time_sync_poll(uint32_t now_ms) {
  static bool s_time_synced_once = false;
  static uint32_t s_last_push_ms = 0;
  int64_t ts = 0;
  if (!pico_net_time_valid(&ts)) return;

  bool due = false;
  if (s_time_force_push) {
    s_time_force_push = false;
    due = true;
  } else if (!s_time_synced_once) {
    due = true;
  } else if (s_time_push_pending && (now_ms - s_last_push_ms >= 3000u)) {
    due = true;
  } else if (now_ms - s_last_push_ms >= 300000u) {
    due = true;
  }
  s_time_push_pending = false;
  if (!due) return;

  s_time_synced_once = true;
  s_last_push_ms = now_ms;
  ev_push_time(ts);
  Serial.printf("[TIME] SNTP synced & pushed ts=%lld\n", (long long)ts);
}

static void ev_push_imu(const char* key, int32_t value, int sh) {
  if (!g_mux) return;
  if (g_ev_count >= EV_RING) return;
  xSemaphoreTake(g_mux, portMAX_DELAY);
  if (g_ev_count < EV_RING) {
    int idx = (g_ev_head + g_ev_count) % EV_RING;
    snprintf(g_ev[idx], EV_LEN,
             "{\"type\":\"imu\",\"key\":\"%s\",\"value\":%ld,\"sh\":%d}",
             key, (long)value, sh);
    g_ev_count++;
  }
  xSemaphoreGive(g_mux);
}

/* 仅在 s_imu_fast_mode == true 时以 20Hz (50ms) 执行：读 12B QMI8658A 并做摇晃边沿检测 */
static void imu_fast_poll(uint32_t now_ms) {
  if (g_sensors_standby) return;
  int32_t acc[3], gyr[3];
  if (!g_qmi.read6(acc, gyr)) return;
  if (s_shake_latch_active && (int32_t)(s_shake_latch_until_ms - now_ms) <= 0) {
    s_shake_latch_active = false;
  }
  double acc_mag = sqrt((double)acc[0] * acc[0] + (double)acc[1] * acc[1] + (double)acc[2] * acc[2]);
  double gyr_mag = sqrt((double)gyr[0] * gyr[0] + (double)gyr[1] * gyr[1] + (double)gyr[2] * gyr[2]);
  bool hit = (fabs(acc_mag - 1000.0) > 550.0) || (gyr_mag > 180000.0);
  if (hit) {
    if (s_shake_hit_valid && (now_ms - s_shake_hit_ms <= 250u)) {
      bool was_latched = s_shake_latch_active;
      s_shake_latch_until_ms = now_ms + 1200u;
      s_shake_latch_active = true;
      if (!was_latched && (!s_shake_ev_valid || (now_ms - s_shake_ev_ms >= 200u))) {
        s_shake_ev_ms = now_ms;
        s_shake_ev_valid = true;
        ev_push_imu("gyro_x",  gyr[0], 1);
        ev_push_imu("gyro_y",  gyr[1], 1);
        ev_push_imu("gyro_z",  gyr[2], 1);
        ev_push_imu("accel_x", acc[0], 1);
        ev_push_imu("accel_y", acc[1], 1);
        ev_push_imu("accel_z", acc[2], 1);
      }
    }
    s_shake_hit_ms = now_ms;
    s_shake_hit_valid = true;
  }
}

/* ---------------- 按键 ----------------
 * v26 起 4 键已移到 S3 侧 TCA9534（U17 P7=KEY1，U15 P0/P1/P2=KEY2/3/4）。
 * PICO 不再直读按键：键值由 S3 经 I2C 读取后，通过 HSPI WRITE_IO/READ_EVENT 下行。
 * 这里保留事件推送通道，供 S3 转发按键事件使用。 */

/* ---------------- WS2812 灯效（MIG(ML-0266)：真实驱动） ----------------
 *
 * 此前这里是 `Serial.printf("[IO] do=%s")` + TODO —— 也就是说
 * **AI 生成的 led_set / led_flash / led_pulse 全部停在日志里**，
 * 一条都没到硬件上。而 `SYSTEM_RULE` 提示词里"提到按键+灯 -> led_flash"
 * 是**首选示例**，等于最常见的那条需求从来没真正生效过。
 *
 * 灯效的"闪烁"不用阻塞实现：本函数每条指令被调用一次，把状态记进
 * s_led_state，由 gateway_poll() 按周期推进相位。否则 `led_flash(count=3)`
 * 会在这里阻塞几十到几百毫秒，而 gateway_poll 跑在 HSPI/网络同一条任务上。
 */
struct LedState {
  bool     active = false;
  bool     pulse = false;      /* true = 单次常亮脉冲；false = 闪烁 */
  bool     on = false;         /* 当前相位是否点亮 */
  uint32_t rgb = 0;
  uint16_t count = 0;          /* 剩余闪烁次数 */
  uint16_t period_ms = 150;    /* 半周期 */
  uint32_t next_ms = 0;        /* 下次翻转/到期的时刻 */
};
static LedState s_led;

static void led_apply(bool on) {
  if (!ws2812_ready()) return;
  ws2812_set_all(on ? s_led.rgb : 0);
  ws2812_show();
}

/* 统一入口：把 JSON 里的颜色/次数/时长变成灯状态机的一次设置。 */
static void led_command(const char* kind, uint32_t rgb, uint16_t count, uint16_t period_ms) {
  if (!ws2812_ready()) {
    /* 灯不可用不应让网关出错：如实记一条，继续处理后面的指令。 */
    Serial.printf("[IO] led %s 忽略（WS2812 未就绪）\n", kind);
    return;
  }
  const uint32_t now = (uint32_t)millis();
  if (strcmp(kind, "led_set") == 0) {
    s_led.active = false;        /* 常亮：取消进行中的闪烁/脉冲 */
    s_led.pulse = false;
    s_led.on = true;
    s_led.rgb = rgb;
    led_apply(true);
    Serial.printf("[IO] led_set rgb=%06lX\n", (unsigned long)rgb);
    return;
  }
  if (strcmp(kind, "led_pulse") == 0) {
    s_led.active = true;
    s_led.pulse = true;
    s_led.on = true;
    s_led.rgb = rgb;
    const uint32_t dur = period_ms ? period_ms : 200;
    s_led.next_ms = now + dur;      /* 亮满 dur 后熄灭 */
    led_apply(true);
    Serial.printf("[IO] led_pulse rgb=%06lX %ums\n", (unsigned long)rgb, (unsigned)dur);
    return;
  }
  /* led_flash：亮-灭交替 count 次 */
  s_led.active = true;
  s_led.pulse = false;
  s_led.rgb = rgb;
  s_led.count = (count == 0) ? 1 : count;
  s_led.period_ms = (period_ms == 0) ? 150 : period_ms;
  s_led.on = true;
  s_led.next_ms = now + s_led.period_ms;
  led_apply(true);
  Serial.printf("[IO] led_flash rgb=%06lX count=%u period=%ums\n",
                (unsigned long)rgb, (unsigned)s_led.count, (unsigned)s_led.period_ms);
}

/* 由 gateway_loop() 周期调用：推进灯效相位（**非阻塞**）。
 *
 * 为什么不在这里阻塞做闪烁：本函数与 HSPI 响应、网络代理在**同一条任务**上。
 * `led_flash(count=3, period=150)` 若用 delay 实现，会阻塞 ~900ms ——
 * 期间 S3 的 HSPI 事务、传感器轮询、网络代理全部停摆。
 * 所以灯效做成状态机：每条 IO 指令只**设置**状态，相位由本函数按时间推进。 */
static void led_poll(uint32_t now_ms) {
  if (!s_led.active || !ws2812_ready()) return;

  if (s_led.pulse) {
    /* 脉冲：亮满 duration 后熄灭。用 deadline 而不是递减计数，
     * 这样不依赖本函数的调用频率（loop 周期可能因网络阻塞而抖动）。 */
    if (s_led.on && (int32_t)(now_ms - s_led.next_ms) >= 0) {
      s_led.on = false;
      s_led.active = false;
      led_apply(false);
    }
    return;
  }

  /* 闪烁：到点翻转相位。 */
  if ((int32_t)(now_ms - s_led.next_ms) < 0) return;
  s_led.next_ms = now_ms + s_led.period_ms;
  s_led.on = !s_led.on;
  led_apply(s_led.on);

  /* 一次"亮->灭"算一次闪烁；计数归零就收工并熄灭。 */
  if (!s_led.on) {
    if (s_led.count > 0) {
      if (--s_led.count == 0) {
        s_led.active = false;
        led_apply(false);
      }
    }
  }
}

static void exec_write_io(const uint8_t* payload, size_t len) {
  JsonDocument d;
  if (deserializeJson(d, (const char*)payload, len)) return;
  const char* do_ = d["do"] | "";

  if (!d["time_req"].isNull()) {
    bool req = d["time_req"].is<bool>() ? d["time_req"].as<bool>()
                                         : ((d["time_req"] | 0) != 0);
    if (req) {
      int64_t ts = 0;
      if (pico_net_time_valid(&ts)) {
        s_time_force_push = true;
        gateway_wake_loop();
      }
    }
    if (do_[0] == '\0' || strcmp(do_, "time_req") == 0) return;
  }

  if (!d["imu_fast"].isNull()) {
    bool fast = d["imu_fast"].is<bool>() ? d["imu_fast"].as<bool>()
                                         : ((d["imu_fast"] | 0) != 0);
    s_imu_fast_mode = fast;
    Serial.printf("[IMU] fast_mode=%d (20Hz/1Hz)\n", fast ? 1 : 0);
    if (fast) gateway_wake_loop();
    if (do_[0] == '\0' || strcmp(do_, "imu_fast") == 0) return;
  }

  /* ---- 灯效：真正驱动硬件（MIG(ML-0266)）---- */
  if (strcmp(do_, "led_set") == 0) {
    led_command("led_set", (uint32_t)(d["rgb"] | 0u), 1, 0);
    return;
  }
  if (strcmp(do_, "led_flash") == 0) {
    led_command("led_flash", (uint32_t)(d["rgb"] | 0u),
                (uint16_t)(d["count"] | 3), (uint16_t)(d["period_ms"] | 150));
    return;
  }
  if (strcmp(do_, "led_pulse") == 0) {
    led_command("led_pulse", (uint32_t)(d["rgb"] | 0u),
                1, (uint16_t)(d["duration_ms"] | 200));
    return;
  }

  if (strcmp(do_, "usb_host_mode") == 0) {
    bool on = d["on"] | false;
    digitalWrite(USB_HOST_MODE_PIN, on ? HIGH : LOW);
    Serial.printf("[IO] usb_host_mode on=%d\n", on ? 1 : 0);
    return;
  }

  /* 其余动作（a2dp_* / mp3_*）仍走各自通道；未知动作如实记录。 */
  Serial.printf("[IO] do=%s（未在此处处理）\n", do_);
}

/* HSPI WRITE_IO 无阻塞队列：task_hspi_slave 仅入队并立即回响应，
 * 将 ArduinoJson + WS2812 RMT + Serial.printf 移出 500us HSPI 窗口。 */
#define IO_Q_CAP      8
#define IO_Q_ITEM_MAX 256
static portMUX_TYPE s_io_mux = portMUX_INITIALIZER_UNLOCKED;
static uint8_t      s_io_q_buf[IO_Q_CAP][IO_Q_ITEM_MAX];
static uint16_t     s_io_q_len[IO_Q_CAP];
static volatile int s_io_q_head  = 0;
static volatile int s_io_q_tail  = 0;
static volatile int s_io_q_count = 0;

static void write_io(const uint8_t* payload, size_t len) {
  if (!payload || len == 0) return;
  if (len > IO_Q_ITEM_MAX) len = IO_Q_ITEM_MAX;
  bool queued = false;
  portENTER_CRITICAL(&s_io_mux);
  if (s_io_q_count < IO_Q_CAP) {
    memcpy(s_io_q_buf[s_io_q_tail], payload, len);
    s_io_q_len[s_io_q_tail] = (uint16_t)len;
    s_io_q_tail = (s_io_q_tail + 1) % IO_Q_CAP;
    s_io_q_count++;
    queued = true;
  }
  portEXIT_CRITICAL(&s_io_mux);
  if (queued) gateway_wake_loop();
}

static void io_poll() {
  for (;;) {
    uint8_t item[IO_Q_ITEM_MAX];
    uint16_t item_len = 0;
    portENTER_CRITICAL(&s_io_mux);
    if (s_io_q_count > 0) {
      item_len = s_io_q_len[s_io_q_head];
      if (item_len > IO_Q_ITEM_MAX) item_len = IO_Q_ITEM_MAX;
      memcpy(item, s_io_q_buf[s_io_q_head], item_len);
      s_io_q_head = (s_io_q_head + 1) % IO_Q_CAP;
      s_io_q_count--;
    }
    portEXIT_CRITICAL(&s_io_mux);
    if (item_len == 0) break;
    exec_write_io(item, item_len);
  }
}

/* ---------------- 网络代理 (HTTPS 经 WiFi) ---------------- */
static void net_respond_error(int req_id, const char* msg) {
  char tmp[512];
  JsonDocument out;
  out["req_id"] = req_id;
  out["status"] = 0;
  out["error"] = msg;
  size_t n = serializeJson(out, tmp, sizeof(tmp));
  bool ok = false;
  if (g_net_mux) xSemaphoreTake(g_net_mux, portMAX_DELAY);
  if (ensure_net_resp_buf()) {
    size_t cp = n < (HSPI_NET_RESP_MAX_BYTES - 1) ? n : (HSPI_NET_RESP_MAX_BYTES - 1);
    memcpy(g_net_resp, tmp, cp);
    g_net_resp[cp] = 0;
    g_net_resp_len = cp;
    g_net_resp_ready = true;
    ok = true;
  }
  if (g_net_mux) xSemaphoreGive(g_net_mux);
  if (ok) digitalWrite(INT_TX_PIN, HIGH);
}

static char*    s_net_rx_buf    = nullptr;
static uint32_t s_net_rx_total  = 0;
static uint32_t s_net_rx_acc    = 0;
static uint16_t s_net_rx_expect = 0;
static bool     s_net_rx_done_valid = false;
static uint16_t s_net_rx_done_seq   = 0;
static uint32_t s_net_rx_done_total = 0;

static void net_rx_reset() {
  if (s_net_rx_buf) {
    free(s_net_rx_buf);
    s_net_rx_buf = nullptr;
  }
  s_net_rx_total  = 0;
  s_net_rx_acc    = 0;
  s_net_rx_expect = 0;
}

static void submit_net_req_owned(char* buf, size_t len) {
  if (!buf) return;
  if (g_net_mux) xSemaphoreTake(g_net_mux, portMAX_DELAY);
  if (g_net_req_buf) {
    free(g_net_req_buf);
    g_net_req_buf = nullptr;
  }
  g_net_req_buf = buf;
  g_net_req_len = len;
  g_net_pending = true;
  g_net_resp_ready = false;
  g_net_resp_len = 0;
  if (g_net_resp) g_net_resp[0] = '\0';
  if (g_net_mux) xSemaphoreGive(g_net_mux);
  digitalWrite(INT_TX_PIN, LOW);
  gateway_kick_net_task();
}

static void write_net_req(const uint8_t* payload, size_t len) {
  if (!payload || len == 0 || len > HSPI_NET_REQ_MAX_BYTES) return;
  s_net_rx_done_valid = false;
  char* buf = (char*)heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!buf) buf = (char*)malloc(len + 1);
  if (!buf) {
    Serial.printf("[NET] write_net_req malloc(%u) 失败\n", (unsigned)(len + 1));
    return;
  }
  memcpy(buf, payload, len);
  buf[len] = 0;
  submit_net_req_owned(buf, len);
}

static uint8_t write_net_req_chunk(const uint8_t* payload, size_t len) {
  if (!payload || len < sizeof(hspi_net_chunk_hdr_t)) {
    net_rx_reset();
    return HSPI_ACK_INVALID;
  }
  hspi_net_chunk_hdr_t ch;
  memcpy(&ch, payload, sizeof(ch));
  const uint8_t* data = payload + sizeof(ch);
  const size_t dlen = len - sizeof(ch);

  if (ch.flags & HSPI_NET_CHUNK_FIRST) {
    s_net_rx_done_valid = false;
    net_rx_reset();
    if (ch.seq != 0 || ch.total_len == 0 || ch.total_len > HSPI_NET_REQ_MAX_BYTES) {
      return HSPI_ACK_INVALID;
    }
    s_net_rx_buf = (char*)heap_caps_malloc((size_t)ch.total_len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_net_rx_buf) s_net_rx_buf = (char*)malloc((size_t)ch.total_len + 1);
    if (!s_net_rx_buf) {
      Serial.printf("[NET] chunk malloc(%u) 失败 (free=%u)\n",
                    (unsigned)(ch.total_len + 1), (unsigned)esp_get_free_heap_size());
      return HSPI_ACK_BUSY;
    }
    s_net_rx_total  = ch.total_len;
    s_net_rx_acc    = 0;
    s_net_rx_expect = 0;
  } else {
    /* 幂等处理：若 S3 未收到上一片的 ACK 而重传，直接回 OK，绝不复位或丢片 */
    if (s_net_rx_buf && (uint32_t)ch.seq + 1u == s_net_rx_expect &&
        ch.total_len == s_net_rx_total) {
      return HSPI_ACK_OK;
    }
    if (!s_net_rx_buf && (ch.flags & HSPI_NET_CHUNK_LAST) && s_net_rx_done_valid &&
        ch.seq == s_net_rx_done_seq && ch.total_len == s_net_rx_done_total) {
      return HSPI_ACK_OK;
    }
  }

  if (!s_net_rx_buf || ch.seq != s_net_rx_expect || ch.total_len != s_net_rx_total ||
      s_net_rx_acc + dlen > s_net_rx_total) {
    net_rx_reset();
    return HSPI_ACK_INVALID;
  }

  if (dlen > 0) {
    memcpy(s_net_rx_buf + s_net_rx_acc, data, dlen);
    s_net_rx_acc += (uint32_t)dlen;
  }
  s_net_rx_expect++;

  if (ch.flags & HSPI_NET_CHUNK_LAST) {
    if (s_net_rx_acc != s_net_rx_total) {
      net_rx_reset();
      return HSPI_ACK_INVALID;
    }
    char* completed = s_net_rx_buf;
    size_t completed_len = (size_t)s_net_rx_total;
    completed[completed_len] = 0;
    s_net_rx_done_valid = true;
    s_net_rx_done_seq   = ch.seq;
    s_net_rx_done_total = s_net_rx_total;
    s_net_rx_buf    = nullptr;
    s_net_rx_total  = 0;
    s_net_rx_acc    = 0;
    s_net_rx_expect = 0;
    submit_net_req_owned(completed, completed_len);
  }
  return HSPI_ACK_OK;
}

static void net_poll() {
  if (pico_asr_is_busy()) return;   /* 协调 TLS 内存：ASR WSS 期间暂缓 HTTP 请求 */
  char* req_copy = nullptr;
  if (g_net_mux) xSemaphoreTake(g_net_mux, portMAX_DELAY);
  if (g_net_pending && g_net_req_buf != nullptr) {
    req_copy      = g_net_req_buf;
    g_net_req_buf = nullptr;
    g_net_req_len = 0;
    g_net_pending = false;
  }
  if (g_net_mux) xSemaphoreGive(g_net_mux);
  if (!req_copy) return;

  /* 零拷贝提取：解析出元信息后将 body 原地左移并用 realloc 缩容，
   * 同时立刻释放 JsonDocument 内存池，避免 TLS 握手期间双份大缓冲占满内存。 */
  char method[16] = "POST";
  char url[384] = {0};
  char hdrs_json[768] = {0};
  int req_id = 0;
  int timeout = 45000;
  size_t body_len = 0;
  bool parse_ok = false;

  {
    JsonDocument d;
    if (deserializeJson(d, req_copy) == DeserializationError::Ok) {
      parse_ok = true;
      snprintf(method, sizeof(method), "%s", d["method"] | "POST");
      snprintf(url, sizeof(url), "%s", d["url"] | "");
      req_id = d["req_id"] | 0;
      timeout = d["timeout_ms"] | 45000;
      if (strstr(url, "api.deepseek.com") != nullptr && timeout < 45000) {
        timeout = 45000;
      }
      if (d["headers"].is<JsonObjectConst>()) {
        serializeJson(d["headers"], hdrs_json, sizeof(hdrs_json));
      }
      const char* body = d["body"] | "";
      body_len = strlen(body);
      if (body_len > 0) {
        memmove(req_copy, body, body_len + 1);
      } else {
        req_copy[0] = '\0';
      }
    }
  }

  if (!parse_ok) {
    free(req_copy);
    net_respond_error(0, "req JSON 非法");
    return;
  }

  if (!pico_net_is_connected()) {
    if (!pico_net_has_credentials()) {
      free(req_copy);
      net_respond_error(req_id, "wifi 未配置");
      return;
    }
    pico_net_ps_acquire(PICO_NET_PS_HTTPS);
    pico_net_connect();
    bool got_ip = pico_net_wait_connected(4500);
    pico_net_ps_release(PICO_NET_PS_HTTPS);
    if (!got_ip) {
      free(req_copy);
      net_respond_error(req_id, pico_net_last_error());
      return;
    }
  }

  if (body_len > 0) {
    char* shrunk = (char*)heap_caps_realloc(req_copy, body_len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!shrunk) shrunk = (char*)realloc(req_copy, body_len + 1);
    if (shrunk) req_copy = shrunk;
  } else {
    free(req_copy);
    req_copy = nullptr;
  }

  const size_t resp_cap = HSPI_NET_RESP_MAX_BYTES;
  char* respbuf = (char*)heap_caps_malloc(resp_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!respbuf) {
    respbuf = (char*)heap_caps_malloc(resp_cap, MALLOC_CAP_8BIT);
  }
  if (!respbuf) {
    if (req_copy) free(req_copy);
    net_respond_error(req_id, "响应缓冲分配失败");
    return;
  }
  respbuf[0] = '\0';
  size_t rn = 0;
  int code = pico_net_https_request(method, url,
                                    hdrs_json[0] ? hdrs_json : nullptr,
                                    req_copy ? req_copy : "",
                                    respbuf, resp_cap, &rn, timeout);
  if (req_copy) {
    free(req_copy);
    req_copy = nullptr;
  }
  if (code <= 0) {
    free(respbuf);
    net_respond_error(req_id, pico_net_last_error());
    return;
  }

  const size_t max_hspi = HSPI_MTU - sizeof(hspi_cmd_header_t);
  const size_t max_resp = HSPI_NET_RESP_MAX_BYTES - 1;
  bool resp_ok = false;
  {
    JsonDocument out;
    out["req_id"] = req_id;
    out["status"] = code;
    out["body"]   = respbuf;      /* 已 NUL 结尾 */
    if (measureJson(out) > max_resp && code != 200 && rn > 512) {
      respbuf[512] = '\0';
      out["body"] = respbuf;
    }
    if (g_net_mux) xSemaphoreTake(g_net_mux, portMAX_DELAY);
    if (ensure_net_resp_buf()) {
      size_t rn_json = serializeJson(out, g_net_resp, HSPI_NET_RESP_MAX_BYTES);
      if (rn_json >= HSPI_NET_RESP_MAX_BYTES) rn_json = HSPI_NET_RESP_MAX_BYTES - 1;
      g_net_resp[rn_json] = 0;
      g_net_resp_len = rn_json;
      if (rn_json >= max_resp) {
        Serial.printf("[NET] ⚠️ 响应 JSON (%u B) 达缓存上限 (%u B)\n",
                      (unsigned)rn_json, (unsigned)max_resp);
      } else if (rn_json > max_hspi) {
        Serial.printf("[NET] 响应 JSON 已缓存 (%u B, 分片拉取)\n",
                      (unsigned)rn_json);
      }
      g_net_resp_ready = true;
      resp_ok = true;
    }
    if (g_net_mux) xSemaphoreGive(g_net_mux);
  }
  free(respbuf);
  if (resp_ok) digitalWrite(INT_TX_PIN, HIGH);  /* 通知主脑有响应 */
}

/* ---------------- hooks 实现 ---------------- */

/* ── 媒体下载流（MIG(ML-0142)）───────────────────────────────────────────
 * S3 是节奏控制方：begin → 反复 read → (EOF|abort)。
 * 这里只做参数解析与状态码包装；真正的 HTTP 流在 pico_net.c。 */
static uint16_t g_dl_seq = 0;
static int      g_dl_http = 0;

static void hk_write_dl_begin(const uint8_t* payload, size_t len,
                              uint8_t* data_out, size_t* data_len) {
  if (data_len) *data_len = 0;
  if (!payload || len == 0) {
    if (data_out && data_len) {
      const char* msg = "{\"err\":\"空载荷\"}";
      memcpy(data_out, msg, strlen(msg));
      *data_len = strlen(msg);
    }
    return;
  }

  JsonDocument d;
  if (deserializeJson(d, payload, len)) {
    const char* msg = "{\"err\":\"JSON 非法\"}";
    if (data_out && data_len) { memcpy(data_out, msg, strlen(msg)); *data_len = strlen(msg); }
    return;
  }
  const char* url    = d["url"] | "";
  const char* type   = d["type"] | "?";
  uint32_t expect    = d["expect"] | 0;
  int timeout        = d["timeout_ms"] | 30000;
  /* A2DP 播放期间钳位下载单次读超时，防止长时间阻塞 HSPI 音频帧 */
  if (a2dp_source_streaming() && timeout > 5000) timeout = 5000;

  g_dl_seq  = 0;
  g_dl_http = 0;
  char dl_hdrs_json[256];
  dl_hdrs_json[0] = 0;
  if (d["headers"].is<JsonObjectConst>()) {
    serializeJson(d["headers"], dl_hdrs_json, sizeof(dl_hdrs_json));
  }
  int rc = pico_net_dl_begin_ex(url, dl_hdrs_json[0] ? dl_hdrs_json : nullptr, expect, timeout);
  Serial.printf("[DL] begin type=%s rc=%d url=%s\n", type, rc, url);

  JsonDocument o;
  o["rc"]     = rc;
  o["type"]   = type;
  o["expect"] = expect;
  if (rc != PICO_DL_OK) o["err"] = pico_net_last_error();
  if (data_out && data_len) {
    size_t n = serializeJson(o, data_out, 240);
    *data_len = n;
  }
}

static void hk_read_dl_data(uint32_t want, uint8_t* out, size_t* out_len) {
  if (out_len) *out_len = 0;
  if (!out) return;

  /* 8 字节头：[0..1]seq [2]status [3]http [4..7]total */
  uint32_t got = 0, total = 0;
  int http = 0;
  int st = pico_net_dl_read(out + HSPI_DL_RESP_HDR, want, &got, &total, &http);
  g_dl_http = http;

  out[0] = (uint8_t)(g_dl_seq & 0xFF);
  out[1] = (uint8_t)((g_dl_seq >> 8) & 0xFF);
  out[2] = (uint8_t)st;
  out[3] = (uint8_t)(http & 0xFF);
  out[4] = (uint8_t)(total & 0xFF);
  out[5] = (uint8_t)((total >> 8) & 0xFF);
  out[6] = (uint8_t)((total >> 16) & 0xFF);
  out[7] = (uint8_t)((total >> 24) & 0xFF);

  ++g_dl_seq;
  if (out_len) *out_len = (size_t)HSPI_DL_RESP_HDR + got;

  /* 结束或出错都要释放连接，避免泄漏 */
  if (st == PICO_DL_EOF || (st != PICO_DL_OK && st != PICO_DL_IDLE)) {
    pico_net_dl_abort();
  }
}

static void hk_write_dl_abort(void) {
  pico_net_dl_abort();
  Serial.printf("[DL] abort（S3 请求中止）\n");
}

/* MIG(ML-0171)：凭据拉取（复用 HSPI_CMD_READ_RADAR 0x11，雷达未实现前）。
 * S3 拿不到 key 时无法调用 LLM；用户在配网门户填的 key 存在 PICO 的 NVS，
 * 所以由 S3 按需拉取 —— key 只存在于 PICO NVS，不进任何源码或 S3 固件。 */
static bool gateway_get_asr_key(char* out, size_t cap) {
  if (!out || cap == 0) return false;
  out[0] = '\0';
  bool loaded = false;
  if (g_cfg_mux) xSemaphoreTake(g_cfg_mux, portMAX_DELAY);
  loaded = g_nvs_creds_loaded;
  if (g_cfg_has_asrkey && g_cfg_asrkey[0] != '\0') {
    snprintf(out, cap, "%s", g_cfg_asrkey);
  } else if (loaded && g_nvs_asrkey[0] != '\0') {
    snprintf(out, cap, "%s", g_nvs_asrkey);
  }
  if (g_cfg_mux) xSemaphoreGive(g_cfg_mux);
  if (!loaded && out[0] == '\0') {
    if (pico_prov_get_asr_key(out, cap) != ESP_OK) out[0] = '\0';
  }
  return out[0] != '\0';
}

static void mask_secret_preview(const char* src, char* dst, size_t cap) {
  if (!dst || cap == 0) return;
  dst[0] = '\0';
  if (!src || !src[0]) return;
  size_t n = strlen(src);
  if (n <= 8) {
    snprintf(dst, cap, "****");
  } else {
    snprintf(dst, cap, "%.4s****%.4s", src, src + n - 4);
  }
}

static void json_escape_str(const char* src, char* dst, size_t cap) {
  if (!dst || cap == 0) return;
  size_t di = 0;
  if (!src) {
    dst[0] = '\0';
    return;
  }
  for (size_t si = 0; src[si] != '\0'; ++si) {
    const unsigned char c = (unsigned char)src[si];
    if (c == '"' || c == '\\') {
      if (di + 2 >= cap) break;
      dst[di++] = '\\';
      dst[di++] = (char)c;
    } else if (c < 0x20) {
      if (di + 1 >= cap) break;
      dst[di++] = ' ';
    } else {
      if (di + 1 >= cap) break;
      dst[di++] = (char)c;
    }
  }
  dst[di] = '\0';
}

static void hk_read_creds(uint8_t* out, size_t* out_len) {
  if (out_len) *out_len = 0;
  if (!out || !out_len) return;

  static char key[256];
  static char asr_tmp[256];
  key[0] = '\0';
  asr_tmp[0] = '\0';

  /* Pure RAM read (< 100us): never call NVS Flash API inside task_hspi_slave */
  if (g_cfg_mux) xSemaphoreTake(g_cfg_mux, portMAX_DELAY);
  if (g_cfg_has_apikey && g_cfg_apikey[0] != '\0') {
    snprintf(key, sizeof(key), "%s", g_cfg_apikey);
  } else if (g_nvs_apikey[0] != '\0') {
    snprintf(key, sizeof(key), "%s", g_nvs_apikey);
  }
  if (g_cfg_has_asrkey && g_cfg_asrkey[0] != '\0') {
    snprintf(asr_tmp, sizeof(asr_tmp), "%s", g_cfg_asrkey);
  } else if (g_nvs_asrkey[0] != '\0') {
    snprintf(asr_tmp, sizeof(asr_tmp), "%s", g_nvs_asrkey);
  }
  if (g_cfg_mux) xSemaphoreGive(g_cfg_mux);

  const bool has_key = (key[0] != '\0');
  const bool has_asr = (asr_tmp[0] != '\0');
  static char asr_mask[24];
  asr_mask[0] = '\0';
  if (has_asr) mask_secret_preview(asr_tmp, asr_mask, sizeof(asr_mask));
  memset(asr_tmp, 0, sizeof(asr_tmp));

  static char ssid_esc[96];
  static char mask_esc[32];
  static char key_esc[320];
  json_escape_str(pico_net_current_ssid(), ssid_esc, sizeof(ssid_esc));
  json_escape_str(asr_mask, mask_esc, sizeof(mask_esc));
  json_escape_str(has_key ? key : "", key_esc, sizeof(key_esc));

  int n = snprintf(
      (char*)out, 480,
      "{\"wifi\":%d,\"ssid\":\"%s\",\"wifi_default\":%d,\"prov\":%d,"
      "\"has\":%d,\"has_asr\":%d,\"asr_mask\":\"%s\",\"apikey\":\"%s\"}",
      pico_net_is_connected() ? 1 : 0,
      ssid_esc,
      pico_net_is_default_wifi() ? 1 : 0,
      pico_prov_running() ? 1 : 0,
      has_key ? 1 : 0,
      has_asr ? 1 : 0,
      mask_esc,
      key_esc);
  memset(key, 0, sizeof(key));
  memset(key_esc, 0, sizeof(key_esc));
  if (n < 0) n = 0;
  if (n >= 480) n = 479;
  *out_len = (size_t)n;
}

static void hk_wifi_scan(uint8_t* out, size_t* out_len) {
  if (out_len) *out_len = 0;
  if (!out || !out_len) return;
  if (a2dp_source_streaming() || pico_net_ps_has(PICO_NET_PS_A2DP)) {
    const char* msg = "{\"aps\":[],\"deferred\":\"a2dp_streaming\"}";
    size_t n = strlen(msg);
    memcpy(out, msg, n);
    *out_len = n;
    return;
  }
  if (pico_net_scan_pop_json((char*)out, 1000, out_len)) {
    return;
  }
  g_scan_start_req = true;
  gateway_wake_loop();
  const char* pending_msg = "{\"aps\":[],\"pending\":true}";
  size_t n = strlen(pending_msg);
  memcpy(out, pending_msg, n);
  *out_len = n;
}

static uint8_t hk_write_cfg(const uint8_t* payload, size_t len) {
  if (!payload || len == 0) {
    Serial.println("[GW][CFG] write_cfg 失败: 空载荷");
    return HSPI_ACK_INVALID;
  }
  JsonDocument d;
  if (deserializeJson(d, payload, len) != DeserializationError::Ok) {
    Serial.printf("[GW][CFG] write_cfg 失败: JSON 解析错误 (len=%u)\n", (unsigned)len);
    return HSPI_ACK_INVALID;
  }
  const char* ssid     = d["ssid"] | "";
  const char* pass     = d["pass"] | "";
  const char* wifi_del = d["wifi_del"] | "";
  const bool  wifi_auto = !d["wifi_auto"].isNull() &&
                          (d["wifi_auto"].is<bool>() ? d["wifi_auto"].as<bool>()
                                                     : ((d["wifi_auto"] | 0) != 0));
  int8_t prio = -1;
  if (!d["prio"].isNull()) {
    int pv = d["prio"] | 2;
    if (pv < 0) pv = 0;
    if (pv > 3) pv = 3;
    prio = (int8_t)pv;
  }
  const char* apikey  = d["apikey"] | "";
  const char* asr_key = d["asr_key"] | "";
  const bool has_prov = !d["prov"].isNull();
  const int  prov_val = d["prov"] | -1;
  const bool restore_def = (!d["wifi_default"].isNull() && (d["wifi_default"] | 0) != 0) ||
                           (!d["restore_default"].isNull() && (d["restore_default"] | false));
  if (ssid[0] == '\0' && wifi_del[0] == '\0' && !wifi_auto &&
      apikey[0] == '\0' && asr_key[0] == '\0' && !has_prov && !restore_def) {
    Serial.println("[GW][CFG] write_cfg 失败: 未包含有效字段");
    return HSPI_ACK_INVALID;
  }

  if (g_cfg_mux) xSemaphoreTake(g_cfg_mux, portMAX_DELAY);
  if (restore_def) {
    g_cfg_restore_default = true;
    g_cfg_has_ssid = false;
  } else if (ssid[0] != '\0') {
    snprintf(g_cfg_ssid, sizeof(g_cfg_ssid), "%s", ssid);
    snprintf(g_cfg_pass, sizeof(g_cfg_pass), "%s", pass);
    g_cfg_prio = prio;
    g_cfg_has_ssid = true;
    g_cfg_restore_default = false;
  }
  if (wifi_del[0] != '\0') {
    snprintf(g_cfg_wifi_del, sizeof(g_cfg_wifi_del), "%s", wifi_del);
    g_cfg_has_wifi_del = true;
  }
  if (wifi_auto) {
    g_cfg_wifi_auto = true;
  }
  if (has_prov) {
    g_cfg_prov_cmd = (prov_val != 0) ? 1 : 0;
  }
  if (apikey[0] != '\0') {
    snprintf(g_cfg_apikey, sizeof(g_cfg_apikey), "%s", apikey);
    g_cfg_has_apikey = true;
  }
  if (asr_key[0] != '\0') {
    snprintf(g_cfg_asrkey, sizeof(g_cfg_asrkey), "%s", asr_key);
    g_cfg_has_asrkey = true;
  }
  if (g_cfg_mux) xSemaphoreGive(g_cfg_mux);
  Serial.printf("[GW][CFG] write_cfg 已接收 (ssid=%d prio=%d del=%d auto=%d def=%d prov=%d apikey=%d asr=%d)\n",
                ssid[0] != '\0' ? 1 : 0, (int)prio,
                wifi_del[0] != '\0' ? 1 : 0, wifi_auto ? 1 : 0,
                restore_def ? 1 : 0, has_prov ? prov_val : -1,
                apikey[0] != '\0' ? 1 : 0, asr_key[0] != '\0' ? 1 : 0);
  gateway_wake_loop();
  return HSPI_ACK_OK;
}

static void cfg_poll() {
  char ssid[64] = {0}, pass[64] = {0}, wifi_del[64] = {0}, apikey[256] = {0}, asr_key[256] = {0};
  bool do_ssid = false, do_wifi_del = false, do_wifi_auto = false;
  bool do_apikey = false, do_asrkey = false, do_restore_def = false;
  int8_t prio = -1;
  int8_t prov_cmd = -1;

  if (g_cfg_mux) xSemaphoreTake(g_cfg_mux, portMAX_DELAY);
  if (g_cfg_restore_default) {
    do_restore_def = true;
    g_cfg_restore_default = false;
  }
  if (g_cfg_has_ssid) {
    snprintf(ssid, sizeof(ssid), "%s", g_cfg_ssid);
    snprintf(pass, sizeof(pass), "%s", g_cfg_pass);
    prio = g_cfg_prio;
    do_ssid = true;
    g_cfg_has_ssid = false;
    g_cfg_prio = -1;
  }
  if (g_cfg_has_wifi_del) {
    snprintf(wifi_del, sizeof(wifi_del), "%s", g_cfg_wifi_del);
    do_wifi_del = true;
    g_cfg_has_wifi_del = false;
  }
  if (g_cfg_wifi_auto) {
    do_wifi_auto = true;
    g_cfg_wifi_auto = false;
  }
  if (g_cfg_prov_cmd >= 0) {
    prov_cmd = g_cfg_prov_cmd;
    g_cfg_prov_cmd = -1;
  }
  if (g_cfg_has_apikey) {
    snprintf(apikey, sizeof(apikey), "%s", g_cfg_apikey);
    do_apikey = true;
  }
  if (g_cfg_has_asrkey) {
    snprintf(asr_key, sizeof(asr_key), "%s", g_cfg_asrkey);
    do_asrkey = true;
  }
  if (g_cfg_mux) xSemaphoreGive(g_cfg_mux);

  if (!do_restore_def && !do_ssid && !do_wifi_del && !do_wifi_auto &&
      prov_cmd < 0 && !do_apikey && !do_asrkey) return;

  if (do_wifi_del && wifi_del[0] != '\0') {
    esp_err_t er = pico_net_remove_wifi(wifi_del);
    Serial.printf("[GW][CFG] wifi_del=%s rc=%s\n", wifi_del, esp_err_to_name(er));
  }
  if (do_restore_def) {
    if (pico_prov_running()) pico_prov_stop();
    pico_net_restore_default_wifi();
    Serial.printf("[GW][CFG] 已恢复出厂默认校园网 SSID=%s\n", pico_net_current_ssid());
  } else if (do_ssid && ssid[0] != '\0') {
    if (pico_prov_running()) pico_prov_stop();
    if (prio >= 0) {
      pico_net_set_credentials_prio(ssid, pass, (uint8_t)prio);
    } else {
      pico_net_set_credentials(ssid, pass);
    }
  } else if (do_wifi_auto) {
    pico_net_auto_select_connect();
    Serial.println("[GW][CFG] 已触发按优先级扫描择优重连");
  }
  if (prov_cmd == 1) {
    if (pico_prov_start() == ESP_OK) {
      Serial.printf("[PROV] 已按 S3 请求开启配网热点 '%s' -> http://%s/\n",
                    PICO_PROV_AP_SSID, PICO_PROV_AP_IP);
    } else {
      Serial.printf("[PROV] ❌ 开启配网热点失败\n");
    }
  } else if (prov_cmd == 0) {
    if (pico_prov_running()) pico_prov_stop();
  }
  esp_err_t e_api = ESP_OK;
  if (do_apikey && apikey[0] != '\0') {
    e_api = pico_prov_set_apikey(apikey);
    char verify[256] = {0};
    const bool ok_rb = (e_api == ESP_OK) &&
                       (pico_prov_get_apikey(verify, sizeof(verify)) == ESP_OK) &&
                       (strcmp(verify, apikey) == 0);
    if (ok_rb) {
      if (g_cfg_mux) xSemaphoreTake(g_cfg_mux, portMAX_DELAY);
      snprintf(g_nvs_apikey, sizeof(g_nvs_apikey), "%s", apikey);
      if (g_cfg_has_apikey && strcmp(g_cfg_apikey, apikey) == 0) {
        g_cfg_has_apikey = false;
      }
      if (g_cfg_mux) xSemaphoreGive(g_cfg_mux);
    } else {
      Serial.printf("[GW][CFG] ⚠️ apikey 写 NVS/回读校验失败: %s\n", esp_err_to_name(e_api));
    }
  }
  if (do_asrkey && asr_key[0] != '\0') {
    esp_err_t e_asr = pico_prov_set_asr_key(asr_key);
    char verify_asr[256] = {0};
    const bool ok_asr_rb = (e_asr == ESP_OK) &&
                           (pico_prov_get_asr_key(verify_asr, sizeof(verify_asr)) == ESP_OK) &&
                           (strcmp(verify_asr, asr_key) == 0);
    memset(verify_asr, 0, sizeof(verify_asr));
    if (ok_asr_rb) {
      if (g_cfg_mux) xSemaphoreTake(g_cfg_mux, portMAX_DELAY);
      snprintf(g_nvs_asrkey, sizeof(g_nvs_asrkey), "%s", asr_key);
      if (g_cfg_has_asrkey && strcmp(g_cfg_asrkey, asr_key) == 0) {
        g_cfg_has_asrkey = false;
      }
      if (g_cfg_mux) xSemaphoreGive(g_cfg_mux);
    } else {
      Serial.printf("[GW][CFG] ⚠️ asr_key 写 NVS/回读校验失败: %s\n", esp_err_to_name(e_asr));
    }
  }
  Serial.printf("[GW][CFG] 收到 S3 下发配置: ssid=%s apikey=%s(rc=%d) asr=%s\n",
                do_ssid ? ssid : "(未变)",
                do_apikey ? "(已更新)" : "(未变)", (int)e_api,
                do_asrkey ? "(已更新)" : "(未变)");
}

static void hk_read_random(uint8_t* out, size_t* out_len) {
  if (!out || !out_len) return;
  esp_fill_random(out, 32);
  *out_len = 32;
}

static int32_t gnss_round_i32(double v) {
  return (v >= 0.0) ? (int32_t)(v + 0.5) : (int32_t)(v - 0.5);
}

static void hk_read_gnss(hspi_gnss_packet_t* out) {
  if (!out) return;
  memset(out, 0, sizeof(*out));

  gnss_fix_t cur;
  gnss_fix_t last_valid;
  int64_t last_us;
  bool valid_ever;
  uint16_t nmea_lines;
  uint8_t gga_lines;
  bool raw_nz;

  portENTER_CRITICAL(&g_gnss_mux);
  cur = g_fix;
  last_valid = g_gnss_last_valid;
  last_us = g_gnss_last_valid_us;
  valid_ever = g_gnss_valid_ever;
  nmea_lines = g_gnss_nmea_lines;
  gga_lines = g_gnss_gga_lines;
  raw_nz = g_gnss_raw_nz;
  portEXIT_CRITICAL(&g_gnss_mux);

  out->fix = cur.fix;
  out->sats = cur.sats;
  out->nmea_lines = nmea_lines;
  out->gga_lines = gga_lines;
  uint8_t base_flags = raw_nz ? HSPI_GNSS_FLAG_RAW_UART_RX : 0u;

  if (!valid_ever) {
    out->age_sec = 0xFFFFu;
    out->flags = base_flags;
    return;
  }

  out->lat_e7 = gnss_round_i32((double)last_valid.lat * 1e7);
  out->lon_e7 = gnss_round_i32((double)last_valid.lon * 1e7);
  out->alt_dm = gnss_round_i32((double)last_valid.alt_m * 10.0);

  int64_t diff_us = esp_timer_get_time() - last_us;
  if (diff_us < 0) diff_us = 0;
  uint64_t age = (uint64_t)diff_us / 1000000ULL;
  out->age_sec = (age > 0xFFFFu) ? 0xFFFFu : (uint16_t)age;

  uint8_t flags = base_flags | HSPI_GNSS_FLAG_VALID_EVER;
  if (cur.fix > 0 && out->age_sec <= 5) {
    flags |= HSPI_GNSS_FLAG_FRESH_FIX;
  }
  out->flags = flags;
}

static void hk_read_sensors(uint8_t* out, size_t* out_len) {
  note_s3_heartbeat();
  g_telemetry.a2dp_buf_pct = a2dp_source_fill_pct();
  *out_len = sizeof(hspi_telemetry_packet_t);
  memcpy(out, &g_telemetry, *out_len);
}

static void hk_write_a2dp(const uint8_t* payload, size_t len) {
  bool was_idle = a2dp_source_connected() && !a2dp_source_streaming();
  if (a2dp_source_write(payload, len) > 0 && was_idle) {
    gateway_wake_loop();
  }
}

static void hk_write_hid(const uint8_t* payload, size_t len) {
  JsonDocument d;
  if (deserializeJson(d, (const char*)payload, len)) return;
  const char* do_ = d["do"] | "";
  if (strcmp(do_, "mouse_move") == 0) {
    hid_device_mouse_move((int16_t)(d["dx"] | 0), (int16_t)(d["dy"] | 0));
  } else if (strcmp(do_, "mouse_click") == 0) {
    hid_device_mouse_click((uint8_t)(d["button"] | 0));
  } else if (strcmp(do_, "keyboard") == 0) {
    hid_device_keyboard((uint8_t)(d["keycode"] | 0), (uint8_t)(d["press"] | 0));
  }
}

static void hk_read_events(uint8_t* out, size_t* out_len) {
  note_s3_heartbeat();
  JsonDocument d;
  JsonArray arr = d["events"].to<JsonArray>();
  xSemaphoreTake(g_mux, portMAX_DELAY);
  while (g_ev_count > 0 && arr.size() < 16) {
    int idx = g_ev_head % EV_RING;
    JsonDocument e;
    deserializeJson(e, g_ev[idx]);
    arr.add(e);
    g_ev_head = (g_ev_head + 1) % EV_RING;
    g_ev_count--;
  }
  xSemaphoreGive(g_mux);
  size_t n = serializeJson(d, (char*)out, 512);
  *out_len = n;
}

static void hk_write_io(const uint8_t* payload, size_t len) { write_io(payload, len); }
static void hk_write_net_req(const uint8_t* payload, size_t len) { write_net_req(payload, len); }
static uint8_t hk_write_net_req_chunk(const uint8_t* payload, size_t len) {
  return write_net_req_chunk(payload, len);
}

static void hk_read_net_resp(uint8_t* out, size_t* out_len) {
  bool ready = false;
  size_t n = 0;
  if (g_net_mux) xSemaphoreTake(g_net_mux, portMAX_DELAY);
  if (g_net_resp_ready && g_net_resp) {
    const size_t max_n = HSPI_MTU - sizeof(hspi_cmd_header_t);
    n = g_net_resp_len;
    if (n > max_n) n = max_n;
    memcpy(out, g_net_resp, n);
    g_net_resp_ready = false;
    ready = true;
  }
  if (g_net_mux) xSemaphoreGive(g_net_mux);
  *out_len = n;
  if (ready) digitalWrite(INT_TX_PIN, LOW);
}

static void hk_read_net_resp_chunk(const uint8_t* payload, size_t plen,
                                   uint8_t* out, size_t* out_len) {
  if (!out || !out_len) return;
  uint32_t offset = 0;
  if (payload && plen >= sizeof(uint32_t)) {
    memcpy(&offset, payload, sizeof(uint32_t));
  }
  bool clear_int = false;
  hspi_net_resp_chunk_hdr_t hdr = {};
  if (g_net_mux) xSemaphoreTake(g_net_mux, portMAX_DELAY);
  uint32_t total_len = (g_net_resp && g_net_resp_len > 0) ? (uint32_t)g_net_resp_len : 0u;
  hdr.total_len = total_len;
  hdr.offset = offset;
  uint16_t chunk_len = 0;
  uint16_t flags = 0;
  if (total_len == 0 || offset >= total_len) {
    chunk_len = 0;
    flags = HSPI_NET_RESP_CHUNK_LAST;
  } else {
    uint32_t rem = total_len - offset;
    chunk_len = (rem > HSPI_NET_RESP_CHUNK_MAX_DATA)
                    ? (uint16_t)HSPI_NET_RESP_CHUNK_MAX_DATA
                    : (uint16_t)rem;
    if (offset + chunk_len >= total_len) {
      flags |= HSPI_NET_RESP_CHUNK_LAST;
    }
  }
  hdr.chunk_len = chunk_len;
  hdr.flags = flags;
  memcpy(out, &hdr, sizeof(hdr));
  if (chunk_len > 0 && g_net_resp) {
    memcpy(out + sizeof(hdr), g_net_resp + offset, chunk_len);
  }
  /* 幂等缓存：保留 g_net_resp / g_net_resp_len 至下一次新请求覆盖，支持重复读任意 offset */
  if (g_net_resp_ready) {
    g_net_resp_ready = false;
    clear_int = true;
  }
  if (g_net_mux) xSemaphoreGive(g_net_mux);
  *out_len = sizeof(hdr) + chunk_len;
  if (clear_int) digitalWrite(INT_TX_PIN, LOW);
}

/* ---------------- PROG_XFER 重组 (S3->PICO 分块接收 + CRC + ACK) ---------------- */
#define XFER_BUF_MAX 16384
static uint8_t* g_xfer_buf = nullptr;
static struct { bool active; uint32_t total_len; uint32_t crc; uint32_t acc; uint16_t expect; } g_xfer;

static void xfer_reset() {
  if (g_xfer_buf) {
    free(g_xfer_buf);
    g_xfer_buf = nullptr;
  }
  g_xfer.active = false;
}

static uint8_t hk_prog_xfer(uint16_t param, const uint8_t* payload, size_t len) {
  uint8_t op = param & 0xFF;
  if (len < sizeof(hspi_xfer_header_t)) return HSPI_ACK_INVALID;
  hspi_xfer_header_t xh;
  memcpy(&xh, payload, sizeof(xh));
  const uint8_t* data = payload + sizeof(xh);
  size_t dlen = len - sizeof(xh);

  if (op == HSPI_XFER_OP_BEGIN) {
    xfer_reset();
    if (xh.total_len == 0 || xh.total_len > XFER_BUF_MAX) return HSPI_ACK_INVALID;
    g_xfer_buf = (uint8_t*)malloc(XFER_BUF_MAX);
    if (!g_xfer_buf) return HSPI_ACK_BUSY;
    g_xfer.active = true;
    g_xfer.total_len = xh.total_len;
    g_xfer.crc = xh.crc32;
    g_xfer.acc = 0;
    g_xfer.expect = 0;
  }
  if (!g_xfer.active || !g_xfer_buf) return HSPI_ACK_INVALID;

  if (op == HSPI_XFER_OP_BEGIN || op == HSPI_XFER_OP_DATA) {
    if (xh.chunk != g_xfer.expect) { xfer_reset(); return HSPI_ACK_INVALID; }
    if (g_xfer.acc + dlen > XFER_BUF_MAX) { xfer_reset(); return HSPI_ACK_INVALID; }
    memcpy(g_xfer_buf + g_xfer.acc, data, dlen);
    g_xfer.acc += dlen;
    g_xfer.expect++;
    return HSPI_ACK_OK;
  }
  if (op == HSPI_XFER_OP_END) {
    if (g_xfer.acc != g_xfer.total_len ||
        hspi_crc32(g_xfer_buf, g_xfer.acc) != g_xfer.crc) {
      xfer_reset();
      return HSPI_ACK_CRC_ERR;
    }
    Serial.printf("[XFER] 收到 %u 字节 CRC OK\n", (unsigned)g_xfer.acc);
    xfer_reset();
    return HSPI_ACK_OK;
  }
  return HSPI_ACK_INVALID;
}

/* ---------------- 生命周期 ---------------- */
void gateway_setup() {
  /* 版本上报（提档 v0.1.0 引入）—— 双芯同版本，便于确认烧录是否配对。
   * 版本号唯一真源是 cpet_version.h；此处只引用宏。 */
  Serial.printf("[PICO] %s (%s build)\n", CPET_VERSION_FULL, CPET_VERSION_STAGE);

  if (!g_mux)     g_mux = xSemaphoreCreateMutex();
  if (!g_net_mux) g_net_mux = xSemaphoreCreateMutex();
  if (!g_cfg_mux) g_cfg_mux = xSemaphoreCreateMutex();

  /* v29 删除 VCC_SENSOR_CE；传感器供电改由 PMIC ALDO1/ALDO2（S3 经 I2C 控制）*/

  /* GPIO46 strap 保护：INT_TX_PIN(IO4 → S3 GPIO46) 上电必须保持低电平 */
  pinMode(INT_TX_PIN, OUTPUT);
  digitalWrite(INT_TX_PIN, LOW);

  /* S3_WAKE(IO8 → S3 GPIO21)：开漏输出，先置 1 再配 GPIO_MODE_OUTPUT_OD（释放靠外部 R29 10k 上拉），防异步上下电灌电流 */
  gpio_set_level((gpio_num_t)S3_WAKE_PIN, 1);
  gpio_config_t wake_cfg = {};
  wake_cfg.pin_bit_mask = 1ULL << S3_WAKE_PIN;
  wake_cfg.mode         = GPIO_MODE_OUTPUT_OD;
  wake_cfg.pull_up_en   = GPIO_PULLUP_DISABLE;
  wake_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
  wake_cfg.intr_type    = GPIO_INTR_DISABLE;
  gpio_config(&wake_cfg);
  gpio_set_level((gpio_num_t)S3_WAKE_PIN, 1);

  /* USB_HOST_MODE(IO7)：默认低（设备模式，板上 R66 10k 下拉） */
  pinMode(USB_HOST_MODE_PIN, OUTPUT);
  digitalWrite(USB_HOST_MODE_PIN, LOW);

  /* 唤醒源输入：TCA_INT(IO32，低有效，板上 R34 4.7k 上拉) 与 IMU_INT(IO20) */
  pinMode(TCA_INT_PIN, INPUT_PULLUP);
  pinMode(IMU_INT_PIN, INPUT);

  /* 按键已移到 S3 TCA9534，PICO 不再直读 GPIO 按键 */

  Wire.begin(PICO_I2C_SDA, PICO_I2C_SCL, 100000);
  g_dps_ok = g_dps.begin();
  bool qmi_ok = g_qmi.begin();
  bool qmc_ok = g_qmc.begin();
  Serial.printf("[GW] SHT40=%d DPS310=%d QMI=%d QMC=%d\n",
                i2c_probe(SHT40_ADDR), g_dps_ok, qmi_ok, qmc_ok);

  /* MIG(ML-0266) + rev A3 校准：板上只有 1 颗 WS2812B（LED1 @ IO27，DO 悬空），
   * 另有 4 颗单色红灯挂在 PMIC BLDO1 上。此处按实板传 1 颗。 */
  if (ws2812_init(WS2812_PIN, 1) == ESP_OK) {
    Serial.printf("[GW] ✅ WS2812 就绪（%u 颗 @ GPIO%d）\n",
                  (unsigned)ws2812_pixel_count(), (int)WS2812_PIN);
  } else {
    Serial.printf("[GW] ⚠️ WS2812 初始化失败：灯效不可用（其余功能不受影响）\n");
  }

  GnssSerial.begin(9600, 0x800001c, GNSS_RX, GNSS_TX);

  /* 遵循 ESP-IDF 经典 ESP32 WiFi+BT 共存黄金顺序：
   * 在 pico_net / SoftAP WiFi 启动之前先初始化 BT/A2DP，让 BT 控制器优先拿到低地址内部 DRAM。 */
  if (!a2dp_source_begin()) {
    Serial.printf("[BT] ❌ A2DP 初始化失败，跳过依赖 BT 栈的 HID 初始化\n");
  } else {
    hid_device_begin();
  }

  /* 🔴 真实网络栈初始化 —— PICO 作为「网关」的核心职责
   *    （esp_netif + esp_event + esp_wifi STA + esp_http_client）
   *    凭据从 NVS 读（namespace cpet_net）；无凭据则不联网，
   *    S3 的代理请求会收到明确错误 "wifi 未配置" 而非静默超时。 */
  if (pico_net_init() != ESP_OK) {    Serial.printf("[NET] ❌ 网络栈初始化失败：%s\n", pico_net_last_error());
  } else {
    Serial.printf("[NET] 网络栈就绪；%s\n",
                  pico_net_is_connected() ? "已联网" : pico_net_last_error());
  }
  {
    char boot_api[256] = {0};
    char boot_asr[256] = {0};
    if (pico_prov_get_apikey(boot_api, sizeof(boot_api)) != ESP_OK) boot_api[0] = '\0';
    if (pico_prov_get_asr_key(boot_asr, sizeof(boot_asr)) != ESP_OK) boot_asr[0] = '\0';
    if (g_cfg_mux) xSemaphoreTake(g_cfg_mux, portMAX_DELAY);
    snprintf(g_nvs_apikey, sizeof(g_nvs_apikey), "%s", boot_api);
    snprintf(g_nvs_asrkey, sizeof(g_nvs_asrkey), "%s", boot_asr);
    g_nvs_creds_loaded = true;
    if (g_cfg_mux) xSemaphoreGive(g_cfg_mux);
    memset(boot_api, 0, sizeof(boot_api));
    memset(boot_asr, 0, sizeof(boot_asr));
  }
  pico_asr_init(gateway_get_asr_key);

  /* 出厂默认自动连接默认开放网络 Campus-Open（保持纯 STA 模式以保障 WiFi+A2DP 共存稳定性）；
   * 用户可随时在 S3 开机向导/设置中点击开启配网热点 CyberPet-Setup (192.168.4.1) 或串口 WIFI 命令切换热点。 */
  if (pico_net_is_default_wifi()) {
    Serial.printf("[NET] 出厂默认校园网 SSID=%s 已激活（可随时切换独立热点或开启 '%s'）\n",
                  pico_net_current_ssid(), PICO_PROV_AP_SSID);
  } else {
    Serial.printf("[NET] 使用已保存自定义热点 SSID=%s\n", pico_net_current_ssid());
  }
}

static void gnss_save_sample_locked(const char* line, int len) {
  int n = (len > 72) ? 72 : len;
  for (int i = 0; i < n; i++) {
    unsigned char uc = (unsigned char)line[i];
    g_gnss_sample[i] = (uc >= 0x20 && uc <= 0x7E && uc != '"') ? (char)uc : '.';
  }
  g_gnss_sample[n] = '\0';
}

static void gnss_poll() {
  while (GnssSerial.available()) {
    int r = GnssSerial.read();
    if (r < 0) break;
    uint8_t ub = (uint8_t)r;
    char c = (char)ub;
    portENTER_CRITICAL(&g_gnss_mux);
    g_gnss_uart_bytes++;
    if (ub != 0) g_gnss_raw_nz = true;
    portEXIT_CRITICAL(&g_gnss_mux);

    if (c == '\n' || c == '\r') {
      if (g_nmea_len > 0) {
        g_nmea[g_nmea_len] = 0;
        bool is_nmea = (g_nmea[0] == '$');
        gnss_fix_t f;
        bool is_gga = gnss_parse_gga(g_nmea, &f);
        int64_t now_us = (is_gga && f.fix > 0) ? esp_timer_get_time() : 0;
        portENTER_CRITICAL(&g_gnss_mux);
        gnss_save_sample_locked(g_nmea, g_nmea_len);
        if (is_nmea && g_gnss_nmea_lines < 65535u) g_gnss_nmea_lines++;
        if (is_gga) {
          if (g_gnss_gga_lines < 255u) g_gnss_gga_lines++;
          g_fix = f;
          if (f.fix > 0) {
            g_gnss_last_valid = f;
            g_gnss_last_valid_us = now_us;
            g_gnss_valid_ever = true;
          }
        }
        portEXIT_CRITICAL(&g_gnss_mux);
        g_nmea_len = 0;
      }
    } else if (g_nmea_len < (int)sizeof(g_nmea) - 1) {
      g_nmea[g_nmea_len++] = c;
      if (g_nmea_len == (int)sizeof(g_nmea) - 1) {
        portENTER_CRITICAL(&g_gnss_mux);
        if (g_gnss_sample[0] == '\0') gnss_save_sample_locked(g_nmea, g_nmea_len);
        portEXIT_CRITICAL(&g_gnss_mux);
      }
    }
  }

  static uint32_t s_last_gnss_log_ms = 0;
  uint32_t now_ms = millis();
  if (now_ms - s_last_gnss_log_ms >= 10000u) {
    s_last_gnss_log_ms = now_ms;
    uint32_t rx;
    uint16_t lines;
    uint8_t gga;
    gnss_fix_t cur;
    char sample[73];
    portENTER_CRITICAL(&g_gnss_mux);
    rx = g_gnss_uart_bytes;
    lines = g_gnss_nmea_lines;
    gga = g_gnss_gga_lines;
    cur = g_fix;
    memcpy(sample, g_gnss_sample, sizeof(sample));
    portEXIT_CRITICAL(&g_gnss_mux);
    Serial.printf("[GNSS] rx=%lu lines=%u gga=%u fix=%u sats=%u sample=\"%s\"\n",
                  (unsigned long)rx, (unsigned)lines, (unsigned)gga,
                  (unsigned)cur.fix, (unsigned)cur.sats,
                  (rx == 0u) ? "" : sample);
  }
}

/* ── rev A3 跨芯唤醒与 TCA_INT(IO32) 中断风暴防护 ────────────────────────
 * TCA9534 挂在 S3 的 TP_I2C 上，PICO 无法读它清 INT#。
 * 当 IO32 为低时：
 *   1. 若尚未锁存（!s_tca_int_latched），立即给 S3_WAKE(IO8) 发一个 10ms 低脉冲唤醒 S3，
 *      并置 s_tca_int_latched = true，在 IO32 恢复高电平前不再重复触发（防风暴）。
 *   2. 若 S3 在 500ms 内仍未读 TCA9534（IO32 持续为低），允许每 500ms 补发一次唤醒脉冲。
 *   3. 一旦 S3 读了 TCA9534 使 IO32 回到高电平，立即解除锁存（重武装）。 */
static bool     s_tca_int_latched = false;
static uint32_t s_tca_wake_ms     = 0;
static uint32_t s_wake_pulse_end  = 0;

static void pulse_s3_wake(uint32_t now) {
  gpio_set_level((gpio_num_t)S3_WAKE_PIN, 0);
  s_wake_pulse_end = now + 10;
  if (s_wake_pulse_end == 0) s_wake_pulse_end = 1;
}

static void wake_chain_poll(uint32_t now) {
  if (s_wake_pulse_end != 0 && (int32_t)(now - s_wake_pulse_end) >= 0) {
    gpio_set_level((gpio_num_t)S3_WAKE_PIN, 1);
    s_wake_pulse_end = 0;
  }

  int tca_lvl = digitalRead(TCA_INT_PIN);
  if (tca_lvl == LOW) {
    if (!s_tca_int_latched || (now - s_tca_wake_ms >= 500)) {
      s_tca_int_latched = true;
      s_tca_wake_ms = now;
      pulse_s3_wake(now);
      ev_push("wake", "tca_int", 1);
    }
  } else {
    s_tca_int_latched = false;
  }
}

void gateway_net_task(void* arg) {
  (void)arg;
  s_net_task = xTaskGetCurrentTaskHandle();
  pico_net_set_net_task(s_net_task);
  for (;;) {
    net_poll();
    (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));
  }
}

uint32_t gateway_loop_wait_ms(void) {
  if (s_led.active || s_wake_pulse_end != 0 || s_io_q_count > 0 ||
      pico_net_scan_is_running() || g_scan_start_req) {
    return 10u;
  }
  if (g_cfg_has_ssid || g_cfg_has_wifi_del || g_cfg_wifi_auto ||
      g_cfg_restore_default || g_cfg_prov_cmd >= 0 ||
      g_cfg_has_apikey || g_cfg_has_asrkey) {
    return 10u;
  }
  if (s_imu_fast_mode && !g_sensors_standby) {
    return 25u;
  }
  return 50u;
}

void gateway_loop() {
  uint32_t now = millis();
  io_poll();
  wake_chain_poll(now);
  static uint32_t last_imu = 0;
  if (s_imu_fast_mode && !g_sensors_standby && (now - last_imu >= 50)) {
    last_imu = now;
    imu_fast_poll(now);
  }
  time_sync_poll(now);
  static uint32_t last_sensor = 0;
  if (now - last_sensor >= 1000) {
    last_sensor = now;
    sensors_poll();
  }
  gnss_poll();
  cfg_poll();
  if (g_scan_start_req) {
    g_scan_start_req = false;
    pico_net_scan_start_async();
  }
  pico_net_scan_poll();
  a2dp_source_poll();
  /* MIG(ML-0266)：推进灯效相位（非阻塞状态机，见 led_poll）。 */
  led_poll(now);
  /* MIG(ML-0170)：配网门户超时维护（未配网时每轮检查一次，代价可忽略） */
  if (pico_prov_running()) {
    static uint32_t last_prov = 0;
    if (now - last_prov >= 1000) {
      last_prov = now;
      pico_prov_tick();
    }
  }
}

/* ══════════════════════════════════════════════════════════════════════════
 * WRITE_POWER：省电协调服务端（S3 主脑 → PICO）
 *
 * 🔴 **为什么必须由 PICO 执行**：
 *    四颗传感器（QMI8658A / DPS310 / QMC5883P / SHT40）挂在 **PICO 的 `DPS_I2C`** 上，
 *    S3 无法直连；而它们的**供电由 PMIC 的 ALDO1/ALDO2 提供**（PMIC 在 S3 的 `TP_I2C` 上）。
 *    ⇒ 职责分离：**PICO 执行待机命令，S3 控制供电轨**。
 *
 * 🔴 **为什么不能靠断轨省电**（见 `verify/省电策略定案_软件待机为主.md` §C18）：
 *    `DPS_I2C` 的上拉（R59/R60 = 2.2k）在 `VCC_3V3_PICO`，从设备在 `ALDO1/ALDO2`。
 *    若 PICO 在而 ALDO 关 ⇒ 上拉经从设备 ESD 二极管灌入 **1.18mA/线（双线 2.36mA）**；
 *    而器件自身待机后总电流仅 ~34µA ⇒ **断轨净亏损**。
 *    ⇒ 关轨时必须与 PICO 域**同一次操作**一起关（由 S3 侧 power_mgr 保证）。
 * ══════════════════════════════════════════════════════════════════════════ */
static void hk_write_power(const uint8_t* payload, size_t len,
                           uint8_t* ack_out, size_t* ack_len) {
  hspi_power_ack_t* ack = (hspi_power_ack_t*)ack_out;
  *ack_len = sizeof(hspi_power_ack_t);
  ack->status = HSPI_PWR_OK;
  ack->sensors_ready = 0;
  ack->gpio_released = 0;
  ack->audio_ready = 0;

  if (!payload || len < sizeof(hspi_power_req_t)) {
    ack->status = HSPI_PWR_BUSY;   /* 载荷不完整 ⇒ 请上层稍后重试 */
    return;
  }
  const hspi_power_req_t* req = (const hspi_power_req_t*)payload;

  /* bit0 = 传感器进待机；bit2 = 恢复工作 */
  const bool want_standby = (req->flags & 0x01) != 0;
  const bool want_active  = (req->flags & 0x04) != 0;

  if (want_standby) {
    uint8_t mask = sensors_set_standby(g_dps, g_qmi, g_qmc, true);
    g_sensors_standby = true;
    /* 四颗都就绪才回报 ready */
    ack->sensors_ready = (mask == 0x0F) ? 1 : 0;
    if (mask != 0x0F) ack->status = HSPI_PWR_BUSY;
    Serial.printf("[GW][PWR] 传感器进待机 mask=0x%02X（IMU/气压/地磁/SHT40）\n", mask);
  } else if (want_active) {
    if (g_sensors_standby) g_dps_wake_sync = true;
    uint8_t mask = sensors_set_standby(g_dps, g_qmi, g_qmc, false);
    g_sensors_standby = false;
    s_tca_int_latched = false;   /* S3 已醒并恢复工作，重武装 TCA_INT */
    ack->sensors_ready = (mask == 0x0F) ? 1 : 0;
    Serial.printf("[GW][PWR] 传感器恢复工作 mask=0x%02X\n", mask);
  }

  /* bit1 = 准备断电：PICO 侧确认可以安全断电。
   * 此处只做"本侧就绪"确认 —— 真正的 GPIO 置高阻由 **S3 侧**完成
   * （HSPI 四根 + INT 都在 S3 那端驱动）。 */
  if (req->flags & 0x02) {
    ack->gpio_released = 1;
    Serial.println("[GW][PWR] 已确认可断电（S3 需自行把 HSPI/INT 置高阻）");
  }

  /* bit3/bit4 = 音频（ES7210）待机/恢复。
   * ⚠️ ES7210 在 **S3 的 TP_I2C** 上，**不归 PICO 管** ⇒ 这里明确回报不支持，
   *    由 S3 自行处理（且 S3 侧刻意不关 BLDO2，见 power_mgr.h 铁律③）。 */
  if (req->flags & 0x18) {
    ack->audio_ready = 0;
  }
}

static void hk_asr_ctrl(uint16_t op, uint8_t* out, size_t* out_len) {
  pico_asr_ctrl(op, out, out_len, 1536);
}

static uint8_t hk_asr_pcm(const uint8_t* payload, size_t len, uint16_t* out_free) {
  return pico_asr_push_pcm(payload, len, out_free);
}

static bool parse_bt_mac_arg(const uint8_t* payload, size_t len, uint8_t out_bda[6]) {
  if (!payload || len == 0 || !out_bda) return false;
  if (len == 6) {
    memcpy(out_bda, payload, 6);
    return true;
  }
  char s[32] = {0};
  size_t n = (len < sizeof(s) - 1) ? len : (sizeof(s) - 1);
  memcpy(s, payload, n);
  unsigned b[6] = {0};
  if (sscanf(s, "%2x:%2x:%2x:%2x:%2x:%2x",
             &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) == 6) {
    for (int i = 0; i < 6; ++i) out_bda[i] = (uint8_t)b[i];
    return true;
  }
  return false;
}

static void hk_bt_ctrl(uint16_t op, const uint8_t* payload, size_t len,
                       uint8_t* out, size_t* out_len) {
  if (out_len) *out_len = 0;
  switch (op) {
    case HSPI_BT_OP_SCAN:
      (void)a2dp_source_start_scan();
      break;
    case HSPI_BT_OP_CONNECT: {
      uint8_t bda[6] = {0};
      if (parse_bt_mac_arg(payload, len, bda)) {
        (void)a2dp_source_connect_bda(bda, nullptr);
      }
      break;
    }
    case HSPI_BT_OP_DISCONNECT:
      (void)a2dp_source_disconnect();
      break;
    case HSPI_BT_OP_CHIME_SET:
      a2dp_source_set_chime(payload && len > 0 && payload[0] != 0);
      break;
    case HSPI_BT_OP_TEST_CHIME:
      a2dp_source_trigger_chime();
      break;
    case HSPI_BT_OP_STATUS:
    default:
      break;
  }
  if (out && out_len) {
    *out_len = a2dp_source_status_json((char*)out, 1536);
  }
}

void gateway_hooks(GatewayHooks* out) {
  if (!g_mux)     g_mux = xSemaphoreCreateMutex();
  if (!g_net_mux) g_net_mux = xSemaphoreCreateMutex();
  if (!g_cfg_mux) g_cfg_mux = xSemaphoreCreateMutex();
  (void)ensure_net_resp_buf();
  out->read_sensors = hk_read_sensors;
  out->read_events = hk_read_events;
  out->write_io = hk_write_io;
  out->write_a2dp = hk_write_a2dp;
  out->write_hid = hk_write_hid;
  out->write_net_req = hk_write_net_req;
  out->write_net_req_chunk = hk_write_net_req_chunk;
  out->read_net_resp = hk_read_net_resp;
  out->read_net_resp_chunk = hk_read_net_resp_chunk;
  out->prog_xfer = hk_prog_xfer;
  out->write_power = hk_write_power;   /* v29 新增：省电协调服务端 */
  out->write_dl_begin = hk_write_dl_begin;   /* MIG(ML-0142): 媒体下载流 */
  out->read_dl_data   = hk_read_dl_data;
  out->write_dl_abort = hk_write_dl_abort;
  out->read_creds     = hk_read_creds;       /* MIG(ML-0171): 凭据拉取 */
  out->wifi_scan      = hk_wifi_scan;        /* v0.12.0: 本机扫描热点 */
  out->write_cfg      = hk_write_cfg;        /* v0.12.0: 本机/TF 卡凭据下发 */
  out->read_random    = hk_read_random;      /* v0.12.0: 射频真随机数拉取 */
  out->read_gnss      = hk_read_gnss;        /* HSPI_CMD_GNSS_READ (0x66) */
  out->asr_ctrl       = hk_asr_ctrl;         /* HSPI_CMD_ASR_CTRL (0x67) */
  out->asr_pcm        = hk_asr_pcm;          /* HSPI_CMD_ASR_PCM (0x68) */
  out->bt_ctrl        = hk_bt_ctrl;          /* HSPI_CMD_BT_CTRL (0x69) */
}
