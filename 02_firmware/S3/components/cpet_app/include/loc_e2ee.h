#ifndef CPET_LOC_E2EE_H
#define CPET_LOC_E2EE_H

/**
 * @file loc_e2ee.h
 * @brief 寻伴雷达端到端加密原语（Curve25519 ECDH + SHA-256 KDF + AES-256-GCM AEAD + 4位防MITM SAS）
 *
 * 密码学规格：
 *   - 密钥交换：X25519 (RFC 7748 Curve25519, 32B 私钥/公钥，小端字节序)
 *   - 会话密钥：K_ab = SHA256("cpet-e2ee-v1" || X25519(sk_self, pk_peer)) (256-bit)
 *   - 面对面核验码：SAS = SHA256("cpet-sas-v1" || min(pk_A,pk_B) || max(pk_A,pk_B)) 前2字节(大端) mod 10000，补零4位
 *   - AEAD 加密：AES-256-GCM，每次加密全新 12B (96-bit) 硬件真随机 nonce，16B (128-bit) 认证 Tag
 *   - 关联数据：AAD = "<sender_id>-><peer_id>"，绑定发送方与接收方防中继重路由冒充
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LOC_E2EE_KEY_BYTES         32u
#define LOC_E2EE_NONCE_BYTES       12u
#define LOC_E2EE_TAG_BYTES         16u
#define LOC_E2EE_PK_B64_MAX        48u
#define LOC_E2EE_NONCE_B64_MAX     20u
#define LOC_E2EE_TAG_B64_MAX       28u
#define LOC_E2EE_SAS_MAX           8u
#define LOC_E2EE_FINGERPRINT_MAX   16u
#define LOC_E2EE_PQ_SEED_BYTES     64u
#define LOC_E2EE_PQ_EK_BYTES       800u
#define LOC_E2EE_PQ_DK_BYTES       1632u
#define LOC_E2EE_PQ_CT_BYTES       768u
#define LOC_E2EE_PQ_SS_BYTES       32u
#define LOC_E2EE_PQ_EK_B64_MAX     1088u
#define LOC_E2EE_PQ_CT_B64_MAX     1040u

/** 生成 32B Curve25519 密钥对 (sk, pk)；私钥已按 RFC 7748 clamp */
bool loc_e2ee_gen_keypair(uint8_t out_sk[LOC_E2EE_KEY_BYTES],
                          uint8_t out_pk[LOC_E2EE_KEY_BYTES]);

/** 由 32B 私钥派生 32B 公钥 pk = X25519(sk, 9) */
bool loc_e2ee_pub_from_priv(const uint8_t sk[LOC_E2EE_KEY_BYTES],
                            uint8_t out_pk[LOC_E2EE_KEY_BYTES]);

/** 计算 X25519 共享秘密 shared = X25519(sk, peer_pk)，拒绝全零弱点 */
bool loc_e2ee_x25519(const uint8_t sk[LOC_E2EE_KEY_BYTES],
                     const uint8_t peer_pk[LOC_E2EE_KEY_BYTES],
                     uint8_t out_shared[LOC_E2EE_KEY_BYTES]);

/** 派生 256-bit 会话密钥 K_ab = SHA256("cpet-e2ee-v1" || X25519(sk_self, pk_peer)) */
bool loc_e2ee_derive_session_key(const uint8_t sk_self[LOC_E2EE_KEY_BYTES],
                                  const uint8_t pk_peer[LOC_E2EE_KEY_BYTES],
                                  uint8_t out_key[LOC_E2EE_KEY_BYTES]);

/** 计算双方对称 4 位面对面防 MITM 安全确认码（如 "4829"） */
bool loc_e2ee_compute_sas(const uint8_t pk_a[LOC_E2EE_KEY_BYTES],
                          const uint8_t pk_b[LOC_E2EE_KEY_BYTES],
                          char out_sas[LOC_E2EE_SAS_MAX]);

/** 生成 64B ML-KEM-512 随机种子 (d[32] || z[32])，S3 上使用硬件 TRNG */
bool loc_e2ee_pq_gen_seed(uint8_t out_seed[LOC_E2EE_PQ_SEED_BYTES]);

/** 由 64B 种子确定性还原 ML-KEM-512 密钥对 (ek[800], dk[1632]) */
bool loc_e2ee_pq_keygen_from_seed(const uint8_t seed[LOC_E2EE_PQ_SEED_BYTES],
                                  uint8_t out_ek[LOC_E2EE_PQ_EK_BYTES],
                                  uint8_t out_dk[LOC_E2EE_PQ_DK_BYTES]);

