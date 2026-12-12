#ifndef CPET_UTF8_SAFE_H
#define CPET_UTF8_SAFE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 校验首字节起是否为合法的 1/2/3/4 字节 UTF-8 码点序列（零截断/零过长/零代理区）。
 * @return 1..4 表示合法序列字节数；0 表示非法或截断序列。
 */
static inline size_t cpet_utf8_seq_len(const unsigned char* s) {
    if (!s || s[0] == '\0') return 0u;
    const unsigned char b0 = s[0];
    if (b0 < 0x80u) {
        return 1u;
    }
    if (b0 >= 0xC2u && b0 <= 0xDFu) {
        if ((s[1] & 0xC0u) == 0x80u) return 2u;
        return 0u;
    }
    if (b0 >= 0xE0u && b0 <= 0xEFu) {
        const unsigned char b1 = s[1];
        if ((b1 & 0xC0u) != 0x80u) return 0u;
        const unsigned char b2 = s[2];
        if ((b2 & 0xC0u) != 0x80u) return 0u;
        if (b0 == 0xE0u && b1 < 0xA0u) return 0u;  /* 过长编码 */
        if (b0 == 0xEDu && b1 >= 0xA0u) return 0u; /* UTF-16 代理区 U+D800..U+DFFF */
        return 3u;
    }
    if (b0 >= 0xF0u && b0 <= 0xF4u) {
        const unsigned char b1 = s[1];
        if ((b1 & 0xC0u) != 0x80u) return 0u;
        const unsigned char b2 = s[2];
        if ((b2 & 0xC0u) != 0x80u) return 0u;
        const unsigned char b3 = s[3];
        if ((b3 & 0xC0u) != 0x80u) return 0u;
        if (b0 == 0xF0u && b1 < 0x90u) return 0u;  /* 过长编码 */
        if (b0 == 0xF4u && b1 > 0x8Fu) return 0u;  /* > U+10FFFF */
        return 4u;
    }
    return 0u;
}

/**
 * @brief 逐码点校验并安全拷贝 UTF-8 字符串，跳过孤立续字节/截断尾字节/非法控制字符，
 *        且永不在多字节 UTF-8 字符中间截断。
 */
static inline size_t cpet_utf8_sanitize_copy(char* dst, size_t cap, const char* src, bool allow_ctrl_ws) {
    if (!dst || cap == 0u) return 0u;
    if (!src) {
        dst[0] = '\0';
        return 0u;
    }
    const unsigned char* p = (const unsigned char*)src;
    size_t w = 0u;
    while (*p != '\0' && w + 1u < cap) {
        const unsigned char c = *p;
        if (c < 0x80u) {
            const bool is_ws = (c == '\t' || c == '\n' || c == '\r');
            if ((c < 0x20u && !(allow_ctrl_ws && is_ws)) || c == 0x7Fu) {
                ++p;
                continue;
            }
            dst[w++] = (char)c;
            ++p;
            continue;
        }
        const size_t clen = cpet_utf8_seq_len(p);
        if (clen == 0u) {
            ++p; /* 跳过非法/孤立续字节/残缺首字节 */
            continue;
        }
        if (w + clen >= cap) {
            break; /* 避免把多字节字符截成半个 */
        }
        for (size_t k = 0u; k < clen; ++k) {
            dst[w++] = (char)p[k];
        }
        p += clen;
    }
    dst[w] = '\0';
    return w;
}

/**
 * @brief 就地清洗并裁剪残缺 UTF-8 字节与非法控制字符（结果长度 <= 原长）。
 */
static inline size_t cpet_utf8_sanitize_inplace(char* buf, bool allow_ctrl_ws) {
    if (!buf) return 0u;
    const unsigned char* p = (const unsigned char*)buf;
    size_t w = 0u;
    while (*p != '\0') {
        const unsigned char c = *p;
        if (c < 0x80u) {
            const bool is_ws = (c == '\t' || c == '\n' || c == '\r');
            if ((c < 0x20u && !(allow_ctrl_ws && is_ws)) || c == 0x7Fu) {
                ++p;
                continue;
            }
            buf[w++] = (char)c;
            ++p;
            continue;
        }
        const size_t clen = cpet_utf8_seq_len(p);
        if (clen == 0u) {
            ++p;
            continue;
        }
        for (size_t k = 0u; k < clen; ++k) {
            buf[w++] = (char)p[k];
        }
        p += clen;
    }
    buf[w] = '\0';
    return w;
}

#ifdef __cplusplus
}
#endif

#endif /* CPET_UTF8_SAFE_H */
