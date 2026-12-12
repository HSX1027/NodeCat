/**
 * @file host_prelude.h   （**宿主机测试专用**）
 *
 * 用一个 `-include` 强制引入的**前置头**，给所有被测源文件提供
 * `millis()` 与 `Serial` —— 也就是 `cpet_compat.h` 里 `program_store.cpp`
 * 真正用到的那两样。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么要用 `-include` 而不是改被测文件
 * ══════════════════════════════════════════════════════════════════════════
 * 试过两条路，都更差：
 *   ① 让 `tests/host/cpet_fs_compat.h` 顺便 include 它 —— 但那个垫层被
 *      `program_store.cpp` include 时**位置在文件中部**，而 `millis()` 的调用
 *      出现在其后；单看能过，一旦被测文件在 include 之前就用到 `Serial` 就会失败。
 *      **依赖"include 顺序恰好合适"的垫层很脆。**
 *   ② 给真品 `cpet_compat.h` 加 `#ifdef CPET_HOST_TEST` 分支 —— 那会把宿主机
 *      概念**渗进固件头文件**，而且那个文件被上百处 include，风险远大于收益。
 *
 * `-include` 在**每个翻译单元的第一行之前**生效，于是：
 *   · 被测源文件**一个字都不用改**（这才是重点：测的是真代码，不是副本）；
 *   · 顺序问题不存在；
 *   · 固件构建完全看不到这个文件（它只在测试的编译命令里）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 还必须配 `-iquote`（而不是只用 `-I`）—— 这是实测踩出来的
 * ══════════════════════════════════════════════════════════════════════════
 * `program_store.cpp` 里写的是 `#include "cpet_fs_compat.h"`，
 * 而**引号形式**的搜索顺序是：
 *     ① 包含它的那个文件所在目录  ② `-iquote` 目录  ③ `-I` 目录  ④ 系统
 * ①在②③之前 ⇒ 真品 `cpet_app/include/cpet_fs_compat.h` **总是赢**，
 * 于是 `-I` 上的垫层根本进不来（现象：仍然报 `esp_log.h: No such file`）。
 *
 * `-iquote <dir>` 插在①和③**之间**，所以能压过"文件自身目录"，
 * 这正是垫层需要的。**用 `-I` 是无效的**，这一点值得写下来：
 * 症状与"垫层文件不存在"一模一样，很容易误判成路径写错。
 */

#pragma once

#include "cpet_host_platform.h"

/* ── v0.8.94：POSIX 兼容补丁，**可选、默认关闭** ─────────────────────────
 *
 * 🔴 为什么必须可选：`tests/host/cpet_fs_host.h` 里有一个**成员函数就叫
 *    `mkdir`**，而 `cpet_fs_host.cpp` 还会调 `::mkdir(path, 0777)`。
 *    一旦在 prelude 里无条件 `#define mkdir(...)`，那个套件立刻炸：
 *    实测 `T57`、`T18`、`T20` 三个套件 `BUILD_FAIL`。
 *
 * ⇒ 与 `CPET_NO_HOST_SERIAL` 同一个思路：**默认行为一个字不变**，
 *    只有显式传 `-DCPET_HOST_POSIX_SHIMS=1` 的套件才拿到这两个补丁。
 *
 * 补的是什么（都是 MinGW 与 POSIX 的差异，不是"假造平台"）：
 *   · `mkdir(path, mode)` —— MinGW 的 `mkdir` 只收一个参数，
 *     模式在 `_mkdir` 里没有对应概念；
 *   · `fsync(fd)` —— MinGW 没有它，`_commit` 是**同一语义**（把缓冲刷到盘）。
 *     ⚠️ 特意**不**把它变成空操作：`media_writer_commit` 的耐久性承诺
 *     建立在它之上，变成空操作会让那句注释**不再有代码支撑**。 */
#ifdef CPET_HOST_POSIX_SHIMS
#ifdef __cplusplus
#include <sys/stat.h>
#include <direct.h>
#include <io.h>
static inline int cpet_host_mkdir2(const char* path, int /*mode*/) {
  return _mkdir(path);
}
#define mkdir(p, m) cpet_host_mkdir2((p), (m))
static inline int cpet_host_fsync(int fd) { return _commit(fd); }
#define fsync(fd) cpet_host_fsync(fd)
#endif
#endif /* CPET_HOST_POSIX_SHIMS */
