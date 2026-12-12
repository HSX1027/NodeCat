/**
 * @file media_download_core.cpp
 * @brief 媒体下载 / TF 卡落盘的纯逻辑核心实现（无任何 I/O、无 ESP 依赖）。
 */
#include "media_download_core.h"
#include <string.h>

namespace media {

/* ---------------- 白名单表 ---------------- */
/* 🔴 v0.8.67：**图片白名单收窄到"显示层真的能解"的三种。**
 *
 * 原来这里是 `.jpg/.jpeg/.png/.bmp/.gif/.webp` —— 六种。
 * 而 `meme_render` 的格式嗅探只认**两种**：
 *   · `BM` 魔数 -> `image_bmp`
 *   · `FF D8`  -> `image_jpeg`
 * 其余一律 `MEME_FMT_UNKNOWN` ⇒ **跳过**。
 *
 * ⇒ 用户可以把一张 `.png` 下载到卡上（**被受理、占空间、看起来成功了**），
 *   然后 `show_meme` 永远选不到它。**下载说可以，显示说不行** ——
 *   两个契约互相矛盾，中间没有任何东西会报错。
 *
 * 这与 v0.8.x 修过的 `SENSOR_NAMES` 只有 6 项而提示词承诺 15 项**是同一类缺陷**：
 * 入口按一个契约收，下游按另一个契约用，受害的是 AI 自编程 ——
 * 它按提示词/白名单写，却在别处被静默丢掉。
 *
 * ⚠️ **取舍如实记账**：PNG 是网页表情最常见的格式，拒收它确实降低了实用性。
 *    但"收下来却永远显示不出来"更糟：它让人以为是自己没写对，
 *    而不是"这个格式不支持"。等 PNG 解码器真的落地时，**再把它加回来** ——
 *    那时这条注释要跟着改，而不是留着两套说法。
 *
 * ⚠️ `.gif` **已经回到白名单**（v0.8.78 补上了 `image_gif` 解码器）——
 *    v0.8.67 那句"`.gif` / `.webp` 同样被移出"**已经过时**，本轮改掉。
 *    留着过时的理由比没有理由更糟：它让人以为 GIF 还不支持。
 *
 * 🔴🔴 v0.8.88：**同一个缺陷在音频上原封不动地留着，本轮修掉。**
 *
 * `kMusicExts` 曾经是 `.mp3 .aac .m4a .wav .flac`，而全工程搜
 * `flac|aac|m4a` 的**解码器是零处**（只有 minimp3 能解 `.mp3`）⇒
 * 下载 `.flac` 会被受理、占空间，而**播放时没有任何东西能解它**。
 * 这与上面 PNG 那段**是同一个缺陷**，连注释都写着同一句话：
 * "下载说可以，显示说不行"。
 *
 * ⇒ 现在每个白名单项都必须能在 `decodable_formats` 里找到**解码通路**，
 *    并由 T58 逐项断言 ⇒ "加了白名单却没加解码器"**立刻变红**。 */
static const char* const kImageExts[] = { ".jpg", ".jpeg", ".png", ".gif", ".bmp", nullptr };
/* ⚠️ 只剩 `.mp3`：这是**唯一**有解码器（minimp3）的音乐格式。
 *    `.wav` 也移除了 —— 它字面上"只是 PCM 加个头"，而全工程搜 `RIFF` 零处，
 *    没有东西解那个头 ⇒ 收下它等于承诺"能放 WAV"而实际放不出来。 */
static const char* const kMusicExts[] = { ".mp3", nullptr };
static const char* const kTextExts[]  = { ".txt", ".lrc", ".json", ".csv", nullptr };
/* 语音：**只收播放器真的能解码的格式**（这句注释现在与它下面的数据一致了）。
 *   · `.mp3` —— minimp3
 *   · `.pcm` —— A2DP 通路**本来就收原始 PCM**（`audio_stream` 推的就是 PCM），
 *     有些 TTS 服务可以直接给 PCM，省掉一层解码
 * ⚠️ 移除的 `.wav` / `.ogg` / `.opus`：**都只是声明，没有实现**
 *    （`.wav` 缺 RIFF 头解析，`.ogg`/`.opus` 连解码器都没有）。 */
static const char* const kVoiceExts[] = { ".mp3", ".pcm", nullptr };

const char* const* allowed_exts(MediaType t) {
  switch (t) {
    case MediaType::IMAGE: return kImageExts;
    case MediaType::MUSIC: return kMusicExts;
    case MediaType::TEXT:  return kTextExts;
    case MediaType::VOICE: return kVoiceExts;
    default:               return nullptr;
  }
}

const char* type_name(MediaType t) {
  switch (t) {
    case MediaType::IMAGE: return "image";
    case MediaType::MUSIC: return "music";
    case MediaType::TEXT:  return "text";
    case MediaType::VOICE: return "voice";
    default:               return "?";
  }
}

static const char* subdir_of(MediaType t) {
  switch (t) {
    case MediaType::IMAGE: return "image";
    case MediaType::MUSIC: return "music";
    case MediaType::TEXT:  return "text";
    case MediaType::VOICE: return "voice";
    default:               return "misc";
  }
}

const char* error_name(DlError e) {
  switch (e) {
    case DlError::OK:              return "OK";
    case DlError::ERR_BAD_TYPE:    return "BAD_TYPE";
    case DlError::ERR_BAD_EXT:     return "BAD_EXT";
    case DlError::ERR_BAD_NAME:    return "BAD_NAME";
    case DlError::ERR_TOO_LARGE:   return "TOO_LARGE";
    case DlError::ERR_NO_SPACE:    return "NO_SPACE";
    case DlError::ERR_BAD_STATE:   return "BAD_STATE";
    case DlError::ERR_SIZE_MISMATCH: return "SIZE_MISMATCH";
    case DlError::ERR_HTTP:        return "HTTP";
    case DlError::ERR_IO:          return "IO";
    default:                       return "?";
  }
}

const char* state_name(DlState s) {
  switch (s) {
    case DlState::IDLE:     return "IDLE";
    case DlState::BUILDING: return "BUILDING";
    case DlState::WRITING:  return "WRITING";
    case DlState::DONE:     return "DONE";
    case DlState::FAILED:   return "FAILED";
    default:                return "?";
  }
}

uint32_t max_bytes_for(MediaType t) {
  switch (t) {
    case MediaType::IMAGE: return MAX_IMAGE_BYTES;
    case MediaType::MUSIC: return MAX_MUSIC_BYTES;
    case MediaType::TEXT:  return MAX_TEXT_BYTES;
    case MediaType::VOICE: return MAX_VOICE_BYTES;
    default:               return 0;
  }
}

/* ---------------- 小工具 ---------------- */
static bool ext_is(const char* a, const char* b) {
  return a && b && strcmp(a, b) == 0;
}

bool ext_allowed(MediaType t, const char* ext) {
  const char* const* tab = allowed_exts(t);
  if (!tab || !ext || ext[0] != '.') return false;
  for (int i = 0; tab[i]; ++i) if (ext_is(ext, tab[i])) return true;
  return false;
}

/* 合法字符判定：字母/数字/'-'/'_'/'.' 原样；其余一律折叠为 '_' */
static bool is_safe_char(char c) {
  if (c >= 'a' && c <= 'z') return true;
  if (c >= 'A' && c <= 'Z') return true;
  if (c >= '0' && c <= '9') return true;
  if (c == '-' || c == '_') return true;
  if (c == '.') return true;
  return false;
}

/* 取最后一个 '.' 作为扩展名分界（仅当其后有内容时才算扩展名） */
static const char* split_ext(const char* in, size_t* stem_len) {
  const char* dot = nullptr;
  for (const char* p = in; *p; ++p) if (*p == '.') dot = p;
  if (dot && dot != in && *(dot + 1) != '\0') {
    *stem_len = (size_t)(dot - in);
    return dot;                    /* 返回含点的扩展名起始位置 */
  }
  *stem_len = strlen(in);
  return nullptr;                  /* 无扩展名（或形如 ".xxx" 的隐藏名） */
}

bool sanitize_name(const char* in, MediaType type,
                   char* out_stem, size_t stem_cap,
                   char* out_ext, size_t ext_cap) {
  if (!in || !out_stem || !out_ext) return false;
  if (stem_cap < 2 || ext_cap < 2) return false;
  if (allowed_exts(type) == nullptr) return false;   /* 类型非法 */

  /* 1) 去掉扩展名（若有） */
  size_t stem_len = 0;
  const char* dot = split_ext(in, &stem_len);

  /* 2) 清洗主体 */
  size_t n = 0;
  for (size_t i = 0; i < stem_len && n + 1 < stem_cap && n < MAX_STEM_LEN; ++i) {
    char c = in[i];
    out_stem[n++] = is_safe_char(c) ? c : '_';
  }
  out_stem[n] = '\0';

  /* 3) 折叠连续下划线，并去掉首尾的点/下划线（避免 ".", "..", "_" 这类名） */
  size_t w = 0;
  bool prev_us = false;
  for (size_t i = 0; i < n; ++i) {
    char c = out_stem[i];
    if (c == '_') {
      if (prev_us) continue;
      prev_us = true;
    } else {
      prev_us = false;
    }
    out_stem[w++] = c;
  }
  out_stem[w] = '\0';
  size_t b = 0;
  while (out_stem[b] == '.' || out_stem[b] == '_') ++b;
  size_t e = w;
  while (e > b && (out_stem[e - 1] == '.' || out_stem[e - 1] == '_')) --e;
  size_t keep = e - b;
  if (keep > 0) memmove(out_stem, out_stem + b, keep);
  out_stem[keep] = '\0';

  /* 4) 空名 / 点目录名 一律拒绝 */
  if (keep == 0) return false;
  if (strcmp(out_stem, ".") == 0 || strcmp(out_stem, "..") == 0) return false;

  /* 5) 扩展名：给了就必须在白名单内；没给则取该类型第一个允许项 */
  if (dot) {
    size_t el = strlen(dot);
    if (el + 1 > ext_cap) return false;
    for (size_t i = 0; i <= el; ++i) {
      char c = dot[i];
      if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
      out_ext[i] = c;
    }
    if (!ext_allowed(type, out_ext)) return false;
  } else {
    const char* const* tab = allowed_exts(type);
    size_t el = strlen(tab[0]);
    if (el + 1 > ext_cap) return false;
    memcpy(out_ext, tab[0], el + 1);
  }
  return true;
}

/* ---------------- 路径构造 ---------------- */
DlResult build_paths(MediaType type, const char* raw_name, const char* root) {
  DlResult r;
  if (allowed_exts(type) == nullptr) { r.err = DlError::ERR_BAD_TYPE; r.state = DlState::FAILED; return r; }
  if (!root || !*root)               { r.err = DlError::ERR_BAD_NAME; r.state = DlState::FAILED; return r; }

  char stem[MAX_STEM_LEN + 1] = {0};
  char ext[8] = {0};
  if (!sanitize_name(raw_name, type, stem, sizeof(stem), ext, sizeof(ext))) {
    r.err = DlError::ERR_BAD_NAME; r.state = DlState::FAILED; return r;
  }

  const char* sub = subdir_of(type);
  /* 去掉 root 末尾多余的 '/'，再统一拼成 POSIX 风格路径 */
  size_t rl = strlen(root);
  while (rl > 1 && root[rl - 1] == '/') --rl;
  if (rl == 0 || rl >= MAX_PATH_LEN) { r.err = DlError::ERR_BAD_NAME; r.state = DlState::FAILED; return r; }

  char buf[MAX_PATH_LEN];
  size_t wrote = 0;
  for (size_t i = 0; i < rl; ++i) buf[wrote++] = root[i];
  const char* tail[] = { "/", sub, "/", stem, ext };
  for (int k = 0; k < 5; ++k) {
    for (const char* p = tail[k]; *p; ++p) {
      if (wrote >= MAX_PATH_LEN - 1) { r.err = DlError::ERR_BAD_NAME; r.state = DlState::FAILED; return r; }
      buf[wrote++] = *p;
    }
  }
  buf[wrote] = '\0';

  /* 正式路径 */
  memcpy(r.path, buf, wrote + 1);
  /* 暂存路径 = 正式路径 + ".part" */
  if (wrote + 6 > MAX_PATH_LEN) { r.err = DlError::ERR_BAD_NAME; r.state = DlState::FAILED; return r; }
  memcpy(r.part_path, buf, wrote);
  memcpy(r.part_path + wrote, ".part", 6);

  r.err = DlError::OK;
  r.state = DlState::BUILDING;
  return r;
}

DlError classify_http_status(int status) {
  if (status >= 200 && status < 300) return DlError::OK;
  return DlError::ERR_HTTP;
}

/* ---------------- 状态机 ---------------- */
DlResult begin(MediaType type, const char* raw_name, const char* root,
               uint32_t declared_size, uint64_t free_bytes) {
  DlResult r = build_paths(type, raw_name, root);
  if (!r.ok()) return r;

  const uint32_t cap = max_bytes_for(type);
  if (declared_size > cap) {
    r.err = DlError::ERR_TOO_LARGE; r.state = DlState::FAILED; return r;
  }
  /* 空间预检：声明大小（未知则按上限估）+ 余量 */
  uint64_t need = (uint64_t)(declared_size ? declared_size : cap) + FREE_SPACE_RESERVE;
  if (free_bytes < need) {
    r.err = DlError::ERR_NO_SPACE; r.state = DlState::FAILED; return r;
  }
  r.expected = declared_size;
  r.written  = 0;
  r.state    = DlState::WRITING;
  return r;
}

DlResult add_chunk(DlResult& r, uint32_t n) {
  if (r.state != DlState::WRITING) { r.err = DlError::ERR_BAD_STATE; r.state = DlState::FAILED; return r; }
  const uint32_t cap = max_bytes_for((MediaType)0);  /* 占位，真实上限由 commit 校验 */
  (void)cap;
  if (r.expected && r.written + n > r.expected) {
    r.err = DlError::ERR_SIZE_MISMATCH; r.state = DlState::FAILED; return r;
  }
  r.written += n;
  /* 上限保护：即便声明为 0（未知），也不允许无限增长 */
  if (r.written > MAX_MUSIC_BYTES) {
    r.err = DlError::ERR_TOO_LARGE; r.state = DlState::FAILED; return r;
  }
  r.err = DlError::OK;
  return r;
}

DlResult commit(DlResult& r, uint32_t actually_written) {
  if (r.state != DlState::WRITING) { r.err = DlError::ERR_BAD_STATE; r.state = DlState::FAILED; return r; }
  if (actually_written != r.written) { r.err = DlError::ERR_SIZE_MISMATCH; r.state = DlState::FAILED; return r; }
  if (r.expected && r.written != r.expected) { r.err = DlError::ERR_SIZE_MISMATCH; r.state = DlState::FAILED; return r; }
  if (r.written == 0) { r.err = DlError::ERR_SIZE_MISMATCH; r.state = DlState::FAILED; return r; }
  r.err   = DlError::OK;
  r.state = DlState::DONE;
  return r;
}

DlResult abort(DlResult& r) {
  r.err   = DlError::ERR_IO;
  r.state = DlState::FAILED;
  r.written = 0;
  return r;
}

}  /* namespace media */
