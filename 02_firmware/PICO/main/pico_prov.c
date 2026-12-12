/**
 * @file pico_prov.c
 * @brief 首次配网门户实现（SoftAP + 极小 HTTP 配置页）。
 *
 * 依赖：esp_wifi（AP 模式）+ esp_http_server + nvs。
 * 注意：HTTP 服务与 AP 都占 RAM，所以页面与解析都写得极简
 *       （无模板引擎、无 JSON 输出、表单用 urlencoded）。
 */
#include "pico_prov.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_http_server.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char* TAG = "PROV";

#define NVS_NS  "cpet_net"     /* 与 pico_net.c 共用命名空间：ssid/pass */
#define NVS_KEY_APIKEY  "apikey"
#define NVS_KEY_ASRKEY  "asr_key"

static httpd_handle_t s_httpd = NULL;
static bool           s_ap_up = false;
static uint32_t       s_start_ms = 0;
static bool           s_has_netif_ap = false;
static esp_netif_t*   s_ap_netif = NULL;

/* ─────────────── 工具 ─────────────── */
static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

/* URL 解码（把 %XX 与 '+' 还原）。就地写回 buf。 */
static void url_decode(char* buf) {
  char* w = buf;
  for (char* r = buf; *r; ++r) {
    if (*r == '+') { *w++ = ' '; }
    else if (*r == '%' && r[1] && r[2]) {
      char h[3] = { r[1], r[2], 0 };
      *w++ = (char)strtol(h, NULL, 16);
      r += 2;
    } else { *w++ = *r; }
  }
  *w = '\0';
}

/* 从 urlencoded 表单里取字段（不修改原串；写进 out）。 */
static bool form_get(const char* body, const char* key, char* out, size_t cap) {
  if (!body || !key || !out || cap == 0) return false;
  size_t klen = strlen(key);
  const char* p = body;
  while (p && *p) {
    if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
      const char* v = p + klen + 1;
      const char* e = strchr(v, '&');
      size_t vlen = e ? (size_t)(e - v) : strlen(v);
      if (vlen >= cap) vlen = cap - 1;
      memcpy(out, v, vlen);
      out[vlen] = '\0';
      url_decode(out);
      return true;
    }
    const char* nxt = strchr(p, '&');
    p = nxt ? nxt + 1 : NULL;
  }
  return false;
}

/* 写入 NVS（空串 = 清除该项）。 */
static esp_err_t nvs_put(const char* key, const char* val) {
  nvs_handle_t h;
  esp_err_t e = nvs_open(NVS_NS, NVS_READWRITE, &h);
  if (e != ESP_OK) return e;
  if (val && val[0]) e = nvs_set_str(h, key, val);
  else               e = nvs_erase_key(h, key);
  if (e == ESP_ERR_NVS_NOT_FOUND) e = ESP_OK;   /* 清不存在的键视为成功 */
  if (e == ESP_OK) e = nvs_commit(h);
  nvs_close(h);
  return e;
}

/* ─────────────── HTTP 处理 ─────────────── */

/* ASCII-only HTML：避免 GBK 控制台/浏览器编码歧义 */
static const char* kFormHtml =
  "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
  "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
  "<title>Cyber-Pet Setup</title>"
  "<style>body{font-family:sans-serif;margin:24px;max-width:420px}"
  "input{width:100%;padding:8px;margin:6px 0;box-sizing:border-box}"
  "button{padding:10px 18px;font-size:16px}</style></head><body>"
  "<h2>Cyber-Pet Setup</h2>"
  "<p>Default open Wi-Fi: <b>Campus-Open</b> (open). Enter a custom Wi-Fi/hotspot below, or leave password blank for open networks.</p>"
  "<form method=\"POST\" action=\"/save\">"
  "<label>Wi-Fi SSID</label><input name=\"ssid\" maxlength=\"63\" required>"
  "<label>Wi-Fi Password</label><input name=\"pass\" type=\"password\" maxlength=\"63\">"
  "<label>LLM API Key (optional)</label><input name=\"apikey\" maxlength=\"120\">"
  "<label>ASR API Key (optional)</label><input name=\"asr_key\" maxlength=\"120\">"
  "<button type=\"submit\">Save and reboot</button>"
  "</form>"
  "<p style=\"color:#666;font-size:13px\">Device will reboot and join your Wi-Fi.</p>"
  "</body></html>";

