/**
 * @file test_music_playlist.cpp
 * @brief 播放列表顺序切换（T64）。纯逻辑，无需任何替身。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么这套值得单独存在
 * ══════════════════════════════════════════════════════════════════════════
 * `mp3_control` 的 `next` / `prev` **写在提示词里**（`MP3_NAMES`，
 * 见 `io_engine.cpp` 的 `ACTION_NAMES` / 提示词基线），也就是说
 * **AI 会去调它们**。而设备侧原来的实现是：
 *
 *     case Mp3Cmd::NEXT:
 *     case Mp3Cmd::PREV:
 *         printf("列表切换待接");
 *         break;                       // 什么都不做
 *
 * ⇒ AI 调用 `mp3 {do:"next"}` 收到成功，设备毫无反应。
 * 这与本项目记过的"能力存在、实现了、但没人调"是**镜像**：
 * 能力**被承诺**、入口**通**、实现**空**。两种都不报错，所以都活得久。
 *
 * 判据抽到 `music_playlist.cpp` 之后，**真正会错的地方**才有断言守着：
 * 空列表、只有一首、当前曲目已不在列表、以及首尾回绕。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 承重的三条
 * ══════════════════════════════════════════════════════════════════════════
 * ① 🔴 **回绕**：末首的 next 是第一首、首首的 prev 是末首。
 *    若这里返回 -1，设备上表现为"按了没反应"，**与"列表是空的"完全同形** ——
 *    两种不同原因给出同一个症状，是最难排查的那一类。
 * ② 🔴 **回绕必须只绕一圈**：整表都是空槽时返回 -1。
 *    写错会让 `seek_nonempty` 变成死循环（设备卡死），
 *    或者返回一个空名字的下标（next 把播放切到空文件）。
 * ③ 🔴 **当前曲目不在列表里**要给出"从这一端重新开始"的确定行为，
 *    而不是 -1（同样会与"空列表"混淆）。
 *
 * ⚠️ 本套件**不测**真正的播放（那要 A2DP + 真机），也不测文件名合法性。
 */
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "music_playlist.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* 造一张与 `media_store_list` 同形状的**定宽表**。
 *
 * ⚠️ 定宽是关键：产品侧拿到的是 `char[cap * name_cap]`，
 *    而"槽里留着上次的残值 / 空槽"是真实状态。
 *    如果测试用 `vector<string>`，那种状态就**表达不出来**，
 *    而边界①②恰恰只在那种状态里暴露。 */
static const size_t CAP = 64;
static std::string make_table(const std::vector<const char*>& items) {
  std::string t(items.size() * CAP, '\0');
  for (size_t i = 0; i < items.size(); ++i) {
    std::strncpy(&t[i * CAP], items[i], CAP - 1);
  }
  return t;
}
static int step(const std::string& t, uint32_t n, const char* cur, int dir) {
  return music_playlist_step(t.data(), n, CAP, cur, dir);
}

