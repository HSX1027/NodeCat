/**
 * @file test_image_bmp.cpp
 * @brief BMP 解码单元测试（纯逻辑，**手写字节流**）。
 *
 * 为什么测试要手写字节流而不是读一个真 BMP 文件：
 *   ① 解码器最容易错的地方是**头解析与边界**，而正常文件的头永远是"对"的 ——
 *      只有故意写坏的流才能测到那些分支；
 *   ② 手写流让每个断言都能算出**期望的确切像素值**；
 *   ③ 宿主测试不该依赖二进制资源（T9 就吃过"没传资源目录则静默跳过"的亏）。
 */
#include <cstdio>
#include <cstring>
#include <vector>
#include <string>
#include "image_bmp.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* BMP 头字段偏移：**故意在测试里独立写一份**，而不是引用实现的常量。
 *
 * 理由：若测试复用实现的偏移常量，那么"实现把偏移写错"这件事
 * 会同时影响构造与解析两侧 —— 两边一起错，测试照样通过。
 * 独立写一份等于把**格式规范**当成测试的独立真源，
 * 实现偏离规范才会红。这是本项目"断言两份表的关系"那条原则的自用版。 */
#define T_OFF_DIB_SIZE   14
#define T_OFF_WIDTH      18
#define T_OFF_HEIGHT     22
#define T_OFF_BITDEPTH   28
#define T_OFF_COMPRESS   30

static void put16(std::vector<uint8_t>& v, uint16_t x) {
  v.push_back((uint8_t)(x & 0xFF)); v.push_back((uint8_t)(x >> 8));
}
static void put32(std::vector<uint8_t>& v, uint32_t x) {
  v.push_back((uint8_t)(x & 0xFF)); v.push_back((uint8_t)((x >> 8) & 0xFF));
  v.push_back((uint8_t)((x >> 16) & 0xFF)); v.push_back((uint8_t)((x >> 24) & 0xFF));
}

/** 造一张 24 位 BMP。`pixels` 按**文件行序**给（BGR 三元组，每行已含填充）。
 *  @param raw_h 传负数造"自上而下" */
/** BMP 每行字节数：`(宽*位深 + 31) / 32 * 4`。
 *
 * ⚠️ 我第一版写成 `(w*3 + 3)/4*4`，**那是错的**：
 *    宽 2 时 6 字节本来就已 4 对齐，正确结果是 **6**；
 *    而那个式子给出 8 ⇒ 测试构造的行距与解码器期望的不一致，
 *    解码器正确地报了 TRUNCATED。**是辅助函数的错，不是解码器的错。** */
static size_t row_bytes_of(int w, int bit_depth) {
  return ((size_t)w * (size_t)bit_depth + 31u) / 32u * 4u;
}

static std::vector<uint8_t> make_bmp24(int w, int h, int32_t raw_h,
                                       const std::vector<uint8_t>& bgr_rows) {
  std::vector<uint8_t> v;
  const size_t row_bytes = row_bytes_of(w, 24);
  put16(v, 0x4D42);                 /* "BM" */
  put32(v, (uint32_t)(14 + 40 + row_bytes * (size_t)(raw_h < 0 ? -raw_h : raw_h)));
  put16(v, 0); put16(v, 0);
  put32(v, 14 + 40);                /* 像素数据偏移 */
  put32(v, 40);                     /* DIB 头尺寸 */
  put32(v, (uint32_t)w);
  put32(v, (uint32_t)raw_h);
  put16(v, 1);                      /* planes */
  put16(v, 24);                     /* 位深 */
  put32(v, 0);                      /* BI_RGB */
  put32(v, (uint32_t)(row_bytes * (size_t)(raw_h < 0 ? -raw_h : raw_h)));
  put32(v, 2835); put32(v, 2835); put32(v, 0); put32(v, 0);
  v.insert(v.end(), bgr_rows.begin(), bgr_rows.end());
  return v;
}

