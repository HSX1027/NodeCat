/**
 * @file export_frames.cpp
 * @brief **把固件真渲染器的帧缓冲导出成图片**（PC 侧，不需要板子）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 它解决什么问题（这是我上一轮自己发现的一个坑）
 * ══════════════════════════════════════════════════════════════════════════
 * 工程里其实**已经有一个 410×502 的 AMOLED 模拟器**
 * （`20_simulation/ui_preview/index.html`，92 KB，标题写着"高保真渲染"）。
 * 但实测它有两处**决定性的**问题：
 *   1. 它是**另写的一套 HTML/JS 渲染**，不是固件的 `ui_render.cpp` ⇒
 *      "它画得对"**证明不了**"固件画得对"；两者可以一起错、也可以各错各的。
 *   2. 宿主侧根本没有接上像素：`tests/host/idf_stub/hal_stub.cpp` 的
 *      `amoled_draw_bitmap_strided()` 把 `px` **直接丢掉**，只累加计数。
 *
 * ⇒ 所以在那之前，"首用引导屏长什么样"这件事**没有任何人真正看过**，
 *    而它恰恰有一个我已经量出来的风险：最宽一行 **406 px / 面板 410 px**，
 *    余量只有 **4 px**。
 *
 * 本工具把三者对上：**真渲染器 → 真帧缓冲 → 图片**。
 *
 * ⚠️ 保真的边界：
 *   · 它跑的是**固件真源** `ui_render.cpp` + `ui_first_run.cpp` + `ui_core.cpp`；
 *   · 它**不经过** AMOLED 驱动（那要 QSPI 硬件）⇒ 这是"固件想让屏显示什么"，
 *     不是"屏实际显示了什么"。色序/极性/亮度那类问题**还是要真机**。
 *   · 输出格式故意是最笨的 **PPM(P6)**：无需任何图像库，Python 的 zlib 就能
 *     转 PNG，而且**肉眼可验证**（丢掉 PNG 头也能看）。
 *
 * 用法:  export_frames <out_dir>
 *        → 写 <out_dir>/*.ppm 与 <out_dir>/report.json（含排版数字实测）
 */
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>

#include "ui_core.h"
#include "ui_first_run.h"
#include "first_run.h"
#include "hspi_protocol.h"

/* 与 T30 同一套用法：把真 UICore 绑到一块画布上，不注入 flush，
 * 于是 `tick()` 只更新画布（这正是宿主模式）—— 画布就是**真帧缓冲**。 */
static std::vector<uint16_t> g_canvas(UI_W * UI_H);

static void write_ppm(const std::string& path) {
  FILE* f = fopen(path.c_str(), "wb");
  if (!f) { fprintf(stderr, "cannot write %s\n", path.c_str()); return; }
  fprintf(f, "P6\n%d %d\n255\n", UI_W, UI_H);
  std::vector<unsigned char> row((size_t)UI_W * 3);
  for (int y = 0; y < UI_H; ++y) {
    for (int x = 0; x < UI_W; ++x) {
      const uint16_t c = g_canvas[(size_t)y * UI_W + x];
      /* RGB565 -> RGB888。**按位扩位**而不是乘 255/31：
       * 乘系数会让 0xFFFF 得到 255、0x0000 得到 0，看似对，
       * 但会让"最暗的非零色"被舍成 0 —— 那正好是引导屏底色 0x0001！ */
      const unsigned r5 = (c >> 11) & 0x1F, g6 = (c >> 5) & 0x3F, b5 = c & 0x1F;
      row[(size_t)x * 3 + 0] = (unsigned char)((r5 << 3) | (r5 >> 2));
      row[(size_t)x * 3 + 1] = (unsigned char)((g6 << 2) | (g6 >> 4));
      row[(size_t)x * 3 + 2] = (unsigned char)((b5 << 3) | (b5 >> 2));
    }
    fwrite(row.data(), 1, row.size(), f);
  }
  fclose(f);
}

/* 统计：非底色像素数、包围盒、出现的颜色数（去重上限）。
 * 这些数字的用处是"**图片之外还能被断言/对比**" —— 光有图，回归就没人守。 */
struct Stats {
  long nonzero = 0;
  long uniq_colors = 0;
  int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
};

static Stats scan(const uint16_t bg) {
  Stats s;
  std::vector<uint16_t> seen;
  for (int y = 0; y < UI_H; ++y) {
    for (int x = 0; x < UI_W; ++x) {
      const uint16_t c = g_canvas[(size_t)y * UI_W + x];
      if (c != bg) {
        ++s.nonzero;
        if (x < s.x0) s.x0 = x;
        if (x > s.x1) s.x1 = x;
        if (y < s.y0) s.y0 = y;
        if (y > s.y1) s.y1 = y;
      }
      if (seen.size() < 64) {
        bool found = false;
        for (uint16_t v : seen) if (v == c) { found = true; break; }
        if (!found) seen.push_back(c);
      }
    }
  }
  s.uniq_colors = (long)seen.size();
  if (s.x1 < 0) { s.x0 = s.y0 = 0; s.x1 = s.y1 = -1; }
  return s;
}

