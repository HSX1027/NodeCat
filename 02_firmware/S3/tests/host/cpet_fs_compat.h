#pragma once
/**
 * @file cpet_fs_compat.h   （**宿主机测试专用垫层**）
 *
 * 真品拖进 `esp_littlefs.h`，宿主上编译不了。这里把它换成内存实现
 * （`cpet_fs_host.h`），**接口与语义对齐** —— 见 `cpet_fs_host.h` 里列的要点。
 *
 * `program_store.cpp` 因此可以**原样**在宿主上编译，
 * 于是它的版本环 / 原子换装 / 崩溃回滚 / 开机禁令第一次有了逐条断言。
 */
#include "cpet_fs_host.h"
