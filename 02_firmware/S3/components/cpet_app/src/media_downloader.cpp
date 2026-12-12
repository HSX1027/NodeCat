/**
 * @file media_downloader.cpp
 * @brief S3 侧下载编排实现（HSPI 事务 → 媒体库落盘）。
 *
 * 事务模型（与 net_proxy.cpp 一致）：
 *   一次 hspi_transact(cmd, param, tx, txlen, &hdr, rx, rxcap, &rxlen) 即完成
 *   "下发命令 + 取回应答"；所以 READ_DL_DATA 直接在返回缓冲里拿到
 *   [8B 头 + 本块数据]。
 */
#include "media_downloader.h"
#include "dl_request.h"   /* MIG(ML-0309): 载荷构造与容量检查 */

#include <string.h>
#include <stdio.h>

#include "hspi_master.h"
#include "hspi_protocol.h"
#include <ArduinoJson.h>

extern "C" {
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
}

static const char* TAG = "DL";

/* 单块缓冲：MTU 上限内。static 以避免占任务栈（任务栈仅 8 KB）。 */
static uint8_t s_rx[HSPI_MTU];

static uint32_t now_ms(void) {
  return (uint32_t)(esp_timer_get_time() / 1000);
}

bool media_download(const char* url, media_type_t type, uint16_t index, const char* name,
                    uint32_t expect, int timeout_ms, media_dl_result_t* out) {
  if (out) memset(out, 0, sizeof(*out));
  if (!out || !url || !name) return false;

  if (!media_store_ready()) {
    snprintf(out->err, sizeof(out->err), "媒体库未就绪（TF 卡挂载？）");
    return false;
  }
  if (timeout_ms <= 0) timeout_ms = 15000;

  /* ── ① 开始下载 ───────────────────────────────────────────── */
  {
    /* MIG(ML-0309)：载荷构造移到 `dl_request`（纯逻辑、有宿主用例）。
     *
     * 原来这里是 `char tx[320]` + `serializeJson(req, tx, sizeof(tx))`：
     * **放不下时它不报错**，只留下一个被截断的 JSON，
     * 于是 PICO 报"解析失败"，而真因（S3 缓冲太小）在日志里看不到。
     * 现在容量检查是显式的，失败会给出**可区分的原因**。
     *
     * ⚠️ `body` 目前恒为 nullptr（GET）：POST 能力是协议扩展，
     *    需要 PICO 侧配合，尚未接。 */
    dl_request_t dreq;
    memset(&dreq, 0, sizeof(dreq));
    dreq.url        = url;
    dreq.kind       = (type == MEDIA_TYPE_IMAGE) ? DL_KIND_IMAGE
                    : (type == MEDIA_TYPE_MUSIC) ? DL_KIND_MUSIC
                    : DL_KIND_TEXT;
    dreq.expect     = expect;
    dreq.timeout_ms = (uint32_t)timeout_ms;
    dreq.body       = nullptr;

    static dl_request_out_t dout;   /* BSS：任务栈只有 8 KB */
    if (!dl_request_build(&dreq, &dout)) {
      snprintf(out->err, sizeof(out->err),
               "下载请求载荷构造失败（%s，url %u 字节）",
               dout.truncated ? "缓冲放不下" : "参数非法",
               (unsigned)strlen(url));
      return false;
    }
    static char tx[DL_REQUEST_CAP_DEFAULT];
    memcpy(tx, dout.json, dout.len + 1);
    size_t txn = dout.len;

    hspi_cmd_header_t hdr;
    size_t rn = 0;
    esp_err_t e = hspi_transact(HSPI_CMD_WRITE_DL_BEGIN, 0,
                                (const uint8_t*)tx, txn,
                                &hdr, s_rx, sizeof(s_rx), &rn);
    if (e != ESP_OK) {
      snprintf(out->err, sizeof(out->err), "WRITE_DL_BEGIN 下发失败（PICO 在线？）");
      return false;
    }
    /* PICO 回 {"rc":0,...}；rc != 0 视为失败 */
    if (rn > 0) {
      JsonDocument resp;
      if (deserializeJson(resp, (const char*)s_rx, rn) == DeserializationError::Ok) {
        int rc = resp["rc"] | -1;
        if (rc != 0) {
          const char* perr = resp["err"] | "PICO 拒绝下载";
          snprintf(out->err, sizeof(out->err), "PICO: %s", perr);
          /* 清理远端状态 */
          hspi_transact(HSPI_CMD_WRITE_DL_ABORT, 0, nullptr, 0, &hdr, s_rx, sizeof(s_rx), &rn);
          return false;
        }
      }
    }
  }

  /* ── ② 打开落盘写入器 ─────────────────────────────────────── */
  char final_path[192] = {0};
  media_writer_t* w = media_writer_open(type, index, name, expect, final_path, sizeof(final_path));
  if (!w) {
    snprintf(out->err, sizeof(out->err), "落盘打开失败：%s", media_store_last_error());
    hspi_cmd_header_t hdr; size_t rn = 0;
    hspi_transact(HSPI_CMD_WRITE_DL_ABORT, 0, nullptr, 0, &hdr, s_rx, sizeof(s_rx), &rn);
    return false;
  }

  /* ── ③ 循环拉块 ───────────────────────────────────────────── */
  bool ok = false;
  uint32_t chunk_seq = 0;
  uint32_t last_total = 0;

  for (;;) {
    hspi_cmd_header_t hdr;
    size_t rn = 0;
    esp_err_t e = hspi_transact(HSPI_CMD_READ_DL_DATA, (uint16_t)HSPI_DL_CHUNK_MAX,
                                nullptr, 0,
                                &hdr, s_rx, sizeof(s_rx), &rn);
    if (e != ESP_OK) {
      snprintf(out->err, sizeof(out->err), "READ_DL_DATA 事务失败（chunk %u）",
               (unsigned)chunk_seq);
      break;
    }
    if (rn < HSPI_DL_RESP_HDR) {
      snprintf(out->err, sizeof(out->err), "应答过短（%u B）", (unsigned)rn);
      break;
    }

    uint16_t seq    = (uint16_t)(s_rx[0] | (s_rx[1] << 8));
    uint8_t  status = s_rx[2];
    uint8_t  http   = s_rx[3];
    uint32_t total  = (uint32_t)s_rx[4] | ((uint32_t)s_rx[5] << 8) |
                      ((uint32_t)s_rx[6] << 16) | ((uint32_t)s_rx[7] << 24);
    uint32_t dlen   = (uint32_t)rn - HSPI_DL_RESP_HDR;

    out->http_status = (int)http;
    last_total = total;

    /* 块序号连续性检查（丢块会导致文件损坏，必须拒绝） */
    if (seq != (uint16_t)chunk_seq) {
      snprintf(out->err, sizeof(out->err), "块序号错位：期望 %u，收到 %u",
               (unsigned)chunk_seq, (unsigned)seq);
      break;
    }
    ++chunk_seq;

    if (dlen > 0) {
      uint32_t wrote = media_writer_write(w, s_rx + HSPI_DL_RESP_HDR, dlen);
      if (wrote != dlen) {
        snprintf(out->err, sizeof(out->err), "写盘不足：%u/%u", (unsigned)wrote, (unsigned)dlen);
        break;
      }
    }

    if (status == HSPI_DL_STATUS_EOF) { ok = true; break; }
    if (status != HSPI_DL_STATUS_OK) {
      snprintf(out->err, sizeof(out->err), "远端状态 %u（HTTP %u，累计 %u B）",
               (unsigned)status, (unsigned)http, (unsigned)total);
      break;
    }
    if (dlen == 0) {
      /* 既非 EOF 又无数据：避免死循环 */
      snprintf(out->err, sizeof(out->err), "空块且未结束（status=%u）", (unsigned)status);
      break;
    }
  }

  /* ── ④ 收尾 ───────────────────────────────────────────────── */
  if (ok) {
    if (media_writer_commit(w)) {
      out->ok = true;
      out->bytes = last_total;
      out->chunks = chunk_seq;
      strncpy(out->path, final_path, sizeof(out->path) - 1);
      ESP_LOGI(TAG, "✅ 下载完成：%s（%u B / %u 块）",
               final_path, (unsigned)last_total, (unsigned)chunk_seq);
      return true;
    }
    snprintf(out->err, sizeof(out->err), "提交失败：%s", media_store_last_error());
    /* commit 失败时 writer 内部已清理，不要再 abort */
    media_writer_abort(w);
  } else {
    media_writer_abort(w);
  }

  out->bytes = last_total;
  out->chunks = chunk_seq;
  ESP_LOGE(TAG, "❌ 下载失败：%s", out->err);

  /* 通知对端中止（幂等），避免 PICO 侧连接泄漏 */
  {
    hspi_cmd_header_t hdr; size_t rn = 0;
    hspi_transact(HSPI_CMD_WRITE_DL_ABORT, 0, nullptr, 0, &hdr, s_rx, sizeof(s_rx), &rn);
  }
  return false;
}
