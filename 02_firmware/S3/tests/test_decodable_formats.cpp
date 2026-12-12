/**
 * @file test_decodable_formats.cpp
 * @brief "收了就必须放得出来"（T58）—— 白名单与解码通路的**逐项**一致性。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这一套在防什么（本项目摔过两次的同一个坑）
 * ══════════════════════════════════════════════════════════════════════════
 * **入口按一个契约收，下游按另一个契约用** ⇒
 * 文件被受理、占空间、看起来成功了，而**永远用不了**，且**没有任何一处报错**。
 *
 * · 第一次（图片）：白名单有 `.png`，而显示层只认 `BM`/`FF D8`。
 * · 🔴 **第二次（音频，本轮实测）**：白名单有 `.aac .m4a .wav .flac`
 *   与 `.ogg .opus`，而全工程的解码器**只有 minimp3**（只会 `.mp3`）。
 *
 * ⚠️ 第二次尤其值得记：第一次修完之后，`media_download_core.cpp` 里
 *    那段注释已经把这件事写得很清楚了，**而音频白名单就在同一段代码下面几行**，
 *    顶着一条写着"只收播放器真的能解码的格式"的注释 ——
 *    **注释与它下面的数据互相矛盾，而两边都"看起来正常"。**
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 判据（只有一条，但它是**结构性**的）
 * ══════════════════════════════════════════════════════════════════════════
 * > **白名单里的每一个扩展名，都必须在 `decodable_formats` 里有解码通路。**
 *
 * 于是"加一个白名单项、却没加解码器"**立刻变红**，而不是等用户在真机上发现。
 *
 * ⚠️ **反向不**断言（"每个能解码的格式都在白名单里"）：
 *    那是**可用性**取舍（可以故意不收某种格式），不是契约违反。
 *    只有"**收了却放不出来**"才是缺陷。把反向也断言会把取舍误判成 bug。
 *
 * ⚠️ 这套测试**只证明"白名单没有超出解码能力"**，
 *    **不证明解码器本身正确**（那由 T13/T29/T44/T45/T52 等各自负责），
 *    也**不证明真机上能放**（未跑过板子）。如实记账。
 */
#include <cstdio>
#include <cstring>
#include <string>

#include "decodable_formats.h"
#include "media_download_core.h"
#include "media_store.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* 把白名单打印成一行（诊断用） */
static std::string join_exts(const char* const* tab) {
  std::string s;
  for (int i = 0; tab && tab[i]; ++i) {
    if (!s.empty()) s += " ";
    s += tab[i];
  }
  return s;
}

