/**
 * @file media_download_core.h
 * @brief 媒体下载 / TF 卡落盘的**纯逻辑核心**（无 ESP-IDF 依赖，可在宿主机单元测试）。
 *
 * 设计目标（对应生产版需求）
 *   1. 把"从网上取到的字节"安全地变成 TF 卡上的**合法媒体文件**（图片 / 音乐 / 文本）；
 *   2. **原子落盘**：先写 `.part` 暂存，成功后 rename 成正式名；失败/断电不能留半成品；
 *   3. **路径安全**：拒绝空名、`..`、超长名、奇怪字符，防止越出媒体根目录；
 *   4. **类型白名单**：扩展名必须与声明类型一致，且不允许可执行/脚本类扩展名；
 *   5. **容量纪律**：单文件上限 + 剩余空间预检，避免写爆 TF 卡。
 *
 * 本文件**不做任何 I/O**，只产出"该做什么"的决策；真正的读写由调用方（ESP 侧适配层或
 * 宿主测试的桩）执行。这样同一套判定逻辑可以在 PC 上被 100% 覆盖测试。
 */
#ifndef MEDIA_DOWNLOAD_CORE_H
#define MEDIA_DOWNLOAD_CORE_H

#include <stdint.h>
#include <stddef.h>

namespace media {

/* ---------------- 媒体类型白名单 ---------------- */
enum class MediaType : uint8_t {
  IMAGE = 0,
  MUSIC,
  TEXT,        /* 歌词 / 字幕 / 清单 */
  /**
   * 合成的语音（TTS 落盘）。
   *
   * ══════════════════════════════════════════════════════════════════════
   * 🔴 为什么要**单独一个类型**，而不是塞进 MUSIC
   * ══════════════════════════════════════════════════════════════════════
   * 两者同属"音频文件"，但**生命周期完全不同**：
   *
   * | | MUSIC | VOICE |
   * |---|---|---|
   * | 谁产生 | **用户**（下载的歌） | **AI 自己**（合成的语音）|
   * | 数量 | 有限、用户在意 | **会不断累积**、没人记得 |
   * | 能否删 | **不能**（用户的资产）| **可以**（随时可重新合成）|
   * | 大小上限 | 32 MB | 小得多（一句话）|
   *
   * 混在一起会有两个具体后果：
   *   · 语音缓存满了会**挤占用户的音乐空间**；
   *   · "清理语音缓存"会**误删用户的歌** —— 因为它分不清哪些是 AI 生成的。
   *
   * ⇒ 类型分开 ⇒ 目录分开（`media/voice/`）⇒ **清理只动自己那一份**。
   */
  VOICE,
  COUNT
};

enum class DlState : uint8_t {
  IDLE = 0,     /* 未开始 */
  BUILDING,     /* 已建路径，尚未写入 */
  WRITING,      /* 正在写 .part */
  DONE,         /* 已 rename 成正式名 */
  FAILED        /* 失败，已清理或待清理 */
};

enum class DlError : uint8_t {
  OK = 0,
  ERR_BAD_TYPE,        /* 类型非法 */
  ERR_BAD_EXT,         /* 扩展名与类型不符 / 不在白名单 */
  ERR_BAD_NAME,        /* 文件名非法（空 / .. / 超长 / 非法字符） */
  ERR_TOO_LARGE,       /* 声明尺寸超过单文件上限 */
  ERR_NO_SPACE,        /* TF 卡剩余空间不足 */
  ERR_BAD_STATE,       /* 状态机顺序错误 */
  ERR_SIZE_MISMATCH,   /* 实收字节与声明不符 */
  ERR_HTTP,            /* 传输层报错 */
  ERR_IO               /* 文件读写失败 */
};

/* ---------------- 容量纪律 ---------------- */
static constexpr uint32_t MAX_IMAGE_BYTES = 4u * 1024 * 1024;    /* 单图 4 MB */
static constexpr uint32_t MAX_MUSIC_BYTES = 32u * 1024 * 1024;   /* 单曲 32 MB */
static constexpr uint32_t MAX_TEXT_BYTES  = 512u * 1024;         /* 文本 512 KB */
/* 单条合成语音 2 MB。
 * 一句话在常见码率下是几十 KB 量级，2 MB 足够容纳"语速很慢的长句"；
 * 设上限的理由不是"放不下"，而是**防止服务端返回异常大的内容把卡写满**。 */
static constexpr uint32_t MAX_VOICE_BYTES = 2u * 1024 * 1024;

/* 落盘前预留的余量，避免把卡写满（写满会让 FAT 与其它功能一起崩） */
static constexpr uint32_t FREE_SPACE_RESERVE = 2u * 1024 * 1024; /* 2 MB */

/* 名称长度上限（与 FATFS 长文件名关闭时的 8.3 兼容；保留扩展名） */
static constexpr size_t MAX_STEM_LEN = 48;
static constexpr size_t MAX_PATH_LEN = 160;

/* ---------------- 结果结构 ---------------- */
struct DlResult {
  DlError  err       = DlError::OK;
  DlState  state     = DlState::IDLE;
  uint32_t written   = 0;      /* 已写入 .part 的字节数 */
  uint32_t expected  = 0;      /* 声明的总字节数（0 = 未知，按流式处理） */
  char     path[MAX_PATH_LEN] = {0};      /* 正式文件路径 */
  char     part_path[MAX_PATH_LEN] = {0}; /* 暂存文件路径（提交前有效） */

