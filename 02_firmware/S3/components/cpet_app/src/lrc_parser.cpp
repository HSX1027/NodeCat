/**
 * @file lrc_parser.cpp
 * @brief 标准 `.lrc` 同步歌词解析与 O(log N) 查找实现
 */

#include "lrc_parser.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void lrc_doc_init(lrc_doc_t* doc) {
    if (!doc) return;
    memset(doc, 0, sizeof(*doc));
}

static bool parse_digits(const char* p, size_t n, uint32_t* out_val) {
    if (!p || n == 0) return false;
    uint32_t v = 0;
    for (size_t i = 0; i < n; ++i) {
        if (p[i] < '0' || p[i] > '9') return false;
        v = v * 10u + (uint32_t)(p[i] - '0');
    }
    *out_val = v;
    return true;
}

/* 解析形如 `mm:ss` / `mm:ss.x` / `mm:ss.xx` / `mm:ss.xxx`（不含外层方括号） */
static bool parse_time_tag(const char* s, size_t len, uint32_t* out_ms) {
    if (!s || len < 4) return false;
    const char* colon = (const char*)memchr(s, ':', len);
    if (!colon) return false;

    size_t m_len = (size_t)(colon - s);
    if (m_len == 0 || m_len > 4) return false;
    uint32_t mins = 0;
    if (!parse_digits(s, m_len, &mins)) return false;

    const char* sec_p = colon + 1;
    size_t rem = len - m_len - 1;
    if (rem == 0) return false;

    const char* dot = (const char*)memchr(sec_p, '.', rem);
    size_t s_len = dot ? (size_t)(dot - sec_p) : rem;
    if (s_len == 0 || s_len > 2) return false;

    uint32_t secs = 0;
    if (!parse_digits(sec_p, s_len, &secs) || secs >= 60u) return false;

    uint32_t ms_part = 0;
    if (dot) {
        size_t f_len = rem - s_len - 1;
        if (f_len == 0 || f_len > 3) return false;
        uint32_t raw_f = 0;
        if (!parse_digits(dot + 1, f_len, &raw_f)) return false;
        if (f_len == 1)      ms_part = raw_f * 100u;
        else if (f_len == 2) ms_part = raw_f * 10u;
        else                 ms_part = raw_f;
    }

    *out_ms = (mins * 60u + secs) * 1000u + ms_part;
    return true;
}

static void copy_trimmed(char* dst, size_t cap, const char* src, size_t len) {
    if (!dst || cap == 0) return;
    while (len > 0 && (*src == ' ' || *src == '\t')) { ++src; --len; }
    while (len > 0 && (src[len - 1] == ' ' || src[len - 1] == '\t')) { --len; }
    if (len >= cap) len = cap - 1;
    if (len > 0) memcpy(dst, src, len);
    dst[len] = '\0';
}

static bool pool_append(lrc_doc_t* doc, const char* text, size_t len,
                        uint16_t* out_off, uint16_t* out_len) {
    if (len > 255u) len = 255u;
    if ((size_t)doc->pool_used + len + 1u > LRC_TEXT_POOL_BYTES) {
        return false;
    }
    *out_off = doc->pool_used;
    *out_len = (uint16_t)len;
    if (len > 0) {
        memcpy(doc->text_pool + doc->pool_used, text, len);
    }
    doc->text_pool[doc->pool_used + len] = '\0';
    doc->pool_used = (uint16_t)(doc->pool_used + len + 1u);
    return true;
}

static void handle_meta_tag(lrc_doc_t* doc, const char* tag, size_t len) {
    const char* colon = (const char*)memchr(tag, ':', len);
    if (!colon) return;
    size_t klen = (size_t)(colon - tag);
    const char* val = colon + 1;
    size_t vlen = len - klen - 1;

    if (klen == 2 && strncasecmp(tag, "ti", 2) == 0) {
        copy_trimmed(doc->title, sizeof(doc->title), val, vlen);
    } else if (klen == 2 && strncasecmp(tag, "ar", 2) == 0) {
        copy_trimmed(doc->artist, sizeof(doc->artist), val, vlen);
    } else if (klen == 2 && strncasecmp(tag, "al", 2) == 0) {
        copy_trimmed(doc->album, sizeof(doc->album), val, vlen);
    } else if (klen == 6 && strncasecmp(tag, "offset", 6) == 0) {
        char num_buf[24];
        copy_trimmed(num_buf, sizeof(num_buf), val, vlen);
        if (num_buf[0] != '\0') {
            doc->offset_ms = (int32_t)strtol(num_buf, NULL, 10);
        }
    }
}

