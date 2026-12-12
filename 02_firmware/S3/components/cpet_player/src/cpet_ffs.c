/**
 * @file cpet_ffs.c
 * @brief TF 卡文件系统访问模块实现（回调式列举 + 简单查询）
 */
#include "cpet_ffs.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "esp_log.h"

static const char* TAG = "CPET_FFS";

static bool has_audio_ext(const char* name)
{
    size_t n = strlen(name);
    if (n < 4) return false;
    const char* e = name + n - 4;
    return strcasecmp(e, ".mp3") == 0 || strcasecmp(e, ".wav") == 0;
}

int cpet_ffs_list(const char* dir, cpet_ffs_visit_cb cb, void* ctx)
{
    if (!dir || !cb) return -1;

    DIR* d = opendir(dir);
    if (!d) {
        ESP_LOGW(TAG, "opendir fail %s", dir);
        return -2;
    }

    char full[320];
    struct stat st;
    int count = 0;

    struct dirent* de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;

        cpet_ffs_entry_t e;
        memset(&e, 0, sizeof(e));
        snprintf(e.name, sizeof(e.name), "%.*s",
                 (int)sizeof(e.name) - 1, de->d_name);

        snprintf(full, sizeof(full), "%.*s/%.*s",
                 (int)sizeof(full) / 2 - 2, dir,
                 (int)sizeof(full) / 2 - 2, de->d_name);

        if (stat(full, &st) == 0) {
            e.is_dir = S_ISDIR(st.st_mode);
            e.size   = e.is_dir ? 0 : (uint64_t)st.st_size;
        } else {
            e.is_dir = false;
            e.size   = 0;
        }

        count++;
        if (!cb(ctx, &e)) break;
    }
    closedir(d);
    return count;
}

int cpet_ffs_list_audio(const char* dir, cpet_ffs_visit_cb cb, void* ctx)
{
    if (!dir || !cb) return -1;

    DIR* d = opendir(dir);
    if (!d) return -2;

    char full[320];
    struct stat st;
    int count = 0;

    struct dirent* de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        if (!has_audio_ext(de->d_name)) continue;

        cpet_ffs_entry_t e;
        memset(&e, 0, sizeof(e));
        snprintf(e.name, sizeof(e.name), "%.*s", (int)sizeof(e.name) - 1, de->d_name);
        snprintf(full, sizeof(full), "%.*s/%.*s",
                 (int)sizeof(full) / 2 - 2, dir,
                 (int)sizeof(full) / 2 - 2, de->d_name);
        if (stat(full, &st) == 0) e.size = (uint64_t)st.st_size;

        count++;
        if (!cb(ctx, &e)) break;
    }
    closedir(d);
    return count;
}

bool cpet_ffs_exists(const char* path)
{
    if (!path) return false;
    struct stat st;
    return stat(path, &st) == 0;
}

int64_t cpet_ffs_size(const char* path)
{
    if (!path) return -1;
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    return (int64_t)st.st_size;
}

/* ── CLI：LS [dir] ───────────────────────────────────────────────
 * 输出格式（便于 GUI / 脚本解析）：
 *   @T LS dir=<dir> count=<n>
 *   @T F <size> <name>      普通文件
 *   @T D <name>             目录
 */
static bool cli_ls_visit(void* ctx, const cpet_ffs_entry_t* e)
{
    (void)ctx;
    if (e->is_dir) {
        printf("@T D %s\n", e->name);
    } else {
        printf("@T F %llu %s\n", (unsigned long long)e->size, e->name);
    }
    return true;
}

bool cpet_ffs_cli(const char* cmd, char* raw_line)
{
    if (!cmd || !raw_line) return false;
    if (strcmp(cmd, "LS") != 0) return false;

    /* 注意：CLI 已用 strtok 把命令行断开，参数位于 strlen(cmd)+1 之后 */
    char* arg = raw_line + strlen(cmd) + 1;
    while (*arg == ' ' || *arg == '\t') arg++;
    size_t n = strlen(arg);
    while (n > 0 && (arg[n - 1] == '\r' || arg[n - 1] == '\n' || arg[n - 1] == ' ')) {
        arg[--n] = 0;
    }

    const char* dir = (n > 0) ? arg : "/sdcard";

    /* 本固件的 TF 卡是懒挂载（只有播放时才挂），列举前先确保挂上 */
    extern esp_err_t sd_card_mount(void);
    (void)sd_card_mount();

    int count = cpet_ffs_list(dir, cli_ls_visit, NULL);
    if (count < 0) {
        printf("@T LS dir=%s FAIL reason=opendir\n", dir);
        return true;
    }
    printf("@T LS dir=%s count=%d\n", dir, count);
    return true;
}