int main() {
  printf("========================================\n");
  printf("  T64 播放列表顺序切换（mp3 next/prev）\n");
  printf("========================================\n");

  /* ---- 1. 空表 / 退化输入 ---- */
  printf("\n[1] 空表与退化输入\n");
  {
    std::string empty;
    check(step(empty, 0, nullptr, +1) == -1, "**空表 next -> -1**（不是 0）");
    check(step(empty, 0, nullptr, -1) == -1, "**空表 prev -> -1**");
    check(music_playlist_step(nullptr, 5, 0, "a", +1) == -1, "names=nullptr -> -1（不崩）");
    /* name_cap 太小说明调用方给错了形状：必须拒绝而不是越界读 */
    std::string t1 = make_table({"a.mp3"});
    check(music_playlist_step(t1.data(), 1, 1, "a.mp3", +1) == -1,
          "**name_cap < 2 -> -1**（拒绝，不越界）");
  }

  /* ---- 2. 只有一首：next 和 prev 都回到它自己 ---- */
  printf("\n[2] 只有一首\n");
  {
    std::string t = make_table({"only.mp3"});
    check(step(t, 1, "only.mp3", +1) == 0, "**单曲 next -> 自己**");
    check(step(t, 1, "only.mp3", -1) == 0, "**单曲 prev -> 自己**");
    /* 没有"当前曲目"时也要能选出来（例如刚开机） */
    check(step(t, 1, nullptr, +1) == 0, "单曲、无当前曲目 -> 0");
    check(step(t, 1, "", +1) == 0, "单曲、当前为空串 -> 0");
  }

  /* ---- 3. 顺序推进 ---- */
  printf("\n[3] 顺序推进\n");
  {
    std::string t = make_table({"a.mp3", "b.mp3", "c.mp3"});
    check(step(t, 3, "a.mp3", +1) == 1, "a -> next = b(1)");
    check(step(t, 3, "b.mp3", +1) == 2, "b -> next = c(2)");
    check(step(t, 3, "c.mp3", -1) == 1, "c -> prev = b(1)");
    check(step(t, 3, "b.mp3", -1) == 0, "b -> prev = a(0)");
  }

  /* ---- 4. 承重①：回绕 ---- */
  printf("\n[4] 首尾回绕（承重）\n");
  {
    std::string t = make_table({"a.mp3", "b.mp3", "c.mp3"});
    check(step(t, 3, "c.mp3", +1) == 0, "**末首 next -> 第一首(0)**");
    check(step(t, 3, "a.mp3", -1) == 2, "**首首 prev -> 末首(2)**");
  }

  /* ---- 5. 承重③：当前曲目不在列表里 ---- */
  printf("\n[5] 当前曲目不在列表里（承重）\n");
  {
    std::string t = make_table({"a.mp3", "b.mp3", "c.mp3"});
    check(step(t, 3, "gone.mp3", +1) == 0, "**不在列表 next -> 第一个(0)**");
    check(step(t, 3, "gone.mp3", -1) == 2, "**不在列表 prev -> 最后一个(2)**");
    check(step(t, 3, nullptr, +1) == 0, "无当前曲目 next -> 0");
    check(step(t, 3, nullptr, -1) == 2, "无当前曲目 prev -> 末首");
  }

  /* ---- 6. 承重②：空槽必须跳过，且整表为空要返回 -1 ---- */
  printf("\n[6] 空槽处理（承重）\n");
  {
    /* 中间一个空槽：next 必须跳过它 */
    std::string t = make_table({"a.mp3", "", "c.mp3"});
    check(step(t, 3, "a.mp3", +1) == 2, "**跳到非空的 c(2)**，不落在空槽 1");
    check(step(t, 3, "c.mp3", -1) == 0, "c -> prev 跳过空槽 -> a(0)");

    /* 尾部有空槽：回绕时也要跳过 */
    std::string t2 = make_table({"a.mp3", "b.mp3", ""});
    check(step(t2, 3, "b.mp3", +1) == 0, "**b 的 next 跳过尾部空槽 -> a(0)**");

    /* count 给了但整表都是空串：这是真实的"残值表"状态 */
    std::string t3 = make_table({"", "", ""});
    check(step(t3, 3, nullptr, +1) == -1, "**整表空槽 -> -1**（不是死循环、不是空名字）");
    check(step(t3, 3, "a.mp3", +1) == -1, "整表空槽、有当前名 -> -1");
    check(step(t3, 3, nullptr, -1) == -1, "整表空槽 prev -> -1");
  }

  /* ---- 7. 名字里的特殊字符不能改变判据 ---- */
  printf("\n[7] 名字保真\n");
  {
    /* 逗号 / 空格 / 中文 / 前缀相同 —— 都不能让"找到了"判断出错 */
    std::string t = make_table({"001,a.mp3", "001 ab.mp3", "001_ab.mp3", "歌曲.mp3"});
    check(step(t, 4, "001,a.mp3", +1) == 1, "含逗号的名字 -> 下一个");
    check(step(t, 4, "001 ab.mp3", +1) == 2, "含空格的名字 -> 下一个");
    check(step(t, 4, "001_ab.mp3", +1) == 3, "含下划线的名字 -> 下一个");
    check(step(t, 4, "歌曲.mp3", +1) == 0, "**非 ASCII 名字能回绕到 0**");
    /* 前缀相同但不是同一个：必须命中**精确**那一条，不能前缀匹配 */
    check(step(t, 4, "001_ab.mp3", -1) == 1,
          "**前缀相同的名字不能互相命中**（001_ab 的 prev 是 001 ab，不是 001,a）");
  }

  /* ---- 8. 歌单管理 + 3种播放顺序 + 收藏持久化 (music_mgr_t) ---- */
  printf("\n[8] 3种播放顺序 (循环/单曲/随机) + 多歌单 (全部/我喜欢/自定义) + 持久化\n");
  {
    static music_mgr_t mgr;
    music_mgr_init(&mgr, 0x12345678u);

    /* 添加 10 首歌，验证突破 6 首截断上限（支持到 64 首） */
    for (int i = 0; i < 10; ++i) {
      char fn[32], title[32];
      snprintf(fn, sizeof(fn), "track_%02d.mp3", i);
      snprintf(title, sizeof(title), "Song %02d", i);
      int idx = music_mgr_add_track(&mgr, fn, title, "Singer", (uint16_t)(180 + i));
      check(idx == i, i < 6 ? "add_track 前6首下标一致" : "add_track 第7..10首不被6截断");
    }
    check(mgr.track_count == 10 && music_mgr_view_count(&mgr) == 10,
          "PLAYLIST_ALL 视图完整包含全部 10 首歌");

    /* 顺序循环 */
    check(mgr.order == ORDER_SEQ_LOOP && strcmp(music_play_order_label(mgr.order), "循环") == 0,
          "默认 ORDER_SEQ_LOOP");
    music_mgr_select_view_index(&mgr, 9);
    check(music_mgr_next(&mgr, true) == 0, "ORDER_SEQ_LOOP 末首(9) auto_next 回绕到 0");
    check(music_mgr_prev(&mgr) == 9, "ORDER_SEQ_LOOP 首首(0) prev 回绕到 9");

    /* 单曲循环：自动结束保持当前曲，手动 next 切到下一首 */
    music_play_order_t cycled = music_mgr_cycle_order(&mgr);
    check(cycled == ORDER_SINGLE_LOOP && strcmp(music_play_order_label(cycled), "单曲") == 0,
          "cycle_order: 循环 -> 单曲");
    music_mgr_select_view_index(&mgr, 4);
    check(music_mgr_next(&mgr, true) == 4, "ORDER_SINGLE_LOOP 自动播完停在当前曲(4)");
    check(music_mgr_next(&mgr, false) == 5, "ORDER_SINGLE_LOOP 手动点击下一首切到 5");

    /* 随机播放（Fisher-Yates 洗牌袋：遍历一轮覆盖全部10首且无连播） */
    cycled = music_mgr_cycle_order(&mgr);
    check(cycled == ORDER_SHUFFLE && strcmp(music_play_order_label(cycled), "随机") == 0,
          "cycle_order: 单曲 -> 随机");
    int prev_song = music_mgr_select_view_index(&mgr, 0);
    bool seen[10] = {};
    seen[prev_song] = true;
    bool no_immediate_repeat = true;
    for (int step_i = 0; step_i < 9; ++step_i) {
      int nxt = music_mgr_next(&mgr, true);
      if (nxt < 0 || nxt >= 10 || nxt == prev_song) no_immediate_repeat = false;
      if (nxt >= 0 && nxt < 10) seen[nxt] = true;
      prev_song = nxt;
    }
    bool all_seen = true;
    for (int k = 0; k < 10; ++k) if (!seen[k]) all_seen = false;
    check(all_seen && no_immediate_repeat,
          "ORDER_SHUFFLE 一轮洗牌覆盖全部10首且无连续重复");
    int across_round = music_mgr_next(&mgr, true);
    check(across_round != prev_song, "ORDER_SHUFFLE 跨轮重洗首首不与上一轮末首重复");

    /* 收藏 + 我喜欢视图 + 自定义歌单 */
    check(music_mgr_toggle_favorite(&mgr, 2) == true, "收藏第2首");
    check(music_mgr_toggle_favorite(&mgr, 7) == true, "收藏第7首");
    check(music_mgr_favorite_count(&mgr) == 2, "总收藏数 == 2");
    music_mgr_set_playlist(&mgr, PLAYLIST_FAVORITES);
    check(music_mgr_view_count(&mgr) == 2, "我喜欢视图长度为 2");
    check(music_mgr_view_store_index(&mgr, 0) == 2 &&
          music_mgr_view_store_index(&mgr, 1) == 7,
          "我喜欢视图 view_idx -> store_idx 映射精确");
    check(music_mgr_select_view_index(&mgr, 1) == 7, "选中我喜欢[1] 命中 store[7]");
    music_mgr_set_order(&mgr, ORDER_SEQ_LOOP);
    check(music_mgr_next(&mgr, true) == 2, "我喜欢视图下 next 回绕到 store[2]");

    /* 自定义歌单 */
    music_mgr_set_custom_slot(&mgr, 1, "睡前轻音乐");
    music_mgr_toggle_track_custom(&mgr, 5, 1);
    music_mgr_set_playlist(&mgr, PLAYLIST_CUSTOM);
    check(music_mgr_view_count(&mgr) == 1 && music_mgr_view_store_index(&mgr, 0) == 5 &&
          strcmp(music_playlist_label(&mgr, PLAYLIST_CUSTOM), "睡前轻音乐") == 0,
          "自定义歌单名称与曲目映射正确");

    /* 持久化导出 -> 跨重扫恢复 */
    const char* prefs_path = "_tmp_music_prefs.txt";
    check(music_mgr_save_prefs_file(&mgr, prefs_path), "保存偏好文件成功");

    static music_mgr_t mgr2;
    music_mgr_init(&mgr2, 0);
    check(music_mgr_load_prefs_file(&mgr2, prefs_path), "先加载偏好文件");
    for (int i = 0; i < 10; ++i) {
      char fn[32];
      snprintf(fn, sizeof(fn), "track_%02d.mp3", i);
      music_mgr_add_track(&mgr2, fn, fn, "Singer", 200);
    }
    check(mgr2.order == ORDER_SEQ_LOOP && mgr2.active_playlist == PLAYLIST_CUSTOM &&
          mgr2.active_custom_slot == 1 && mgr2.tracks[2].favorite && mgr2.tracks[7].favorite &&
          !mgr2.tracks[0].favorite && (mgr2.tracks[5].custom_mask & (1u << 1)) != 0,
          "重扫 SD 曲库后自动恢复收藏、自定义歌单、播放顺序和激活视图");
    remove(prefs_path);

    /* 边界：满 64 首容量支持，第 65 首安全返回 -1 */
    music_mgr_clear_tracks(&mgr2);
    int last_ok = -1;
    for (int i = 0; i < MUSIC_PLAYLIST_MAX_TRACKS; ++i) {
      char fn[32];
      snprintf(fn, sizeof(fn), "s%02d.mp3", i);
      last_ok = music_mgr_add_track(&mgr2, fn, fn, "A", 120);
    }
    check(last_ok == 63 && mgr2.track_count == 64 &&
          music_mgr_add_track(&mgr2, "overflow.mp3", "x", "y", 10) == -1,
          "支持满 64 首，第 65 首安全拒绝返回 -1");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
