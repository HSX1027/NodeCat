/**
 * @file test_lrc_parser.cpp
 * @brief T110 .lrc 同步歌词解析与 O(log N) 时间轴查找引擎单元测试
 */
#include <cstdio>
#include <cstring>
#include <string>

#include "lrc_parser.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

int main() {
  printf("========================================\n");
  printf("  T110 LRC Lyric Parser & Lookup Engine\n");
  printf("========================================\n");

  /* ---- 1. 路径推导 ---- */
  printf("\n[1] 音频路径自动推导 .lrc 路径\n");
  {
    char cands[2][LRC_PATH_MAX];
    size_t n = lrc_build_candidate_paths("/sdcard/media/music/呓语-毛不易.mp3", cands, 2);
    check(n == 2, "生成 2 条候选路径");
    check(strcmp(cands[0], "/sdcard/media/music/呓语-毛不易.lrc") == 0,
          "候选[0]: 同目录同名 .lrc");
    check(strcmp(cands[1], "/sdcard/lyrics/呓语-毛不易.lrc") == 0,
          "候选[1]: /sdcard/lyrics/ 回退路径");

    char cands_no_ext[2][LRC_PATH_MAX];
    size_t n2 = lrc_build_candidate_paths("/sdcard/music/track01", cands_no_ext, 2);
    check(n2 == 2 && strcmp(cands_no_ext[0], "/sdcard/music/track01.lrc") == 0,
          "无扩展名路径也能追加 .lrc");

    check(lrc_build_candidate_paths(nullptr, cands, 2) == 0, "nullptr 路径返回 0");
    check(lrc_build_candidate_paths("", cands, 2) == 0, "空路径返回 0");
  }

  /* ---- 2. 多格式时间戳、BOM、元信息与排序 ---- */
  printf("\n[2] BOM 剥离 + 元信息 + 多种时间戳 + 乱序排序 + 多标签展开\n");
  {
    static lrc_doc_t doc;
    const std::string raw =
        "\xEF\xBB\xBF"
        "[ti:呓语]\r\n"
        "[ar:毛不易]\n"
        "[al:幼鸟指南]\n"
        "[offset:+500]\n"
        "[00:10.50]第二句\n"
        "[00:05.25][00:25.125]副歌重复句\n"
        "[00:02.3]第一句带单分位小数\n"
        "[00:00]前奏无小数\n"
        "[00:15.00]   \n"; /* 空歌词行允许保留或过滤？验证真实文本行按顺序排列 */

    int lines = lrc_parse_buffer(&doc, raw.data(), raw.size());
    check(lines >= 5, "解析有效时间行 (>=5)");
    check(doc.loaded, "doc.loaded = true");
    check(strcmp(doc.title, "呓语") == 0, "[ti:] 元信息解析");
    check(strcmp(doc.artist, "毛不易") == 0, "[ar:] 元信息解析");
    check(strcmp(doc.album, "幼鸟指南") == 0, "[al:] 元信息解析");
    check(doc.offset_ms == 500, "[offset:+500] 解析正确");

    /* 检查 offset=+500 后顺序：
     * [00:00] -> 500ms
     * [00:02.3] -> 2300+500 = 2800ms
     * [00:05.25] -> 5250+500 = 5750ms
     * [00:10.50] -> 10500+500 = 11000ms
     * [00:25.125] -> 25125+500 = 25625ms */
    bool strictly_sorted = true;
    for (uint16_t i = 1; i < doc.line_count; ++i) {
      if (doc.lines[i].time_ms < doc.lines[i - 1].time_ms) {
        strictly_sorted = false;
      }
    }
    check(strictly_sorted, "时间戳严格递增排序");
    check(doc.lines[0].time_ms == 500 &&
          strcmp(lrc_line_text(&doc, 0), "前奏无小数") == 0,
          "[00:00]+500ms 排序第0位");
    check(doc.lines[1].time_ms == 2800 &&
          strcmp(lrc_line_text(&doc, 1), "第一句带单分位小数") == 0,
          "[00:02.3] 解析为 2300ms + 500ms");
    check(doc.lines[2].time_ms == 5750 &&
          strcmp(lrc_line_text(&doc, 2), "副歌重复句") == 0,
          "多时间戳首处 [00:05.25] 展开正确");
    check(doc.lines[3].time_ms == 11000 &&
          strcmp(lrc_line_text(&doc, 3), "第二句") == 0,
          "[00:10.50] 展开正确");
    check(doc.lines[4].time_ms == 15500 &&
          strcmp(lrc_line_text(&doc, 4), "") == 0,
          "[00:15.00] 空白间奏行保留空串且时间补偿正确");
    check(doc.lines[5].time_ms == 25625 &&
          strcmp(lrc_line_text(&doc, 5), "副歌重复句") == 0,
          "多时间戳次处 [00:25.125] 毫秒级精度展开正确");

    /* 负 offset 钳制到 0，不发生无符号下溢 */
    static lrc_doc_t neg_doc;
    const char* neg_lrc = "[offset:-5000]\n[00:01.00]开头\n[00:08.00]后段\n";
    int n_neg = lrc_parse_buffer(&neg_doc, neg_lrc, strlen(neg_lrc));
    check(n_neg == 2 && neg_doc.lines[0].time_ms == 0 && neg_doc.lines[1].time_ms == 3000,
          "负 offset 钳位到 0 不下溢");
  }

  /* ---- 3. O(log N) 查找与 5 行居中窗口 ---- */
  printf("\n[3] O(log N) 时间轴查找与 5 行窗口 (cur-2..cur+2)\n");
  {
    static lrc_doc_t doc;
    const char* lrc =
        "[00:02.00]L0\n"
        "[00:04.00]L1\n"
        "[00:06.00]L2\n"
        "[00:08.00]L3\n"
        "[00:10.00]L4\n"
        "[00:12.00]L5\n";
    lrc_parse_buffer(&doc, lrc, strlen(lrc));

    check(lrc_find_line(&doc, 0) == -1, "首句之前 (0ms) -> -1");
    check(lrc_find_line(&doc, 1999) == -1, "首句前 1ms (1999ms) -> -1");
    check(lrc_find_line(&doc, 2000) == 0, "精确命中首句 (2000ms) -> 0");
    check(lrc_find_line(&doc, 5999) == 1, "句间 (5999ms) -> L1(1)");
    check(lrc_find_line(&doc, 6000) == 2, "精确命中 (6000ms) -> L2(2)");
    check(lrc_find_line(&doc, 999999) == 5, "尾句之后 -> L5(5)");

    lrc_window_t win;
    lrc_get_window(&doc, 0, &win);
    check(win.current_idx == -1 && !win.valid[0] && !win.valid[1] && !win.valid[2] &&
          win.valid[3] && strcmp(win.lines[3], "L0") == 0 &&
          win.valid[4] && strcmp(win.lines[4], "L1") == 0,
          "首句前窗口预览下一句 L0/L1");

    lrc_get_window(&doc, 6500, &win); /* cur = 2 (L2) */
    check(win.current_idx == 2 &&
          win.valid[0] && strcmp(win.lines[0], "L0") == 0 &&
          win.valid[1] && strcmp(win.lines[1], "L1") == 0 &&
          win.valid[2] && strcmp(win.lines[2], "L2") == 0 &&
          win.valid[3] && strcmp(win.lines[3], "L3") == 0 &&
          win.valid[4] && strcmp(win.lines[4], "L4") == 0,
          "居中 5 行窗口 L0/L1/[L2]/L3/L4");

    lrc_get_window(&doc, 15000, &win); /* cur = 5 (L5) */
    check(win.current_idx == 5 &&
          strcmp(win.lines[0], "L3") == 0 &&
          strcmp(win.lines[1], "L4") == 0 &&
          strcmp(win.lines[2], "L5") == 0 &&
          !win.valid[3] && !win.valid[4],
          "尾句窗口下两行置空");
  }

  /* ---- 4. 真实临时文件加载 + 容量上限边界 ---- */
  printf("\n[4] 文件加载与容量上限防护\n");
  {
    const char* audio_path = "_tmp_test_lrc_song.mp3";
    const char* lrc_path   = "_tmp_test_lrc_song.lrc";
    FILE* fp = fopen(lrc_path, "wb");
    check(fp != nullptr, "创建临时 .lrc 测试文件");
    if (fp) {
      const char* content = "[ti:TestSong]\n[00:01.00]Hello\n[00:03.50]World\n";
      fwrite(content, 1, strlen(content), fp);
      fclose(fp);
    }

    static lrc_doc_t doc;
    char found[LRC_PATH_MAX] = {};
    bool ok = lrc_load_for_audio(&doc, audio_path, found, sizeof(found));
    check(ok && strcmp(found, lrc_path) == 0 && doc.line_count == 2 &&
          strcmp(lrc_line_text(&doc, 1), "World") == 0,
          "lrc_load_for_audio 自动匹配同名 .lrc 文件并解析");
    remove(lrc_path);

    /* 超过 LRC_MAX_LINES (256) 不越界 */
    std::string big;
    for (int i = 0; i < 300; ++i) {
      char line[48];
      snprintf(line, sizeof(line), "[%02d:%02d.00]Line_%d\n", i / 60, i % 60, i);
      big += line;
    }
    static lrc_doc_t big_doc;
    int cnt = lrc_parse_buffer(&big_doc, big.data(), big.size());
    check(cnt == LRC_MAX_LINES && big_doc.line_count == LRC_MAX_LINES,
          "超过 256 行时安全截断在 LRC_MAX_LINES");

    /* 非法与退化输入 */
    check(lrc_parse_buffer(nullptr, "a", 1) == -1, "doc=nullptr 安全返回 -1");
    check(lrc_load_file(&big_doc, "_nonexistent_12345.lrc") == false, "不存在文件返回 false");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
