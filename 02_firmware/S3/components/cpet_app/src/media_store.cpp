/**
 * @file media_store.cpp
 * @brief TF 卡媒体库存储层实现（文件 I/O）；策略复用 media_download_core（纯逻辑、已测）。
 *
 * 注意：本文件虽为 .cpp（因要调用 media_download_core 的 C++ 接口），
 *       但对外暴露的是**纯 C 接口**（media_store.h），供 main.c 使用。
 */
#include "media_store.h"
#include "media_download_core.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ESP-IDF 不提供 sys/statvfs.h；FAT 的容量查询用 esp_vfs_fat_info()。
 * 头文件在 fatfs 组件（本组件已在 REQUIRES 中声明 fatfs）。 */
#include "esp_vfs_fat.h"
#include "esp_log.h"

using namespace media;

static const char* TAG = "MEDIA";

/* ─────────────── 内部状态 ─────────────── */
struct media_writer {
  FILE*        fp;
  char         part_path[192];
  char         final_path[192];
  uint32_t     written;
  uint32_t     declared;
  MediaType    type;
  bool         failed;
};

static char   s_root[64];       /* "/sdcard" */
static bool   s_ready = false;
static char   s_err[128] = "未初始化";

/* 目录表**必须与 `media_type_t` 逐项对齐** —— 顺序即索引。
 * 新增类型时漏改这里，会让该类型落到 `nullptr`（`media_store_dir` 会失败），
 * 或者更糟：与另一个类型**共用目录**。 */
static const char* kDirRel[MEDIA_TYPE_COUNT] = {
  "media/image", "media/music", "media/text",
  /* VOICE：AI 合成的语音。**独立目录**是"清理只动自己那一份"的前提。 */
  "media/voice",
};

static MediaType to_core(media_type_t t) {
  switch (t) {
    case MEDIA_TYPE_IMAGE: return MediaType::IMAGE;
    case MEDIA_TYPE_MUSIC: return MediaType::MUSIC;
    case MEDIA_TYPE_TEXT:  return MediaType::TEXT;
    case MEDIA_TYPE_VOICE: return MediaType::VOICE;
    default:               return MediaType::IMAGE;
  }
}

static void set_err(const char* fmt, const char* a = nullptr) {
  if (a) snprintf(s_err, sizeof(s_err), fmt, a);
  else   snprintf(s_err, sizeof(s_err), "%s", fmt);
}

const char* media_store_last_error(void) { return s_err; }

const char* media_type_name(media_type_t t) {
  return (t < MEDIA_TYPE_COUNT) ? type_name(to_core(t)) : "?";
}

bool media_store_ready(void) { return s_ready; }

bool media_store_dir(media_type_t type, char* out, size_t cap) {
  if (!s_ready || type >= MEDIA_TYPE_COUNT || !out) return false;
  int n = snprintf(out, cap, "%s/%s", s_root, kDirRel[type]);
  return n > 0 && (size_t)n < cap;
}

