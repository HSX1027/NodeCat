/**
 * @file cpet_ffs.h
 * @brief TF 卡（FatFs）文件系统访问模块 —— 供 GUI / CLI 复用
 *
 * 设计目标
 *   · 纯回调式列举：调用方不需要知道 dirent/stat 细节
 *   · 不负责挂载：挂载由 sd_card 模块负责，本模块只在已挂载前提下工作
 *   · 可复用：GUI 可以用回调收集条目，CLI 用回调直接打印
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CPET_FFS_NAME_MAX 256

typedef struct {
    char     name[CPET_FFS_NAME_MAX];   /* 文件名（不含目录） */
    uint64_t size;                      /* 字节数，目录为 0 */
    bool     is_dir;
} cpet_ffs_entry_t;

/** 访问回调；返回 false 可提前终止列举 */
typedef bool (*cpet_ffs_visit_cb)(void* ctx, const cpet_ffs_entry_t* e);

/** 列举目录。返回条目数（>=0），负数为错误。
 *  err: -1 参数错，-2 目录打不开 */
int cpet_ffs_list(const char* dir, cpet_ffs_visit_cb cb, void* ctx);

/** 只列举音频文件（.mp3/.wav） */
int cpet_ffs_list_audio(const char* dir, cpet_ffs_visit_cb cb, void* ctx);

/** 文件是否存在且可读 */
bool cpet_ffs_exists(const char* path);

/** 取文件大小（字节），失败返回 -1 */
int64_t cpet_ffs_size(const char* path);

#ifdef __cplusplus
}
#endif
