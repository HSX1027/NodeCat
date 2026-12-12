/**
 * @file decodable_formats.cpp
 * @brief "能不能解码"的权威表。理由见头文件。
 */
#include "decodable_formats.h"
#include <string.h>
#include <ctype.h>

/* ══════════════════════════════════════════════════════════════════════════
 * 判据：**"真的有一处代码能解它"**，而不是"常见"或"业界都支持"。
 *
 * 每一条都要能指出**具体是哪段代码** —— 否则这张表就成了"我希望支持"清单，
 * 而那正是本轮要消灭的东西。
 * ══════════════════════════════════════════════════════════════════════════ */
static const decodable_fmt_t kDecodable[] = {
  /* 图片：`meme_render` 的格式嗅探 + 四个解码器，以及自定义壁纸 `wallpaper_image.c`（各有多套宿主用例）*/
  { ".bmp",  "image_bmp.cpp (BM magic) + wallpaper_image.c (24/32bpp)" },
  { ".jpg",  "image_jpeg.cpp (FF D8) + jpeg_idct.cpp + wallpaper_image.c" },
  { ".jpeg", "image_jpeg.cpp (FF D8) + jpeg_idct.cpp + wallpaper_image.c" },
  /* 注：`.cwp` 为专用锁屏/桌面动态壁纸容器（见 `wallpaper.cpp`），不走媒体下载白名单 */
  { ".png",  "image_png.cpp + inflate.cpp (89 50 4E 47)" },
  { ".gif",  "image_gif.cpp (GIF87a/GIF89a, first frame)" },

  /* 音频：**只有 minimp3**。
   * ⚠️ 这正是本轮的核心：全工程搜 `flac|aac|m4a|ogg|opus` 的**解码器**
   *    是**零处**，所以它们都不该出现在白名单里。 */
  { ".mp3",  "mp3_decoder.h (minimp3)" },

  /* 裸 PCM：A2DP 通路**本来就收原始 PCM**（`audio_stream` 推的就是 PCM），
   * 不需要解码器 —— 它是"直接送"，不是"解码"。 */
  { ".pcm",  "raw PCM over A2DP (audio_stream.h), no decoder needed" },

  /* ⚠️ `.wav` **仍然不在表里**，但理由**变了** —— 这一点值得写清楚。
   *
   * v0.8.88 时的理由：**没有任何代码解 RIFF 头**（全工程搜 `RIFF` 零处）。
   * v0.8.89 起，那条理由**已经不成立**：`wav_parse.[ch]` 就是头解析器。
   * v0.8.90 起，`wav_decoder` 也接进了 `AudioOutput`（按扩展名选解码器）。
   *
   * 🔴 那么为什么还不在表里？**因为从没在真机上放过一次。**
   *
   *   · `wav_decoder` 依赖 `FILE*` ⇒ **没有宿主用例**（与 `Mp3Decoder` 一样）；
   *   · 本项目对这类适配器的既定做法是"策略抽成纯函数、适配器真机验"，
   *     而 `wav_check_playable`（A2DP 契约）确实有 58 项宿主用例 ——
   *     但那**只证明判据对，不证明搬运对**（偏移、分块边界、EOF 都可能错）。
   *
   * ⇒ **"已实现但未验证"和"未实现"是两件事**，而白名单承诺的是后者之外的东西：
   *    **用户能放出来**。在真机验证之前加进去，就又回到了"收了却放不出来"。
   *
   * ⚠️ 激活只差一步：真机放一次符合契约的 WAV 通过后，
   *    把 `.wav` 加进 `kMusicExts` 与本表（并写明 `wav_decoder.cpp` 的理由），
   *    T58 会立刻核对两项一致。**不要只改白名单。** */
};
static const int kDecodableCount = (int)(sizeof(kDecodable) / sizeof(kDecodable[0]));

/** 大小写不敏感的比较（只对扩展名这类短 ASCII 串用）。 */
static int ieq(const char* a, const char* b) {
  if (!a || !b) return 0;
  while (*a && *b) {
    if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
    ++a; ++b;
  }
  return *a == 0 && *b == 0;
}

const decodable_fmt_t* decodable_all(int* count) {
  if (count) *count = kDecodableCount;
  return kDecodable;
}

const decodable_fmt_t* decodable_find(const char* ext) {
  for (int i = 0; i < kDecodableCount; ++i) {
    if (ieq(kDecodable[i].ext, ext)) return &kDecodable[i];
  }
  return 0;
}

int decodable_has(const char* ext) {
  return decodable_find(ext) != 0;
}

const char* decodable_decoder_for(const char* ext) {
  const decodable_fmt_t* f = decodable_find(ext);
  return f ? f->decoder : 0;
}

/* 索引与 `media::MediaType` 的序号一致：
 *   IMAGE=0, MUSIC=1, TEXT=2, VOICE=3
 * ⚠️ 这里**不 include** `media_download_core.h`：那会把 ArduinoJson
 *    拖进这个纯模块，而它要能在没有 ArduinoJson 的地方用。
 *    序号一致性由 T58 的断言守住（它两侧都能看到）。 */
int media_type_needs_decoder(int type_index) {
  switch (type_index) {
    case 0: return 1;   /* IMAGE：字节不是给人看的，必须有解码器 */
    case 1: return 1;   /* MUSIC */
    case 2: return 0;   /* TEXT：**直接显示**，不存在"解码器" */
    case 3: return 1;   /* VOICE */
    default: return 0;
  }
}