int main() {
  printf("=== 白名单 ⇄ 解码通路（T58）===\n\n");

  int n = 0;
  const decodable_fmt_t* all = decodable_all(&n);
  printf("[0] 权威表 %d 项\n", n);

  /* ---- 1. 表自身的完整性 ---- */
  printf("\n[1] 权威表自检\n");
  {
    int bad_ext = 0, bad_dec = 0, dup = 0;
    for (int i = 0; i < n; ++i) {
      if (!all[i].ext || all[i].ext[0] != '.') { ++bad_ext; }
      /* ⚠️ `decoder` 必须非空**且非空串**：空串等于"这条没有理由"，
       *    而理由缺失正是这张表会退化成"我希望支持"清单的原因。 */
      if (!all[i].decoder || all[i].decoder[0] == 0) {
        ++bad_dec;
        printf("       [diag] %s 没有解码通路说明\n", all[i].ext ? all[i].ext : "(null)");
      }
      for (int j = i + 1; j < n; ++j) {
        if (all[i].ext && all[j].ext && strcmp(all[i].ext, all[j].ext) == 0) {
          ++dup;
          printf("       [diag] 重复: %s\n", all[i].ext);
        }
      }
    }
    check(bad_ext == 0, "**每个条目都以 '.' 开头**");
    check(bad_dec == 0, "**每个条目都写明了哪段代码能解它**（空理由 = 退化成愿望清单）");
    check(dup == 0, "没有重复条目");
    check(n > 0, "表非空");
  }

  /* ---- 2. 查询接口的边界 ---- */
  printf("\n[2] 查询接口\n");
  {
    check(decodable_has(".mp3") == 1, ".mp3 可解码");
    check(decodable_has(".MP3") == 1, "**`.MP3` 同判**（大小写不敏感，否则与用户输入捉迷藏）");
    check(decodable_has(".flac") == 0, "**`.flac` 不可解码**（全工程没有它的解码器）");
    check(decodable_has(".ogg") == 0, "**`.ogg` 不可解码**");
    check(decodable_has(".opus") == 0, "**`.opus` 不可解码**");
    check(decodable_has(".aac") == 0, "**`.aac` 不可解码**");
    check(decodable_has(".m4a") == 0, "**`.m4a` 不可解码**");
    check(decodable_has(".wav") == 0, "**`.wav` 不可解码**（没有 RIFF 头解析）");
    check(decodable_has(".mp3") == 1 && decodable_has(nullptr) == 0, "nullptr 为假（不崩）");
    check(decodable_has("mp3") == 0, "**少了点不算**（【.mp3】与【mp3】不同）");
    check(decodable_decoder_for(".mp3") != nullptr, "能取到 .mp3 的通路说明");
    check(decodable_decoder_for(".flac") == nullptr, "取不到 .flac 的通路说明");
  }

  /* ---- 3. 🔴 承重：白名单不得超出解码能力 ---- */
  /* ---- 3. 🔴 承重：需要解码器的类型，白名单不得超出解码能力 ---- */
  printf("\n[3] 🔴 白名单不得超出解码能力（承重）\n");
  {
    const media::MediaType types[] = {
      media::MediaType::IMAGE, media::MediaType::MUSIC,
      media::MediaType::TEXT,  media::MediaType::VOICE
    };
    const char* names[] = { "IMAGE", "MUSIC", "TEXT", "VOICE" };
    int total_checked = 0, offenders = 0;

    /* 🔴 先钉住"哪些类型需要解码器"这条**区分本身** ——
     *    否则下面那句 `if (!needs) continue;` 就成了一个可以藏东西的洞。
     *    TEXT 不需要：它**直接显示**，硬要求它有"解码器"等于为了测试通过
     *    而歪曲事实。 */
    check(media_type_needs_decoder(0) == 1, "IMAGE 需要解码通路");
    check(media_type_needs_decoder(1) == 1, "MUSIC 需要解码通路");
    check(media_type_needs_decoder(2) == 0,
          "**TEXT 不需要解码通路**（它是直接显示，不是解码 —— 这是真区别，不是洞）");
    check(media_type_needs_decoder(3) == 1, "VOICE 需要解码通路");
    check(media_type_needs_decoder(99) == 0, "未知类型 -> 0（不崩）");

    for (size_t t = 0; t < sizeof(types) / sizeof(types[0]); ++t) {
      const char* const* tab = media::allowed_exts(types[t]);
      const std::string joined = join_exts(tab);
      const int needs = media_type_needs_decoder((int)t);
      printf("       [info] %-5s (需要解码器=%d) -> %s\n", names[t], needs, joined.c_str());
      check(tab != nullptr, "白名单存在");
      if (!tab) continue;
      for (int i = 0; tab[i]; ++i) {
        if (!needs) continue;          /* TEXT：直接显示，不适用 */
        ++total_checked;
        if (!decodable_has(tab[i])) {
          ++offenders;
          printf("       [diag] %s 收了 %s，但**没有解码通路**\n", names[t], tab[i]);
        }
      }
    }
    printf("       [info] 共核对 %d 个需要解码器的白名单项\n", total_checked);
    check(total_checked >= 8, "核对到了足够多的项（否则这条断言没有区分度）");
    check(offenders == 0,
          "**每个需要解码器的白名单项都能找到解码通路**");
  }

  /* ---- 4. 具体回归：本轮移掉的那几个 ---- */
  printf("\n[4] 本轮修掉的具体项\n");
  {
    /* 这几个是**实测**曾经在白名单里、而没有解码器的。
     * 逐条钉住，免得将来又被"顺手加回来"。 */
    static const char* const kMustNotBeOffered[] = { ".flac", ".aac", ".m4a", ".ogg", ".opus", ".wav" };
    for (size_t i = 0; i < sizeof(kMustNotBeOffered) / sizeof(kMustNotBeOffered[0]); ++i) {
      const char* e = kMustNotBeOffered[i];
      int in_any = 0;
      const media::MediaType types[] = { media::MediaType::IMAGE, media::MediaType::MUSIC, media::MediaType::TEXT, media::MediaType::VOICE };
      for (size_t t = 0; t < sizeof(types)/sizeof(types[0]); ++t) {
        const char* const* tab = media::allowed_exts(types[t]);
        for (int k = 0; tab && tab[k]; ++k) {
          if (strcmp(tab[k], e) == 0) in_any = 1;
        }
      }
      char buf[128];
      snprintf(buf, sizeof(buf), "**%s 不再出现在任何白名单里**（没有解码器）", e);
      check(in_any == 0, buf);
    }
    /* 而且它们确实不可解码 —— 与上面的"不在白名单"是同一件事的两面 */
    check(decodable_has(".flac") == 0 && decodable_has(".wav") == 0,
          "它们确实**没有解码通路**（这才是不该收的理由）");
  }

  /* ---- 4b. 🔴 防"自证"：理由里点名的解码器必须**真的存在** ---- */
  printf("\n[4b] 🔴 解码器必须真的存在\n");
  {
    /* ⚠️ 这一节是因为一个**通过的扰动**才加的：
     *    我往权威表里插一条 `{ ".flac", "" }`，全套 38 项**照样全绿** ——
     *    因为"可解码"这个判断**只查这张表自己**。
     *    换句话说：**这张表可以自己证明自己**，而那是没有意义的。
     *
     * ⇒ 必须把表里的**理由**与磁盘上的**真实文件**对上。 */
    static const char* const kRealDecoderFiles[] = {
      "image_bmp.cpp", "image_jpeg.cpp", "jpeg_idct.cpp",
      "image_png.cpp", "inflate.cpp", "image_gif.cpp",
      "mp3_decoder.h",
      /* ⚠️ `audio_stream` 不是解码器 —— 它是"裸 PCM 直接送"那条通路。
       *    把它列进来是**如实**的：`.pcm` 确实不需要解码。 */
      "audio_stream.h",
    };
    auto names_real_file = [](const char* reason) {
      for (size_t i = 0; i < sizeof(kRealDecoderFiles)/sizeof(kRealDecoderFiles[0]); ++i) {
        if (strstr(reason, kRealDecoderFiles[i]) != nullptr) return true;
      }
      return false;
    };
    int fabricated = 0;
    for (int i = 0; i < n; ++i) {
      if (!names_real_file(all[i].decoder)) {
        ++fabricated;
        printf("       [diag] %s 的理由没有点名任何**已知解码器文件**: \"%s\"\n",
               all[i].ext ? all[i].ext : "(null)", all[i].decoder ? all[i].decoder : "(null)");
      }
    }
    check(fabricated == 0,
          "**每条理由都点名了一个真实的解码器文件**（表不能自己证明自己）");
    printf("       [info] 已知解码器文件 %u 个\n",
           (unsigned)(sizeof(kRealDecoderFiles)/sizeof(kRealDecoderFiles[0])));
  }

  /* ---- 5. 白名单里该有的仍然在 ---- */
  printf("\n[5] 该有的仍在\n");
  {
    const char* const* img = media::allowed_exts(media::MediaType::IMAGE);
    const char* const* mus = media::allowed_exts(media::MediaType::MUSIC);
    const char* const* vox = media::allowed_exts(media::MediaType::VOICE);
    auto has = [](const char* const* tab, const char* e) {
      for (int i = 0; tab && tab[i]; ++i) if (strcmp(tab[i], e) == 0) return true;
      return false;
    };
    check(has(img, ".png"), "**PNG 仍在图片白名单**（v0.8.68 起有解码器）");
    check(has(img, ".gif"), "**GIF 仍在图片白名单**（v0.8.78 起有解码器）");
    check(has(mus, ".mp3"), "MP3 仍在音乐白名单");
    check(has(vox, ".mp3") && has(vox, ".pcm"), "语音白名单是 mp3 + pcm（两条真通路）");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
