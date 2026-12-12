#ifndef CPET_DICT_PACK_FMT_H
#define CPET_DICT_PACK_FMT_H

/**
 * @file cpet_dict_pack_fmt.h
 * @brief CyberPet S3 `dict` 分区零堆内存只读模糊拼音词典格式 (`CPPY` v1)
 *
 * 分区布局建议（位于低 16MB 可 mmap 区域）：
 *   dict, data, 0x42, 0xEF0000, 0x40000    (256 KB = 262,144 B)
 *
 * 设计要点：
 *   1. `bucket[26]` 按拼音紧凑串首字母 `'a'..'z'` 分桶，每桶记录 `(start_idx, count)`；
 *   2. 桶内按 `(py_compact 字典序, freq 降序)` 排列；
 *   3. `entries_off`、`str_pool_off` 以及每条字符串的 `py_off` / `word_off` 均 **4 字节对齐**、
 *      小端序、NUL 结尾，可直接经 `esp_partition_mmap` 只读访问，**零额外堆内存**；
 *   4. `pinyin_engine_query_alpha()` 只需遍历首字母 `clean[0]` 及其 QWERTY 邻键对应的 5~7 个桶，
 *      无需线性扫全表。
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CPPY_MAGIC        0x59505043u  /* "CPPY" little-endian */
#define CPPY_VERSION      1u
#define CPPY_MAX_PART_SZ  0x40000u     /* 256 KB = 262,144 B */

typedef struct __attribute__((packed)) {
    uint16_t start_idx;        /* 该首字母在 entries[] 中的起始下标 */
    uint16_t count;            /* 该首字母包含词条数 */
} cppy_bucket_t;               /* 4 bytes */

typedef struct __attribute__((packed)) {
    uint32_t py_off;           /* 相对包头偏移 (4B 对齐)，紧凑小写拼音串，如 "nihao\0" */
    uint32_t word_off;         /* 相对包头偏移 (4B 对齐)，UTF-8 汉字/词组，如 "你好\0" */
    uint16_t freq;             /* 归一化词频权重 (700..1300，对齐 kBuiltinDict 尺度) */
    uint8_t  py_len;           /* py_compact 字符串长度 (1..31) */
    uint8_t  split_pos;        /* 0=单字；>0 表示双字词首音节长度（如 "nihao" -> 2） */
} cppy_entry_t;                /* 12 bytes */

typedef struct __attribute__((packed)) {
    uint32_t magic;            /* CPPY_MAGIC */
    uint16_t version;          /* CPPY_VERSION */
    uint16_t flags;            /* bit0: 1=含单字+双字词 */
    uint32_t entry_count;      /* entries[] 总条数 */
    uint32_t single_count;     /* 其中单字条数（统计用） */
    uint32_t phrase_count;     /* 其中双字词条数（统计用） */
    uint32_t entries_off;      /* cppy_entry_t[entry_count] 偏移 (4B 对齐) */
    uint32_t str_pool_off;     /* 去重 4B 对齐字符串池起始偏移 */
    uint32_t total_bytes;      /* 整个 dict_pack.bin 精确字节数 (<= CPPY_MAX_PART_SZ) */
    uint32_t crc32;            /* 从 entries_off 到 total_bytes 的 CRC32 */
    cppy_bucket_t buckets[26]; /* 'a'..'z' 首字母分桶索引 */
} cppy_header_t;               /* 36 + 104 = 140 bytes */

#ifdef __cplusplus
}
#endif

#endif /* CPET_DICT_PACK_FMT_H */
