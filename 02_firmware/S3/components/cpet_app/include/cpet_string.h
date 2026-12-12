/**
 * @file cpet_string.h
 * @brief Arduino `String` 兼容类型（ESP-IDF 版）
 *
 * 为什么不用 `using String = std::string`：
 *   ArduinoJson 会同时探测 `ARDUINO_STRING` 与 `STD_STRING` 两条路径。
 *   若 `String` 只是 std::string 的别名，两条路径会冲突，导致
 *   `Writer.hpp: invalid conversion from 'uint8_t' to 'const char*'`。
 *   ⇒ 用**独立子类**，并把 ArduinoJson 的 ARDUINO_STRING 探测关掉
 *     （见 CMakeLists 的 ARDUINOJSON_ENABLE_STD_STRING=1）。
 *
 * 另外补上 Arduino String 常用而 std::string 没有的方法：
 *   endsWith / startsWith / substring / toInt / toFloat / indexOf
 *
 * 📌 迁移过渡用。P4 阶段建议直接改用 std::string 并同步改业务代码。
 */

#pragma once

#include <string>
#include <cstdlib>
#include <cstring>
#include <cctype>

class String : public std::string {
public:
    using std::string::string;
    String() = default;
    String(const std::string& s) : std::string(s) {}
    String(std::string&& s) : std::string(std::move(s)) {}
    String(const char* s) : std::string(s ? s : "") {}
    String(char c) : std::string(1, c) {}
    String(int v) : std::string(std::to_string(v)) {}
    String(unsigned v) : std::string(std::to_string(v)) {}
    String(long v) : std::string(std::to_string(v)) {}
    String(unsigned long v) : std::string(std::to_string(v)) {}
    String(double v, int decimals = 2) {
        char b[32];
        snprintf(b, sizeof(b), "%.*f", decimals, v);
        assign(b);
    }
    String(float v, int decimals = 2) : String((double)v, decimals) {}

    /* ── Arduino 专有方法 ── */
    bool endsWith(const String& suf) const {
        return size() >= suf.size() &&
               compare(size() - suf.size(), suf.size(), suf) == 0;
    }
    bool endsWith(const char* suf) const { return endsWith(String(suf)); }

    bool startsWith(const String& pre) const {
        return size() >= pre.size() && compare(0, pre.size(), pre) == 0;
    }
    bool startsWith(const char* pre) const { return startsWith(String(pre)); }

    /* Arduino: substring(from) / substring(from, to) —— 注意是 [from, to) */
    String substring(size_t from) const {
        return (from >= size()) ? String() : String(substr(from));
    }
    String substring(size_t from, size_t to) const {
        if (from >= size() || to <= from) return String();
        if (to > size()) to = size();
        return String(substr(from, to - from));
    }

    int indexOf(char c) const {
        size_t p = find(c);
        return (p == npos) ? -1 : (int)p;
    }
    int indexOf(const String& s) const {
        size_t p = find(s);
        return (p == npos) ? -1 : (int)p;
    }

    int toInt() const { return (int)strtol(c_str(), nullptr, 10); }
    float toFloat() const { return strtof(c_str(), nullptr); }
    double toDouble() const { return strtod(c_str(), nullptr); }

    void trim() {
        size_t b = 0, e = size();
        while (b < e && isspace((unsigned char)(*this)[b])) b++;
        while (e > b && isspace((unsigned char)(*this)[e - 1])) e--;
        assign(substr(b, e - b));
    }
    void toUpperCase() { for (auto& c : *this) c = (char)toupper((unsigned char)c); }
    void toLowerCase() { for (auto& c : *this) c = (char)tolower((unsigned char)c); }

    /* Arduino 的 c_str() 已是 std::string 的，无需重定义 */
    unsigned length() const { return (unsigned)size(); }

    /* 🔴 **必须提供这两个 write 重载**：
     * 本类是 `std::string` 的**派生类**，ArduinoJson 不会把它匹配到
     * STD_STRING 的序列化特化，而是落到通用 `Writer<TDestination>`：
     *     Writer.hpp:18  size_t write(uint8_t c)        { return dest_->write(c); }
     *     Writer.hpp:22  size_t write(const uint8_t*, size_t)
     * ⇒ 缺任一个都会在 Writer.hpp 报错（曾分别表现为
     *   "no member named 'write'" 与 "invalid conversion from uint8_t to const char*"）。*/
    size_t write(uint8_t c) { push_back((char)c); return 1; }
    size_t write(const uint8_t* buf, size_t n) {
        append((const char*)buf, n);
        return n;
    }
};
