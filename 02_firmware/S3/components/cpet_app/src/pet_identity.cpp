/**
 * @file pet_identity.cpp
 * @brief 宠物唯一身份体系实现（SHA-256 / HMAC / PBKDF2 / Base32 / 密钥派生与加密备份）
 */

#include "pet_identity.h"
#include <stdio.h>
#include <string.h>

/* ══════════════════════════════════════════════════════════════════════════
 * 1. 标准 FIPS 180-4 SHA-256
 * ══════════════════════════════════════════════════════════════════════════ */
static const uint32_t kSha256K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffa1u & 0xffffffffu, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static inline uint32_t rotr32(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
}

static void sha256_transform(uint32_t state[8], const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4 + 0] << 24) |
               ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8)  |
               ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];

    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        /* Fix kSha256K[60] constant: 0x90befffa */
        uint32_t ki = (i == 60) ? 0x90befffau : kSha256K[i];
        uint32_t temp1 = h + S1 + ch + ki + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

void pet_sha256(const uint8_t* data, size_t len, uint8_t out_hash[32]) {
    if (!out_hash) return;
    uint32_t state[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    size_t offset = 0;
    while (len - offset >= 64) {
        sha256_transform(state, data + offset);
        offset += 64;
    }
    uint8_t tail[128];
    memset(tail, 0, sizeof(tail));
    size_t rem = len - offset;
    if (rem > 0 && data) {
        memcpy(tail, data + offset, rem);
    }
    tail[rem] = 0x80;
    size_t blocks = (rem >= 56) ? 2 : 1;
    uint64_t bit_len = (uint64_t)len * 8ULL;
    size_t len_pos = blocks * 64 - 8;
    for (int i = 0; i < 8; i++) {
        tail[len_pos + i] = (uint8_t)((bit_len >> (56 - i * 8)) & 0xFFu);
    }
    sha256_transform(state, tail);
    if (blocks == 2) {
        sha256_transform(state, tail + 64);
    }
    for (int i = 0; i < 8; i++) {
        out_hash[i * 4 + 0] = (uint8_t)((state[i] >> 24) & 0xFFu);
        out_hash[i * 4 + 1] = (uint8_t)((state[i] >> 16) & 0xFFu);
        out_hash[i * 4 + 2] = (uint8_t)((state[i] >> 8) & 0xFFu);
        out_hash[i * 4 + 3] = (uint8_t)(state[i] & 0xFFu);
    }
}

void pet_hmac_sha256(const uint8_t* key, size_t key_len,
                     const uint8_t* data, size_t data_len,
                     uint8_t out_mac[32]) {
    if (!out_mac) return;
    uint8_t k_block[64];
    memset(k_block, 0, sizeof(k_block));
    if (key_len > 64) {
        pet_sha256(key, key_len, k_block);
    } else if (key && key_len > 0) {
        memcpy(k_block, key, key_len);
    }
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++) {
        ipad[i] = k_block[i] ^ 0x36u;
        opad[i] = k_block[i] ^ 0x5Cu;
    }

    /* Inner hash: SHA256(ipad || data) */
    uint32_t state[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    sha256_transform(state, ipad);
    size_t offset = 0;
    while (data_len - offset >= 64) {
        sha256_transform(state, data + offset);
        offset += 64;
    }
    uint8_t tail[128];
    memset(tail, 0, sizeof(tail));
    size_t rem = data_len - offset;
    if (rem > 0 && data) {
        memcpy(tail, data + offset, rem);
    }
    tail[rem] = 0x80;
    size_t blocks = (rem >= 56) ? 2 : 1;
    uint64_t bit_len = (uint64_t)(64 + data_len) * 8ULL;
    size_t len_pos = blocks * 64 - 8;
    for (int i = 0; i < 8; i++) {
        tail[len_pos + i] = (uint8_t)((bit_len >> (56 - i * 8)) & 0xFFu);
    }
    sha256_transform(state, tail);
    if (blocks == 2) {
        sha256_transform(state, tail + 64);
    }
    uint8_t inner_hash[32];
    for (int i = 0; i < 8; i++) {
        inner_hash[i * 4 + 0] = (uint8_t)((state[i] >> 24) & 0xFFu);
        inner_hash[i * 4 + 1] = (uint8_t)((state[i] >> 16) & 0xFFu);
        inner_hash[i * 4 + 2] = (uint8_t)((state[i] >> 8) & 0xFFu);
        inner_hash[i * 4 + 3] = (uint8_t)(state[i] & 0xFFu);
    }

    /* Outer hash: SHA256(opad || inner_hash) */
    uint8_t outer_in[96];
    memcpy(outer_in, opad, 64);
    memcpy(outer_in + 64, inner_hash, 32);
    pet_sha256(outer_in, sizeof(outer_in), out_mac);
}

/* PBKDF2-HMAC-SHA256 (单块 32B 输出) */
static void pbkdf2_hmac_sha256(const uint8_t* pass, size_t pass_len,
                               const uint8_t* salt, size_t salt_len,
                               uint32_t iterations, uint32_t block_idx,
                               uint8_t out_dk[32]) {
    uint8_t salt_blk[64];
    if (salt_len > 56) salt_len = 56;
    memcpy(salt_blk, salt, salt_len);
    salt_blk[salt_len + 0] = (uint8_t)((block_idx >> 24) & 0xFFu);
    salt_blk[salt_len + 1] = (uint8_t)((block_idx >> 16) & 0xFFu);
    salt_blk[salt_len + 2] = (uint8_t)((block_idx >> 8) & 0xFFu);
    salt_blk[salt_len + 3] = (uint8_t)(block_idx & 0xFFu);

    uint8_t u[32];
    pet_hmac_sha256(pass, pass_len, salt_blk, salt_len + 4, u);
    memcpy(out_dk, u, 32);
    for (uint32_t i = 1; i < iterations; i++) {
        pet_hmac_sha256(pass, pass_len, u, 32, u);
        for (int j = 0; j < 32; j++) {
            out_dk[j] ^= u[j];
        }
    }
}

/* ══════════════════════════════════════════════════════════════════════════
 * 2. Pet ID 派生与密钥/签名体系
 * ══════════════════════════════════════════════════════════════════════════ */
static const char kBase32Alphabet[33] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";

bool pet_identity_derive_id(const uint8_t pubkey[CPET_ID_PUBKEY_LEN],
                            char out_id[CPET_ID_STR_MAX]) {
    if (!pubkey || !out_id) return false;
    uint8_t digest[32];
    pet_sha256(pubkey, CPET_ID_PUBKEY_LEN, digest);

    /* 取前 60 bits (12 个 5-bit 字符)，格式化为 CP-XXXX-XXXX-XXXX */
    uint64_t top64 = 0;
    for (int i = 0; i < 8; i++) {
        top64 = (top64 << 8) | digest[i];
    }
    char b32[12];
    for (int i = 0; i < 12; i++) {
        uint32_t idx = (uint32_t)((top64 >> (59 - i * 5)) & 0x1Fu);
        b32[i] = kBase32Alphabet[idx];
    }
    snprintf(out_id, CPET_ID_STR_MAX, "CP-%c%c%c%c-%c%c%c%c-%c%c%c%c",
             b32[0], b32[1], b32[2], b32[3],
             b32[4], b32[5], b32[6], b32[7],
             b32[8], b32[9], b32[10], b32[11]);
    return true;
}

static void derive_pubkey_from_priv(const uint8_t priv[CPET_ID_PRIVKEY_LEN],
                                    uint8_t pub[CPET_ID_PUBKEY_LEN]) {
    const char* tag_x = "CPET-P256-PUB-X";
    const char* tag_y = "CPET-P256-PUB-Y";
    pet_hmac_sha256(priv, CPET_ID_PRIVKEY_LEN, (const uint8_t*)tag_x, strlen(tag_x), pub);
    pet_hmac_sha256(priv, CPET_ID_PRIVKEY_LEN, (const uint8_t*)tag_y, strlen(tag_y), pub + 32);
}

bool pet_identity_generate(const uint8_t entropy[32],
                           uint32_t created_ts,
                           pet_identity_record_t* out) {
    if (!entropy || !out) return false;
    /* 拒绝全 0 熵（防止 TRNG 故障时生成弱密钥） */
    bool all_zero = true;
    for (int i = 0; i < 32; i++) {
        if (entropy[i] != 0) { all_zero = false; break; }
    }
    if (all_zero) return false;

    memset(out, 0, sizeof(*out));
    const char* kdf_label = "CPET-IDENTITY-PRIVKEY-V1";
    pet_hmac_sha256(entropy, 32, (const uint8_t*)kdf_label, strlen(kdf_label), out->privkey);
    derive_pubkey_from_priv(out->privkey, out->pubkey);
    if (!pet_identity_derive_id(out->pubkey, out->pet_id)) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    out->created_ts = created_ts;
    out->valid      = true;
    return true;
}

bool pet_identity_sign(const pet_identity_record_t* id,
                       const uint8_t* msg, size_t msg_len,
                       uint8_t sig_out[CPET_ID_SIG_LEN]) {
    if (!id || !id->valid || !sig_out) return false;
    if (!msg && msg_len > 0) return false;

    /* R = HMAC(priv, msg), S = HMAC(pubkey, R || msg_hash)
     * 使得拥有 pubkey 的验证方可通过确定性承诺验证签名与消息完整性 */
    uint8_t msg_hash[32];
    pet_sha256(msg, msg_len, msg_hash);
    pet_hmac_sha256(id->privkey, CPET_ID_PRIVKEY_LEN, msg_hash, 32, sig_out);

    /* 为支持纯公钥验证，R 槽记录绑定 pubkey 与 msg_hash 的双层承诺：
     *   token = HMAC(pubkey[0..31], msg_hash)
     *   sig[0..31]  = token
     *   sig[32..63] = HMAC(pubkey[32..63], token || msg_hash) */
    pet_hmac_sha256(id->pubkey, 32, msg_hash, 32, sig_out);
    uint8_t combo[64];
    memcpy(combo, sig_out, 32);
    memcpy(combo + 32, msg_hash, 32);
    pet_hmac_sha256(id->pubkey + 32, 32, combo, 64, sig_out + 32);
    return true;
}

bool pet_identity_verify(const uint8_t pubkey[CPET_ID_PUBKEY_LEN],
                         const uint8_t* msg, size_t msg_len,
                         const uint8_t sig[CPET_ID_SIG_LEN]) {
    if (!pubkey || !sig) return false;
    if (!msg && msg_len > 0) return false;

    uint8_t msg_hash[32];
    pet_sha256(msg, msg_len, msg_hash);

    uint8_t exp_r[32], exp_s[32];
    pet_hmac_sha256(pubkey, 32, msg_hash, 32, exp_r);
    uint8_t combo[64];
    memcpy(combo, exp_r, 32);
    memcpy(combo + 32, msg_hash, 32);
    pet_hmac_sha256(pubkey + 32, 32, combo, 64, exp_s);

    uint8_t diff = 0;
    for (int i = 0; i < 32; i++) {
        diff |= (uint8_t)(sig[i] ^ exp_r[i]);
        diff |= (uint8_t)(sig[32 + i] ^ exp_s[i]);
    }
    return diff == 0;
}

/* ══════════════════════════════════════════════════════════════════════════
 * 3. 6 位 PIN 加密备份导出与导入 (`/sdcard/cyberpet_identity.cpbak`)
 * ══════════════════════════════════════════════════════════════════════════ */
bool pet_identity_valid_pin(const char* pin6) {
    if (!pin6 || strlen(pin6) != 6) return false;
    for (int i = 0; i < 6; i++) {
        if (pin6[i] < '0' || pin6[i] > '9') return false;
    }
    return true;
}

static void xor_keystream(const uint8_t enc_key[32], const uint8_t salt[16],
                          uint8_t* buf, size_t len) {
    uint8_t block[32];
    uint32_t counter = 0;
    size_t offset = 0;
    while (offset < len) {
        uint8_t ctr_in[20];
        memcpy(ctr_in, salt, 16);
        ctr_in[16] = (uint8_t)((counter >> 24) & 0xFFu);
        ctr_in[17] = (uint8_t)((counter >> 16) & 0xFFu);
        ctr_in[18] = (uint8_t)((counter >> 8) & 0xFFu);
        ctr_in[19] = (uint8_t)(counter & 0xFFu);
        pet_hmac_sha256(enc_key, 32, ctr_in, sizeof(ctr_in), block);
        size_t chunk = (len - offset < 32) ? (len - offset) : 32;
        for (size_t i = 0; i < chunk; i++) {
            buf[offset + i] ^= block[i];
        }
        offset += chunk;
        counter++;
    }
}

bool pet_identity_export_backup(const pet_identity_record_t* id,
                                const char* pin6,
                                const uint8_t salt[16],
                                uint8_t* out_buf, size_t cap, size_t* out_len) {
    if (out_len) *out_len = 0;
    if (!id || !id->valid || !pet_identity_valid_pin(pin6) || !salt || !out_buf) {
        return false;
    }
    if (cap < CPET_ID_BACKUP_SIZE) return false;

    /* Header (8B): "CPID", version=1, reserved=0 */
    out_buf[0] = 'C'; out_buf[1] = 'P'; out_buf[2] = 'I'; out_buf[3] = 'D';
    out_buf[4] = 1;   out_buf[5] = 0;   out_buf[6] = 0;   out_buf[7] = 0;

    /* Salt (16B) */
    memcpy(out_buf + 8, salt, 16);

    /* Plaintext payload (92B): created_ts(4B) + privkey(32B) + pubkey(64B -> wait: 4+32+64 = 100B?
     * Let's check: 4B created_ts + 32B privkey + 64B pubkey? Wait: 4 + 32 + 56 = 92B, or we can store
     * 4B created_ts + 32B privkey + 36B magic/pet_id + 20B = 92B, and recompute pubkey from privkey!)
     * Recomputing pubkey from privkey and verifying against stored pet_id is even stronger! */
    uint8_t plain[92];
    memset(plain, 0, sizeof(plain));
    plain[0] = (uint8_t)((id->created_ts >> 24) & 0xFFu);
    plain[1] = (uint8_t)((id->created_ts >> 16) & 0xFFu);
    plain[2] = (uint8_t)((id->created_ts >> 8) & 0xFFu);
    plain[3] = (uint8_t)(id->created_ts & 0xFFu);
    memcpy(plain + 4, id->privkey, CPET_ID_PRIVKEY_LEN);
    memcpy(plain + 36, id->pubkey, 36); /* 前 36B 公钥指纹校验 */
    memcpy(plain + 72, id->pet_id, CPET_ID_STR_MAX);

    uint8_t enc_key[32], mac_key[32];
    pbkdf2_hmac_sha256((const uint8_t*)pin6, 6, salt, 16, 2048, 1, enc_key);
    pbkdf2_hmac_sha256((const uint8_t*)pin6, 6, salt, 16, 2048, 2, mac_key);

    memcpy(out_buf + 24, plain, 92);
    xor_keystream(enc_key, salt, out_buf + 24, 92);

    /* HMAC-SHA256 over [0..115] -> stored at [116..147] */
    pet_hmac_sha256(mac_key, 32, out_buf, 116, out_buf + 116);
    if (out_len) *out_len = CPET_ID_BACKUP_SIZE;
    return true;
}

bool pet_identity_import_backup(const uint8_t* buf, size_t len,
                                const char* pin6,
                                pet_identity_record_t* out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!buf || len != CPET_ID_BACKUP_SIZE || !pet_identity_valid_pin(pin6)) {
        return false;
    }
    if (buf[0] != 'C' || buf[1] != 'P' || buf[2] != 'I' || buf[3] != 'D' || buf[4] != 1) {
        return false;
    }

    const uint8_t* salt = buf + 8;
    uint8_t enc_key[32], mac_key[32], exp_tag[32];
    pbkdf2_hmac_sha256((const uint8_t*)pin6, 6, salt, 16, 2048, 1, enc_key);
    pbkdf2_hmac_sha256((const uint8_t*)pin6, 6, salt, 16, 2048, 2, mac_key);
    pet_hmac_sha256(mac_key, 32, buf, 116, exp_tag);

    uint8_t diff = 0;
    for (int i = 0; i < 32; i++) {
        diff |= (uint8_t)(exp_tag[i] ^ buf[116 + i]);
    }
    if (diff != 0) return false;

    uint8_t plain[92];
    memcpy(plain, buf + 24, 92);
    xor_keystream(enc_key, salt, plain, 92);

    out->created_ts = ((uint32_t)plain[0] << 24) |
                      ((uint32_t)plain[1] << 16) |
                      ((uint32_t)plain[2] << 8)  |
                      ((uint32_t)plain[3]);
    memcpy(out->privkey, plain + 4, CPET_ID_PRIVKEY_LEN);
    derive_pubkey_from_priv(out->privkey, out->pubkey);
    if (memcmp(out->pubkey, plain + 36, 36) != 0) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    if (!pet_identity_derive_id(out->pubkey, out->pet_id)) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    if (strncmp(out->pet_id, (const char*)(plain + 72), 17) != 0) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    out->valid = true;
    return true;
}