  bool ok() const { return err == DlError::OK; }
};

/* ---------------- 纯函数 API ---------------- */

/** 按类型返回允许的扩展名表（以 nullptr 结尾）。 */
const char* const* allowed_exts(MediaType t);

/** 类型名（用于日志/清单）。 */
const char* type_name(MediaType t);

/** 错误码名。 */
const char* error_name(DlError e);

/** 状态名。 */
const char* state_name(DlState s);

/** 给定类型下允许的单文件上限。 */
uint32_t max_bytes_for(MediaType t);

/** 判断扩展名（小写，含点，如 ".jpg"）是否属于该类型白名单。 */
bool ext_allowed(MediaType t, const char* ext);

/**
 * @brief 清洗文件名主体（去掉路径分隔符与控制字符，折叠为 '[_0-9A-Za-z.-]'）。
 * @param in       原始名（可含扩展名也可以不含）
 * @param type     媒体类型（用于校验/补齐扩展名）
 * @param out_stem 输出主体（不含扩展名），长度 <= MAX_STEM_LEN
 * @param out_ext  输出扩展名（含点，小写）
 * @return true = 名称可用；false = 无法产出合法名（调用方应报 ERR_BAD_NAME）
 */
bool sanitize_name(const char* in, MediaType type,
                   char* out_stem, size_t stem_cap,
                   char* out_ext, size_t ext_cap);

/**
 * @brief 构造 TF 卡上的正式路径与暂存路径。
 *   正式：<root>/<subdir>/<stem><ext>      例如 /sdcard/media/music/song01.mp3
 *   暂存：正式路径 + ".part"
 * @return DlResult（err != OK 时 path 为空）
 */
DlResult build_paths(MediaType type, const char* raw_name, const char* root);

/**
 * @brief 开始一次下载（容量与路径预检）。
 * @param declared_size 声明大小；0 = 未知（流式，仍受上限保护）
 * @param free_bytes    TF 卡剩余字节（由调用方查询后传入）
 */
DlResult begin(MediaType type, const char* raw_name, const char* root,
               uint32_t declared_size, uint64_t free_bytes);

/**
 * @brief 记入一段已接收的字节（分块写入用）。
 * @return 出错时应中止并调用 abort()
 */
DlResult add_chunk(DlResult& r, uint32_t n);

/**
 * @brief 提交：校验总大小后 rename .part → 正式文件。
 * @param actually_written 实际写入字节数（与 r.written 交叉校验）
 */
DlResult commit(DlResult& r, uint32_t actually_written);

/** 失败清理：删除 .part（幂等）。 */
DlResult abort(DlResult& r);

/** 从 HTTP 状态码映射到下载结果（2xx = 可继续，其余 = 失败）。 */
DlError classify_http_status(int status);

}  /* namespace media */

#endif  /* MEDIA_DOWNLOAD_CORE_H */