/* ── 极简 JSON 写手（只输出已知形状）────────────────────────────────────── */
static std::string jesc(const std::string& s) {
  std::string o;
  for (unsigned char c : s) {
    switch (c) {
      case '"':  o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n";  break;
      case '\r': o += "\\r";  break;
      case '\t': o += "\\t";  break;
      default:
        if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04X", c); o += b; }
        else o += (char)c;
    }
  }
  return o;
}

int main(int argc, char** argv) {
  const std::string out = (argc > 1) ? argv[1] : ".";
  UICore& ui = UICore::instance();
  if (!ui.begin(g_canvas.data(), g_canvas.size())) {
    fprintf(stderr, "UICore::begin failed: %s\n", ui.last_error() ? ui.last_error() : "?");
    return 2;
  }

  std::string rep = "{\n  \"panel\": {\"w\": ";
  rep += std::to_string(UI_W) + ", \"h\": " + std::to_string(UI_H) + "},\n";
  rep += "  \"layout_constants\": {\n";
  rep += "    \"title_scale\": " + std::to_string(UI_FR_TITLE_SCALE) + ",\n";
  rep += "    \"body_scale\": " + std::to_string(UI_FR_BODY_SCALE) + ",\n";
  rep += "    \"row_pitch\": " + std::to_string(UI_FR_ROW_PITCH) + ",\n";
  rep += "    \"title_baseline\": " + std::to_string(UI_FR_TITLE_BASELINE) + ",\n";
  rep += "    \"face_cx\": " + std::to_string(UI_FR_FACE_CX) + ",\n";
  rep += "    \"face_cy\": " + std::to_string(UI_FR_FACE_CY) + ",\n";
  rep += "    \"face_r\": " + std::to_string(UI_FR_FACE_R) + "\n  },\n";

  /* ══════════════════════════════════════════════════════════════════════
   * ① 六个引导阶段 —— 这就是用户开机第一眼会看到的东西
   * ══════════════════════════════════════════════════════════════════════ */
  struct Case { const char* id; int wifi; bool key; bool ever; const char* why; };
  /* 每一屏都由**装置侧真状态机**产生（不是直接调 `first_run_view()`）。
   *
   * 🔴 我第一版就是直接调 `first_run_view()` 的，于是 `fr6`（有 Key 但没连上）
   *    渲染出来是 CANNOT CONNECT —— 因为"有 Key 就覆盖遥测"这条规则在
   *    `first_run.cpp` 的**状态机**里，而不在那个纯函数里。
   *    也就是说：那个工具**画了一张设备上不会出现的屏**。
   *    ⇒ 导出"真渲染器"的帧，却喂给它**假的输入**，等于白导。
   *      现在改成 reset → note_telemetry → note_key → tick，与设备上同一条路径。 */
  static const Case cases[] = {
    {"fr1_onboard_ap",     HSPI_WIFI_ST_UNPROVISIONED, false, false, "①未配置：给出 AP 与配置页"},
    {"fr2_connect_failed", HSPI_WIFI_ST_PROVISIONED,   false, false, "配了但从没连上（查密码）"},
    {"fr3_need_api_key",   HSPI_WIFI_ST_ONLINE,        false, false, "③有网但没 Key（最易漏的中间态）"},
    {"fr4_ready",          HSPI_WIFI_ST_ONLINE,        true,  false, "④有网有 Key ⇒ READY（撤掉引导屏）"},
    {"fr5_offline",        HSPI_WIFI_ST_PROVISIONED,   false, true,  "⑥曾在线又断（查信号）"},
    {"fr6_key_no_conn",    HSPI_WIFI_ST_PROVISIONED,   true,  false, "有 Key 但连不上 ⇒ 有 Key 覆盖遥测 ⇒ READY"},
  };

  /* 渲染回调：把状态机给出的视图交给 UICore。`FR_READY` 表示"撤掉引导屏"，
   * 与 `cpet_app_glue.cpp` 里的接法**逐字一致** —— 否则导出的就不是真机画面。 */
  struct Sink {
    static void render(const first_run_view_t* v, void* user) {
      UICore* ui = (UICore*)user;
      if (v->stage == FR_READY) ui->set_first_run(nullptr);
      else                      ui->set_first_run(v);
    }
  };

  rep += "  \"first_run\": [\n";
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    const Case& c = cases[i];
    /* 与设备同一条路径：reset → 曾经在线的记忆 → 当前遥测 → Key → tick。
     * `ever` 靠"先报一次 ONLINE"制造，因为 `ever_online` 是**记忆**，只增不减。 */
    first_run_reset();
    if (c.ever) first_run_note_telemetry(HSPI_WIFI_ST_ONLINE);
    first_run_note_telemetry(c.wifi);
    first_run_note_key(c.key);
    first_run_tick(1000, &Sink::render, &ui);
    const first_run_view_t v = *first_run_current_view();
    ui.tick();                       /* 无 flush ⇒ 只更新画布 */
    const bool banner = ui.first_run_active();
    const std::string ppm = out + "/" + c.id + ".ppm";
    write_ppm(ppm);
    Stats st = scan(0x0001);
    const ui_first_run_plan_t* p = ui.first_run_plan();

    rep += "    {\n";
    rep += "      \"id\": \"" + std::string(c.id) + "\",\n";
    rep += "      \"why\": \"" + jesc(c.why) + "\",\n";
    rep += "      \"stage\": \"" + std::string(first_run_stage_name(v.stage)) + "\",\n";
    rep += "      \"banner_shown\": ";
    rep += banner ? "true" : "false";
    rep += ",\n      \"ppm\": \"" + std::string(c.id) + ".ppm\",\n";
    rep += "      \"ink_pixels\": " + std::to_string(st.nonzero) + ",\n";
    rep += "      \"bbox\": [" + std::to_string(st.x0) + "," + std::to_string(st.y0) + ","
           + std::to_string(st.x1) + "," + std::to_string(st.y1) + "],\n";
    /* 排版实测：**每一行的真实宽度与右边界** —— 这就是那点余量的原始数据。
     * 我把它导出来而不是只写在报告里：图片能看到"好不好看"，
     * 数字才能回答"还差几个像素就掉字"。 */
    rep += "      \"lines\": [";
    if (p) {
      for (int k = 0; k < p->lines; ++k) {
        const ui_first_run_line_t& L = p->row[k];
        char b[256];
        snprintf(b, sizeof(b),
                 "%s{\"text\":\"%s\",\"scale\":%d,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,"
                 "\"right\":%d,\"slack_right\":%d,\"highlight\":%s}",
                 (k ? ", " : ""), jesc(L.text ? L.text : "").c_str(), (int)L.scale,
                 L.x, L.y, L.w, L.h, L.x + L.w, UI_W - (L.x + L.w),
                 L.highlight ? "true" : "false");
        rep += b;
      }
    }
    rep += "],\n";
    /* ⚠️ `fits`/`readable` 只在**真的有引导屏**时才有意义。
     *    READY 的屏 `banner_shown=false`、`first_run_plan()` 返回 nullptr
     *    （此时整幅是常规界面的页面底色，所以 `ink_pixels` 会是整个画布大小）。
     *    这时报 `false` 是**误导** —— 看着像"这一屏排版不合格"。
     *    ⇒ 报 `null`，由呈现侧印成 "—"。 */
    if (banner && p) {
      rep += "      \"fits\": ";
      rep += ui_first_run_plan_fits(p) ? "true" : "false";
      rep += ",\n      \"readable\": ";
      rep += ui_first_run_plan_readable(p) ? "true" : "false";
      /* 🔴 `fits` 与 `readable` 必须**分别**报出来。
       *    它们是两条独立的性质，而"放得下"曾经**通过**、屏上却是糊的：
       *    重叠的像素全都是屏内像素。只报一个数字就会让人以为检查过了。 */
    } else {
      rep += "      \"fits\": null,\n      \"readable\": null";
    }
    rep += "\n    }";
    rep += (i + 1 < sizeof(cases) / sizeof(cases[0])) ? ",\n" : "\n";
  }
  rep += "  ],\n";

  /* ══════════════════════════════════════════════════════════════════════
   * ② 常规界面（六个表情各一张）—— 引导屏撤掉之后的世界
   * ══════════════════════════════════════════════════════════════════════ */
  ui.set_first_run(nullptr);
  ui.set_page(UiPage::HOME);
  rep += "  \"normal\": [\n";
  static const char* face_names[] = {"happy", "sad", "tired", "angry", "sleep", "idle"};
  for (int f = 0; f < 6; ++f) {
    ui.set_face((Face)f);
    ui.set_text("Hello, I am CyberPet");
    ui.tick();
    const std::string id = std::string("normal_") + face_names[f];
    write_ppm(out + "/" + id + ".ppm");
    char line[256];
    snprintf(line, sizeof(line), "    {\"id\": \"%s\", \"ppm\": \"%s.ppm\"}%s\n",
             id.c_str(), id.c_str(), (f < 5) ? "," : "");
    rep += line;
  }
  rep += "  ],\n";
  rep += "  \"note\": \"由固件真源 ui_render.cpp + ui_first_run.cpp + ui_core.cpp 渲染；"
         "不经过 AMOLED 驱动，故色序/极性/亮度仍需真机\"\n";
  rep += "}\n";

  FILE* rf = fopen((out + "/report.json").c_str(), "wb");
  if (rf) { fwrite(rep.data(), 1, rep.size(), rf); fclose(rf); }
  printf("wrote %zu bytes of report to %s/report.json\n", rep.size(), out.c_str());
  return 0;
}