/* ─────────────── 初始化 ─────────────── */
bool media_store_init(const char* mount_point) {
  if (!mount_point || !mount_point[0]) { set_err("挂载点为空"); return false; }

  /* 🔴 v0.9.2：**先判长度，再碰文件系统**。
   *
   * 原写法是无条件 `snprintf(s_root, sizeof(s_root), "%s", mount_point);`
   * —— `s_root` 只有 64 字节，超长挂载点会被**静默截断**。后果不是"报个错"，
   * 而是一连串**看起来正常**的行为：
   *   · 截断后的目录树会被**真的建出来**（`mkdir` 成功）；
   *   · 容量探测（`esp_vfs_fat_info`）在截断后的路径上**也能成功**；
   *   ⇒ `media_store_init` 报 **OK**，而此后**每一次写入都失败**，
   *     错误信息里**一个字都不会提到长度**。
   *
   * 实测过这个形状：测试根目录 `.../t63_media` 被存成 `.../t63_medi`，
   * 截断后的树被建出来、探测通过，于是 init 成功而写入全败。
   *
   * 所以这里**显式拒绝**，并且把**实际长度与上限**写进错误串 ——
   * 与本项目"错误诊断要能指导下一步"的约定一致
   * （对照 `trend_manifest` 的 `TREND_MAX_PATH`、`dl_request` 的 `truncated`）。
   *
   * ⚠️ 顺序是有意的：**在任何 `mkdir` 之前返回**，
   *    免得先建出一棵属于截断路径的垃圾目录树再报错。
   * ⚠️ 用长度而不是"截断后不相等"来判断：`snprintf` 的返回值是**本该写入的长度**，
   *    它不受 `sizeof` 影响，是最直接的判据。 */
  const int need = snprintf(s_root, sizeof(s_root), "%s", mount_point);
  if (need < 0 || need >= (int)sizeof(s_root)) {
    char msg[128];
    snprintf(msg, sizeof(msg), "挂载点过长：%d 字符（上限 %d）",
             need < 0 ? -1 : need, (int)sizeof(s_root) - 1);
    /* `set_err(fmt)` 单参版本是**纯字符串拷贝**（不再做格式化），
     * 所以这里直接传已经拼好的串。 */
    set_err(msg);
    s_ready = false;
    return false;
  }

  for (int i = 0; i < MEDIA_TYPE_COUNT; ++i) {
    char dir[160];
    if (snprintf(dir, sizeof(dir), "%s/%s", s_root, kDirRel[i]) >= (int)sizeof(dir)) {
      set_err("目录路径过长"); return false;
    }
    /* 逐级建目录：先 media 再子目录（mkdir 幂等，EEXIST 视为成功） */
    char base[160];
    snprintf(base, sizeof(base), "%s/%s", s_root, MEDIA_ROOT_REL);
    mkdir(base, 0775);
    if (mkdir(dir, 0775) != 0 && errno != EEXIST) {
      ESP_LOGW(TAG, "建目录失败 %s: errno=%d", dir, errno);
    }
  }

  /* 可达性检查：能取到容量即认为挂载可用 */
  uint64_t total = 0, freeb = 0;
  if (esp_vfs_fat_info(s_root, &total, &freeb) != ESP_OK) {
    set_err("容量查询失败（TF 卡未挂载？）");
    s_ready = false;
    return false;
  }
  s_ready = true;
  set_err("OK");
  ESP_LOGI(TAG, "媒体库就绪：%s（总 %llu MB / 剩 %llu MB）", s_root,
           (unsigned long long)(total / (1024 * 1024)),
           (unsigned long long)(freeb / (1024 * 1024)));
  return true;
}

bool media_store_stat(media_stat_t* out) {
  if (!out || !s_ready) return false;
  memset(out, 0, sizeof(*out));
  uint64_t total = 0, freeb = 0;
  if (esp_vfs_fat_info(s_root, &total, &freeb) != ESP_OK) return false;
  out->total_kb = total / 1024;
  out->free_kb  = freeb / 1024;

  uint32_t* cnt[MEDIA_TYPE_COUNT] = { &out->image_count, &out->music_count, &out->text_count,
                                      &out->voice_count };
  for (int i = 0; i < MEDIA_TYPE_COUNT; ++i) {
    char dir[160];
    if (!media_store_dir((media_type_t)i, dir, sizeof(dir))) continue;
    DIR* d = opendir(dir);
    if (!d) continue;
    struct dirent* e;
    while ((e = readdir(d)) != nullptr) {
      if (e->d_name[0] == '.') continue;
      (*cnt[i])++;
    }
    closedir(d);
  }
  return true;
}

uint32_t media_store_list(media_type_t type, char* out, size_t cap, size_t name_cap) {
  if (!s_ready || type >= MEDIA_TYPE_COUNT || !out || name_cap == 0) return 0;
  char dir[160];
  if (!media_store_dir(type, dir, sizeof(dir))) return 0;

  DIR* d = opendir(dir);
  if (!d) return 0;

  uint32_t total = 0, kept = 0;
  struct dirent* e;
  while ((e = readdir(d)) != nullptr) {
    if (e->d_name[0] == '.') continue;
    /* 只列媒体文件，不列 .part 半成品 */
    size_t nl = strlen(e->d_name);
    if (nl > 5 && strcmp(e->d_name + nl - 5, ".part") == 0) continue;
    if (kept < cap) {
      char* slot = out + kept * name_cap;
      strncpy(slot, e->d_name, name_cap - 1);
      slot[name_cap - 1] = '\0';
      ++kept;
    }
    ++total;
  }
  closedir(d);
  return total;
}

bool media_store_delete(media_type_t type, const char* name) {
  if (!s_ready || type >= MEDIA_TYPE_COUNT || !name || !name[0]) return false;
  /* 安全：拒绝任何含路径分隔符或 .. 的名字 —— 删除只允许发生在媒体目录内 */
  if (strchr(name, '/') || strchr(name, '\\') || strstr(name, "..")) {
    set_err("非法文件名（含路径分隔符）");
    return false;
  }
  char path[208];
  char dir[160];
  if (!media_store_dir(type, dir, sizeof(dir))) return false;
  if (snprintf(path, sizeof(path), "%s/%s", dir, name) >= (int)sizeof(path)) {
    set_err("路径过长"); return false;
  }
  if (remove(path) != 0) { set_err("删除失败"); return false; }
  set_err("OK");
  return true;
}

