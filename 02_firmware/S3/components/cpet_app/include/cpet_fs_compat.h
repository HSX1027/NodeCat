#pragma once
/**
 * @file cpet_fs_compat.h
 * @brief Arduino 文件系统 → ESP-IDF 兼容垫层（LittleFS / File）
 *
 * 目的：让 `program_store` / `app_session` 这类用 Arduino `LittleFS` API 的
 *       业务文件**零改动**跑在 ESP-IDF 上。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 映射
 * ══════════════════════════════════════════════════════════════════════════
 *   LittleFS.begin()             →  esp_littlefs 挂载 "/littlefs"
 *   LittleFS.open(path, "r"/"w") →  CpetFile（包一层 FILE*）
 *   File.read() / write()        →  fread / fwrite
 *   File.readString()            →  读全文到 String
 *   File.print() / println()     →  fprintf
 *   File.size() / name()         →  ftell / 路径
 *   File.close() / operator bool →  fclose / 句柄有效
 *   LittleFS.exists/remove/rename → access/remove/rename
 *
 * ⚠️ 路径约定：业务代码里的小写路径（如 "/apps/x.json"）会被**自动**加上
 *    挂载前缀 "/littlefs"。这样 Arduino 代码无需改动。
 *
 * 📌 本层是**迁移过渡用**。P4 阶段建议直接调 esp_littlefs / stdio。
 */

#include "cpet_compat.h"
#include <stdio.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_littlefs.h"
#include "esp_log.h"

/* ══════════════════════════════════════════════════════════════════════════
 * 挂载点
 * ══════════════════════════════════════════════════════════════════════════ */
#define CPET_LFS_MOUNT   "/littlefs"
#define CPET_LFS_PART    "littlefs"     /* 对应 partitions.csv 的分区名 */

/** 把业务路径规范到挂载点下 */
static inline void cpet_fs_path(char* out, size_t cap, const char* p) {
    if (!p) { out[0] = 0; return; }
    if (strncmp(p, CPET_LFS_MOUNT, strlen(CPET_LFS_MOUNT)) == 0) {
        snprintf(out, cap, "%s", p);                     /* 已带前缀 */
    } else if (p[0] == '/') {
        snprintf(out, cap, "%s%s", CPET_LFS_MOUNT, p);
    } else {
        snprintf(out, cap, "%s/%s", CPET_LFS_MOUNT, p);
    }
}

/* ══════════════════════════════════════════════════════════════════════════
 * File —— 薄封装 stdio
 * ══════════════════════════════════════════════════════════════════════════ */
class File {
public:
    File() = default;
    explicit File(FILE* f, const char* path = "") : f_(f) {
        if (path) { strncpy(path_, path, sizeof(path_) - 1); }
    }
    ~File() { close(); }

    /* 禁止**拷贝**（FILE* 独占），但允许**移动赋值** ——
     * 业务代码里有 `f = dir.openNextFile();` 这种写法，
     * 需要 operator= 可用（走移动语义，安全）。*/
    File(const File&) = delete;
    File& operator=(const File&) = delete;

    File(File&& o) noexcept : f_(o.f_), dir_(o.dir_) {
        strncpy(path_, o.path_, sizeof(path_) - 1);
        o.f_ = nullptr;
        o.dir_ = nullptr;
    }
    File& operator=(File&& o) noexcept {
        if (this != &o) {
            close();
            f_   = o.f_;
            dir_ = o.dir_;
            strncpy(path_, o.path_, sizeof(path_) - 1);
            o.f_ = nullptr;
            o.dir_ = nullptr;
        }
        return *this;
    }

    operator bool() const { return f_ != nullptr; }
    bool operator!() const { return f_ == nullptr; }

    /* 🔴 必须同时提供三个 write 重载：
     *   ArduinoJson 的 Writer<TDestination>::write(uint8_t) 调 `dest_->write(c)`。
     *   若缺 `write(uint8_t)`，编译器会把 uint8_t 隐式转成 const char* 去匹配
     *   `write(const char*)`，报 "invalid conversion from 'uint8_t' to 'const char*'"
     *   （现象出现在 ArduinoJson/Serialization/Writer.hpp:18）。*/
    size_t write(uint8_t c) {
        return f_ ? fwrite(&c, 1, 1, f_) : 0;
    }
    size_t write(const uint8_t* buf, size_t n) {
        return f_ ? fwrite(buf, 1, n, f_) : 0;
    }
    size_t write(const char* s) { return s ? write((const uint8_t*)s, strlen(s)) : 0; }

    int read() { return f_ ? fgetc(f_) : -1; }
    size_t read(uint8_t* buf, size_t n) { return f_ ? fread(buf, 1, n, f_) : 0; }

