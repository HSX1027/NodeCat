/**
 * @file test_vp8l_bits.cpp
 * @brief VP8L 位读取器（T61）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 为什么这一层的测试**全部用"手工算过的期望值"**
 * ══════════════════════════════════════════════════════════════════════════
 * 位读取器的 bug 形状很特殊：**它几乎不会崩**。
 * 读错位序（比如从高位起读）照样返回一个数，只是那个数是错的；
 * 越界照样返回一个数，因为越界的那几个字节"也是字节"。
 * 于是错误一路传到 Huffman 表、再传到像素，
 * 最后表现为**一张看起来像噪声的图**，而没有一层报错。
 *
 * ⇒ 本文件里每一个期望值都是**我在纸上按 LSB-first 算出来的**，
 *    不是"跑一遍看它返回什么就写什么"。
 *    跑一遍再抄下来，只能锁住"它现在这样"，锁不住"它是对的"。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 第二个必须钉的点：**越界不能读到垃圾**
 * ══════════════════════════════════════════════════════════════════════════
 * 最常见的实现是"要 20 位、剩 3 位，那就把后面 2 个字节也读进来"——
 * 那 2 个字节**可能是上一张图的数据、可能是别的字段**，
 * 于是解出一堆垃圾而**不报错**。
 * ⇒ 本实现越界位**一律补 0** 并置 `overrun`，让上层能看见。
 */
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <vector>

#include "vp8l_bits.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