int main() {
  printf("=== image_bmp 单元测试 ===\n\n");

  /* ---- 1. RGB888 → RGB565 量化 ---- */
  printf("[1] 颜色量化\n");
  {
    check(img_bmp_rgb565(0, 0, 0) == 0x0000, "黑 -> 0x0000");
    check(img_bmp_rgb565(255, 255, 255) == 0xFFFF, "白 -> 0xFFFF");
    check(img_bmp_rgb565(255, 0, 0) == 0xF800, "纯红 -> 0xF800");
    check(img_bmp_rgb565(0, 255, 0) == 0x07E0, "纯绿 -> 0x07E0");
    check(img_bmp_rgb565(0, 0, 255) == 0x001F, "纯蓝 -> 0x001F");
    /* 🔴 量化方式必须与"直接截断"**可区分**，否则这条断言等于没测。
     *
     * 我第一版用的值是 0/255/128/8，**扰动测试没能变红** ——
     * 因为那些值在两种算法下恰好同结果（例如 v=8：8*31/255=0.97 四舍五入
     * 得 1，而 8>>3 也是 1，**巧合一致**）。
     * 实测两种公式的**分歧点**：5 位从 **v=5** 起（round=1，trunc=0），
     * 6 位从 **v=3** 起（round=1，trunc=0）。所以必须拿这些值断言。 */
    check(img_bmp_rgb565(5, 0, 0) == (uint16_t)(1 << 11),
          "R=5 -> 5 位 1（**与截断 0 可区分**：两种算法的分歧点）");
    check(img_bmp_rgb565(0, 3, 0) == (uint16_t)(1 << 5),
          "G=3 -> 6 位 1（**6 位通道的分歧点**，v>>2 会给 0）");
    check(img_bmp_rgb565(0, 0, 5) == (uint16_t)1,
          "B=5 -> 5 位 1（蓝通道同样四舍五入）");
    check(img_bmp_rgb565(4, 2, 4) == 0, "R=4/G=2/B=4 仍为 0（分歧点之下）");
    check(img_bmp_rgb565(128, 0, 0) == (uint16_t)(16 << 11), "128 -> 5 位 16");
  }

  /* ---- 2. 24 位基本解码 + 行序 ---- */
  printf("\n[2] 24 位解码与行序\n");
  {
    /* 2x2，文件里是自下而上：文件第 0 行 = 图的最后一行（纯蓝）
     *                                  文件第 1 行 = 图的第一行（纯红） */
    /* ⚠️ 行填充必须按**每行自己的字节数**算，而不是 `rows.size() % 4`。
     *    后者用的是**累积**长度：宽 2 时每行 6 字节本来就已 4 对齐，
     *    而 `6 % 4 = 2` ⇒ 会多补 2 字节 ⇒ 行距变成 8，
     *    与解码器按规范算出的 6 不符 ⇒ 解码器正确地报 TRUNCATED。
     *    **是构造辅助的错，不是解码器的错** —— 已改用 row_bytes_of()。 */
    const size_t rb = row_bytes_of(2, 24);
    std::vector<uint8_t> rows;
    for (int i = 0; i < 2; ++i) {
      const uint8_t b = (i == 0) ? 255 : 0;   /* 文件行 0 = 蓝，行 1 = 红 */
      const uint8_t r = (i == 0) ? 0 : 255;
      const size_t start = rows.size();
      for (int x = 0; x < 2; ++x) { rows.push_back(b); rows.push_back(0); rows.push_back(r); }
      while (rows.size() - start < rb) rows.push_back(0);   /* 按行补到 rb */
    }
    auto bmp = make_bmp24(2, 2, 2, rows);
    uint16_t out[4] = {0};
    img_bmp_info_t info;
    const img_bmp_error_t e = img_bmp_decode(bmp.data(), bmp.size(), out, 4, &info);
    check(e == IMG_BMP_OK, "24 位解码成功");
    if (e == IMG_BMP_OK) {
      check(info.width == 2 && info.height == 2, "尺寸 2x2");
      check(info.top_down == 0, "识别为**自下而上**");
      check(info.out_pixels == 4, "输出 4 像素");
      /* 输出必须自上而下：第 0 行 = 图的第一行 = 红 */
      check(out[0] == 0xF800 && out[1] == 0xF800, "**输出第 0 行是红**（行序已翻转）");
      check(out[2] == 0x001F && out[3] == 0x001F, "输出第 1 行是蓝");
    }

    /* 自上而下：raw_h 为负 ⇒ 文件行 0 就是图的第一行 */
    std::vector<uint8_t> rows2;
    for (int i = 0; i < 2; ++i) {
      const uint8_t b = (i == 0) ? 255 : 0;
      const uint8_t r = (i == 0) ? 0 : 255;
      const size_t start = rows2.size();
      for (int x = 0; x < 2; ++x) { rows2.push_back(b); rows2.push_back(0); rows2.push_back(r); }
      while (rows2.size() - start < rb) rows2.push_back(0);
    }
    auto bmp2 = make_bmp24(2, 2, -2, rows2);
    uint16_t out2[4] = {0};
    const img_bmp_error_t e2 = img_bmp_decode(bmp2.data(), bmp2.size(), out2, 4, &info);
    check(e2 == IMG_BMP_OK, "自上而下解码成功");
    check(info.top_down == 1, "识别为**自上而下**");
    check(info.height == 2, "高度取绝对值（2，不是 -2）");
    check(out2[0] == 0x001F, "自上而下时第 0 行就是文件第 0 行（蓝）");
  }

  /* ---- 3. 🔴 行填充：漏掉会让图像斜切 ---- */
  printf("\n[3] 行填充（4 字节对齐）\n");
  {
    /* 宽 3、24 位 ⇒ 9 字节 ⇒ 补到 12。若按 9 字节推进，第 2 行就错位。 */
    std::vector<uint8_t> rows;
    for (int y = 0; y < 2; ++y) {
      /* 每行一个可辨识的颜色：行 0（文件）= (10,20,30)，行 1 = (200,100,50) */
      const uint8_t b = (y == 0) ? 30 : 50;
      const uint8_t g = (y == 0) ? 20 : 100;
      const uint8_t r = (y == 0) ? 10 : 200;
      const size_t start = rows.size();
      for (int x = 0; x < 3; ++x) { rows.push_back(b); rows.push_back(g); rows.push_back(r); }
      while (rows.size() - start < row_bytes_of(3, 24)) rows.push_back(0xEE);  /* 填充用 0xEE，写错会被发现 */
    }
    auto bmp = make_bmp24(3, 2, 2, rows);
    uint16_t out[6] = {0};
    const img_bmp_error_t e = img_bmp_decode(bmp.data(), bmp.size(), out, 6, nullptr);
    check(e == IMG_BMP_OK, "宽 3 的解码成功");
    if (e == IMG_BMP_OK) {
      /* 自上而下输出：第 0 行 = 文件行 1 = (200,100,50)；第 1 行 = 文件行 0 */
      const uint16_t expect_top = img_bmp_rgb565(200, 100, 50);
      const uint16_t expect_bot = img_bmp_rgb565(10, 20, 30);
      check(out[0] == expect_top && out[1] == expect_top && out[2] == expect_top,
            "**第 0 行整行正确**（填充被正确跳过）");
      check(out[3] == expect_bot && out[4] == expect_bot && out[5] == expect_bot,
            "**第 1 行整行正确**（没有因填充错位而斜切）");
      int bad = 0;
      for (int i = 0; i < 6; ++i) if (out[i] == 0xEEEE) ++bad;
      check(bad == 0, "填充字节 0xEE **没有泄漏**到任何像素");
    }
  }

  /* ---- 4. 32 位 BGRA（忽略 alpha） ---- */
  printf("\n[4] 32 位 BGRA\n");
  {
    std::vector<uint8_t> v;
    const int w = 2, h = 1;
    const size_t row_bytes = (size_t)w * 4u;
    put16(v, 0x4D42); put32(v, (uint32_t)(14 + 40 + row_bytes)); put16(v, 0); put16(v, 0);
    put32(v, 14 + 40); put32(v, 40);
    put32(v, (uint32_t)w); put32(v, (uint32_t)h);
    put16(v, 1); put16(v, 32); put32(v, 0);
    put32(v, (uint32_t)row_bytes); put32(v, 2835); put32(v, 2835); put32(v, 0); put32(v, 0);
    /* BGRA：像素 0 = 蓝（alpha=0，**不应让像素消失**），像素 1 = 红 */
    v.push_back(255); v.push_back(0); v.push_back(0); v.push_back(0);      /* B,G,R,A=0 */
    v.push_back(0); v.push_back(0); v.push_back(255); v.push_back(255);    /* R=255,A=255 */
    uint16_t out[2] = {0};
    const img_bmp_error_t e = img_bmp_decode(v.data(), v.size(), out, 2, nullptr);
    check(e == IMG_BMP_OK, "32 位解码成功");
    if (e == IMG_BMP_OK) {
      check(out[0] == 0x001F, "**alpha=0 的像素照样解析出颜色**（忽略 alpha）");
      check(out[1] == 0xF800, "第二个像素是红");
    }
  }

  /* ---- 5. 8 位调色板 ---- */
  printf("\n[5] 8 位调色板\n");
  {
    std::vector<uint8_t> v;
    const int w = 4, h = 1;                       /* 4 像素 -> 行无需填充 */
    const uint32_t pal_n = 4;
    put16(v, 0x4D42); put32(v, 14 + 40 + pal_n * 4 + 4); put16(v, 0); put16(v, 0);
    put32(v, 14 + 40 + pal_n * 4);                /* 数据偏移在调色板之后 */
    put32(v, 40);
    put32(v, (uint32_t)w); put32(v, (uint32_t)h);
    put16(v, 1); put16(v, 8); put32(v, 0);
    put32(v, 4); put32(v, 2835); put32(v, 2835);
    put32(v, pal_n); put32(v, 0);
    /* 调色板 BGRA：0=白 1=红 2=绿 3=蓝 */
    const uint8_t pal[4][3] = { {255,255,255}, {0,0,255}, {0,255,0}, {255,0,0} };
    for (int i = 0; i < 4; ++i) {
      v.push_back(pal[i][0]); v.push_back(pal[i][1]); v.push_back(pal[i][2]); v.push_back(0);
    }
    /* 索引 [1,2,3,0] -> 红 绿 蓝 白 */
    v.push_back(1); v.push_back(2); v.push_back(3); v.push_back(0);
    uint16_t out[4] = {0};
    img_bmp_info_t info;
    const img_bmp_error_t e = img_bmp_decode(v.data(), v.size(), out, 4, &info);
    check(e == IMG_BMP_OK, "8 位解码成功");
    if (e == IMG_BMP_OK) {
      check(out[0] == 0xF800, "索引 1 -> 红");
      check(out[1] == 0x07E0, "索引 2 -> 绿");
      check(out[2] == 0x001F, "索引 3 -> 蓝");
      check(out[3] == 0xFFFF, "索引 0 -> 白");
      check(info.out_pixels == 4, "输出 4 像素");
    }
  }

  /* ---- 6. 🔴 拒绝路径：每一条都要有**明确的错误码** ---- */
  printf("\n[6] 拒绝路径（明确的错误码）\n");
  {
    std::vector<uint8_t> good;
    {
      std::vector<uint8_t> rows;
      for (int x = 0; x < 1; ++x) { rows.push_back(0); rows.push_back(0); rows.push_back(255); }
      while (rows.size() % 4 != 0) rows.push_back(0);
      good = make_bmp24(1, 1, 1, rows);
    }
    uint16_t out[16] = {0};
    img_bmp_info_t info;

    check(img_bmp_decode(good.data(), good.size(), out, 16, &info) == IMG_BMP_OK,
          "基准：合法 1x1 解码成功");

    /* 空指针 */
    check(img_bmp_decode(nullptr, good.size(), out, 16, &info) == IMG_BMP_ERR_NULL, "data=null -> NULL");
    check(img_bmp_decode(good.data(), good.size(), nullptr, 16, &info) == IMG_BMP_ERR_NULL, "out=null -> NULL");

    /* 太短 */
    check(img_bmp_decode(good.data(), 3, out, 16, &info) == IMG_BMP_ERR_TRUNCATED, "只有 3 字节 -> TRUNCATED");
    check(img_bmp_decode(good.data(), 20, out, 16, &info) == IMG_BMP_ERR_TRUNCATED, "头不全 -> TRUNCATED");

    /* 签名错 */
    {
      auto b = good; b[0] = 'X';
      check(img_bmp_decode(b.data(), b.size(), out, 16, &info) == IMG_BMP_ERR_SIGNATURE, "签名非 BM -> SIGNATURE");
    }
    /* OS/2 头 */
    {
      auto b = good; b[T_OFF_DIB_SIZE] = 12; b[T_OFF_DIB_SIZE + 1] = 0;
      b[T_OFF_DIB_SIZE + 2] = 0; b[T_OFF_DIB_SIZE + 3] = 0;
      check(img_bmp_decode(b.data(), b.size(), out, 16, &info) == IMG_BMP_ERR_DIB_SIZE,
            "OS/2 12 字节头 -> DIB_SIZE（字段布局不同，混解会读错）");
    }
    /* 位深不支持 */
    {
      auto b = good; b[T_OFF_BITDEPTH] = 16;
      check(img_bmp_decode(b.data(), b.size(), out, 16, &info) == IMG_BMP_ERR_BIT_DEPTH, "16 位 -> BIT_DEPTH");
      b = good; b[T_OFF_BITDEPTH] = 1;
      check(img_bmp_decode(b.data(), b.size(), out, 16, &info) == IMG_BMP_ERR_BIT_DEPTH, "1 位 -> BIT_DEPTH");
    }
    /* 压缩不支持 */
    {
      auto b = good; b[T_OFF_COMPRESS] = 2;   /* RLE8 */
      check(img_bmp_decode(b.data(), b.size(), out, 16, &info) == IMG_BMP_ERR_COMPRESSION,
            "RLE8 -> COMPRESSION（宁可拒绝也不要解错）");
    }
    /* 尺寸非法 */
    {
      auto b = good;
      b[T_OFF_WIDTH] = 0; b[T_OFF_WIDTH + 1] = 0; b[T_OFF_WIDTH + 2] = 0; b[T_OFF_WIDTH + 3] = 0;
      check(img_bmp_decode(b.data(), b.size(), out, 16, &info) == IMG_BMP_ERR_DIMENSIONS, "宽 0 -> DIMENSIONS");
      b = good; for (int i = 0; i < 4; ++i) b[T_OFF_HEIGHT + i] = 0;
      check(img_bmp_decode(b.data(), b.size(), out, 16, &info) == IMG_BMP_ERR_DIMENSIONS, "高 0 -> DIMENSIONS");
      b = good;
      b[T_OFF_WIDTH] = 0xFF; b[T_OFF_WIDTH + 1] = 0xFF; b[T_OFF_WIDTH + 2] = 0xFF; b[T_OFF_WIDTH + 3] = 0x7F;
      check(img_bmp_decode(b.data(), b.size(), out, 16, &info) == IMG_BMP_ERR_DIMENSIONS,
            "宽 2^31-1 -> DIMENSIONS（不尝试分配）");
    }
    /* 输出太小 */
    check(img_bmp_decode(good.data(), good.size(), out, 0, &info) == IMG_BMP_ERR_OUT_TOO_SMALL,
          "out_cap=0 -> OUT_TOO_SMALL");
    /* 像素数据被截断 */
    {
      auto b = good;
      b.resize(b.size() - 2);
      check(img_bmp_decode(b.data(), b.size(), out, 16, &info) == IMG_BMP_ERR_TRUNCATED,
            "像素数据不全 -> TRUNCATED（不是越界读）");
    }
    /* 8 位但缺调色板 */
    {
      auto b = good;
      b[T_OFF_BITDEPTH] = 8;
      check(img_bmp_decode(b.data(), b.size(), out, 16, &info) == IMG_BMP_ERR_PALETTE,
            "声称 8 位但没有调色板 -> PALETTE");
    }
  }

  /* ---- 7. 每个错误码都有可读名字（日志/界面要用） ---- */
  printf("\n[7] 错误码名字\n");
  {
    const img_bmp_error_t all[] = {
      IMG_BMP_OK, IMG_BMP_ERR_NULL, IMG_BMP_ERR_TRUNCATED, IMG_BMP_ERR_SIGNATURE,
      IMG_BMP_ERR_DIB_SIZE, IMG_BMP_ERR_BIT_DEPTH, IMG_BMP_ERR_COMPRESSION,
      IMG_BMP_ERR_DIMENSIONS, IMG_BMP_ERR_OUT_TOO_SMALL, IMG_BMP_ERR_PALETTE,
    };
    int bad = 0;
    std::vector<std::string> names;
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); ++i) {
      const char* n = img_bmp_error_name(all[i]);
      if (!n || !n[0] || strcmp(n, "?") == 0) ++bad;
      names.push_back(n ? n : "");
    }
    check(bad == 0, "每个错误码都有非空名字");
    /* 名字必须**各不相同** —— 否则日志里分不清是哪种失败 */
    int dup = 0;
    for (size_t i = 0; i < names.size(); ++i)
      for (size_t j = i + 1; j < names.size(); ++j)
        if (names[i] == names[j]) ++dup;
    check(dup == 0, "**错误码名字互不重复**（日志可区分）");
    check(strcmp(img_bmp_error_name(IMG_BMP_ERR_COMPRESSION), "unsupported_compression") == 0,
          "COMPRESSION 名字正确");
  }

  /* ---- 8. 与贴图链路衔接：解出来直接交给 fit ---- */
  printf("\n[8] 解码结果可直接贴图（尺寸契约）\n");
  {
    /* 用 3x2 造一张，确认 info 给的尺寸与"逐行遍历得到的非零范围"一致 ——
     * 这是"解码出来能直接喂 ui_render_bitmap"的可判定形式。 */
    std::vector<uint8_t> rows;
    for (int y = 0; y < 2; ++y) {
      const size_t start = rows.size();
      for (int x = 0; x < 3; ++x) { rows.push_back(0x40); rows.push_back(0x80); rows.push_back(0xC0); }
      while (rows.size() - start < row_bytes_of(3, 24)) rows.push_back(0);
    }
    auto bmp = make_bmp24(3, 2, 2, rows);
    std::vector<uint16_t> out(6, 0);
    img_bmp_info_t info;
    const img_bmp_error_t e = img_bmp_decode(bmp.data(), bmp.size(), out.data(), out.size(), &info);
    check(e == IMG_BMP_OK, "3x2 解码成功");
    check(info.width * info.height == (int)out.size(),
          "**info 的宽高乘积 == 输出像素数**（下游按这个算 stride）");
    check(info.width == 3 && info.height == 2, "尺寸与文件一致");
  }

  /* ---- 9. `img_bmp_peek_size`：只读头，不解像素 ---- */
  printf("\n[9] 尺寸探测（不解像素）\n");
  {
    std::vector<uint8_t> rows;
    for (int y = 0; y < 3; ++y) {
      const size_t start = rows.size();
      for (int x = 0; x < 4; ++x) { rows.push_back(9); rows.push_back(8); rows.push_back(7); }
      while (rows.size() - start < row_bytes_of(4, 24)) rows.push_back(0);
    }
    auto bmp = make_bmp24(4, 3, 3, rows);
    int w = 0, h = 0, td = -1;
    check(img_bmp_peek_size(bmp.data(), bmp.size(), &w, &h, &td) == IMG_BMP_OK, "peek 成功");
    check(w == 4 && h == 3, "尺寸正确 4x3");
    check(td == 0, "行序 = 自下而上");

    /* 自上而下 */
    auto bmp2 = make_bmp24(4, 3, -3, rows);
    check(img_bmp_peek_size(bmp2.data(), bmp2.size(), &w, &h, &td) == IMG_BMP_OK, "peek 自下而上成功");
    check(h == 3 && td == 1, "高度取绝对值且行序 = 自上而下");

    /* 🔴 关键：**像素数据被截断时 peek 仍应成功**（它只读头）——
     *    这正是它存在的意义：`meme_render` 要先用它算目标尺寸，
     *    再只为目标尺寸准备缓冲。若 peek 也要求像素完整，那大图仍然解不了。 */
    auto cut = bmp;
    cut.resize(14 + 40 + 2);            /* 头完整，像素只剩 2 字节 */
    check(img_bmp_peek_size(cut.data(), cut.size(), &w, &h, &td) == IMG_BMP_OK,
          "**像素被截断但头完整 -> peek 仍成功**（只读头）");
    check(w == 4 && h == 3, "并且尺寸仍然正确");
    /* 对照：同一份数据，完整解码必须失败（它要看像素） */
    uint16_t out[16] = {0};
    check(img_bmp_decode(cut.data(), cut.size(), out, 16, nullptr) == IMG_BMP_ERR_TRUNCATED,
          "对照：同一份数据**完整解码**报 TRUNCATED");

    /* peek 的拒绝路径与解码保持一致 */
    check(img_bmp_peek_size(nullptr, 100, &w, &h, &td) == IMG_BMP_ERR_NULL, "peek nullptr -> NULL");
    check(img_bmp_peek_size(bmp.data(), 3, &w, &h, &td) == IMG_BMP_ERR_TRUNCATED, "peek 太短 -> TRUNCATED");
    auto sig = bmp; sig[0] = 'X';
    check(img_bmp_peek_size(sig.data(), sig.size(), &w, &h, &td) == IMG_BMP_ERR_SIGNATURE, "peek 签名 -> SIGNATURE");
    auto os2 = bmp; os2[T_OFF_DIB_SIZE] = 12; os2[T_OFF_DIB_SIZE + 1] = 0;
    os2[T_OFF_DIB_SIZE + 2] = 0; os2[T_OFF_DIB_SIZE + 3] = 0;
    check(img_bmp_peek_size(os2.data(), os2.size(), &w, &h, &td) == IMG_BMP_ERR_DIB_SIZE, "peek OS/2 -> DIB_SIZE");
    auto zero = bmp; for (int i = 0; i < 4; ++i) zero[T_OFF_HEIGHT + i] = 0;
    check(img_bmp_peek_size(zero.data(), zero.size(), &w, &h, &td) == IMG_BMP_ERR_DIMENSIONS, "peek 高 0 -> DIMENSIONS");
    /* 出参可传 nullptr（不能崩） */
    check(img_bmp_peek_size(bmp.data(), bmp.size(), nullptr, nullptr, nullptr) == IMG_BMP_OK,
          "peek 三个出参都可为空");
  }

  /* ---- 10. `img_bmp_decode_scaled`：**按目的尺寸直接解码** ---- */
  printf("\n[10] 缩放到目的尺寸\n");
  {
    /* 4x2 的图，每个像素可辨识；缩到 2x1。
     *
     * ⚠️ 行序陷阱（我第一版就在这里写错了期望值）：BMP 的 height 为正 =
     *    **自下而上**，所以**文件第 0 行是图的最后一行**。
     *    经解码器翻转后，**输出的第 0 行来自文件第 1 行**。
     *    我原来按"输出第 0 行来自文件第 0 行"写期望，于是三条断言全红 ——
     *    **是期望错了，不是解码器错了**（解码器报 out=08A0/18A2，与文件第 1 行的
     *    G=20 完全对应）。这里把每个源行给不同的 G，正是为了能看出取了哪一行。 */
    std::vector<uint8_t> rows;
    for (int y = 0; y < 2; ++y) {
      const size_t start = rows.size();
      for (int x = 0; x < 4; ++x) {
        rows.push_back((uint8_t)(x * 10));      /* B */
        rows.push_back((uint8_t)(y * 20));      /* G */
        rows.push_back((uint8_t)(x * 10 + 5));  /* R */
      }
      while (rows.size() - start < row_bytes_of(4, 24)) rows.push_back(0);
    }
    auto bmp = make_bmp24(4, 2, 2, rows);

    /* 4x2 -> 2x1：目的行 0 取源行 (0*2)/1 = 0；目的列 0 取源列 (0*4)/2 = 0、
     * 目的列 1 取源列 (1*4)/2 = 2。 */
    uint16_t out[8] = {0};
    img_bmp_info_t info;
    const img_bmp_error_t e = img_bmp_decode_scaled(bmp.data(), bmp.size(), 2, 1, out, 8, &info);
    check(e == IMG_BMP_OK, "4x2 缩到 2x1 成功");
    if (e == IMG_BMP_OK) {
      check(info.width == 4 && info.height == 2, "info 报的是**源**尺寸 4x2");
      check(info.out_pixels == 2, "**out_pixels 是目的像素数 2**（不是源像素数）");
      /* 目的行 0 来自**文件行 1**（G=20）；列取样 (0*4)/2=0 与 (1*4)/2=2。 */
      check(out[0] == img_bmp_rgb565(5, 20, 0),
            "目的 (0,0) = 文件行 1 的源列 0（**行序已翻转**）");
      check(out[1] == img_bmp_rgb565(25, 20, 20),
            "目的 (1,0) = 源列 2（**跳过了源列 1**）");
    }

    /* 缓冲阈值应看**目的**像素数：目的 2x1 只需 2 个，给 2 够、给 1 不够 */
    check(img_bmp_decode_scaled(bmp.data(), bmp.size(), 2, 1, out, 2, nullptr) == IMG_BMP_OK,
          "缓冲正好够 -> 成功");
    check(img_bmp_decode_scaled(bmp.data(), bmp.size(), 2, 1, out, 1, nullptr)
          == IMG_BMP_ERR_OUT_TOO_SMALL,
          "**缓冲按目的像素数判定**（给 1 不够）");

    /* 放大：2x1 -> 4x2，缓冲只需 8 个（源是 4x2 = 8，恰好一样大，
     * 所以换一个更小的源来体现差别） */
    uint16_t big[64] = {0};
    check(img_bmp_decode_scaled(bmp.data(), bmp.size(), 8, 8, big, 64, &info) == IMG_BMP_OK,
          "放大到 8x8 成功");
    check(info.out_pixels == 64, "out_pixels = 64");
    check(big[0] == img_bmp_rgb565(5, 20, 0), "放大后左上仍取文件行 1 的源列 0");

    /* 目的尺寸非法 */
    check(img_bmp_decode_scaled(bmp.data(), bmp.size(), 0, 1, out, 8, nullptr)
          == IMG_BMP_ERR_DIMENSIONS, "dst_w=0 -> DIMENSIONS");
    check(img_bmp_decode_scaled(bmp.data(), bmp.size(), 1, -1, out, 8, nullptr)
          == IMG_BMP_ERR_DIMENSIONS, "dst_h<0 -> DIMENSIONS");

    /* 🔴 恒等性：`img_bmp_decode()` 必须等于"缩放到源尺寸" ——
     *    这是我对解码器做大改之后**行为不变**的可判定形式。 */
    uint16_t a[8] = {0}, b[8] = {0};
    check(img_bmp_decode(bmp.data(), bmp.size(), a, 8, nullptr) == IMG_BMP_OK, "原样解成功");
    check(img_bmp_decode_scaled(bmp.data(), bmp.size(), 4, 2, b, 8, nullptr) == IMG_BMP_OK,
          "缩放到源尺寸成功");
    int same = 1;
    for (int i = 0; i < 8; ++i) if (a[i] != b[i]) same = 0;
    check(same, "**`img_bmp_decode()` == 缩放到源尺寸**（逐像素相同）");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
