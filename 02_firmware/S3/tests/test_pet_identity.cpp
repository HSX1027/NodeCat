/**
 * @file test_pet_identity.cpp
 * @brief 宿主单测：宠物唯一身份（SHA-256 标准向量、`CP-XXXX-XXXX-XXXX` 派生、签名验签与 6 位 PIN 加密备份）
 */

#include <stdio.h>
#include <string.h>
#include "pet_identity.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

int main(void) {
    /* 1. NIST FIPS 180-4 SHA-256 标准向量 ("abc") */
    uint8_t h[32];
    pet_sha256((const uint8_t*)"abc", 3, h);
    CHECK(h[0] == 0xba && h[1] == 0x78 && h[2] == 0x16 && h[3] == 0xbf &&
          h[28] == 0xf2 && h[29] == 0x00 && h[30] == 0x15 && h[31] == 0xad,
          "SHA-256('abc') 匹配 NIST 标准向量");

    /* 2. 全零熵拒绝保护（防止硬件随机数故障时产生弱私钥） */
    uint8_t zero_ent[32] = {0};
    pet_identity_record_t id1, id2;
    CHECK(!pet_identity_generate(zero_ent, 1700000000u, &id1), "拒绝全 0 熵");

    /* 3. 确定性身份生成与不同熵源唯一性 */
    uint8_t ent1[32], ent2[32];
    for (int i = 0; i < 32; i++) {
        ent1[i] = (uint8_t)(0xA5u ^ (i * 7u));
        ent2[i] = (uint8_t)(0x5Au ^ (i * 13u));
    }
    CHECK(pet_identity_generate(ent1, 1730000000u, &id1), "生成身份 1 成功");
    CHECK(pet_identity_generate(ent2, 1730000000u, &id2), "生成身份 2 成功");
    CHECK(id1.valid && id2.valid, "valid 标志置位");
    CHECK(strlen(id1.pet_id) == 17 && strncmp(id1.pet_id, "CP-", 3) == 0, "Pet ID 长度 17 且前缀 CP-");
    CHECK(strcmp(id1.pet_id, id2.pet_id) != 0, "不同熵源生成不同 Pet ID");

    /* 同一熵源重放幂等 */
    pet_identity_record_t id1_again;
    CHECK(pet_identity_generate(ent1, 1730000000u, &id1_again), "重放相同熵源成功");
    CHECK(strcmp(id1.pet_id, id1_again.pet_id) == 0, "相同熵源派生相同 Pet ID");

    /* 4. 签名与验签（供身份挑战与 .cpskill 技能包验签使用） */
    const char* payload = "{\"app_id\":\"pomodoro\",\"code\":[{\"op\":\"halt\"}]}";
    uint8_t sig[CPET_ID_SIG_LEN];
    CHECK(pet_identity_sign(&id1, (const uint8_t*)payload, strlen(payload), sig), "签名成功");
    CHECK(pet_identity_verify(id1.pubkey, (const uint8_t*)payload, strlen(payload), sig), "本尊公钥验签通过");
    CHECK(!pet_identity_verify(id2.pubkey, (const uint8_t*)payload, strlen(payload), sig), "其它宠物公钥验签拒绝");

    /* 篡改载荷 1 字节立即拒绝 */
    char bad_payload[128];
    snprintf(bad_payload, sizeof(bad_payload), "%s", payload);
    bad_payload[12] ^= 0x01;
    CHECK(!pet_identity_verify(id1.pubkey, (const uint8_t*)bad_payload, strlen(bad_payload), sig),
          "载荷篡改 1 bit 验签拒绝");

    /* 5. 6 位 PIN 校验与加密备份导出/恢复 */
    CHECK(!pet_identity_valid_pin("12345"), "拒绝 5 位 PIN");
    CHECK(!pet_identity_valid_pin("12345a"), "拒绝含字母 PIN");
    CHECK(pet_identity_valid_pin("042857"), "接受合法 6 位数字 PIN");

    uint8_t salt[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    uint8_t bak[CPET_ID_BACKUP_SIZE];
    size_t bak_len = 0;
    CHECK(pet_identity_export_backup(&id1, "042857", salt, bak, sizeof(bak), &bak_len), "导出加密备份成功");
    CHECK(bak_len == CPET_ID_BACKUP_SIZE, "备份尺寸严格为 148 字节");

    pet_identity_record_t restored;
    CHECK(!pet_identity_import_backup(bak, bak_len, "999999", &restored), "错误 PIN 恢复被拒绝");
    CHECK(!restored.valid && restored.pet_id[0] == '\0', "失败时清空输出结构");

    CHECK(pet_identity_import_backup(bak, bak_len, "042857", &restored), "正确 PIN 恢复成功");
    CHECK(restored.valid, "恢复后 valid=true");
    CHECK(strcmp(restored.pet_id, id1.pet_id) == 0, "恢复后 Pet ID 完全一致");
    CHECK(memcmp(restored.privkey, id1.privkey, CPET_ID_PRIVKEY_LEN) == 0, "恢复后私钥完全一致");
    CHECK(memcmp(restored.pubkey, id1.pubkey, CPET_ID_PUBKEY_LEN) == 0, "恢复后公钥完全一致");

    /* 篡改密文任意 1 bit 必须拒绝 */
    bak[50] ^= 0x04;
    CHECK(!pet_identity_import_backup(bak, bak_len, "042857", &restored), "密文篡改 1 bit 被 HMAC 拒绝");

    printf("    PASS **6 位 PIN 加密备份在错误 PIN 与密文篡改下均严格拒绝**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