int32_t media_store_read(media_type_t type, const char* name, void* buf, size_t cap) {
  if (!s_ready || type >= MEDIA_TYPE_COUNT || !name || !buf || cap == 0) return -1;
  if (strchr(name, '/') || strchr(name, '\\') || strstr(name, "..")) return -1;
  char path[208], dir[160];
  if (!media_store_dir(type, dir, sizeof(dir))) return -1;
  if (snprintf(path, sizeof(path), "%s/%s", dir, name) >= (int)sizeof(path)) return -1;

  FILE* fp = fopen(path, "rb");
  if (!fp) { set_err("打开失败"); return -1; }
  size_t n = fread(buf, 1, cap, fp);
  bool err = ferror(fp) != 0;
  fclose(fp);
  if (err) { set_err("读取失败"); return -1; }
  return (int32_t)n;
}

/* ─────────────── 流式写入 ─────────────── */

/* 空间预检：剩余字节；失败返回 0 */
static uint64_t free_bytes(void) {
  uint64_t total = 0, freeb = 0;
  if (esp_vfs_fat_info(s_root, &total, &freeb) != ESP_OK) return 0;
  return freeb;
}

media_writer_t* media_writer_open(media_type_t type, uint16_t index, const char* raw_name,
                                  uint32_t declared, char* out_path, size_t path_cap) {
  if (!s_ready || type >= MEDIA_TYPE_COUNT || !out_path) { set_err("未就绪"); return nullptr; }

  /* 1) 用已测的纯逻辑做路径构造 + 容量/空间预检 */
  /* ⚠️ BUG FIX: hand `build_paths()` the MEDIA ROOT (`<mount>/media`), not the
   * type directory.
   *
   * `build_paths()` takes a root and appends `<subdir>/<stem><ext>` itself,
   * where the subdir is just the type leaf (`image`/`music`/`text`/`voice`).
   * Its contract, stated in `media_download_core.h` and asserted by T1, is:
   *     build_paths(MUSIC, "song01.mp3", "/sdcard/media")
   *         -> "/sdcard/media/music/song01.mp3"
   *
   * This function used to pass `media_store_dir(type)`, which is ALREADY
   * `<mount>/media/<type>` -- so the type segment was appended a SECOND time
   * and every file landed in `<mount>/media/<type>/<type>/<name>`.
   *
   * The consequence was measured, and it is the whole reason this looked
   * mysterious: `media_store_dir()` is what the listing, the statistics,
   * `PLAY` and `sweep_voice` all use, so those looked in
   * `<mount>/media/<type>` while the writer wrote one level deeper. The listing
   * reported zero files, sweep removed nothing, and playback never found what
   * had just been written; the only visible symptom was "cannot create
   * temporary file" whenever that extra directory happened not to exist.
   *
   * ⚠️ `media_store_dir()` itself is correct and unchanged -- the whole project
   *    keys off `media/<type>/` (`media_path.cpp`, the meme index, the trend
   *    manifest). It was only this argument that was wrong. */
  char root[160];
  snprintf(root, sizeof(root), "%s/%s", s_root, MEDIA_ROOT_REL);
  if (!root[0]) { set_err("未初始化"); return nullptr; }
  /* 加序号前缀：把 raw_name 的名字部分改造成 "<idx>_<clean>" */
  char stem[64] = {0}, ext[8] = {0};
  if (!sanitize_name(raw_name, to_core(type), stem, sizeof(stem), ext, sizeof(ext))) {
    set_err("文件名非法或扩展名不匹配类型");
    return nullptr;
  }
  char numbered[96];
  snprintf(numbered, sizeof(numbered), "%03u_%s%s", (unsigned)(index % 1000), stem, ext);

  DlResult r = begin(to_core(type), numbered, root, declared, free_bytes());
  if (!r.ok()) {
    set_err("预检失败：%s", error_name(r.err));
    return nullptr;
  }

  auto* w = new media_writer_t();
  if (!w) { set_err("内存不足"); return nullptr; }
  memset(w, 0, sizeof(*w));
  w->type = to_core(type);
  w->declared = declared;
  snprintf(w->final_path, sizeof(w->final_path), "%s", r.path);
  snprintf(w->part_path, sizeof(w->part_path), "%s", r.part_path);

  w->fp = fopen(w->part_path, "wb");
  if (!w->fp) {
    set_err("无法创建暂存文件");
    delete w;
    return nullptr;
  }
  if (out_path && path_cap) {
    strncpy(out_path, w->final_path, path_cap - 1);
    out_path[path_cap - 1] = '\0';
  }
  set_err("OK");
  return w;
}

