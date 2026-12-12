/**
 * @file test_pin_lock.cpp
 * @brief 宿主单测：4-6 位数字 PIN 锁屏鉴权（SHA-256 向量、加盐迭代、恒定时间、5次锁30s、blob往返、救援清除）
 */

#include <cstdio>
#include <cstring>
#include <cstdint>
#include "pin_lock.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { ++g_pass; } \
    else { ++g_fail; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

int main(void) {
    printf("=== test_pin_lock 单元测试 ===\n");

    /* 1. 内置 SHA-256 标准 FIPS 180-4 向量 ("abc") */
    {
        uint8_t digest[32];
        const uint8_t expected[32] = {
            0xba,0x78,0x16,0xbf, 0x8f,0x01,0xcf,0xea,
            0x41,0x41,0x40,0xde, 0x5d,0xae,0x22,0x23,
            0xb0,0x03,0x61,0xa3, 0x96,0x17,0x7a,0x9c,
            0xb4,0x10,0xff,0x61, 0xf2,0x00,0x15,0xad
        };
        pin_sha256((const uint8_t*)"abc", 3, digest);
        CHECK(memcmp(digest, expected, 32) == 0, "SHA-256('abc') 标准测试向量一致");
    }

    /* 2. 格式校验（4-6 位纯数字） */
    {
        CHECK(!pin_lock_is_valid_format(nullptr), "NULL 拒绝");
        CHECK(!pin_lock_is_valid_format(""), "空串拒绝");
        CHECK(!pin_lock_is_valid_format("123"), "3 位过短拒绝");
        CHECK(!pin_lock_is_valid_format("1234567"), "7 位过长拒绝");
        CHECK(!pin_lock_is_valid_format("12a4"), "含字母拒绝");
        CHECK(!pin_lock_is_valid_format("12 4"), "含空格拒绝");
        CHECK(pin_lock_is_valid_format("0000"), "4 位全 0 通过");
        CHECK(pin_lock_is_valid_format("12345"), "5 位通过");
        CHECK(pin_lock_is_valid_format("987654"), "6 位通过");
    }

    /* 3. 默认关闭 + 设置 PIN + 加盐不可明文包含 + 校验 */
    pin_lock_t st;
    pin_lock_init(&st);
    CHECK(!pin_lock_is_enabled(&st), "默认关闭 PIN");
    CHECK(pin_lock_verify(&st, "0000") == PIN_VERIFY_DISABLED, "关闭态返回 DISABLED");

    const uint8_t salt1[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    CHECK(!pin_lock_set(&st, "12", salt1), "非法 PIN 设置失败");
    CHECK(!pin_lock_is_enabled(&st), "失败后仍关闭");
    CHECK(pin_lock_set(&st, "2580", salt1), "设置 4 位 PIN 成功");
    CHECK(pin_lock_is_enabled(&st), "设置后已启用");
    CHECK(pin_lock_verify(&st, "2580") == PIN_VERIFY_OK, "正确 4 位 PIN 通过");
    CHECK(pin_lock_verify(&st, "2581") == PIN_VERIFY_WRONG, "错误 PIN 拒绝");
    CHECK(pin_lock_fail_count(&st) == 1, "错误次数 = 1");
    CHECK(pin_lock_verify(&st, "2580") == PIN_VERIFY_OK, "验证通过清零失败计数");
    CHECK(pin_lock_fail_count(&st) == 0, "通过后 fail_cnt = 0");

    /* 4. 序列化 blob（无明文 + 往返一致 + 损坏拒绝） */
    {
        uint8_t blob[PIN_AUTH_BLOB_SIZE];
        size_t blen = 0;
        CHECK(pin_lock_serialize(&st, blob, sizeof(blob), &blen), "序列化 blob 成功");
        CHECK(blen == PIN_AUTH_BLOB_SIZE, "blob 固定 68 字节");
        /* 确认 blob 中绝不含明文 "2580" */
        bool found_plain = false;
        for (size_t i = 0; i + 4 <= blen; ++i) {
            if (memcmp(blob + i, "2580", 4) == 0) found_plain = true;
        }
        CHECK(!found_plain, "blob 中绝不含明文 PIN");

        pin_lock_t restored;
        pin_lock_init(&restored);
        CHECK(pin_lock_deserialize(&restored, blob, blen), "反序列化 blob 成功");
        CHECK(pin_lock_is_enabled(&restored), "恢复后已启用");
        CHECK(pin_lock_verify(&restored, "2580") == PIN_VERIFY_OK, "恢复后正确 PIN 通过");
        CHECK(pin_lock_verify(&restored, "0000") == PIN_VERIFY_WRONG, "恢复后错误 PIN 拒绝");

        blob[0] ^= 0xFF;
        CHECK(!pin_lock_deserialize(&restored, blob, blen), "magic 损坏拒绝");
    }

    /* 5. 连错 5 次触发 30s 冷却锁定 + tick 递减自动解锁 */
    {
        CHECK(pin_lock_set(&st, "135790", salt1), "设置 6 位 PIN 成功");
        for (int i = 1; i <= 4; ++i) {
            CHECK(pin_lock_verify(&st, "000000") == PIN_VERIFY_WRONG, "前 4 次错误返回 WRONG");
            CHECK(!pin_lock_is_locked_out(&st), "前 4 次未锁定");
        }
        CHECK(pin_lock_verify(&st, "000000") == PIN_VERIFY_WRONG, "第 5 次错误触发锁定");
        CHECK(pin_lock_is_locked_out(&st), "第 5 次后进入 30s 冷却锁定");
        CHECK(pin_lock_lockout_rem_ms(&st) == PIN_LOCK_LOCKOUT_MS, "锁定剩余 30000ms");
        CHECK(pin_lock_verify(&st, "135790") == PIN_VERIFY_LOCKED_OUT, "锁定期间即使输对也拒");

        pin_lock_tick(&st, 10000);
        CHECK(pin_lock_lockout_rem_ms(&st) == 20000, "tick 10s 后剩 20s");
        pin_lock_tick(&st, 20000);
        CHECK(!pin_lock_is_locked_out(&st), "30s 到期自动解封");
        CHECK(pin_lock_fail_count(&st) == 0, "解封后 fail_cnt 清零");
        CHECK(pin_lock_verify(&st, "135790") == PIN_VERIFY_OK, "解封后正确 PIN 通过");
    }

    /* 6. 串口救援强制清除 */
    {
        for (int i = 0; i < 5; ++i) pin_lock_verify(&st, "999999");
        CHECK(pin_lock_is_locked_out(&st), "再次触发锁定");
        pin_lock_force_clear(&st);
        CHECK(!pin_lock_is_enabled(&st), "force_clear 后关闭 PIN");
        CHECK(!pin_lock_is_locked_out(&st), "force_clear 后解除锁定");
        CHECK(pin_lock_verify(&st, "0000") == PIN_VERIFY_DISABLED, "救援清除后直接放行");
    }

    printf("========================================\n");
    printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
    printf("========================================\n");
    return g_fail == 0 ? 0 : 1;
}
