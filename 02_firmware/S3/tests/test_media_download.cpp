/**
 * @file test_media_download.cpp
 * @brief media_download_core 的宿主机单元测试（纯逻辑，无需硬件 / 无需 TF 卡）。
 *
 * 运行：见 cpet_next/40_tools/run_host_tests.ps1
 */
#include <cstdio>
#include <cstring>
#include "media_download_core.h"

using namespace media;

static int g_pass = 0, g_fail = 0;

static void check(bool cond, const char* what) {
  if (cond) { ++g_pass; printf("  PASS %s\n", what); }
  else      { ++g_fail; printf("  FAIL %s\n", what); }
}

static bool has_suffix(const char* s, const char* suf) {
  size_t ls = strlen(s), lf = strlen(suf);
  return ls >= lf && strcmp(s + ls - lf, suf) == 0;
}

int main() {
  printf("=== media_download_core 单元测试 ===\n\n");

  /* ---------- 1. 路径构造 ---------- */
  printf("[1] 路径构造与扩展名\n");
  {
    DlResult r = build_paths(MediaType::MUSIC, "song01.mp3", "/sdcard/media");
    check(r.ok(), "音乐：合法名应通过");
    check(strcmp(r.path, "/sdcard/media/music/song01.mp3") == 0, "音乐：路径正确");
    check(has_suffix(r.part_path, ".part"), "音乐：暂存路径带 .part");
    check(strcmp(r.part_path, "/sdcard/media/music/song01.mp3.part") == 0, "音乐：暂存路径正确");
  }
  {
    DlResult r = build_paths(MediaType::IMAGE, "wallpaper.jpg", "/sdcard/media/");
    check(r.ok(), "图片：root 末尾多余 / 应被容忍");
    check(strcmp(r.path, "/sdcard/media/image/wallpaper.jpg") == 0, "图片：路径正确（无重复斜杠）");
  }
  {
    DlResult r = build_paths(MediaType::TEXT, "lyric", "/sdcard/media");
    check(r.ok(), "文本：无扩展名应按白名单补首个（.txt）");
    check(strcmp(r.path, "/sdcard/media/text/lyric.txt") == 0, "文本：自动补 .txt");
  }

  /* ---------- 2. 扩展名白名单 ---------- */
  printf("\n[2] 扩展名白名单（类型与扩展名必须一致）\n");
  {
    DlResult r = build_paths(MediaType::IMAGE, "evil.exe", "/sdcard/media");
    check(!r.ok() && r.err == DlError::ERR_BAD_NAME, "图片：.exe 应被拒绝");
  }
  {
    DlResult r = build_paths(MediaType::IMAGE, "a.mp3", "/sdcard/media");
    check(!r.ok() && r.err == DlError::ERR_BAD_NAME, "图片：跨类型扩展名 .mp3 应被拒绝");
  }
  {
    DlResult r = build_paths(MediaType::MUSIC, "UP.MP3", "/sdcard/media");
    check(r.ok() && strcmp(r.path, "/sdcard/media/music/UP.mp3") == 0, "音乐：大写扩展名应归一为小写");
  }
  check(ext_allowed(MediaType::IMAGE, ".jpg"), "白名单：图片允许 .jpg");
  check(!ext_allowed(MediaType::IMAGE, ".sh"), "白名单：图片拒绝 .sh");
  check(!ext_allowed(MediaType::IMAGE, "jpg"),  "白名单：缺少点号应拒绝");

  /* ---------- 2b. 🔴 v0.8.67：白名单必须与**显示层的解码能力**一致 ----------
   *
   * 这个文件管"什么能下载到卡上"，`meme_render` 管"什么能显示出来"。
   * 两者对图片格式的承诺**必须相同** —— 否则会出现：
   * **下载说可以（受理、占空间、看起来成功了），显示说不行（永远选不到它）**，
   * 中间没有任何东西报错。
   *
   * 这正是原来发生的事：白名单收了 `.png/.gif/.webp`，
   * 而 `meme_render` 的嗅探只认 `BM`（BMP）与 `FF D8`（JPEG）两种。
   *
   * ⚠️ 本用例**故意不 include `image_jpeg.h`**：它要断言的是**一份收窄后的名单**，
   *    而不是"调用解码器问它支持什么"。理由是这是**策略**问题不是能力问题 ——
   *    即使将来 JPEG 解码器支持了某种格式，要不要允许用户下载它仍需单独决定。
   *    但名单一旦扩大，这条断言就会红，逼人回来重新表态。 */
  printf("\n[2b] 图片白名单 == 显示层能解的格式\n");
  {
    static const char* const kSupported[] = { ".jpg", ".jpeg", ".png", ".gif", ".bmp" };
    const int kSupportedN = (int)(sizeof(kSupported) / sizeof(kSupported[0]));

    /* ① 三种能解的必须都在白名单里 */
    int missing = 0;
    for (int i = 0; i < kSupportedN; ++i) {
      if (!ext_allowed(MediaType::IMAGE, kSupported[i])) {
        ++missing;
        printf("       [diag] 白名单缺少 %s\n", kSupported[i]);
      }
    }
    check(missing == 0, "**显示层能解的三种（.jpg/.jpeg/.bmp）都在白名单里**");

    /* ② 不在支持列表里的图片扩展名必须被拒 —— 逐个体检常见的几种 */
    static const char* const kUnsupported[] = { ".webp", ".tif", ".heic", ".svg", ".avif" };
    int wrongly = 0;
    for (int i = 0; i < (int)(sizeof(kUnsupported) / sizeof(kUnsupported[0])); ++i) {
      if (ext_allowed(MediaType::IMAGE, kUnsupported[i])) {
        ++wrongly;
        printf("       [diag] 白名单错误地接受了 %s（显示层解不了）\n", kUnsupported[i]);
      }
    }
    check(wrongly == 0,
          "**显示层解不了的图片扩展名一律被拒**（下载不再承诺做不到的事）");

    /* ④ 🔴 v0.8.88：**音频白名单不得超出解码能力**。
     *
     * 本轮实测：`kMusicExts` 曾是 `.mp3 .aac .m4a .wav .flac`，而全工程
     * 的解码器**只有 minimp3**（只会 `.mp3`）⇒ 下载 `.flac` 会被受理，
     * 而**播放时没有任何东西能解它** —— 与当年 PNG 那次**同一个缺陷**。
     *
     * ⚠️ 这条只是**具体回归**；结构性那条在 T58（逐项对照权威解码表）。 */
    {
      static const char* const kNoDecoder[] = {
        ".flac", ".aac", ".m4a", ".ogg", ".opus", ".wav"
      };
      int offered = 0;
      const MediaType audio_types[] = { MediaType::MUSIC, MediaType::VOICE };
      for (int i = 0; i < (int)(sizeof(kNoDecoder) / sizeof(kNoDecoder[0])); ++i) {
        for (int t = 0; t < 2; ++t) {
          if (ext_allowed(audio_types[t], kNoDecoder[i])) {
            ++offered;
            printf("       [diag] 音频白名单错误地接受了 %s（没有解码器）\n", kNoDecoder[i]);
          }
        }
      }
      check(offered == 0,
            "**没有解码器的音频格式一律被拒**（.flac/.aac/.m4a/.ogg/.opus/.wav）");
      check(ext_allowed(MediaType::MUSIC, ".mp3"), "`.mp3` 仍在音乐白名单（唯一有解码器的）");
      check(ext_allowed(MediaType::VOICE, ".pcm"), "`.pcm` 仍在语音白名单（裸 PCM 通路）");
    }

    /* ③ 反向：白名单里**不能**出现支持列表之外的图片扩展名。
     *    这条是"名单被悄悄扩大"的哨兵。 */
    static const char* const kProbe[] = { ".jpg", ".jpeg", ".bmp", ".png", ".gif",
                                          ".webp", ".tif", ".heic", ".svg", ".ico" };
    int extra = 0;
    for (int i = 0; i < (int)(sizeof(kProbe) / sizeof(kProbe[0])); ++i) {
      const bool in_white = ext_allowed(MediaType::IMAGE, kProbe[i]);
      bool in_supported = false;
      for (int j = 0; j < kSupportedN; ++j)
        if (strcmp(kProbe[i], kSupported[j]) == 0) in_supported = true;
      if (in_white != in_supported) {
        ++extra;
        printf("       [diag] %s：白名单=%d 支持=%d\n", kProbe[i], (int)in_white, (int)in_supported);
      }
    }
    check(extra == 0,
          "**白名单与支持列表逐项一致**（多一个少一个都会红）");
  }
  /* ---------- 3. 路径穿越与非法名 ---------- */
  printf("\n[3] 路径穿越 / 非法名防护\n");
  {
    DlResult r = build_paths(MediaType::IMAGE, "../../etc/passwd.jpg", "/sdcard/media");
    check(r.ok(), "穿越名：应通过但被清洗");
    check(strstr(r.path, "..") == nullptr, "穿越名：结果路径不含 ..");
    check(strstr(r.path, "/etc/") == nullptr, "穿越名：结果路径不含 /etc/");
    check(strncmp(r.path, "/sdcard/media/image/", 20) == 0, "穿越名：仍锁定在媒体根内");
  }
  {
    DlResult r = build_paths(MediaType::IMAGE, "", "/sdcard/media");
    check(!r.ok() && r.err == DlError::ERR_BAD_NAME, "空名应被拒绝");
  }
  {
    DlResult r = build_paths(MediaType::IMAGE, "..", "/sdcard/media");
    check(!r.ok() && r.err == DlError::ERR_BAD_NAME, "纯 '..' 应被拒绝");
  }
  {
    DlResult r = build_paths(MediaType::IMAGE, "...", "/sdcard/media");
    check(!r.ok() && r.err == DlError::ERR_BAD_NAME, "纯 '...' 应被拒绝（清洗后为空）");
  }
  {
    DlResult r = build_paths(MediaType::IMAGE, "a/b\\c:d*e?.jpg", "/sdcard/media");
    check(r.ok(), "非法字符：应通过但被替换");
    check(strchr(r.path, '\\') == nullptr && strchr(r.path, ':') == nullptr &&
          strchr(r.path, '*') == nullptr && strchr(r.path, '?') == nullptr,
          "非法字符：结果不含 \\ : * ?");
  }
  {
    char longname[200];
    memset(longname, 'x', sizeof(longname) - 1);
    longname[sizeof(longname) - 1] = '\0';
    DlResult r = build_paths(MediaType::IMAGE, longname, "/sdcard/media");
    check(r.ok(), "超长名：应通过（被截断）");
    check(strlen(r.path) < MAX_PATH_LEN, "超长名：结果路径不超长");
  }

  /* ---------- 4. 容量纪律 ---------- */
  printf("\n[4] 容量纪律（单文件上限 + 剩余空间预检）\n");
  {
    DlResult r = begin(MediaType::IMAGE, "big.jpg", "/sdcard/media",
                       MAX_IMAGE_BYTES + 1, 100u * 1024 * 1024);
    check(!r.ok() && r.err == DlError::ERR_TOO_LARGE, "超过图片上限应拒绝");
  }
  {
    DlResult r = begin(MediaType::MUSIC, "huge.mp3", "/sdcard/media",
                       MAX_MUSIC_BYTES + 1, 1024u * 1024 * 1024);
    check(!r.ok() && r.err == DlError::ERR_TOO_LARGE, "超过音乐上限应拒绝");
  }
  {
    DlResult r = begin(MediaType::IMAGE, "ok.jpg", "/sdcard/media",
                       1024u * 1024, 1u * 1024 * 1024);
    check(!r.ok() && r.err == DlError::ERR_NO_SPACE, "剩余空间不足（含 2MB 余量）应拒绝");
  }
  {
    DlResult r = begin(MediaType::IMAGE, "ok.jpg", "/sdcard/media",
                       1024u * 1024, 8u * 1024 * 1024);
    check(r.ok() && r.state == DlState::WRITING, "空间充足应进入 WRITING");
    check(r.expected == 1024u * 1024, "expected 应等于声明大小");
  }

  /* ---------- 5. 流式（声明大小未知） ---------- */
  printf("\n[5] 流式下载（声明大小未知）\n");
  {
    DlResult r = begin(MediaType::MUSIC, "stream.mp3", "/sdcard/media", 0, 64u * 1024 * 1024);
    check(r.ok() && r.state == DlState::WRITING, "未知大小应允许开始");
    for (int i = 0; i < 100; ++i) add_chunk(r, 4096);
    check(r.ok() && r.written == 100u * 4096, "分块累加应正确");
    r = commit(r, r.written);
    check(r.ok() && r.state == DlState::DONE, "未知大小提交应成功");
  }
  {
    DlResult r = begin(MediaType::MUSIC, "overflow.mp3", "/sdcard/media", 0, 1024u * 1024 * 1024);
    check(r.ok(), "未知大小：开始成功");
    uint32_t step = 4u * 1024 * 1024;
    bool tripped = false;
    for (int i = 0; i < 16; ++i) {
      r = add_chunk(r, step);
      if (!r.ok()) { tripped = true; break; }
    }
    check(tripped && r.err == DlError::ERR_TOO_LARGE, "未知大小也不得无限增长（超上限即失败）");
  }

  /* ---------- 6. 分块与提交校验 ---------- */
  printf("\n[6] 分块与提交校验\n");
  {
    DlResult r = begin(MediaType::TEXT, "l.lrc", "/sdcard/media", 1000, 8u * 1024 * 1024);
    check(r.ok(), "文本：开始成功");
    r = add_chunk(r, 600); check(r.ok() && r.written == 600, "第一块 600B");
    r = add_chunk(r, 400); check(r.ok() && r.written == 1000, "第二块 400B，累计 1000B");
    r = add_chunk(r, 1);
    check(!r.ok() && r.err == DlError::ERR_SIZE_MISMATCH, "超过声明大小应报 SIZE_MISMATCH");
  }
  {
    DlResult r = begin(MediaType::TEXT, "m.lrc", "/sdcard/media", 1000, 8u * 1024 * 1024);
    add_chunk(r, 999);
    r = commit(r, 999);
    check(!r.ok() && r.err == DlError::ERR_SIZE_MISMATCH, "实收 999 != 声明 1000 应拒绝提交");
  }
  {
    DlResult r = begin(MediaType::TEXT, "n.lrc", "/sdcard/media", 1000, 8u * 1024 * 1024);
    add_chunk(r, 1000);
    r = commit(r, 1000);
    check(r.ok() && r.state == DlState::DONE, "完全一致应提交成功");
  }
  {
    DlResult r = begin(MediaType::TEXT, "z.lrc", "/sdcard/media", 0, 8u * 1024 * 1024);
    r = commit(r, 0);
    check(!r.ok() && r.err == DlError::ERR_SIZE_MISMATCH, "零字节文件应拒绝提交");
  }
  {
    DlResult r = begin(MediaType::TEXT, "s.lrc", "/sdcard/media", 10, 8u * 1024 * 1024);
    r = commit(r, r.written);
    check(!r.ok(), "未写入就提交应失败（状态/大小校验）");
  }
  {
    DlResult r;
    r = add_chunk(r, 10);
    check(!r.ok() && r.err == DlError::ERR_BAD_STATE, "IDLE 状态加块应报 BAD_STATE");
  }

  /* ---------- 7. 失败清理 ---------- */
  printf("\n[7] 失败清理（幂等）\n");
  {
    DlResult r = begin(MediaType::IMAGE, "x.jpg", "/sdcard/media", 100, 8u * 1024 * 1024);
    add_chunk(r, 50);
    r = abort(r);
    check(r.state == DlState::FAILED && r.written == 0, "abort 应回到 FAILED 并清零计数");
    r = abort(r);
    check(r.state == DlState::FAILED, "abort 幂等");
  }

  /* ---------- 8. HTTP 状态映射 ---------- */
  printf("\n[8] HTTP 状态映射\n");
  check(classify_http_status(200) == DlError::OK,  "200 -> OK");
  check(classify_http_status(206) == DlError::OK,  "206（断点续传）-> OK");
  check(classify_http_status(301) != DlError::OK,  "301 -> 非 OK（需显式跟随）");
  check(classify_http_status(404) == DlError::ERR_HTTP, "404 -> ERR_HTTP");
  check(classify_http_status(500) == DlError::ERR_HTTP, "500 -> ERR_HTTP");

  /* ---------- 9. 非法类型 ---------- */
  printf("\n[9] 非法类型\n");
  {
    DlResult r = build_paths((MediaType)99, "a.jpg", "/sdcard/media");
    check(!r.ok() && r.err == DlError::ERR_BAD_TYPE, "未知 MediaType 应被拒绝");
  }
  {
    DlResult r = build_paths(MediaType::IMAGE, "a.jpg", "");
    check(!r.ok() && r.err == DlError::ERR_BAD_NAME, "空 root 应被拒绝");
  }

  /* ---- MIG(ML-0310)：VOICE 类型（AI 合成的语音）----
   *
   * 🔴 这一节守的是**一条安全边界**，不是"多一个类型"这么轻：
   *    语音是 AI 自己产生的、**可以重新合成**的产物；
   *    音乐/图片是**用户放进去的、删掉就没了**。
   *    两者混在一个类型/一个目录里，"清理语音缓存"在实现上
   *    就**无法区分该删谁** —— 而写错的代价是**用户丢歌**。
   *    §这里断言目录与类型名**真的分开了**。 */
  printf("\n[voice]\n");
  {
    /* ① 路径落在 media/voice/ */
    DlResult r = build_paths(MediaType::VOICE, "line.mp3", "/sdcard/media");
    check(r.ok(), "VOICE 能建路径");
    printf("       [info] %s\n", r.path);
    check(strstr(r.path, "/media/voice/") != nullptr,
          "**落在 media/voice/ 而不是 media/music/**（清理只动自己那一份的前提）");
    check(strstr(r.path, "/media/music/") == nullptr,
          "**不在 music 目录里**（否则清理会误删用户的歌）");

    /* ② 类型名是 voice，且与 music 不同 */
    check(strcmp(type_name(MediaType::VOICE), "voice") == 0, "类型名 = voice");
    check(strcmp(type_name(MediaType::VOICE), type_name(MediaType::MUSIC)) != 0,
          "**与 music 的名字不同**（日志/目录才能分辨）");

    /* ③ 扩展名白名单：只收播放器真能解码的 */
    const char* const* ve = allowed_exts(MediaType::VOICE);
    check(ve != nullptr, "**有白名单**（不是 nullptr）");
    if (ve) {
      int has_mp3 = 0, has_wav = 0, has_pcm = 0, has_png = 0;
      for (int i = 0; ve[i]; ++i) {
        if (strcmp(ve[i], ".mp3") == 0) has_mp3 = 1;
        if (strcmp(ve[i], ".wav") == 0) has_wav = 1;
        if (strcmp(ve[i], ".pcm") == 0) has_pcm = 1;
        if (strcmp(ve[i], ".jpg") == 0) has_png = 1;
      }
      /* ⚠️ v0.8.88：这里原本断言"含 `.mp3` 与 `.wav`"，而 **`.wav` 没有解码器**
       *    （全工程搜 `RIFF` 零处，没人解那个头）⇒ 收下它等于承诺"能放 WAV"
       *    而实际放不出来。这条断言**当时是绿的**，正因为它只问"白名单里有没有"，
       *    而不问"收了之后放不放得出来"。 */
      check(has_mp3, "含 .mp3（minimp3 —— **唯一**有解码器的音频格式）");
      check(!has_wav, "**不含 .wav**（没有 RIFF 头解析 ⇒ 收了也放不出来）");
      check(has_pcm, "含 .pcm（A2DP 通路本来就收原始 PCM，可省一层解码）");
      check(!has_png, "**不含图片扩展名**（类型隔离）");
    }

    /* ④ 跨类型扩展名要被拒 —— 这是真正拦住"塞错目录"的地方 */
    {
      DlResult bad = build_paths(MediaType::VOICE, "song.mp3", "/sdcard/media");
      check(bad.ok(), "voice + .mp3 允许");
      /* ⚠️ 拒绝是**对的**，但我第一版把错误码写成了 `ERR_BAD_EXT`，
       *    实测返回的是 `ERR_BAD_NAME` —— 断言命名了**实现不会返回的码**。
       *
       * 实测发现：`ERR_BAD_EXT` 在 `media_download_core.cpp` 里
       * **只出现在 `error_name()` 的 switch 里，没有任何地方返回它** ——
       * 扩展名不符是通过 `sanitize_name()` 报 `ERR_BAD_NAME` 的。
       * 这是同一类问题的又一实例：**枚举里有，但走不到**。
       * 这里按**实际行为**断言，并把这个不一致记下来（见版本记录）。 */
      DlResult bad2 = build_paths(MediaType::VOICE, "pic.bmp", "/sdcard/media");
      check(!bad2.ok() && bad2.err == DlError::ERR_BAD_NAME,
            "**voice + .bmp 被拒**（实报 BAD_NAME）");
      DlResult bad3 = build_paths(MediaType::MUSIC, "line.pcm", "/sdcard/media");
      check(!bad3.ok() && bad3.err == DlError::ERR_BAD_NAME,
            "**music + .pcm 被拒**（两种类型不互相渗透）");
      /* 并**钉住**"ERR_BAD_EXT 是死枚举"这件事，免得以后有人以为它能用 */
      int bad_ext_reachable = 0;
      for (int ti = 0; ti < (int)MediaType::COUNT; ++ti) {
        const char* const* ex = allowed_exts((MediaType)ti);
        if (!ex) continue;
        DlResult r2 = build_paths((MediaType)ti, "x.nosuchext", "/sdcard/media");
        if (!r2.ok() && r2.err == DlError::ERR_BAD_EXT) bad_ext_reachable = 1;
      }
      check(bad_ext_reachable == 0,
            "**ERR_BAD_EXT 确实不可达**（死枚举；扩展名不符走 BAD_NAME）");
    }

    /* ⑤ 大小上限：语音的上限必须**远小于**音乐 ——
     *    否则一条异常大的语音能把用户的音乐空间吃掉。 */
    const uint32_t mv = max_bytes_for(MediaType::VOICE);
    const uint32_t mm = max_bytes_for(MediaType::MUSIC);
    printf("       [info] voice 上限 %u 字节 / music 上限 %u 字节\n",
           (unsigned)mv, (unsigned)mm);
    check(mv > 0, "**有大小上限**（不是 0 = 不设限）");
    check(mv < mm, "**语音上限小于音乐上限**（防一条异常语音吃掉音乐空间）");

    /* ⑥ 每一种类型的白名单都必须非空 ——
     *    新增类型时忘了加白名单，会让该类型**永远下不了任何文件**，
     *    而错误只是"扩展名不在白名单"，看起来像用户的问题。 */
    int all_types_have_exts = 1;
    for (int i = 0; i < (int)MediaType::COUNT; ++i) {
      const char* const* ex = allowed_exts((MediaType)i);
      if (!ex || !ex[0]) {
        all_types_have_exts = 0;
        printf("      [diag] MediaType %d 的白名单为空\n", i);
      }
    }
    check(all_types_have_exts, "**每种类型都有非空白名单**（新增类型漏加会红）");
  }
  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
