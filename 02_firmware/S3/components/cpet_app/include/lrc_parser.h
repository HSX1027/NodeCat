/**
 * @file lrc_parser.h
 * @brief 标准 `.lrc` 同步歌词解析与 O(log N) 时间轴查找引擎（纯逻辑，PSRAM 友好）
 *
 * 特性：
 *   1. 自动路径推导：按音频路径推导同名 `.lrc`（如 `/sdcard/media/music/a.mp3` ->
 *      `/sdcard/media/music/a.lrc`），同时兼容 `/sdcard/lyrics/<同名>.lrc` 回退；
 *   2. 完整格式兼容：支持 `[mm:ss.xx]`、`[mm:ss.xxx]`、`[mm:ss.x]`、`[mm:ss]`、
 *      一行多时间戳（`[00:12.30][01:25.40]副歌`）、UTF-8 BOM 自动剥离、
 *      `[ti:]` / `[ar:]` / `[al:]` 元信息解析与 `[offset:±ms]` 时间补偿；
 *   3. 固定扁平内存布局（256 行 / 16KB 文本池 ≈ 18.6KB），可直接置于 PSRAM (`EXT_RAM_BSS_ATTR`)，
 *      零动态每行 malloc，不占内部 SRAM；
 *   4. O(log N) 二分查找当前歌词行，并直接产出居中高亮 5 行上下文窗口（cur-2 .. cur+2）。
 */

#ifndef CPET_LRC_PARSER_H
#define CPET_LRC_PARSER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LRC_MAX_LINES        256
#define LRC_TEXT_POOL_BYTES  16384
#define LRC_META_LEN         64
#define LRC_PATH_MAX         280
#define LRC_WINDOW_LINES     5

typedef struct {
    uint32_t time_ms;   /**< 补偿并排序后的有效时间戳（毫秒） */
    uint16_t text_off;  /**< 在 text_pool 中的偏移 */
    uint16_t text_len;  /**< 歌词文本字节长度（不含结尾 '\0'） */
} lrc_line_t;

typedef struct {
    bool       loaded;
    uint16_t   line_count;
    uint16_t   pool_used;
    int32_t    offset_ms;                 /**< 来自 [offset:±ms]，effective = max(0, tag_ms + offset_ms) */
    char       title[LRC_META_LEN];       /**< 可选 [ti:] */
    char       artist[LRC_META_LEN];      /**< 可选 [ar:] */
    char       album[LRC_META_LEN];       /**< 可选 [al:] */
    lrc_line_t lines[LRC_MAX_LINES];
    char       text_pool[LRC_TEXT_POOL_BYTES];
} lrc_doc_t;

typedef struct {
    int32_t     current_idx;                /**< 当前高亮行下标，-1 表示尚未到首句或无歌词 */
    uint16_t    total_lines;
    const char* lines[LRC_WINDOW_LINES];    /**< [0]=cur-2, [1]=cur-1, [2]=cur, [3]=cur+1, [4]=cur+2 */
    bool        valid[LRC_WINDOW_LINES];    /**< 对应窗口槽位是否存在真实歌词行 */
} lrc_window_t;

/** 初始化/清空 lrc_doc_t */
void lrc_doc_init(lrc_doc_t* doc);

/**
 * @brief 从内存缓冲解析 `.lrc` 文本。
 * @return 解析得到的有效时间行数（>=0）；参数非法返回 -1。
 */
int lrc_parse_buffer(lrc_doc_t* doc, const char* buf, size_t len);

/**
 * @brief 从文件加载并解析 `.lrc`（单文件读取上限受文本池制约，安全有界）。
 * @return true = 文件可读且至少解析到 1 行或有效头；false = 打开失败或无有效时间行
 */
bool lrc_load_file(lrc_doc_t* doc, const char* lrc_path);

/**
 * @brief 根据音频文件路径生成候选 `.lrc` 路径：
 *   [0] 同目录同名 `.lrc`（如 `/sdcard/media/music/song.mp3` -> `/sdcard/media/music/song.lrc`）
 *   [1] `/sdcard/lyrics/<同名>.lrc`
 * @return 写入的候选路径条数（0..max_candidates）
 */
size_t lrc_build_candidate_paths(const char* audio_path,
                                 char out_paths[][LRC_PATH_MAX],
                                 size_t max_candidates);

/**
 * @brief 自动查找并加载音频文件对应的 `.lrc` 歌词。
 * @param out_found_path 可选（可传 NULL），返回实际命中的 `.lrc` 路径
 * @return true = 找到且成功解析至少 1 行时间歌词
 */
bool lrc_load_for_audio(lrc_doc_t* doc,
                        const char* audio_path,
                        char* out_found_path,
                        size_t found_cap);

/**
 * @brief O(log N) 二分查找 `elapsed_ms` 对应的当前歌词行索引。
 * @return 行索引 `0..line_count-1`；若无歌词或尚在首句之前返回 -1。
 */
int lrc_find_line(const lrc_doc_t* doc, uint32_t elapsed_ms);

/** 获取指定行文本（越界安全返回 ""） */
const char* lrc_line_text(const lrc_doc_t* doc, int idx);

/**
 * @brief 获取 `elapsed_ms` 对应的 5 行歌词上下文窗口（cur-2 .. cur+2，下标 2 为当前句）。
 */
void lrc_get_window(const lrc_doc_t* doc, uint32_t elapsed_ms, lrc_window_t* out);

#ifdef __cplusplus
}
#endif

#endif /* CPET_LRC_PARSER_H */
