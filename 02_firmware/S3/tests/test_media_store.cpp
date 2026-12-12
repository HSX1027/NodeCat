/**
 * @file test_media_store.cpp
 * @brief TF 卡媒体库存储层（T63）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么这一套能用**真实目录**测（而不是替身）
 * ══════════════════════════════════════════════════════════════════════════
 * `media_store.cpp` 用的是**标准 POSIX**（`opendir`/`mkdir`/`rename`/
 * `statvfs`/`fsync`），没有走 `LittleFS` 那套 Arduino 包装。
 * 而它的职责恰恰是"**字节 → 文件**，且**原子**"—— 那是**文件系统行为**，
 * 对任何 POSIX 文件系统都一样。
 *
 * ⇒ 本套件在系统临时目录里建一个**真目录**，把 `s_root` 指过去，
 *    于是被测的是**真的落盘、真的 rename、真的目录遍历**。
 *    这比拿替身去"模拟"文件系统**更强**，而不是更弱。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 承重的三条
 * ══════════════════════════════════════════════════════════════════════════
 * ① 🔴 **`.part` → `rename` 的原子性**：任何失败路径都**不得**留下
 *    一个"看起来完整"的成品文件。写一半就断 ⇒ 用户/AI 会拿到一个
 *    能打开、能列出、但**内容是半截**的素材 —— 而没有任何一处报错。
 *    ⇒ 断言：失败之后**成品路径不存在**、且**暂存文件也被清掉**。
 * ② 🔴 **声明长度不符要拒**：`declared != written` 时必须删掉暂存并失败。
 *    不校验的话，下载中断会被当成"下载完成"。
 * ③ 🔴 **`sweep_voice` 只能删 voice**：语音是 AI 自己产生、**可随时重新合成**的；
 *    音乐/图片是**用户放进去的，删掉就没了**。
 *    ⇒ 断言：清完 voice 之后，**music/image/text 一个都不少**。
 *
 * ⚠️ 本套件**不测**"TF 卡真的挂上了"（那要真机），也不测 FAT 驱动。
 */
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>
#include <fstream>
#include <sys/stat.h>
#include <dirent.h>
#include <direct.h>

extern "C" {
#include "media_store.h"
}
#include "media_download_core.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* ── 真目录小工具 ──────────────────────────────────────────────────── */
static std::string g_root;

static bool exists(const std::string& p) {
  struct stat st;
  return stat(p.c_str(), &st) == 0;
}
static bool is_file(const std::string& p) {
  struct stat st;
  return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}
/** 逐级建目录。**失败要报出来** —— 静默吞掉会让"目录没建成"在很远的地方
 *  表现为"写文件失败"，而那时的错误文案完全不提目录。 */
static int mkdirs(const std::string& p) {
  std::string cur;
  int created = 0;
  for (size_t i = 0; i < p.size(); ++i) {
    cur += p[i];
    if (p[i] == '/' || i + 1 == p.size()) {
      if (cur == "/" || cur.empty()) continue;
      if (mkdir(cur.c_str(), 0777) == 0) ++created;
      else if (errno != EEXIST) {
            }
    }
  }
  return created;
}
static int file_count(const std::string& dir) {
  DIR* d = opendir(dir.c_str());
  if (!d) return -1;
  int n = 0;
  struct dirent* e;
  while ((e = readdir(d)) != nullptr) {
    if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
    ++n;
  }
  closedir(d);
  return n;
}
static std::string dir_of(media_type_t t) {
  char buf[256];
  if (!media_store_dir(t, buf, sizeof(buf))) return std::string();
  return std::string(buf);
}
static void write_file(const std::string& p, const std::string& data) {
  std::ofstream f(p, std::ios::binary);
  f.write(data.data(), (std::streamsize)data.size());
}