uint32_t media_writer_write(media_writer_t* w, const void* data, uint32_t len) {
  if (!w || !w->fp || w->failed) return 0;
  /* 单文件上限保护（类型相关） */
  if (w->written + len > max_bytes_for(w->type)) {
    ESP_LOGE(TAG, "超过单文件上限（%u B）", (unsigned)max_bytes_for(w->type));
    w->failed = true;
    return 0;
  }
  size_t n = fwrite(data, 1, len, w->fp);
  if (n != len) {
    ESP_LOGE(TAG, "写入失败：%u/%u（errno=%d）", (unsigned)n, (unsigned)len, errno);
    w->failed = true;
    return (uint32_t)n;
  }
  w->written += (uint32_t)n;
  return (uint32_t)n;
}

bool media_writer_commit(media_writer_t* w) {
  if (!w || !w->fp || w->failed) { set_err("提交前已失败"); return false; }

  /* 1) 落盘：fflush + fsync 后再 rename，保证断电不产生"看起来完整"的半文件 */
  if (fflush(w->fp) != 0) { set_err("fflush 失败"); w->failed = true; return false; }
  int fd = fileno(w->fp);
  if (fd >= 0 && fsync(fd) != 0) {
    ESP_LOGW(TAG, "fsync 失败（继续尝试 rename）：errno=%d", errno);
  }
  fclose(w->fp);
  w->fp = nullptr;

  /* 2) 长度校验：声明值与实写值必须一致（声明 0 = 未知，不校验） */
  if (w->declared != 0 && w->written != w->declared) {
    ESP_LOGE(TAG, "长度不符：声明 %u，实收 %u", (unsigned)w->declared, (unsigned)w->written);
    remove(w->part_path);
    set_err("长度不符");
    delete w;
    return false;
  }
  if (w->written == 0) {
    remove(w->part_path);
    set_err("零字节文件");
    delete w;
    return false;
  }

  /* 3) 原子提交 */
  if (rename(w->part_path, w->final_path) != 0) {
    ESP_LOGE(TAG, "rename 失败：errno=%d", errno);
    remove(w->part_path);
    set_err("rename 失败");
    delete w;
    return false;
  }
  ESP_LOGI(TAG, "✅ 媒体落盘：%s（%u B）", w->final_path, (unsigned)w->written);
  set_err("OK");
  delete w;
  return true;
}

void media_writer_abort(media_writer_t* w) {
  if (!w) return;
  if (w->fp) { fclose(w->fp); w->fp = nullptr; }
  if (w->part_path[0]) remove(w->part_path);
  set_err("已中止");
  delete w;
}

uint32_t media_writer_written(const media_writer_t* w) {
  return w ? w->written : 0;
}

/* ══════════════════════════════════════════════════════════════════════════
 * MIG(ML-0310)：清理合成语音（**只动 AI 自己产生的那一份**）
 *
 * 为什么存在：语音缓存会**不断累积**（每句新话一条），
 * 而卡满时必须先牺牲**可以重新生成的**东西 —— 那就是语音。
 * 音乐/图片是用户放进去的，删掉就没了，**永远不在这里清**。
 *
 * 🔴 这个函数能写得这么简单，前提是"语音"是**独立类型、独立目录**。
 *    如果它和音乐共用一个目录，实现上就**无法区分该删谁** ——
 *    而写错的代价是**用户丢歌**。类型分开不是洁癖，是**安全边界**。
 * ══════════════════════════════════════════════════════════════════════════ */
int media_store_sweep_voice(void) {
  if (!s_ready) { set_err("未就绪"); return -1; }

  char dir[160];
  if (!media_store_dir(MEDIA_TYPE_VOICE, dir, sizeof(dir))) {
    set_err("语音目录路径过长");
    return -1;
  }
  DIR* d = opendir(dir);
  if (!d) { set_err("语音目录不可达"); return -1; }

  int removed = 0;
  struct dirent* e;
  while ((e = readdir(d)) != nullptr) {
    const char* n = e->d_name;
    if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0))) continue;  /* . 与 .. */

    /* ⚠️ **只删白名单扩展名**。
     *    万一有人往这个目录里放了别的东西（用户手动拷进来的），
     *    这里就不该动它 —— "清理缓存"不该变成"删掉不认识的文件"。 */
    const char* dot = strrchr(n, '.');
    if (!dot || !media::ext_allowed(MediaType::VOICE, dot)) continue;

    char full[300];
    const int m = snprintf(full, sizeof(full), "%s/%s", dir, n);
    if (m <= 0 || (size_t)m >= sizeof(full)) continue;   /* 路径过长：跳过，不猜 */
    if (remove(full) == 0) ++removed;
  }
  closedir(d);
  set_err("语音清理完成");
  return removed;
}