int main() {
  printf("=== VP8L 位读取器（T61）===\n\n");

  /* ---- 1. 🔴 LSB-first：位序错了这里就红 ═══════════════════════ */
  printf("[1] 🔴 LSB-first 位序（手工算过的期望值）\n");
  {
    /* 单字节 0b1010'0110 = 0xA6：
     *   bit0=0 bit1=1 bit2=1 bit3=0 bit4=0 bit5=1 bit6=0 bit7=1
     * ⇒ 读 1 位得 0；读 3 位得 0b011 = 3；读 4 位得 0b0101 = 10。
     * ⚠️ 若按**高位起**读：1 位得 1、3 位得 0b101=5、4 位得 0b0011=3。
     *    两组数字完全不同 ⇒ 这条断言能直接分辨位序。 */
    const uint8_t d[1] = { 0xA6 };
    vp8l_bits_t b;
    vp8l_bits_init(&b, d, 1);
    check(vp8l_bits_get(&b, 1) == 0, "**读 1 位 = 0**（bit0）");
    check(vp8l_bits_get(&b, 3) == 3, "**读 3 位 = 3**（bit1..3 = 011）");
    check(vp8l_bits_get(&b, 4) == 10, "**读 4 位 = 10**（bit4..7 = 0101）");
    check(!b.overrun, "刚好读完 8 位，未越界");
    check(vp8l_bits_bytes_used(&b) == 1, "已用 1 字节");
  }

  /* ---- 2. 跨字节 ═════════════════════════════════════════════ */
  printf("\n[2] 跨字节\n");
  {
    /* d = 0xA6 0x3C = 1010'0110 , 0011'1100
     * LSB-first 位序列：0,1,1,0,0,1,0,1, 0,0,1,1,1,1,0,0
     * 读 6 位：0,1,1,0,0,1 -> 值 0b100110 = 0x26 = 38
     * 再读 6 位：0,1,0,1,0,0 -> 值 0b110010 = 50
     */
    const uint8_t d[2] = { 0xA6, 0x3C };
    vp8l_bits_t b;
    vp8l_bits_init(&b, d, 2);
    check(vp8l_bits_get(&b, 6) == 38, "**跨字节读 6 位 = 38**（0b100110）");
    check(vp8l_bits_get(&b, 6) == 50, "**再读 6 位 = 50**（0b110010）");
    check(!b.overrun, "未越界（共 12 位 <= 16 位）");
    check(vp8l_bits_remaining(&b) == 4, "剩 4 位");
  }

  /* ---- 3. 16 位小端字段（VP8L 的宽高就是这种）═══════════════ */
  printf("\n[3] 14/16 位字段\n");
  {
    /* 0x2F 之后的宽高是 14+14 位。手工算一个：w-1 = 300-1 = 299 = 0x12B
     *   h-1 = 200-1 = 199 = 0x0C7
     * 打包 32 位小端：bits = 299 | (199 << 14) = 0x0031C12B
     * 字节（小端）：2B C1 31 00
     * ⇒ 读 14 位得 299，再读 14 位得 199。 */
    const uint8_t d[4] = { 0x2B, 0xC1, 0x31, 0x00 };
    vp8l_bits_t b;
    vp8l_bits_init(&b, d, 4);
    const uint32_t w = vp8l_bits_get(&b, 14);
    const uint32_t h = vp8l_bits_get(&b, 14);
    printf("       [info] 读 14+14 位 -> %u , %u\n", w, h);
    check(w == 299, "**宽字段 = 299**（+1 就是 300）");
    check(h == 199, "**高字段 = 199**（+1 就是 200）");
    check(!b.overrun, "未越界");
    check(vp8l_bits_get(&b, 1) == 0, "接着的 alpha 位 = 0");
  }

  /* ---- 4. 🔴 越界必须补 0 并置标志 ═══════════════════════════ */
  printf("\n[4] 🔴 越界\n");
  {
    /* ⚠️ 这是本层**最重要**的一条：越界时若从已越界的字节里凑数，
     *    会解出垃圾而**不报错**。 */
    const uint8_t d[2] = { 0xFF, 0xFF };
    vp8l_bits_t b;
    vp8l_bits_init(&b, d, 2);
    check(vp8l_bits_get(&b, 16) == 0xFFFFu, "读满 16 位 = 0xFFFF");
    check(!b.overrun, "刚好用完，未越界");
    /* 再读 8 位 —— 已经越过输入尾部 */
    const uint32_t v = vp8l_bits_get(&b, 8);
    printf("       [info] 越界读 8 位 -> 0x%02X, overrun=%d, pads=%u\n",
           v, b.overrun, b.zero_pads);
    check(v == 0, "**越界位补 0**（不是垃圾）");
    check(b.overrun == 1, "**置了 overrun 标志**（上层能看见）");
    check(b.zero_pads == 8, "补了 8 个 0（记账准确）");
    /* 越界一次之后再读仍然是 0，且标志保持 */
    check(vp8l_bits_get(&b, 4) == 0 && b.overrun == 1, "继续越界仍补 0 且标志保持");
    check(vp8l_bits_remaining(&b) == 0, "剩余位数为 0（不报负数）");
  }

  /* ---- 5. 单字节缓冲：8 位全都算数 ========================== */
  printf("\n[5] 单字节缓冲的 8 位\n");
  {
    /* d = 0xA5 -> bit0=1 bit1=0 bit2=1 bit3=0 bit4=0 bit5=1 bit6=0 bit7=1
     * LSB-first 读满 8 位就是 0xA5，而且**这 8 位全都是真的**，
     * 所以 overrun 必须是 0、一个 0 都没补。
     *
     * HONEST NOTE ON THIS SECTION. 我一度以为这里抓到了一个真 bug
     * （"单字节缓冲时守卫不生效、第 4~7 位被当成越界"），
     * 并改写了实现与注释。**那是错的**：两种守卫写法在数学上等价
     * （floor(p/8) >= L 当且仅当 p >= 8L），我用穷举验证过。
     *
     * 真正错的一直是**我这个测试用例**：先写了 `sizeof(d)`（在 uint8_t[1]
     * 上等于 1，既是字节数又是位数），把"1 字节"当成了"1 位"；
     * 后来又写"只有 4 位可用"却给了一个整字节 —— 一个字节有 8 位，
     * 那句话本身就是假的。
     * ⇒ 症状是"越界计数与值自相矛盾"，我先怀疑实现，其实该先怀疑输入。
     *
     * 这条断言仍然有价值（它钉住 8 位都算数、且不报越界），
     * 但它**不是**回归测试 —— 它从一开始就会通过。 */
    const uint8_t d[1] = { 0xA5 };
    vp8l_bits_t b;
    vp8l_bits_init(&b, d, 1);
    const uint32_t v = vp8l_bits_get(&b, 8);
    printf("       [info] 单字节读 8 位 -> 0x%02X, overrun=%d, pads=%u\n",
           v, b.overrun, (unsigned)b.zero_pads);
    check(v == 0xA5u, "**8 位全都读出来 = 0xA5**");
    check(b.overrun == 0, "**这 8 位都是真的 => 不报越界**");
    check(b.zero_pads == 0, "没有补任何 0");
    check(vp8l_bits_remaining(&b) == 0, "刚好读完");
    check(vp8l_bits_get(&b, 1) == 0 && b.overrun == 1,
          "**第 9 位才是越界**，且被记上");
  }

  /* ---- 6. 0 位与非法参数 ═════════════════════════════════════ */
  printf("\n[6] 边界参数\n");
  {
    const uint8_t d[4] = { 0xAA, 0xBB, 0xCC, 0xDD };
    vp8l_bits_t b;
    vp8l_bits_init(&b, d, 4);
    check(vp8l_bits_get(&b, 0) == 0, "读 0 位 = 0 且不推进");
    check(vp8l_bits_remaining(&b) == 32, "读 0 位后剩余不变");
    check(vp8l_bits_get(&b, -1) == 0, "读负数位 = 0 且不推进");
    check(vp8l_bits_remaining(&b) == 32, "负数后剩余仍不变");
    /* n > 24 被夹到 24（契约） */
    const uint32_t v = vp8l_bits_get(&b, 40);
    printf("       [info] 请求 40 位 -> 0x%06X（夹到 24 位）, remaining=%u\n",
           v, (unsigned)vp8l_bits_remaining(&b));
    check((v >> 24) == 0, "**请求 40 位被夹到 24 位**（高 8 位为 0）");
    check(vp8l_bits_remaining(&b) == 8, "只消费了 24 位 ⇒ 剩 8 位");
  }

  /* ---- 7. 空输入 / nullptr ══════════════════════════════════ */
  printf("\n[7] 空输入\n");
  {
    vp8l_bits_t b;
    vp8l_bits_init(&b, nullptr, 10);
    check(b.len == 0, "**buf=nullptr 时 len 归零**（不给【能读 10 字节】的假象）");
    check(vp8l_bits_get(&b, 8) == 0, "空输入读 8 位 = 0");
    check(b.overrun == 1, "空输入读立即置 overrun");

    vp8l_bits_t z;
    vp8l_bits_init(&z, nullptr, 0);
    check(z.overrun == 0 && vp8l_bits_remaining(&z) == 0, "全空时没有越界（因为没读）");

    check(vp8l_bits_remaining(nullptr) == 0, "remaining(nullptr) = 0（不崩）");
    check(vp8l_bits_bytes_used(nullptr) == 0, "bytes_used(nullptr) = 0（不崩）");
    check(vp8l_bits_get(nullptr, 8) == 0, "get(nullptr) = 0（不崩）");
  }

  /* ---- 8. bytes_used 的进位 ═════════════════════════════════ */
  printf("\n[8] 字节占用（向上取整）\n");
  {
    const uint8_t d[4] = { 0, 0, 0, 0 };
    vp8l_bits_t b;
    vp8l_bits_init(&b, d, 4);
    check(vp8l_bits_bytes_used(&b) == 0, "读 0 位 -> 0 字节");
    vp8l_bits_get(&b, 1);
    check(vp8l_bits_bytes_used(&b) == 1, "**读 1 位 -> 占 1 字节**（向上取整）");
    vp8l_bits_get(&b, 7);
    check(vp8l_bits_bytes_used(&b) == 1, "读满 8 位 -> 仍 1 字节");
    vp8l_bits_get(&b, 1);
    check(vp8l_bits_bytes_used(&b) == 2, "第 9 位 -> 2 字节");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
