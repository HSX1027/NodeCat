#pragma once
/**
 * @file cpet_host_platform.h   （**宿主机测试专用垫层**）
 *
 * 真品 `cpet_app/include/cpet_compat.h` 会拖进 `esp_log.h` / `esp_timer.h` /
 * `driver/gpio.h` / FreeRTOS 等 ESP-IDF 头 ⇒ 宿主上编译不了。
 * 而 `program_store.cpp` 只用到其中**两样**：
 *   · `millis()`           —— 用于 `last_active_ts`
 *   · `Serial.printf(...)` —— 用于两条日志
 *
 * 所以这里只提供这两样。**这不是在"假装"一个平台** ——
 * 被替换掉的只有日志与时钟，`program_store` 的**状态机**
 * （版本环、原子换装、崩溃回滚、开机禁令）一行都没动。
 *
 * ⚠️ 本文件由 `host_prelude.h` 经 `-include` 引入，因此对**每个翻译单元**
 *    都在最前面生效（见 host_prelude.h 里对"为什么不用改被测文件"的说明）。
 */

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 单调毫秒。**由测试自己定义**（见 test_program_store.cpp），便于控制时间。 */
uint32_t millis(void);

#ifdef __cplusplus
}

/* 极简 Serial：只实现 program_store 用到的那一个方法。 */
/* v0.8.93: suppressible, because a source that includes the PRODUCT
 * `cpet_compat.h` brings its own `extern CpetSerial Serial;` -- a DIFFERENT
 * type under the SAME variable name, so both being visible is a conflicting
 * declaration (measured). Suites that need the product one define
 * CPET_NO_HOST_SERIAL and use `CpetSerial Serial;` instead.
 *
 * Opt-in rather than always-on: T18/T20 rely on this shim's `Serial`, and
 * removing it unconditionally broke both (measured BUILD_FAIL). */
#ifndef CPET_NO_HOST_SERIAL
struct CpetHostSerial {
    int printf(const char* fmt, ...) {
        va_list ap; va_start(ap, fmt);
        /* 打到 stderr 而不是吞掉：诊断信息在排查测试失败时有用。 */
        const int n = vfprintf(stderr, fmt, ap);
        va_end(ap);
        return n;
    }
};
extern CpetHostSerial Serial;
#endif /* CPET_NO_HOST_SERIAL */

#endif /* __cplusplus */
