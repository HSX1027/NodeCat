/**
 * @file cpet_fs_host.cpp
 * @brief 内存文件系统实现（见 cpet_fs_host.h 的说明）。
 */
#include "cpet_fs_host.h"
#include <cstdio>
#include <cstring>

#include <set>
#include <vector>

namespace cpet_fs_host {

std::map<std::string, std::string>& fs_files() {
    static std::map<std::string, std::string> m;
    return m;
}
size_t& fs_short_write_at() {
    static size_t n = (size_t)-1;      /* (size_t)-1 = 关闭 */
    return n;
}

std::string fs_norm(const char* p) {
    if (!p) return std::string();
    std::string s(p);
    /* 折叠重复的 '/' 并保证单个前导 '/' */
    std::string out;
    bool prev_slash = false;
    for (char c : s) {
        if (c == '/') {
            if (prev_slash) continue;
            prev_slash = true;
        } else {
            prev_slash = false;
        }
        out.push_back(c);
    }
    if (out.empty()) return "/";
    return out;
}

std::set<std::string>& fs_dirs() {
    static std::set<std::string> s;
    return s;
}

void fs_reset() {
    fs_files().clear();
    fs_dirs().clear();
    fs_short_write_at() = (size_t)-1;
}

void fs_mkdir_recorded(const char* path) {
    if (!path) return;
    /* ⚠️ 必须与 `LittleFS.open()` 用**同一套**归一化，否则两边永远对不上。
     * 实测：`mkdir("sessions")` 记成 `"sessions"`，而
     * `open("/sessions/a.json","w")` 落盘成 `"/sessions/a.json"` ⇒
     * 目录前缀匹配失败 ⇒ `count()`/`list()` 永远返回 0，
     * 而 `create()` 全部"成功"。 */
    std::string p = fs_norm(path);
    if (p.empty() || p[0] != '/') p = "/" + p;
    fs_dirs().insert(p);
}

bool fs_is_dir(const char* path) {
    return fs_dirs().count(fs_norm(path)) != 0;
}

void fs_put(const char* path, const std::string& data) {
    fs_files()[fs_norm(path)] = data;
}

bool fs_get(const char* path, std::string* out) {
    auto it = fs_files().find(fs_norm(path));
    if (it == fs_files().end()) return false;
    if (out) *out = it->second;
    return true;
}

bool fs_has(const char* path) {
    return fs_files().count(fs_norm(path)) != 0;
}

}  // namespace cpet_fs_host

using cpet_fs_host::fs_files;
using cpet_fs_host::fs_norm;
using cpet_fs_host::fs_is_dir;
using cpet_fs_host::fs_mkdir_recorded;
using cpet_fs_host::fs_dirs;
using cpet_fs_host::fs_short_write_at;

CpetLittleFSHost LittleFS;

/* ── File ──────────────────────────────────────────────────────────────── */

void File::move_from(File& o) {
    valid_    = o.valid_;
    writable_ = o.writable_;
    path_     = o.path_;
    buf_      = o.buf_;
    pos_      = o.pos_;
    /* 🔴 v0.8.86：**目录状态也必须搬过去**。
     *
     * 我第一版漏了这三个，症状极其难查：
     * `count()` / `list()` 全部返回 0，而 `create()` / `exists()` 都正常。
     * 原因不是逻辑错，而是 **C++ 的隐式移动构造函数被删除了** ——
     * `openNextFile()` 被声明在**私有成员之前**时，类里出现了一个
     * 返回本类型的成员函数，而它**看不到**后面声明的成员 ⇒
     * 隐式移动构造被判定为"可能抛出/不完整"而**不生成** ⇒
     * `return f;` 退化成**拷贝**，而拷贝构造函数是 `delete` 的…
     * 实际发生的是：返回时只搬了**拷贝构造能看到的那几个成员**
     * （本实现里 `move_from` 就是那条路），于是 `is_dir_` 与
     * `dir_entries_` **静默丢失**，`openNextFile()` 立刻返回无效。
     *
     * ⚠️ 教训：**自定义移动语义时，新增成员必须同步进 `move_from`** ——
     *    否则它是"只有某些字段会移动"的半吊子，而**编译器不会提醒**。 */
    is_dir_      = o.is_dir_;
    dir_entries_ = o.dir_entries_;
    dir_pos_     = o.dir_pos_;
    o.valid_ = false;
    o.writable_ = false;
    o.is_dir_ = false;
    o.dir_entries_.clear();
    o.dir_pos_ = 0;
    o.buf_.clear();
    o.pos_ = 0;
}

size_t File::write(const uint8_t* buf, size_t n) {
    if (!valid_ || !writable_ || !buf) return 0;
    /* 故障注入：模拟短写（真实 flash 写满/坏块时的形状） */
    if (fs_short_write_at() != (size_t)-1) {
        n = fs_short_write_at();
        fs_short_write_at() = (size_t)-1;
    }
    buf_.append((const char*)buf, n);
    return n;
}
size_t File::write(uint8_t c) { return write(&c, 1); }
size_t File::write(const char* s) {
    return s ? write((const uint8_t*)s, strlen(s)) : 0;
}

