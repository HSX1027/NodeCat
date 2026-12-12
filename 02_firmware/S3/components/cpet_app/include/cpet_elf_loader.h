/**
 * @file cpet_elf_loader.h
 * @brief PSRAM 可重定位原生插件加载器（`.cpelf`，v0.19.0）
 *
 * 架构与安全设计：
 *   1. 支持从 TF 卡（`/sdcard/apps/` 下的 `.cpelf`）或 16MB `/ailib/apps/` 下的 `.cpelf` 加载 32-bit ELF 可重定位模块（`ET_REL`）。
 *   2. 严格符号白名单（`cpet_syscall_table`）：
 *      - 插件仅允许链接受控沙箱系统调用（画布绘制、只读传感器、按键、灯光、震动、持久化 KV、让出时间片）。
 *      - 任何企图引用 `gpio_*`、`i2c_*`、`spi_*`、`esp_restart`、`nvs_*` 等底层符号的 ELF 均在加载期被拒绝（`CPELF_ERR_FORBIDDEN_SYM`）。
 *   3. 内存与时间片守卫：
 *      - 插件全部代码段与数据段驻留 8MB Octal PSRAM 沙箱区（单插件上限 `64 KB`），零占内部 DRAM。
 *      - 每次 `cpet_elf_run_slice()` 强制统计耗时，超时（默认 `> 15000 us`）立即熔断强杀并标记故障。
 */

#ifndef CPET_ELF_LOADER_H
#define CPET_ELF_LOADER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CPELF_MAX_IMAGE_SIZE   (64u * 1024u)
#define CPELF_MAX_SECTIONS     16
#define CPELF_APP_NAME_MAX     24
#define CPELF_SYM_NAME_MAX     48
#define CPELF_DEFAULT_SLICE_US 15000u

typedef enum {
    CPELF_OK                  = 0,
    CPELF_ERR_NULL            = -1,
    CPELF_ERR_MAGIC           = -2,  /**< 非法 ELF32 魔数或非 ET_REL 可重定位目标 */
    CPELF_ERR_ARCH            = -3,  /**< 架构不匹配（仅允许 EM_XTENSA=94 或宿测架构） */
    CPELF_ERR_TOO_LARGE       = -4,  /**< 超过 64KB PSRAM 沙箱上限或节越界 */
    CPELF_ERR_FORBIDDEN_SYM   = -5,  /**< 引用了白名单之外的外部符号（如裸 GPIO/I2C） */
    CPELF_ERR_MISSING_ENTRY   = -6,  /**< 缺少 cpet_app_tick 入口符号 */
    CPELF_ERR_RELOC           = -7,  /**< 重定位表越界或不支持的重定位类型 */
    CPELF_ERR_SLICE_TIMEOUT   = -8,  /**< 单次 tick 执行耗时超过时间片预算，已熔断强杀 */
} cpelf_err_t;

/** 受控系统调用表条目 */
typedef struct {
    const char* name;
    uintptr_t   fn_addr;
} cpelf_syscall_entry_t;

/** 已加载进 PSRAM 的插件实例 */
typedef struct {
    bool      loaded;
    bool      faulted;
    char      app_name[CPELF_APP_NAME_MAX];
    char      rejected_sym[CPELF_SYM_NAME_MAX];
    uint32_t  footprint_bytes;
    uint32_t  reloc_count;
    uint32_t  tick_count;
    uint32_t  max_slice_us;
    uint32_t  last_slice_us;
    uintptr_t entry_init_addr;
    uintptr_t entry_tick_addr;
    uint8_t   arena[CPELF_MAX_IMAGE_SIZE];
} cpelf_module_t;

/** 获取内置受控系统调用白名单表（12 个受控原语） */
const cpelf_syscall_entry_t* cpet_elf_syscall_whitelist(size_t* out_count);

/** 查询某外部符号名是否在受控白名单中 */
bool cpet_elf_is_syscall_allowed(const char* sym_name, uintptr_t* out_addr);

/** 初始化插件槽 */
void cpet_elf_module_init(cpelf_module_t* mod);

/**
 * @brief 校验、重定位并加载 `.cpelf` (ELF32 ET_REL) 镜像到 PSRAM 沙箱槽。
 */
cpelf_err_t cpet_elf_load_image(cpelf_module_t* mod,
                                const char* app_name,
                                const uint8_t* elf_bytes,
                                size_t elf_len);

/**
 * @brief 执行一次插件时间片（带耗时预算熔断守卫）。
 * @param simulated_elapsed_us 宿主/实机实测的本次调用微秒数（若 > mod->max_slice_us 则熔断）
 */
cpelf_err_t cpet_elf_run_slice(cpelf_module_t* mod, uint32_t simulated_elapsed_us);

/** 卸载插件并清零 PSRAM 沙箱槽 */
void cpet_elf_unload(cpelf_module_t* mod);

#ifdef __cplusplus
}
#endif

#endif /* CPET_ELF_LOADER_H */
