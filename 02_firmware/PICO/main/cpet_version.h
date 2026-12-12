/**
 * @file cpet_version.h
 * @brief PICO 网关版本标识。
 *
 * ⚠️ 本文件是 **S3 同名文件的副本**，内容必须**逐字节一致**（双芯同版本）。
 *    提交前 `40_tools/check_hygiene.ps1` 会比对两份文件，漂移即拦截。
 *    修改版本号时请**同时**改两个文件（推荐做法：改完跑一次检查脚本）。
 *
 * 版本策略与格式见 00_charter/版本管理规范.md。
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