/** ML-KEM-512 封装：校验对端 ek[800] 后生成密文 ct[768] 与共享秘密 ss_pq[32] */
bool loc_e2ee_pq_encaps(const uint8_t ek[LOC_E2EE_PQ_EK_BYTES],
                        uint8_t out_ct[LOC_E2EE_PQ_CT_BYTES],
                        uint8_t out_ss[LOC_E2EE_PQ_SS_BYTES]);

/** ML-KEM-512 解封装（隐式拒绝）：由 ct[768] 与 dk[1632] 恢复 ss_pq[32] */
bool loc_e2ee_pq_decaps(const uint8_t ct[LOC_E2EE_PQ_CT_BYTES],
                        const uint8_t dk[LOC_E2EE_PQ_DK_BYTES],
                        uint8_t out_ss[LOC_E2EE_PQ_SS_BYTES]);

/** 派生混合后量子会话密钥：K_ab = SHA256("cpet-pq-v1" || ss_x25519[32] || ss_mlkem512[32]) */
bool loc_e2ee_derive_pq_hybrid_key(const uint8_t ss_x25519[LOC_E2EE_KEY_BYTES],
                                   const uint8_t ss_mlkem[LOC_E2EE_PQ_SS_BYTES],
                                   uint8_t out_key[LOC_E2EE_KEY_BYTES]);

/** 计算混合后量子 4 位 SAS：SHA256("cpet-pqsas-v1" || ss_x25519[32] || ss_mlkem512[32]) 前 2 字节 mod 10000 */
bool loc_e2ee_compute_pq_sas(const uint8_t ss_x25519[LOC_E2EE_KEY_BYTES],
                             const uint8_t ss_mlkem[LOC_E2EE_PQ_SS_BYTES],
                             char out_sas[LOC_E2EE_SAS_MAX]);

/** 计算公钥短指纹（12 位十六进制字符，取 SHA256(pk) 前 6 字节） */
void loc_e2ee_pk_fingerprint(const uint8_t pk[LOC_E2EE_KEY_BYTES],
                             char* out_hex,
                             size_t cap);

/** SHA-256 哈希 */
void loc_e2ee_sha256(const uint8_t* data, size_t len, uint8_t out_hash[32]);

/** 生成随机字节（S3 使用硬件 esp_fill_random） */
void loc_e2ee_random_bytes(uint8_t* out, size_t len);

/** AES-256-GCM 加密（自动生成全新 12B 真随机 nonce） */
bool loc_e2ee_aead_encrypt(const uint8_t key[LOC_E2EE_KEY_BYTES],
                           const char* aad, size_t aad_len,
                           const uint8_t* plaintext, size_t pt_len,
                           uint8_t out_nonce[LOC_E2EE_NONCE_BYTES],
                           uint8_t* out_ct,
                           uint8_t out_tag[LOC_E2EE_TAG_BYTES]);

/** AES-256-GCM 加密（使用调用方指定 12B nonce，供标准向量验证） */
bool loc_e2ee_aead_encrypt_with_nonce(const uint8_t key[LOC_E2EE_KEY_BYTES],
                                      const uint8_t nonce[LOC_E2EE_NONCE_BYTES],
                                      const char* aad, size_t aad_len,
                                      const uint8_t* plaintext, size_t pt_len,
                                      uint8_t* out_ct,
                                      uint8_t out_tag[LOC_E2EE_TAG_BYTES]);

/** AES-256-GCM 解密并常时校验 16B Tag；失败时清零 out_pt 并返回 false */
bool loc_e2ee_aead_decrypt(const uint8_t key[LOC_E2EE_KEY_BYTES],
                           const uint8_t nonce[LOC_E2EE_NONCE_BYTES],
                           const char* aad, size_t aad_len,
                           const uint8_t* ct, size_t ct_len,
                           const uint8_t tag[LOC_E2EE_TAG_BYTES],
                           uint8_t* out_pt);

/** 构造标准 AAD 字符串 "<sender_id>-><peer_id>" */
bool loc_e2ee_format_aad(const char* sender_id, const char* peer_id,
                         char* out_aad, size_t cap, size_t* out_len);

/** 标准 Base64 编码 */
bool loc_e2ee_b64_encode(const uint8_t* in, size_t in_len, char* out, size_t out_cap);

/** 标准 Base64 严格解码 */
bool loc_e2ee_b64_decode(const char* in, size_t in_len,
                         uint8_t* out, size_t out_cap, size_t* out_len);

/** 防编译器优化清零敏感内存 */
void loc_e2ee_zeroize(void* ptr, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* CPET_LOC_E2EE_H */