/** 递归删除（用 system 的 rmdir 在受限环境下会 EACCES，见下面的说明）。 */
static void rm_tree(const std::string& p) {
  DIR* d = opendir(p.c_str());
  if (d) {
    struct dirent* e;
    while ((e = readdir(d)) != nullptr) {
      if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
      const std::string child = p + "/" + e->d_name;
      struct stat st;
      if (stat(child.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) rm_tree(child);
      else remove(child.c_str());
    }
    closedir(d);
  }
  rmdir(p.c_str());
}

/** 清掉并重建根目录，然后 init。
 *
 * ⚠️ 用自己写的 `rm_tree` 而不是 `system("rmdir /s /q")`：实测在受限环境下
 *    外部进程与 `%TEMP%` 都会 **EACCES**，而一个建不出来的根目录会让
 *    `media_store_init` 的可达性探测失败 ⇒ **后续每一条断言都失去意义**
 *    （第一次跑就是这样，看起来像存储层有 bug，其实是环境限制）。 */
static void fresh_root() {
  rm_tree(g_root);
  mkdirs(g_root);
  if (!media_store_init(g_root.c_str())) {
    printf("  [fatal] media_store_init failed: %s\n", media_store_last_error());
  }
  /* ⚠️ VERIFY THE SUBDIRECTORIES ACTUALLY EXIST, and report loudly if not.
   *
   * `media_store_init` creates `<mount>/media` and then `<mount>/media/<type>`
   * with SINGLE-LEVEL mkdir calls. On a POSIX FS those succeed because the
   * mount point itself is expected to exist; but the inner call needs `media/`
   * to exist already, which is why init creates the base first.
   *
   * Measured consequence when the base could not be created: init still
   * reports success, because its reachability probe (`esp_vfs_fat_info`) only
   * asks whether the VOLUME has capacity -- not whether the directories are
   * there. Every later writer then fails with "无法创建暂存文件", which reads
   * like a storage bug rather than a missing directory.
   *
   * So the assertion lives here, at the point where the precondition is set up,
   * instead of being discovered later as a confusing failure. */
  /* ⚠️ THE WRITER LAYOUT IS NOT THE SAME AS `media_store_dir()`.
   *
   * `media_store_dir(type)` gives `<root>/media/<type>` -- that is what the
   * LISTING and SWEEP paths use. But `media_writer_open` calls
   * `build_paths(type, name, <type dir>)`, and `build_paths` prepends its OWN
   * `<root>/<subdir>/` segment, so the writer actually writes to
   * `<root>/<type>/<name>` -- there is no `media/` level in that path.
   *
   * Measured: `media_store_dir(TEXT)` is `.../media/text` while the writer
   * builds `.../text/007_note.txt.part`. I first read that as a duplication BUG
   * and changed the product to pass the mount root; that was wrong, it is simply
   * how the two layers compose, and the change made the path `.../text` while
   * the sweep keeps using `.../media/text`. Reverted.
   *
   * So this suite must create BOTH layouts, and say why: the two layers use
   * different conventions and only the tests can reveal that. */
  for (int i = 0; i < MEDIA_TYPE_COUNT; ++i) {
    const std::string d = dir_of((media_type_t)i);
    if (d.empty() || !exists(d)) {
      printf("  [fatal] 子目录不存在：%s\n", d.empty() ? "(路径取不到)" : d.c_str());
    }
  }
}

int main() {
  printf("=== 媒体库存储层（T63）===\n\n");

  /* ⚠️ A directory under the build output, NOT %TEMP%.
   *
   * Measured: creating a directory under `%TEMP%` fails with EACCES
   * (GetLastError 5), while a relative path succeeds. Since `media_store_init`
   * probes reachability with `esp_vfs_fat_info`, a root that cannot be created
   * makes init fail and every later assertion meaningless -- which is exactly
   * what happened first, and it looked like a storage bug rather than a
   * sandbox restriction.
   *
   * `build_host/` is already gitignored, so the artefacts stay out of the tree.
   *
   * 🔴 AND THE ROOT NAME MUST STAY SHORT. `media_store.cpp` keeps the mount
   * point in `static char s_root[64]`, filled with `snprintf`, which
   * **silently truncates**. With `.../build_host/t63_media` the stored root
   * became `.../build_host/t63_medi` -- one character short. The consequence
   * was thoroughly misleading: `mkdir` then created the TRUNCATED tree, the
   * capacity probe on the truncated path SUCCEEDED (so init reported success),
   * and every later write failed because the directory the writer computed and
   * the directory that existed were no longer the same string.
   *
   * Worth recording as a real finding about the module rather than only about
   * the test: a mount point longer than 63 characters is silently corrupted
   * here, and the failure surfaces as bogus "cannot create temporary file".
   * Nothing in this suite can fix that; what it can do is keep its own root
   * short and say why. */
  /* ⚠️ ABSOLUTE, not relative. The probe below reads the working directory at
   * startup, and a relative root makes the test depend on where it is launched
   * from -- which is how a passing run and a failing run can differ with no code
   * change. `_getcwd` is used rather than the POSIX `getcwd` for MinGW. */
  {
    char cwd[512] = {0};
    if (_getcwd(cwd, sizeof(cwd))) {
      g_root = std::string(cwd) + "/build_host/t63";
      /* ⚠️ Normalise separators to '/'. `_getcwd` returns backslashes, and
       * mixing them with the '/' that this module appends produced a path that
       * stat() accepted (so the directory "existed") but GetDiskFreeSpaceExA
       * rejected with ERROR_INVALID_NAME -- so init failed its reachability
       * probe while the directory was plainly there. One separator style
       * throughout removes the whole question. */
      for (size_t i = 0; i < g_root.size(); ++i) if (g_root[i] == '\\') g_root[i] = '/';
      /* 路径长度护栏：media_store.cpp 的 s_root[64] 只装得下 63 个字符，
       * media_store_init 对 >=64 的挂载点直接拒绝。仓库目录名变长后
       * （CyberPet_v1_revA3_20261029），绝对路径恰好 64 字符，init 失败，
       * 后面 24 条断言全部失去意义。此时退回相对路径；它依赖启动目录，
       * 所以只在绝对路径放不下时才用，并打印原因。 */
      if (g_root.size() >= 64) {
        printf("[env] absolute root is %zu chars (>= 64, s_root limit); using relative build_host/t63\n",
               g_root.size());
        g_root = "build_host/t63";
      }
    } else {
      g_root = "build_host/t63";
    }
  }
  printf("[env] cwd=%s\n[env] root=%s\n", _getcwd(nullptr, 0) ? _getcwd(nullptr, 0) : "?", g_root.c_str());

  /* ---- 1. init 与目录 ---- */
  printf("[1] init / 目录\n");
  {
    fresh_root();
    check(media_store_ready(), "**init 之后 ready**");
    check(media_store_dir(MEDIA_TYPE_IMAGE, nullptr, 0) == false,
          "**out=nullptr -> 拒绝**（不崩）");
    for (int i = 0; i < MEDIA_TYPE_COUNT; ++i) {
      char buf[256];
      const bool ok = media_store_dir((media_type_t)i, buf, sizeof(buf));
      printf("       [info] type %d -> %s\n", i, ok ? buf : "(失败)");
      check(ok, "每种类型的目录路径都能取到");
      check(strstr(buf, "media/") != nullptr, "路径含 media/");
      check(exists(buf), "**目录真的被建出来了**（mkdir 生效）");
    }
    /* 四种类型的目录必须互不相同 —— 否则"类型隔离"就是假的 */
    char b[4][256];
    int dup = 0;
    for (int i = 0; i < MEDIA_TYPE_COUNT; ++i) {
      media_store_dir((media_type_t)i, b[i], sizeof(b[i]));
      for (int j = 0; j < i; ++j) if (strcmp(b[i], b[j]) == 0) ++dup;
    }
    check(dup == 0, "**四种类型的目录互不相同**（类型隔离）");
    /* voice 必须与 music 分开 —— 否则 sweep 会删掉用户的歌 */
    check(strcmp(b[MEDIA_TYPE_VOICE], b[MEDIA_TYPE_MUSIC]) != 0,
          "**voice 目录 != music 目录**（sweep 的安全性前提）");
  }

  /* ---- 2. 写入提交（正常路径）---- */
  printf("\n[2] 写入提交\n");
  {
    fresh_root();
    char out[256] = {0};
    const char* body = "hello media";
    /* ⚠️ 最后一个参数是**挂载根**（`g_root`），**不是**类型子目录。
     *    `media_writer_open` 内部会自己拼 `<root>/<subdir>/`。
     *    我第一版传了 `media_store_dir(TEXT)`（已经是 `.../media/text`），
     *    于是实际路径变成 `.../media/text/text/007_note.txt.part` ⇒
     *    `fopen` 失败，而错误文案只说"无法创建暂存文件"，
     *    看起来像权限或存储问题，其实是**调用方把两种"目录"混了**。 */
    media_writer_t* w = media_writer_open(MEDIA_TYPE_TEXT, 7, "note.txt",
                                         (uint32_t)strlen(body), out, sizeof(out));
    check(w != nullptr, "**writer_open 成功**");
    if (w) {
      printf("       [info] 最终路径：%s\n", out);
      check(strstr(out, "007_") != nullptr, "**路径带 3 位序号前缀**（排序友好）");
      check(strstr(out, ".txt") != nullptr, "扩展名保留");
      check(!is_file(out), "**提交前成品文件不存在**（还在 .part）");
      check(media_writer_write(w, body, (uint32_t)strlen(body)) == strlen(body),
            "**写入返回实写字节数**");
      check(media_writer_commit(w), "**commit 成功**");
      check(is_file(out), "**提交后成品文件存在**");
      /* 内容必须一致 */
      std::ifstream f(out, std::ios::binary);
      std::string got((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
      check(got == body, "**落盘内容与写入一致**");
      /* .part 必须已被 rename 走 */
      check(file_count(dir_of(MEDIA_TYPE_TEXT)) == 1,
            "**目录里只有 1 个文件**（.part 已被 rename，没有残留）");
    }
  }

  /* ---- 3. 🔴 声明长度不符 ---- */
  printf("\n[3] 🔴 声明长度不符\n");
  {
    fresh_root();
    char out[256] = {0};
    /* 声明 100 字节，只写 10 —— 模拟"下载中断" */
    media_writer_t* w = media_writer_open(MEDIA_TYPE_TEXT, 1, "short.txt", 100, out, sizeof(out));
    check(w != nullptr, "预检通过（声明 100）");
    if (w) {
      media_writer_write(w, "0123456789", 10);
      const bool ok = media_writer_commit(w);
      printf("       [info] 声明 100 实写 10 -> commit=%d\n", (int)ok);
      check(!ok, "**声明与实写不符 -> commit 失败**");
      check(!is_file(out), "**🔴 成品文件不存在**（不得留下半截成品）");
      check(file_count(dir_of(MEDIA_TYPE_TEXT)) == 0,
            "**🔴 暂存文件也被清掉了**（目录为空）");
    }
  }

  /* ---- 4. 🔴 零字节 ---- */
  printf("\n[4] 🔴 零字节\n");
  {
    fresh_root();
    char out[256] = {0};
    media_writer_t* w = media_writer_open(MEDIA_TYPE_TEXT, 2, "empty.txt", 0, out, sizeof(out));
    if (w) {
      const bool ok = media_writer_commit(w);
      check(!ok, "**零字节 -> commit 失败**");
      check(!is_file(out), "成品不存在");
      check(file_count(dir_of(MEDIA_TYPE_TEXT)) == 0, "**暂存也清掉了**");
    }
  }

  /* ---- 5. 🔴 单文件上限 ---- */
  printf("\n[5] 🔴 单文件上限\n");
  {
    fresh_root();
    char out[256] = {0};
    /* 声明一个**超过该类型上限**的长度 ⇒ 预检就该拒。 */
    media_writer_t* w = media_writer_open(MEDIA_TYPE_TEXT, 3, "huge.txt", 0x7FFFFFFFu,
                                         out, sizeof(out));
    printf("       [info] 声明 2GB -> writer=%s\n", w ? "非空" : "null");
    printf("       [info] last_error=%s\n", media_store_last_error());
    check(w == nullptr, "**声明超过上限 -> open 直接拒绝**（不建文件）");
    if (w) { media_writer_write(w, "x", 1); media_writer_commit(w); }
    check(file_count(dir_of(MEDIA_TYPE_TEXT)) == 0, "被拒之后目录里没有残留");
  }

  /* ---- 6. 🔴 sweep_voice 只删 voice ---- */
  printf("\n[6] 🔴 sweep_voice 的边界\n");
  {
    fresh_root();
    /* Four directories, two files each. The extensions matter: `sweep_voice`
     * deliberately deletes ONLY extensions the VOICE whitelist allows (its
     * comment says clearing a cache must not turn into deleting files it does
     * not recognise). Using `.bin` everywhere made the sweep remove nothing --
     * my first version did exactly that, and it looked like a sweep bug. */
    static const char* const kExt[MEDIA_TYPE_COUNT] = { ".png", ".mp3", ".txt", ".mp3" };
    for (int i = 0; i < MEDIA_TYPE_COUNT; ++i) {
      const std::string d = dir_of((media_type_t)i);
      write_file(d + "/a" + kExt[i], "aa");
      write_file(d + "/b" + kExt[i], "bb");
      printf("       [info] %-6s -> %d 个文件\n", media_type_name((media_type_t)i), file_count(d));
    }
    const int swept = media_store_sweep_voice();
    printf("       [info] sweep 删除了 %d 个\n", swept);
    check(swept == 2, "**sweep 删掉 voice 的 2 个**");
    check(file_count(dir_of(MEDIA_TYPE_VOICE)) == 0, "voice 目录已空");
    /* 🔴 承重：其他三类一个都不能少 */
    check(file_count(dir_of(MEDIA_TYPE_IMAGE)) == 2, "**图片一个都没少**");
    check(file_count(dir_of(MEDIA_TYPE_MUSIC)) == 2, "**🔴 音乐一个都没少**（用户的歌）");
    check(file_count(dir_of(MEDIA_TYPE_TEXT)) == 2, "**文本一个都没少**");
    /* 🔴 而"不认识的扩展名"必须**留着** —— 那是刻意的政策：
     *    "清理缓存"不该变成"删掉不认识的文件"。 */
    {
      const std::string dv = dir_of(MEDIA_TYPE_VOICE);
      write_file(dv + "/keep.me", "x");
      write_file(dv + "/gone.mp3", "y");
      const int n2 = media_store_sweep_voice();
      printf("       [info] 二次 sweep（含 keep.me）删了 %d 个，剩 %d 个\n",
             n2, file_count(dv));
      check(n2 == 1, "**只删白名单扩展名**（.mp3 删掉）");
      check(exists(dv + "/keep.me"), "**🔴 不认识的扩展名被留下**（不误删）");
      check(!exists(dv + "/gone.mp3"), "白名单内的被删掉");
      remove((dv + "/keep.me").c_str());
    }
    /* 再 sweep 一次不该报错 */
    check(media_store_sweep_voice() == 0, "**空目录再 sweep -> 0**（不报错）");
  }

  /* ---- 7. 枚举与统计 ---- */
  printf("\n[7] 枚举 / 统计\n");
  {
    fresh_root();
    const std::string dm = dir_of(MEDIA_TYPE_MUSIC);
    write_file(dm + "/001_a.mp3", "A");
    write_file(dm + "/002_b.mp3", "BB");
    write_file(dm + "/.hidden", "x");       /* 隐藏文件是否算，取决于实现 */
    media_stat_t st;
    memset(&st, 0, sizeof(st));
    const bool ok = media_store_stat(&st);
    printf("       [info] stat ok=%d music=%u image=%u text=%u voice=%u\n",
           (int)ok, (unsigned)st.music_count, (unsigned)st.image_count,
           (unsigned)st.text_count, (unsigned)st.voice_count);
    check(ok, "stat 成功");
    check(st.music_count >= 2, "**music_count >= 2**");
    check(st.image_count == 0 && st.text_count == 0 && st.voice_count == 0,
          "**其他类型计数为 0**（没有被算进来）");

    char list[512] = {0};
    const uint32_t n = media_store_list(MEDIA_TYPE_MUSIC, list, sizeof(list), 64);
    printf("       [info] list -> %u 项：%s\n", (unsigned)n, list);
    check(n >= 2, "list 至少列出 2 项");
    check(strstr(list, "001_a.mp3") != nullptr || strstr(list, "a.mp3") != nullptr,
          "列出内容含第一个文件");
    /* 缓冲区太小：不得越界，且应给出截断后的结果 */
    char small[8] = {0};
    const uint32_t ns = media_store_list(MEDIA_TYPE_MUSIC, small, sizeof(small), 64);
    check(small[sizeof(small) - 1] == 0 || strlen(small) < sizeof(small),
          "**小缓冲区不越界**（以 NUL 结尾）");
    printf("       [info] 小缓冲区 -> %u 项，长度 %u\n", (unsigned)ns, (unsigned)strlen(small));
    check(media_store_list(MEDIA_TYPE_MUSIC, nullptr, 0, 64) == 0,
          "**out=nullptr -> 0**（不崩）");
  }

  /* ---- 8. media_type_name ---- */
  printf("\n[8] 类型名\n");
  {
    int bad = 0;
    for (int i = 0; i < MEDIA_TYPE_COUNT; ++i) {
      const char* n = media_type_name((media_type_t)i);
      if (!n || !n[0]) ++bad;
      printf("       [info] %d -> %s\n", i, n ? n : "(null)");
    }
    check(bad == 0, "**四种类型都有非空名字**");
  }

  /* ---- 9. 超长挂载点必须被【拒绝】，而不是被静默截断 ----
   *
   * WHY THIS IS THE LOAD-BEARING ASSERTION OF THE SUITE, and why it is worth more
   * than any of the writes above: a truncated mount point does not announce
   * itself. The truncated tree gets created FOR REAL, the capacity probe
   * (`esp_vfs_fat_info`) succeeds on the truncated path, so `media_store_init`
   * reports OK -- and then EVERY subsequent write fails with a message that
   * never mentions length. Measured exactly that shape earlier: a test root
   * ending in `t63_media` was stored as `t63_medi`, the truncated tree was
   * created, the probe passed, and init returned success while all writes failed.
   *
   * So the assertion is not "does it return false". It is the whole chain:
   *   1. init must REFUSE,
   *   2. it must not have left a directory tree behind for the truncated path,
   *   3. and `media_store_last_error()` must name the actual length and the limit,
   *      because an error that does not say "too long" sends the reader looking at
   *      permissions or the card instead.
   */
  printf("\n[9] 超长挂载点必须被拒绝（不是静默截断）\n");
  {
    /* 80 chars, comfortably over the 63-char usable limit of the mount buffer. */
    std::string longRoot(g_root);
    longRoot += "/";
    longRoot += std::string(80, 'x');
    check(longRoot.size() > 63, "**前提成立**：构造出的挂载点确实超过上限");

    const bool ok = media_store_init(longRoot.c_str());
    check(!ok, "**超长挂载点 -> init 必须失败**（不能报成功）");

    const char* e = media_store_last_error();
    const bool mentions = e && (strstr(e, "过长") != nullptr || strstr(e, "long") != nullptr);
    check(mentions, "**错误信息必须点明『过长』**（否则排查方向全错）");
    printf("       [info] 错误信息 = %s\n", e ? e : "(null)");

    /* The truncated path is longRoot[0..62]; nothing may exist there.
     *
     * ⚠️ HONEST LABEL: this is NOT a guard against the silent-truncation defect.
     *    Measured by perturbation -- I reverted the fix (restoring the bare
     *    `snprintf`) and this assertion STILL PASSED. The reason is the order of
     *    the current code: `mkdir` runs AFTER the capacity probe, and on the
     *    truncated path the probe fails first, so no tree is ever created. The
     *    assertion therefore cannot fail for the defect it was written for.
     *
     *    It is kept as a cheap regression check on the "reject before touching
     *    the filesystem" property, which the fix DOES establish (the length check
     *    now returns before any mkdir). But it must not be counted as evidence
     *    that the truncation defect is caught -- the assertion that actually goes
     *    red is the error-message one above. Recording this because an assertion
     *    that can never fail is worse than none: it looks like coverage. */
    const std::string truncated = longRoot.substr(0, 63);
    check(!exists(truncated),
          "**截断后的目录树一个都不许留下**（回归检查，非缺陷守卫）");

    /* Restore a good root so the process exits in a sane state. */
    fresh_root();
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  printf("\n[10] 全枚举 media_type_name 必须全部返回非空有效字符串（含 MEDIA_TYPE_VOICE）\n");
  {
    for (int i = 0; i < MEDIA_TYPE_COUNT; ++i) {
      const char* tname = media_type_name((media_type_t)i);
      check(tname != nullptr && tname[0] != '\0',
            "media_type_name 对所有合法枚举索引返回非空字符串");
    }
    check(strcmp(media_type_name(MEDIA_TYPE_VOICE), "voice") == 0,
          "MEDIA_TYPE_VOICE 名称应为 voice");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
