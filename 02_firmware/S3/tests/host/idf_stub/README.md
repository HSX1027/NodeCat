# idf_stub — T62 专用，**不是**全局替身

`life_system.cpp` 会包含**产品**的 `cpet_compat.h`，而它拖进
`esp_log.h` / `esp_timer.h` / `driver/gpio.h` / FreeRTOS。本目录给这些头
提供**最小替身**，让 T62 能在宿主上编过。

## 🔴 为什么放在**子目录**、只在 T62 的包含路径里生效

放成全局替身会让 T18/T20 立刻炸：产品头声明 `extern CpetSerial Serial;`，
而 `tests/host/cpet_host_platform.h` 声明 `extern CpetHostSerial Serial;`
—— **两个不同类型、同一个变量名**。实测把宿主目录加进全局 `-I` 之后，
T18 与 T20 双双 `BUILD_FAIL`。放在子目录并按套件加路径，其他套件一行不受影响。

## 🔴 以及两条绕了不少弯的教训

1. **`#define` 一个头文件的守卫是拦不住 `#pragma once` 的。** 产品
   `cpet_compat.h` 用的是 `#pragma once`，它与任何宏无关。我试过在 prelude 里
   `#define CPET_COMPAT_H`，报错仍停在 `esp_log.h: No such file`。
   要换掉一个 `#pragma once` 的头，唯一可靠的办法是**在搜索路径上放同名文件**。
2. **时间必须从 `esp_timer_get_time()` 那一层接进来。** 产品头把 `millis()`
   定义成 `cpet_millis()`，所以**测试自己定义 `millis()` 是无效的**
   （实测：`macro 'millis' passed 1 arguments, but takes just 0`）。
   ⇒ 测试提供 `host_get_millis()`，本目录的 `esp_timer_get_time()` 读它。

被替换掉的**只有**时钟与日志 —— 被测模块的状态机一行没动。