static esp_err_t h_root(httpd_req_t* req) {
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  return httpd_resp_send(req, kFormHtml, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t h_save(httpd_req_t* req) {
  char body[512];
  int total = req->content_len;
  if (total <= 0 || total >= (int)sizeof(body)) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body too large");
    return ESP_FAIL;
  }
  int got = 0;
  while (got < total) {
    int r = httpd_req_recv(req, body + got, total - got);
    if (r <= 0) { httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "recv failed"); return ESP_FAIL; }
    got += r;
  }
  body[got] = '\0';

  char ssid[64] = {0}, pass[64] = {0}, apikey[128] = {0}, asr_key[128] = {0};
  bool ok_ssid = form_get(body, "ssid", ssid, sizeof(ssid));
  form_get(body, "pass", pass, sizeof(pass));
  form_get(body, "apikey", apikey, sizeof(apikey));
  form_get(body, "asr_key", asr_key, sizeof(asr_key));

  if (!ok_ssid || ssid[0] == '\0') {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "ssid required");
    return ESP_FAIL;
  }

  ESP_LOGI(TAG, "收到配置：ssid=%s pass=%s apikey=%s asr=%s",
           ssid, pass[0] ? "(已设置)" : "(空)",
           apikey[0] ? "(已设置)" : "(空)",
           asr_key[0] ? "(已设置)" : "(空)");

  esp_err_t e1 = nvs_put("ssid", ssid);
  esp_err_t e2 = nvs_put("pass", pass);
  esp_err_t e3 = nvs_put(NVS_KEY_APIKEY, apikey);   /* 空则清除 */
  esp_err_t e4 = (asr_key[0] != '\0') ? nvs_put(NVS_KEY_ASRKEY, asr_key) : ESP_OK;

  const char* page =
    "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>Saved</title></head><body>"
    "<h2>Saved</h2><p>Device is rebooting and will join your Wi-Fi.</p>"
    "</body></html>";
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_send(req, page, HTTPD_RESP_USE_STRLEN);

  if (e1 == ESP_OK && e2 == ESP_OK && e3 == ESP_OK && e4 == ESP_OK) {
    ESP_LOGI(TAG, "配置已写入 NVS，2 秒后重启");
    vTaskDelay(pdMS_TO_TICKS(2000));
    esp_restart();
  } else {
    ESP_LOGE(TAG, "NVS 写入失败：%s / %s / %s",
             esp_err_to_name(e1), esp_err_to_name(e2), esp_err_to_name(e3));
  }
  return ESP_OK;
}

/* 其它路径一律回表单（简易 captive-portal 效果） */
static esp_err_t h_any(httpd_req_t* req) {
  return h_root(req);
}

/* LLM API key 的读取接口（供 S3 经 HSPI 拉取；只读单个键，不暴露 WiFi 密码） */
esp_err_t pico_prov_get_apikey(char* out, size_t cap) {
  if (!out || cap == 0) return ESP_ERR_INVALID_ARG;
  out[0] = '\0';
  nvs_handle_t h;
  esp_err_t e = nvs_open(NVS_NS, NVS_READONLY, &h);
  if (e != ESP_OK) return e;
  size_t n = cap;
  e = nvs_get_str(h, NVS_KEY_APIKEY, out, &n);
  nvs_close(h);
  return e;
}

esp_err_t pico_prov_set_apikey(const char* apikey) {
  return nvs_put(NVS_KEY_APIKEY, apikey);
}

esp_err_t pico_prov_set_asr_key(const char* asr_key) {
  return nvs_put(NVS_KEY_ASRKEY, asr_key);
}

esp_err_t pico_prov_get_asr_key(char* out, size_t cap) {
  if (!out || cap == 0) return ESP_ERR_INVALID_ARG;
  out[0] = '\0';
  nvs_handle_t h;
  esp_err_t e = nvs_open(NVS_NS, NVS_READONLY, &h);
  if (e != ESP_OK) return e;
  size_t n = cap;
  e = nvs_get_str(h, NVS_KEY_ASRKEY, out, &n);
  nvs_close(h);
  return e;
}

/* ─────────────── 生命周期 ─────────────── */
bool pico_prov_needed(void) {
  nvs_handle_t h;
  if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return true;
  char ssid[64] = {0};
  size_t n = sizeof(ssid);
  esp_err_t e = nvs_get_str(h, "ssid", ssid, &n);
  nvs_close(h);
  return (e != ESP_OK) || ssid[0] == '\0';
}