/* 插入排序保持时间相同行的原有出现顺序稳定 */
static void sort_lines_stable(lrc_doc_t* doc) {
    for (uint16_t i = 1; i < doc->line_count; ++i) {
        lrc_line_t key = doc->lines[i];
        int j = (int)i - 1;
        while (j >= 0 && doc->lines[j].time_ms > key.time_ms) {
            doc->lines[j + 1] = doc->lines[j];
            --j;
        }
        doc->lines[j + 1] = key;
    }
}

int lrc_parse_buffer(lrc_doc_t* doc, const char* buf, size_t len) {
    if (!doc) return -1;
    lrc_doc_init(doc);
    if (!buf || len == 0) return 0;

    /* 剥离 UTF-8 BOM (EF BB BF) */
    size_t pos = 0;
    if (len >= 3 &&
        (unsigned char)buf[0] == 0xEF &&
        (unsigned char)buf[1] == 0xBB &&
        (unsigned char)buf[2] == 0xBF) {
        pos = 3;
    }

    while (pos < len) {
        /* 定位行尾 (\r\n / \n / \r) */
        size_t line_start = pos;
        while (pos < len && buf[pos] != '\n' && buf[pos] != '\r') {
            ++pos;
        }
        size_t line_len = pos - line_start;
        if (pos < len && buf[pos] == '\r') ++pos;
        if (pos < len && buf[pos] == '\n') ++pos;

        const char* line = buf + line_start;
        while (line_len > 0 && (*line == ' ' || *line == '\t')) { ++line; --line_len; }
        if (line_len == 0) continue;

        /* 收集本行行首所有连续时间戳标签，并处理独立元信息标签 */
        uint32_t row_times[16];
        size_t   row_time_count = 0;
        size_t   cur = 0;

        while (cur < line_len && line[cur] == '[') {
            const char* close = (const char*)memchr(line + cur + 1, ']', line_len - cur - 1);
            if (!close) break;
            const char* inner = line + cur + 1;
            size_t inner_len = (size_t)(close - inner);

            uint32_t ms = 0;
            if (parse_time_tag(inner, inner_len, &ms)) {
                if (row_time_count < sizeof(row_times) / sizeof(row_times[0])) {
                    row_times[row_time_count++] = ms;
                }
            } else {
                handle_meta_tag(doc, inner, inner_len);
            }
            cur = (size_t)(close - line) + 1u;
            while (cur < line_len && (line[cur] == ' ' || line[cur] == '\t')) {
                ++cur;
            }
        }

        if (row_time_count == 0) continue;

        /* 清理正文首尾空白并追加进扁平文本池（多时间戳共享同一段 text_pool 字符串） */
        char clean_buf[256];
        size_t raw_txt_len = (cur < line_len) ? (line_len - cur) : 0;
        copy_trimmed(clean_buf, sizeof(clean_buf), line + cur, raw_txt_len);
        size_t clean_len = strlen(clean_buf);

        uint16_t off = 0, stored_len = 0;
        if (!pool_append(doc, clean_buf, clean_len, &off, &stored_len)) {
            break; /* 文本池已满，安全终止解析 */
        }

        for (size_t k = 0; k < row_time_count; ++k) {
            if (doc->line_count >= LRC_MAX_LINES) break;
            doc->lines[doc->line_count].time_ms  = row_times[k];
            doc->lines[doc->line_count].text_off = off;
            doc->lines[doc->line_count].text_len = stored_len;
            doc->line_count++;
        }
    }

    /* 若在解析过程中读到了 [offset:±ms]（可能出现在尾部或头部），统一应用时间补偿并稳定排序 */
    if (doc->offset_ms != 0) {
        for (uint16_t i = 0; i < doc->line_count; ++i) {
            int64_t adj = (int64_t)doc->lines[i].time_ms + (int64_t)doc->offset_ms;
            if (adj < 0) adj = 0;
            doc->lines[i].time_ms = (uint32_t)adj;
        }
    }
    sort_lines_stable(doc);
    doc->loaded = (doc->line_count > 0);
    return (int)doc->line_count;
}

bool lrc_load_file(lrc_doc_t* doc, const char* lrc_path) {
    if (!doc) return false;
    lrc_doc_init(doc);
    if (!lrc_path || lrc_path[0] == '\0') return false;

    FILE* fp = fopen(lrc_path, "rb");
    if (!fp) return false;

    static constexpr size_t MAX_FILE_READ = 32768u;
    char* tmp = (char*)malloc(MAX_FILE_READ + 1u);
    if (!tmp) {
        fclose(fp);
        return false;
    }

    size_t n = fread(tmp, 1, MAX_FILE_READ, fp);
    fclose(fp);
    tmp[n] = '\0';

    int count = lrc_parse_buffer(doc, tmp, n);
    free(tmp);
    return count > 0;
}

