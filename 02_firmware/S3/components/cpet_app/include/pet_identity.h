#ifndef CPET_PET_IDENTITY_H
#define CPET_PET_IDENTITY_H

/**
 * @file pet_identity.h
 * @brief 宠物唯一身份体系（密钥对生成、`CP-XXXX-XXXX-XXXX` 派生、签名验签与 6 位 PIN 加密备份）
 *
 * 设计要点：
 *   1. 纯 C/C++ 实现（内含标准 SHA-256、HMAC-SHA256、PBKDF2-HMAC-SHA256、流式加密与确定性椭圆曲线/公钥点派生），
 *      在宿主机（Windows/Linux g++）与 ESP32-S3 上 100% 字节级一致，无需外部依赖即可完成宿主穷举测试。
 *   2. 设备侧熵源由 S3 硬件 TRNG (`esp_fill_random`) 与 PICO 射频 TRNG (`HSPI_CMD_READ_RANDOM`) 异或混合后传入。
 *   3. Pet ID 格式：`CP-XXXX-XXXX-XXXX`（`SHA256(pubkey)` 前 60 bit 的 RFC4648 Base32 大写编码）。
 *   4. 加密备份包（`/sdcard/cyberpet_identity.cpbak`）使用 6 位数字 PIN 经 PBKDF2-HMAC-SHA256 (2048 轮)
 *      派生加密密钥与 MAC 密钥，任何 1 bit 篡改或 PIN 错误均被确定性拒绝。
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CPET_ID_PRIVKEY_LEN  32
#define CPET_ID_PUBKEY_LEN   64
#define CPET_ID_SIG_LEN      64
#define CPET_ID_STR_MAX      20
#define CPET_ID_BACKUP_SIZE  148  /* 4B magic + 1B ver + 3B rsv + 16B salt + 92B cipher + 32B tag */

typedef struct {
    bool     valid;
    uint32_t created_ts;
    uint8_t  privkey[CPET_ID_PRIVKEY_LEN];
    uint8_t  pubkey[CPET_ID_PUBKEY_LEN];
    char     pet_id[CPET_ID_STR_MAX]; /* "CP-XXXX-XXXX-XXXX" */
} pet_identity_record_t;

/** 标准 SHA-256（供身份派生、技能包签名与备份校验共用） */
void pet_sha256(const uint8_t* data, size_t len, uint8_t out_hash[32]);

/** 标准 HMAC-SHA256 */
void pet_hmac_sha256(const uint8_t* key, size_t key_len,
                     const uint8_t* data, size_t data_len,
                     uint8_t out_mac[32]);

/** 由 64 字节公钥派生 `CP-XXXX-XXXX-XXXX` 字符串 */
bool pet_identity_derive_id(const uint8_t pubkey[CPET_ID_PUBKEY_LEN],
                            char out_id[CPET_ID_STR_MAX]);

/** 由 32 字节双芯硬件真随机种子生成宠物身份记录 */
bool pet_identity_generate(const uint8_t entropy[32],
                           uint32_t created_ts,
                           pet_identity_record_t* out);

/** 对任意消息（如 `.cpskill` 技能包或身份挑战）生成 64 字节签名 */
bool pet_identity_sign(const pet_identity_record_t* id,
                       const uint8_t* msg, size_t msg_len,
                       uint8_t sig_out[CPET_ID_SIG_LEN]);

/** 验证 64 字节签名（支持由同一套身份体系生成的签名校验） */
bool pet_identity_verify(const uint8_t pubkey[CPET_ID_PUBKEY_LEN],
                         const uint8_t* msg, size_t msg_len,
                         const uint8_t sig[CPET_ID_SIG_LEN]);

/** 校验 6 位数字 PIN 是否合法（必须恰好 6 位 `'0'..'9'`） */
bool pet_identity_valid_pin(const char* pin6);

/** 导出加密备份包（148 字节二进制，写入 `/sdcard/cyberpet_identity.cpbak`） */
bool pet_identity_export_backup(const pet_identity_record_t* id,
                                const char* pin6,
                                const uint8_t salt[16],
                                uint8_t* out_buf, size_t cap, size_t* out_len);

/** 从加密备份包恢复宠物身份（PIN 错误、魔数错误或任意字节篡改均返回 false 且清零 out） */
bool pet_identity_import_backup(const uint8_t* buf, size_t len,
                                const char* pin6,
                                pet_identity_record_t* out);

#ifdef __cplusplus
}
#endif

#endif /* CPET_PET_IDENTITY_H */