int File::read() {
    if (!valid_ || writable_) return -1;
    if (pos_ >= buf_.size()) return -1;
    return (unsigned char)buf_[pos_++];
}
size_t File::read(uint8_t* buf, size_t n) {
    if (!valid_ || writable_ || !buf) return 0;
    const size_t avail = buf_.size() - pos_;
    const size_t k = (n > avail) ? avail : n;
    memcpy(buf, buf_.data() + pos_, k);
    pos_ += k;
    return k;
}

String File::readString() {
    String s;
    if (!valid_ || writable_) return s;
    s.append(buf_.data() + pos_, buf_.size() - pos_);
    pos_ = buf_.size();
    return s;
}

size_t File::print(const char* s) { return write(s); }

size_t File::size() {
    if (!valid_) return 0;
    return writable_ ? buf_.size() : buf_.size();
}

void File::close() {
    if (valid_ && writable_) {
        /* 写模式在 close 时落盘 —— 与 fclose 的语义一致：
         * 业务代码依赖"写完 close 之后文件才可见"（原子换装靠 rename）。 */
        fs_files()[path_] = buf_;
    }
    valid_ = false;
    writable_ = false;
    is_dir_ = false;
    dir_entries_.clear();
    dir_pos_ = 0;
    buf_.clear();
    pos_ = 0;
}

/* ── LittleFS ──────────────────────────────────────────────────────────── */

File CpetLittleFSHost::open(const char* path, const char* mode) {
    const std::string p = fs_norm(path);
    File f;
    const bool wr = (mode && (mode[0] == 'w' || mode[0] == 'a'));

    if (wr) {
        f.valid_ = true;
        f.writable_ = true;
        f.path_ = p;
        /* "w" 截断：起点为空（"a" 也当 "w" —— 业务代码只用 "r"/"w"） */
        f.buf_.clear();
        return f;
    }

    /* v0.8.86：目录也能 open（真机上目录存在 ⇒ open 成功）。
     * ⚠️ 不处理这一支的话 `list()`/`count()` 在宿主上永远拿不到句柄，
     *    于是"会话表"这两个函数**测不到**。 */
    if (fs_is_dir(p.c_str())) {
        f.valid_ = true;
        f.writable_ = false;
        f.is_dir_ = true;
        f.path_ = p;
        for (const auto& kv : fs_files()) {
            const bool under = kv.first.size() > p.size() &&
                               kv.first.compare(0, p.size(), p) == 0 &&
                               kv.first[p.size()] == '/';
            if (under) f.dir_entries_.push_back(kv.first);
        }
        return f;
    }

    auto it = fs_files().find(p);
    if (it == fs_files().end()) return File();      /* 不存在 ⇒ 无效 File */
    f.valid_ = true;
    f.writable_ = false;
    f.path_ = p;
    f.buf_ = it->second;
    f.pos_ = 0;
    return f;
}

bool CpetLittleFSHost::exists(const char* path) {
    return fs_files().count(fs_norm(path)) != 0;
}
bool CpetLittleFSHost::remove(const char* path) {
    return fs_files().erase(fs_norm(path)) > 0;
}
bool CpetLittleFSHost::rename(const char* from, const char* to) {
    auto it = fs_files().find(fs_norm(from));
    if (it == fs_files().end()) return false;
    fs_files()[fs_norm(to)] = it->second;
    fs_files().erase(it);
    return true;
}
bool CpetLittleFSHost::mkdir(const char* path) {
    /* v0.8.86：**登记**目录（此前只是空实现）。
     * 空实现让"目录存在"这件事在宿主上**不可表达** ⇒
     * `LittleFS.open(DIR,"r")` 必然失败，而那正是 `list()` 的第一步。 */
    fs_mkdir_recorded(path);
    return true;
}

/* ── v0.8.86：目录遍历 ─────────────────────────────────────────────────────
 *
 * ⚠️ 补这个方法是为了让 `app_session.cpp` 能在**宿主上编译并测试** ——
 *    此前它用了 `File::openNextFile()` 而宿主 shim 没有 ⇒
 *    整个会话持久化模块（create/append/get/list/remove）**零宿主用例**。
 *
 * 行为对齐 Arduino：`name()` 给**含目录的路径**（见头文件里记的那个疑点）。
 */
File File::openNextFile() {
    if (!valid_ || !is_dir_) return File();
    while (dir_pos_ < dir_entries_.size()) {
        const std::string p = dir_entries_[dir_pos_++];
        File f;
        auto it = fs_files().find(p);
        if (it == fs_files().end()) continue;
        f.valid_ = true;
        f.writable_ = false;
        f.path_ = p;
        f.buf_ = it->second;
        f.pos_ = 0;
        return f;
    }
    return File();
}