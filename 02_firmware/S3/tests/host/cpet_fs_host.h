#ifndef CPET_FS_HOST_H
#define CPET_FS_HOST_H

/**
 * @file cpet_fs_host.h
 * @brief 宿主机用的**内存文件系统**，接口与 `cpet_fs_compat.h` 的
 *        `LittleFS` / `File` 一致 ⇒ `program_store.cpp` 可以**原样**在宿主上编译。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么需要它
 * ══════════════════════════════════════════════════════════════════════════
 * `program_store.cpp` 是 AI 自编程链路里**唯一没有宿主测试的核心模块** ——
 * 版本环、原子换装、崩溃回滚、开机禁令全在里面，而它 include 的
 * `cpet_fs_compat.h` 拖着 `esp_littlefs.h` ⇒ 宿主上编译不了。
 *
 * 于是本工程**改过它十几次，一次都没在宿主上跑过**：
 * 回滚把 active/prev 对调、`crashed` 数组、`boot_blocked` 落盘、
 * `list()` 的字段…… 全靠"编译过了"和真机。
 *
 * 这个垫层把"文件系统"换成内存实现，于是那些**状态机**可以被逐条断言。
 * 它测不到"LittleFS 真的会掉电丢数据"，但能测到**我们自己的逻辑对不对** ——
 * 而后者才是改坏的地方。
 *
 * ⚠️ 语义对齐要点（与 cpet_fs_compat.h 一致，否则测的不是同一个东西）：
 *   · `open(path,"w")` **截断**；`open(path,"r")` 不存在则返回无效 File
 *   · `remove` 缺失文件返回 false；`rename` 源不存在返回 false
 *   · `mkdir` 已存在也算成功
 *   · 路径前导 '/' 归一化（真实实现是加挂载前缀，行为等价于"同一命名空间"）
 */

#include <stdint.h>
#include <stddef.h>
#include "cpet_string.h"

#ifdef __cplusplus
#include <map>
#include <string>
#include <vector>

namespace cpet_fs_host {

/* 全局内存盘：路径 → 内容。测试之间用 fs_reset() 清空。 */
std::map<std::string, std::string>& fs_files();
/** 模拟"写入失败"：非 0 时，下一次 write 只写入前 N 字节并返回 N。 */
size_t& fs_short_write_at();

/** 清空内存盘与所有故障注入开关。 */
void fs_reset();

/** 归一化路径（去掉重复 /，前导 / 统一）。 */
std::string fs_norm(const char* p);

/** 测试辅助：直接放一个文件（不走 File 接口）。 */
void fs_put(const char* path, const std::string& data);

/** v0.8.86：登记一个目录。内存盘本来没有目录概念，
 *  而 `LittleFS.open(DIR, "r")` 在真机上**会成功**（目录存在），
 *  在宿主上**必然失败** ⇒ `app_session.cpp` 的 `list()`/`count()`
 *  在宿主上永远走不到遍历分支。补上目录登记后两者行为一致。 */
void fs_mkdir_recorded(const char* path);
bool fs_is_dir(const char* path);
/** 测试辅助：读一个文件；不存在返回 false。 */
bool fs_get(const char* path, std::string* out);
/** 测试辅助：文件是否存在。 */
bool fs_has(const char* path);

}  // namespace cpet_fs_host

/* ── File：与 cpet_fs_compat.h 的 File 同接口（可移动，不可拷贝）────────── */
class File {
public:
    File() = default;
    ~File() { close(); }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    File(File&& o) noexcept { move_from(o); }
    File& operator=(File&& o) noexcept { if (this != &o) { close(); move_from(o); } return *this; }

    operator bool() const { return valid_; }
    bool operator!() const { return !valid_; }

    size_t write(uint8_t c);
    size_t write(const uint8_t* buf, size_t n);
    size_t write(const char* s);

    int read();                       /* 一个字节；EOF 返回 -1 */
    size_t read(uint8_t* buf, size_t n);

    String readString();

    size_t print(const char* s);
    size_t print(const String& s) { return print(s.c_str()); }
    size_t println(const char* s) { return print(s) + print("\n"); }
    size_t println(const String& s) { return println(s.c_str()); }
    size_t println() { return print("\n"); }

    size_t size();
    /** ⚠️ 与 Arduino 一致：返回**含目录的路径**（`sessions/a.json`）。
     *
     * 🔴 这个语义有个直接的后果，值得写下来：`app_session.cpp` 的
     *    `list()` 按 `endsWith(".json")` 过滤后用
     *    `name.substring(0, len - 5)` 当 **app_id** 去 `load()` ——
     *    它把 `name` 当成了**目录内的文件基名**。
     *    而在 Arduino/LittleFS 上 `name()` 给的是**完整路径**，
     *    所以那里 `list()` 喂给 `load()` 的会是 `"sessions/a"` 而不是 `"a"`。
     *    本轮不修它（见 T57 的记账：**主机上复现不出**，
     *    因为主机的 `name()` 由**本次实现**决定），只**记录**这个疑点。 */
    const char* name() const { return path_.c_str(); }
    void flush() {}
    void close();

    /** v0.8.86：目录遍历（Arduino/ESP-IDF 的 `File::openNextFile`）。
     *
     * ⚠️ 此前**没有**这个方法 ⇒ `app_session.cpp` 在宿主上**编不过**
     *    （它用 `list()`/`count()` 遍历 `sessions/`）⇒
     *    整个会话持久化模块**零宿主用例**。
     *    补上它之后 T57 才能测到 create/append/get/list/remove。
     *
     * ⚠️ 它**必须声明在所有私有成员之后** —— 见下面 `move_from` 的说明：
     *    声明在成员之前会让 C++ **不生成隐式移动构造**，
     *    而 `return f;` 会退化成"只搬部分字段"，静默丢掉目录状态。 */
    File openNextFile();

private:
    friend class CpetLittleFSHost;
    void move_from(File& o);
    bool valid_ = false;
    bool writable_ = false;
    bool is_dir_ = false;            /* v0.8.86：这是一个目录句柄 */
    std::string path_;
    std::string buf_;        /* 读：整个内容；写：累积后落盘 */
    size_t pos_ = 0;
    std::vector<std::string> dir_entries_;   /* 目录遍历的快照 */
    size_t dir_pos_ = 0;
};

/* ── LittleFS：内存版 ──────────────────────────────────────────────────── */
class CpetLittleFSHost {
public:
    bool begin(bool = false) { return true; }
    void end() {}
    File open(const char* path, const char* mode = "r");
    bool exists(const char* path);
    bool remove(const char* path);
    bool rename(const char* from, const char* to);
    bool mkdir(const char* path);
    bool mounted() const { return true; }
};

extern CpetLittleFSHost LittleFS;

#endif /* __cplusplus */
#endif /* CPET_FS_HOST_H */