bool pico_prov_running(void) { return s_ap_up; }

uint32_t pico_prov_uptime_ms(void) { return s_ap_up ? (now_ms() - s_start_ms) : 0; }

esp_err_t pico_prov_start(void) {
  if (s_ap_up) return ESP_OK;

  /* 1) AP netif（只建一次） */
  if (!s_has_netif_ap) {
    s_ap_netif = esp_netif_create_default_wifi_ap();
    if (!s_ap_netif) {
      ESP_LOGE(TAG, "创建 AP netif 失败");
      return ESP_FAIL;
    }
    s_has_netif_ap = true;
  }

  /* 2) 切到 AP 模式（若已在 STA 则改为 APSTA，保证 STA 状态不丢） */
  wifi_mode_t mode = WIFI_MODE_AP;
  esp_wifi_get_mode(&mode);
  if (mode == WIFI_MODE_STA) mode = WIFI_MODE_APSTA;
  else if (mode != WIFI_MODE_APSTA) mode = WIFI_MODE_AP;

  wifi_config_t apc = {};
  snprintf((char*)apc.ap.ssid, sizeof(apc.ap.ssid), "%s", PICO_PROV_AP_SSID);
  apc.ap.ssid_len = (uint8_t)strlen(PICO_PROV_AP_SSID);
  apc.ap.channel = 1;
  apc.ap.max_connection = 2;
  apc.ap.authmode = WIFI_AUTH_OPEN;      /* 首次配网用开放热点，降低门槛 */
  apc.ap.pmf_cfg.required = false;

  esp_err_t e = esp_wifi_set_mode(mode);
  if (e != ESP_OK) { ESP_LOGE(TAG, "set_mode 失败：%s", esp_err_to_name(e)); return e; }
  e = esp_wifi_set_config(WIFI_IF_AP, &apc);
  if (e != ESP_OK) { ESP_LOGE(TAG, "set_config(AP) 失败：%s", esp_err_to_name(e)); return e; }

  /* 3) HTTP 服务 */
  httpd_config_t hc = HTTPD_DEFAULT_CONFIG();
  hc.max_uri_handlers = 4;
  hc.stack_size = 4096;
  hc.lru_purge_enable = true;
  if (httpd_start(&s_httpd, &hc) != ESP_OK) {
    ESP_LOGE(TAG, "httpd_start 失败");
    s_httpd = NULL;
    return ESP_FAIL;
  }
  httpd_uri_t u_root = { .uri = "/",      .method = HTTP_GET,  .handler = h_root };
  httpd_uri_t u_save = { .uri = "/save",  .method = HTTP_POST, .handler = h_save };
  httpd_uri_t u_fav  = { .uri = "/favicon.ico", .method = HTTP_GET, .handler = h_any };
  httpd_register_uri_handler(s_httpd, &u_root);
  httpd_register_uri_handler(s_httpd, &u_save);
  httpd_register_uri_handler(s_httpd, &u_fav);

  s_ap_up = true;
  s_start_ms = now_ms();
  ESP_LOGW(TAG, "=== 配网门户已开启 ===");
  ESP_LOGW(TAG, "  1) 手机连接热点：%s", PICO_PROV_AP_SSID);
  ESP_LOGW(TAG, "  2) 浏览器打开：http://%s/", PICO_PROV_AP_IP);
  ESP_LOGW(TAG, "  3) 填入 WiFi 名/密码（可选 LLM API key）→ 保存并重启");
  ESP_LOGW(TAG, "  门户将在 %u 秒后自动关闭", (unsigned)(PICO_PROV_TIMEOUT_MS / 1000));
  return ESP_OK;
}

void pico_prov_stop(void) {
  if (s_httpd) { httpd_stop(s_httpd); s_httpd = NULL; }
  if (s_ap_up) {
    /* 关 AP：切回 STA（若 STA 有凭据则继续尝试联网） */
    esp_wifi_set_mode(WIFI_MODE_STA);
    ESP_LOGW(TAG, "配网门户已关闭");
  }
  s_ap_up = false;
}

bool pico_prov_tick(void) {
  if (!s_ap_up) return false;
  if (pico_prov_uptime_ms() >= PICO_PROV_TIMEOUT_MS) {
    ESP_LOGW(TAG, "配网门户超时（%u 秒）⇒ 自动关闭", (unsigned)(PICO_PROV_TIMEOUT_MS / 1000));
    pico_prov_stop();
    return true;
  }
  return false;
}
