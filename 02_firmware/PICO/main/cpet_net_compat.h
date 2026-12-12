#pragma once
/**
 * @file cpet_net_compat.h
 * @brief Arduino 网络 → ESP-IDF 兼容垫层（**最小 stub**）
 *
 * ⚠️ **本层是占位实现**，不是完整移植：
 *   `network_ai` / `net_proxy` 原走 Arduino 的 `WiFi` + `HTTPClient`。
 *   在 IDF 上的正解是用 `esp_http_client` + `esp_wifi`（或干脆让 **PICO 网关**
 *   承担联网，S3 只经 HSPI 转发——v29 架构本就如此设计）。
 *
 * 本文件仅提供足以让业务层**编译通过**的接口面，所有操作返回"未联网"。
 * 真正的联网实现见待办：
 *   · 方案 A：S3 侧用 esp_http_client（需配 WiFi 栈 + 凭据 NVS）
 *   · 方案 B（推荐）：S3 经 `HSPI_CMD_WRITE_NET_REQ` 把请求交给 PICO 代理
 *     —— 与 v29「PICO 是网关」的架构一致，且省电层 L3 关 PICO 即断网
 */

#include "cpet_compat.h"
#include <string.h>
#include <stdio.h>

/* ══════════════════════════════════════════════════════════════════════════
 * WiFi —— stub
 * ══════════════════════════════════════════════════════════════════════════ */
enum CpetWifiStatus { CPET_WL_IDLE_STATUS = 0, CPET_WL_CONNECTED = 3 };

class CpetWiFiClass {
public:
    /** 占位：真实实现见文件头「方案 B」*/
    int begin(const char* ssid, const char* pass) {
        (void)ssid; (void)pass;
        ESP_LOGW("NET", "WiFi stub：未实现（建议走 PICO 代理，见 cpet_net_compat.h）");
        connected_ = false;
        return 0;
    }
    void disconnect() { connected_ = false; }
    int status() { return connected_ ? CPET_WL_CONNECTED : CPET_WL_IDLE_STATUS; }
    bool isConnected() { return connected_; }
    String localIP() { return String("0.0.0.0"); }
    void mode(int) {}

private:
    bool connected_ = false;
};

class CpetWiFiClient {
public:
    bool connect(const char*, uint16_t) { return false; }
    void stop() {}
    bool connected() { return false; }
    size_t write(const uint8_t*, size_t) { return 0; }
    int available() { return 0; }
    int read() { return -1; }
    String readString() { return String(); }
};

class CpetWiFiClientSecure : public CpetWiFiClient {
public:
    void setInsecure() {}
    void setCACert(const char*) {}
};

/* ══════════════════════════════════════════════════════════════════════════
 * HTTPClient —— stub
 * ══════════════════════════════════════════════════════════════════════════ */
class CpetHTTPClient {
public:
    bool begin(const char* url) { url_ = url ? url : ""; return false; }
    bool begin(String url) { return begin(url.c_str()); }
    /* Arduino 的 HTTPClient 也支持 `begin(WiFiClient&, url)`（复用具名 client）*/
    bool begin(CpetWiFiClient& c, const char* url) { (void)c; return begin(url); }
    bool begin(CpetWiFiClient& c, String url) { (void)c; return begin(url.c_str()); }
    void end() {}
    void setTimeout(uint32_t) {}
    void addHeader(const char*, const char*) {}
    void addHeader(const String&, const String&) {}

    int GET() { return -1; }
    int POST(const uint8_t*, size_t) { return -1; }
    int POST(String) { return -1; }

    int getSize() { return -1; }
    String getString() { return String(); }
    int getStatusCode() { return -1; }

private:
    String url_;
};

/* 全局实例（Arduino 风格）*/
extern CpetWiFiClass        WiFi;
extern CpetWiFiClientSecure WiFiClientSecure;

/* Arduino 的 WiFiClient（普通 TCP）*/
using WiFiClient = CpetWiFiClient;
