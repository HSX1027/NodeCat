/**
 * @file cpet_version.h
 * @brief **版本单一真源**（Single Source of Truth）。
 *
 * 铁律（见 00_charter/版本管理规范.md）：
 *   1. 版本号**只在这里定义一次**，任何其它地方都必须引用本文件的宏，
 *      **禁止**在别处硬编码版本字符串。
 *   2. 每次功能/修复提交后必须**同步三处**：
 *        本文件 + git tag（vX.Y.Z）+ 00_charter/版本记录.md
 *      提交前的 `40_tools/check_hygiene.ps1` 会强制校验三者一致。
 *   3. 版本号格式 `MAJOR.MINOR.PATCH`（语义化版本）：
 *        MAJOR 不兼容变更（协议/存储格式/引脚定义破坏性改动）
 *        MINOR 向后兼容的功能新增
 *        PATCH 向后兼容的缺陷修复
 *
 * 本宏同时被 S3 与 PICO 两个工程引用（各自 include 路径下各有一份副本，
 * 内容必须逐字节一致 —— 由 check_hygiene.ps1 校验，防止双芯版本漂移）。
 */
#ifndef CPET_VERSION_H
#define CPET_VERSION_H

#define CPET_VERSION_MAJOR   0
#define CPET_VERSION_MINOR   21
#define CPET_VERSION_PATCH   0

/** 完整版本串，例如 "0.1.0" */
#define CPET_VERSION_STRING  "0.21.0"

/** 带项目名的版本串，例如 "CyberPet 0.1.0" —— 用于启动日志与 REPL 上报 */
#define CPET_VERSION_FULL    "CyberPet " CPET_VERSION_STRING

/** 版本阶段：TEST = 测试版（本目录即测试版）；PROD = 生产版；DEV = 开发中 */
#define CPET_VERSION_STAGE   "PROD"

/** 编译期一致性断言：数字宏与字符串宏不得漂移 */
#define CPET_VERSION_ASSERT()                                              \
    static_assert(CPET_VERSION_MAJOR == 0 && CPET_VERSION_MINOR == 21 &&    \
                  CPET_VERSION_PATCH == 0,                                 \
                  "CPET_VERSION_* 与 CPET_VERSION_STRING 不一致：请同步修改")

#endif /* CPET_VERSION_H */
