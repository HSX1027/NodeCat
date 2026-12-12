/**
 * @file media_downloader.h
 * @brief S3 侧下载编排：请求 PICO 流式下载 → 落 TF 卡（媒体库）。
 *
 * 完整链路（MIG(ML-0150)）：
 *   S3                                        PICO                    互联网
 *   media_download() ─┐
 *     ① WRITE_DL_BEGIN {url,type,expect} ──▶ pico_net_dl_begin ──▶ HTTP GET
 *     ② 循环 READ_DL_DATA(param=want) ─────▶ pico_net_dl_read  ◀── 数据流
 *        └─ media_writer_write(8B 头之后的数据)  → TF 卡 .part
 *     ③ 收到 EOF → media_writer_commit()（fsync + rename）
 *     ④ 任何失败 → media_writer_abort() + WRITE_DL_ABORT
 *
 * 设计原则：
 *   · **背压天然存在**：S3 不来拉，PICO 就不读 ⇒ 不会撑爆 PICO 的 RAM；
 *   · **流式**：S3 侧不整体缓存文件（音乐可达 32 MB），逐块落盘；
 *   · **可测**：落盘策略在 media_download_core（53 项宿主测试）；
 *     本文件只负责"HSPI 事务 → 写文件"的编排，无法在宿主测试（需硬件）。
 */
#ifndef MEDIA_DOWNLOADER_H
#define MEDIA_DOWNLOADER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "media_store.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  bool     ok;
  uint32_t bytes;        /* 实收字节数 */
  uint32_t chunks;       /* 块数 */
  int      http_status;  /* 最后一次 HTTP 状态（诊断） */
  char     path[192];    /* 落盘后的正式路径 */
  char     err[96];      /* 失败原因（人可读） */
} media_dl_result_t;

/**
 * @brief 下载一个媒体文件并存到 TF 卡。
 *
 * @param url       完整 URL（http/https）
 * @param type      媒体类型（决定子目录与扩展名白名单）
 * @param index     文件名序号（0..999，用于排序）
 * @param name      文件名（扩展名须与类型匹配；会被清洗）
 * @param expect    预期字节数（0 = 未知）
 * @param timeout_ms 每次 HSPI 取块的等待上限
 * @param out       结果
 * @return true = 成功落盘
 *
 * ⚠️ 需要 TF 卡已挂载且 `media_store_init()` 已成功；否则直接失败。
 */
bool media_download(const char* url, media_type_t type, uint16_t index, const char* name,
                    uint32_t expect, int timeout_ms, media_dl_result_t* out);

#ifdef __cplusplus
}
#endif

#endif  /* MEDIA_DOWNLOADER_H */