size_t lrc_build_candidate_paths(const char* audio_path,
                                 char out_paths[][LRC_PATH_MAX],
                                 size_t max_candidates) {
    if (!audio_path || audio_path[0] == '\0' || !out_paths || max_candidates == 0) {
        return 0;
    }

    const char* slash = strrchr(audio_path, '/');
    const char* bslash = strrchr(audio_path, '\\');
    if (bslash && (!slash || bslash > slash)) slash = bslash;
    const char* base_name = slash ? (slash + 1) : audio_path;
    if (base_name[0] == '\0') return 0;

    const char* dot = strrchr(base_name, '.');
    size_t stem_len = dot ? (size_t)(dot - base_name) : strlen(base_name);
    if (stem_len == 0) return 0;

    size_t written = 0;

    /* 候选 0：同目录同名 `.lrc` */
    if (written < max_candidates) {
        size_t dir_len = (size_t)(base_name - audio_path);
        int n = snprintf(out_paths[written], LRC_PATH_MAX, "%.*s%.*s.lrc",
                         (int)dir_len, audio_path,
                         (int)stem_len, base_name);
        if (n > 0 && n < LRC_PATH_MAX) {
            written++;
        }
    }

    /* 候选 1：兼容 `/sdcard/lyrics/<同名>.lrc` */
    if (written < max_candidates) {
        char alt[LRC_PATH_MAX];
        int n = snprintf(alt, sizeof(alt), "/sdcard/lyrics/%.*s.lrc",
                         (int)stem_len, base_name);
        if (n > 0 && n < LRC_PATH_MAX) {
            if (written == 0 || strcmp(alt, out_paths[0]) != 0) {
                snprintf(out_paths[written], LRC_PATH_MAX, "%s", alt);
                written++;
            }
        }
    }

    return written;
}

bool lrc_load_for_audio(lrc_doc_t* doc,
                        const char* audio_path,
                        char* out_found_path,
                        size_t found_cap) {
    if (out_found_path && found_cap > 0) out_found_path[0] = '\0';
    if (!doc || !audio_path || audio_path[0] == '\0') return false;

    char cands[2][LRC_PATH_MAX];
    size_t n = lrc_build_candidate_paths(audio_path, cands, 2);
    for (size_t i = 0; i < n; ++i) {
        if (lrc_load_file(doc, cands[i])) {
            if (out_found_path && found_cap > 0) {
                snprintf(out_found_path, found_cap, "%s", cands[i]);
            }
            return true;
        }
    }
    return false;
}

int lrc_find_line(const lrc_doc_t* doc, uint32_t elapsed_ms) {
    if (!doc || doc->line_count == 0) return -1;
    if (elapsed_ms < doc->lines[0].time_ms) return -1;

    int lo = 0;
    int hi = (int)doc->line_count - 1;
    int ans = 0;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (doc->lines[mid].time_ms <= elapsed_ms) {
            ans = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return ans;
}

const char* lrc_line_text(const lrc_doc_t* doc, int idx) {
    if (!doc || idx < 0 || idx >= (int)doc->line_count) return "";
    uint16_t off = doc->lines[idx].text_off;
    if (off >= LRC_TEXT_POOL_BYTES) return "";
    return doc->text_pool + off;
}

void lrc_get_window(const lrc_doc_t* doc, uint32_t elapsed_ms, lrc_window_t* out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    for (int i = 0; i < LRC_WINDOW_LINES; ++i) {
        out->lines[i] = "";
        out->valid[i] = false;
    }
    if (!doc || doc->line_count == 0) {
        out->current_idx = -1;
        out->total_lines = 0;
        return;
    }

    int cur = lrc_find_line(doc, elapsed_ms);
    out->current_idx = cur;
    out->total_lines = doc->line_count;

    /* 若尚未到第一句（cur == -1），将第 0、1 句预显示在 cur+1 / cur+2 位置 */
    for (int slot = 0; slot < LRC_WINDOW_LINES; ++slot) {
        int target = cur + (slot - 2);
        if (target >= 0 && target < (int)doc->line_count) {
            out->lines[slot] = lrc_line_text(doc, target);
            out->valid[slot] = true;
        }
    }
}