    /** 读到文件尾（Arduino 常用）*/
    String readString() {
        String s;
        if (!f_) return s;
        char buf[256];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f_)) > 0) s.append(buf, n);
        return s;
    }

    size_t print(const char* s)  { return f_ ? fputs(s ? s : "", f_) : 0; }
    size_t print(const String& s){ return print(s.c_str()); }
    size_t println(const char* s){ return print(s) + print("\n"); }
    size_t println(const String& s) { return println(s.c_str()); }
    size_t println() { return print("\n"); }

    int printf(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
        if (!f_) return 0;
        va_list ap; va_start(ap, fmt);
        int n = vfprintf(f_, fmt, ap);
        va_end(ap);
        return n;
    }

    size_t size() {
        if (!f_) return 0;
        long cur = ftell(f_);
        fseek(f_, 0, SEEK_END);
        long end = ftell(f_);
        fseek(f_, cur, SEEK_SET);
        return (size_t)(end < 0 ? 0 : end);
    }

    const char* name() const { return path_; }
    void flush() { if (f_) fflush(f_); }

    /* ── 目录遍历（Arduino File::openNextFile）──
     * 业务代码（app_session）用它来扫描目录。
     * 这里用 POSIX opendir/readdir 实现，File 对象同时持目录句柄。*/
    File openNextFile(const char* mode = "r") {
        if (!dir_) {
            char full[160];
            cpet_fs_path(full, sizeof(full), path_);
            dir_ = opendir(full);
            if (!dir_) return File();
        }
        struct dirent* de;
        while ((de = readdir(dir_)) != nullptr) {
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
            /* 缓冲区要能容纳 path_(96) + '/' + d_name(最多 255) + NUL ⇒ 取 384 */
            char sub[384];
            snprintf(sub, sizeof(sub), "%s/%s", path_, de->d_name);
            return open_(sub, mode);
        }
        return File();   /* 遍历结束 */
    }

    bool isDirectory() {
        char full[160];
        cpet_fs_path(full, sizeof(full), path_);
        struct stat st;
        return stat(full, &st) == 0 && S_ISDIR(st.st_mode);
    }

    void close() {
        if (dir_) { closedir(dir_); dir_ = nullptr; }
        if (f_)   { fclose(f_);     f_ = nullptr; }
    }

private:
    FILE* f_ = nullptr;
    DIR*  dir_ = nullptr;
    char  path_[96] = {};

    /* 内部：按路径开文件（不做挂载前缀二次处理）*/
    static File open_(const char* p, const char* mode) {
        FILE* f = fopen(p, mode);   /* p 已含挂载前缀 */
        if (!f) return File();
        return File(f, p);
    }
};

/* ══════════════════════════════════════════════════════════════════════════
 * LittleFS —— esp_littlefs 的 Arduino 风格外壳
 * ══════════════════════════════════════════════════════════════════════════ */
class CpetLittleFS {
public:
    bool begin(bool formatOnFail = false) {
        if (mounted_) return true;
        esp_vfs_littlefs_conf_t cfg = {};
        cfg.base_path          = CPET_LFS_MOUNT;
        cfg.partition_label    = CPET_LFS_PART;
        cfg.format_if_mount_failed = formatOnFail;
        cfg.dont_mount         = false;

        esp_err_t e = esp_vfs_littlefs_register(&cfg);
        if (e != ESP_OK) {
            ESP_LOGE("LFS", "挂载失败 (%s)：分区 '%s' 是否存在？先跑 idf.py partition-table",
                     esp_err_to_name(e), CPET_LFS_PART);
            mounted_ = false;
            return false;
        }
        size_t total = 0, used = 0;
        esp_littlefs_info(CPET_LFS_PART, &total, &used);
        ESP_LOGI("LFS", "已挂载 %s  总量 %u KB / 已用 %u KB",
                 CPET_LFS_MOUNT, (unsigned)(total / 1024), (unsigned)(used / 1024));
        mounted_ = true;
        return true;
    }

    void end() {
        if (mounted_) { esp_vfs_littlefs_unregister(CPET_LFS_PART); mounted_ = false; }
    }

    File open(const char* path, const char* mode = "r") {
        char full[160];
        cpet_fs_path(full, sizeof(full), path);
        FILE* f = fopen(full, mode);
        if (!f) return File();
        return File(f, path);
    }

    bool exists(const char* path) {
        char full[160];
        cpet_fs_path(full, sizeof(full), path);
        struct stat st;
        return stat(full, &st) == 0;
    }

    bool remove(const char* path) {
        char full[160];
        cpet_fs_path(full, sizeof(full), path);
        return ::remove(full) == 0;
    }

    bool rename(const char* from, const char* to) {
        char a[160], b[160];
        cpet_fs_path(a, sizeof(a), from);
        cpet_fs_path(b, sizeof(b), to);
        return ::rename(a, b) == 0;
    }

    bool mkdir(const char* path) {
        char full[160];
        cpet_fs_path(full, sizeof(full), path);
        return ::mkdir(full, 0777) == 0 || exists(path);   /* 已存在也算成功 */
    }

    bool mounted() const { return mounted_; }

private:
    bool mounted_ = false;
};

extern CpetLittleFS LittleFS;
