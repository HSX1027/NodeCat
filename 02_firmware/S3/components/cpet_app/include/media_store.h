/**
 * @file media_store.h
 * @brief TF 卡媒体库存储层（C 接口，供 main.c / 业务层调用）。
 *
 * 职责：把"下载到的字节"安全地变成 TF 卡上的媒体文件，并提供枚举/删除/空间查询。
 *   · 目录布局：<mount>/media/{image,music,text}/<name>.<ext>
 *   · **原子落盘**：流式写 `.part` → `fsync` → `rename`；任何失败/中断都不留半成品
 *   · **防写爆**：落盘前查剩余空间（含保留余量），单文件按类型限流
 *   · **路径安全**：名称清洗 + 类型白名单由 media_download_core 负责（已 53 项测试）
 *
 * 命名规则（排序友好）：`<序号3位>_<清洗后的名字>.<ext>`，例如 `007_song.mp3`。
 * 序号由调用方给出（通常取自清单/下载队列），保证同目录内稳定排序。
 *
 * ⚠️ 本模块**不做网络**：它只负责"字节 → 文件"。取字节由 PICO 侧下载器 + HSPI 完成。
 */
#ifndef MEDIA_STORE_H
#define MEDIA_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 媒体类型（与 media_download_core 的 MediaType 顺序一致，勿改） */
typedef enum {
  MEDIA_TYPE_IMAGE = 0,
  MEDIA_TYPE_MUSIC = 1,
  MEDIA_TYPE_TEXT  = 2,
  /**
   * 合成的语音（AI 自己产生的），落在 `media/voice/`。
   *
   * ⚠️ **必须排在末尾**：前面三个的数值已被既有代码与 DSL 产物写死，
   *    插在中间会让"音乐"变成"文本"这类**静默错位**。
   *
   * 🔴 与 MUSIC 分开的理由见 `media_download_core.h` 的 `MediaType::VOICE`：
   *    它是**可删的**，而用户的音乐不是。混在一起会让"清缓存"误删用户的歌。
   */
  MEDIA_TYPE_VOICE = 3,
  MEDIA_TYPE_COUNT
} media_type_t;

/** 媒体根目录（相对挂载点）。 */
#define MEDIA_ROOT_REL  "media"

typedef struct {
  uint64_t total_kb;
  uint64_t free_kb;
  uint32_t image_count;
  uint32_t music_count;
  uint32_t text_count;
  uint32_t voice_count;   /**< 合成语音条数（AI 产生的，可清理）*/
} media_stat_t;

/**
 * @brief 初始化：建目录树并做一次可达性检查。
 * @param mount_point VFS 挂载点，例如 "/sdcard"
 * @return true = 可用
 */
bool media_store_init(const char* mount_point);

/** 是否已就绪。 */
bool media_store_ready(void);

/**
 * @brief **清空媒体库里的合成语音**（`media/voice/` 下的所有文件）。
 *
 * @return 删除的文件数；-1 = 未就绪/路径不可达
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么只清语音，不清别的
 * ══════════════════════════════════════════════════════════════════════════
 * 语音是 **AI 自己产生的、可随时重新合成** 的产物 ——
 * 它没有"用户资产"的属性，所以在卡满时**第一个该被牺牲**。
 * 而音乐/图片是用户放进去的，**删掉就没了**。
 *
 * ⚠️ 这也是为什么"语音"必须是**独立类型**：只要它和音乐共用一个目录，
 *    这个函数在实现上就**无法区分**该删谁 —— 而写错的代价是**用户丢歌**。
 */
int media_store_sweep_voice(void);

/** 统计（容量 + 各类型文件数）。 */
bool media_store_stat(media_stat_t* out);

/** 类型名（"image"/"music"/"text"/"voice"）。 */
const char* media_type_name(media_type_t t);

/* ─────────────── 流式写入（下载用）─────────────── */

typedef struct media_writer media_writer_t;

/**
 * @brief 开始一次流式写入。
 * @param type       媒体类型
 * @param index      文件名序号（0..999）
 * @param raw_name   原始名（会被清洗；扩展名须与类型匹配）
 * @param declared   声明总字节数（0 = 未知，按流式处理）
 * @param out_path   输出：最终正式路径（缓冲至少 192 字节）
 * @param path_cap   out_path 容量
 * @return 非 NULL = 成功；NULL = 失败（原因见 media_store_last_error()）
 */
media_writer_t* media_writer_open(media_type_t type, uint16_t index, const char* raw_name,
                                  uint32_t declared, char* out_path, size_t path_cap);

/**
 * @brief 追加一段数据。
 * @return 已写入的字节数（< len 表示出错，调用方应中止）
 */
uint32_t media_writer_write(media_writer_t* w, const void* data, uint32_t len);

/**
 * @brief 提交：校验总长度 → fsync → rename 成正式名。
 * @return true = 成功（文件已可用）
 */
bool media_writer_commit(media_writer_t* w);

/** 中止并清理 `.part`（幂等；w 之后不可再用）。 */
void media_writer_abort(media_writer_t* w);

/** 已写入字节数。 */
uint32_t media_writer_written(const media_writer_t* w);

/* ─────────────── 枚举 / 读取 / 删除 ─────────────── */

/**
 * @brief 列出某类型下的全部媒体文件。
 * @param out     输出缓冲（每个元素为文件名，不含目录）
 * @param cap     缓冲可容纳的条目数
 * @param name_cap 每个文件名的缓冲长度（建议 >= 64）
 * @return 实际条目数（可能 > cap，此时只填前 cap 个）
 */
uint32_t media_store_list(media_type_t type, char* out, size_t cap, size_t name_cap);

/** 删除一个媒体文件（仅允许媒体目录内的名字）。 */
bool media_store_delete(media_type_t type, const char* name);

/** 读取整个媒体文件到调用方缓冲（图片/文本用；音乐不建议整体读）。 */
int32_t media_store_read(media_type_t type, const char* name, void* buf, size_t cap);

/** 取某类型目录的绝对路径（例如 "/sdcard/media/music"）。 */
bool media_store_dir(media_type_t type, char* out, size_t cap);

/** 最近一次错误描述（人可读）。 */
const char* media_store_last_error(void);

#ifdef __cplusplus
}
#endif

#endif  /* MEDIA_STORE_H */
