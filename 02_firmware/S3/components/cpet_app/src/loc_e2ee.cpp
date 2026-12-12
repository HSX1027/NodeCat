/**
 * @file loc_e2ee.cpp
 * @brief 寻伴雷达端到端加密原语实现（S3 mbedTLS 硬件真随机 + 宿主机 RFC7748/SHA256/AES-256-GCM 同构实现）
 */

#include "loc_e2ee.h"
#include "mlkem512.h"

#include <stdio.h>
#include <string.h>

#ifndef CPET_HOST_TEST
extern "C" {
#include "esp_random.h"
#include "mbedtls/ecdh.h"
#include "mbedtls/ecp.h"
#include "mbedtls/gcm.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"
}
#else
#include <chrono>
#include <random>
#endif

namespace {

inline void clamp_x25519_scalar(uint8_t sk[32]) {
    sk[0] &= 248u;
    sk[31] &= 127u;
    sk[31] |= 64u;
}

inline bool is_all_zero_32(const uint8_t buf[32]) {
    uint8_t acc = 0;
    for (size_t i = 0; i < 32; i++) {
        acc |= buf[i];
    }
    return acc == 0;
}

inline int ct_memcmp_16(const uint8_t a[16], const uint8_t b[16]) {
    uint8_t diff = 0;
    for (size_t i = 0; i < 16; i++) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return diff;
}

#ifndef CPET_HOST_TEST

int s3_mbedtls_rng(void* ctx, unsigned char* out, size_t len) {
    (void)ctx;
    if (out && len > 0) {
        esp_fill_random(out, len);
    }
    return 0;
}

bool x25519_raw(const uint8_t scalar_in[32], const uint8_t point_in[32], uint8_t out_32[32]) {
    uint8_t sk[32];
    memcpy(sk, scalar_in, 32);
    clamp_x25519_scalar(sk);

    mbedtls_ecp_group grp;
    mbedtls_mpi d;
    mbedtls_mpi z;
    mbedtls_ecp_point Qp;

    mbedtls_ecp_group_init(&grp);
    mbedtls_mpi_init(&d);
    mbedtls_mpi_init(&z);
    mbedtls_ecp_point_init(&Qp);

    bool ok = false;
    int rc = mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_CURVE25519);
    if (rc == 0) rc = mbedtls_mpi_read_binary_le(&d, sk, 32);
    if (rc == 0) rc = mbedtls_ecp_point_read_binary(&grp, &Qp, point_in, 32);
    if (rc == 0) rc = mbedtls_ecdh_compute_shared(&grp, &z, &Qp, &d, s3_mbedtls_rng, nullptr);
    if (rc == 0) rc = mbedtls_mpi_write_binary_le(&z, out_32, 32);
    if (rc == 0 && !is_all_zero_32(out_32)) {
        ok = true;
    } else {
        loc_e2ee_zeroize(out_32, 32);
    }

    loc_e2ee_zeroize(sk, sizeof(sk));
    mbedtls_ecp_point_free(&Qp);
    mbedtls_mpi_free(&z);
    mbedtls_mpi_free(&d);
    mbedtls_ecp_group_free(&grp);
    return ok;
}

#else /* CPET_HOST_TEST: 宿主机自包含 RFC 7748 + FIPS 180-4 SHA-256 + NIST AES-256-GCM */

/* ── 1. RFC 7748 X25519 (16-limb GF(2^255 - 19)) ── */
typedef int64_t gf[16];

inline void gf_set(gf o, int64_t v) {
    o[0] = v;
    for (int i = 1; i < 16; i++) o[i] = 0;
}

inline void gf_car(gf o) {
    for (int i = 0; i < 16; i++) {
        o[i] += (1LL << 16);
        int64_t c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c << 16;
    }
}

inline void gf_sel(gf p, gf q, int b) {
    int64_t c = ~(int64_t)(b - 1);
    for (int i = 0; i < 16; i++) {
        int64_t t = c & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

inline void gf_unpack(gf o, const uint8_t* n) {
    for (int i = 0; i < 16; i++) {
        o[i] = (int64_t)n[2 * i] + ((int64_t)n[2 * i + 1] << 8);
    }
    o[15] &= 0x7fff;
}

inline void gf_pack(uint8_t* o, const gf n) {
    gf m, t;
    for (int i = 0; i < 16; i++) t[i] = n[i];
    gf_car(t);
    gf_car(t);
    gf_car(t);
    for (int j = 0; j < 2; j++) {
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; i++) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        int b = (int)((m[15] >> 16) & 1);
        m[14] &= 0xffff;
        gf_sel(t, m, 1 - b);
    }
    for (int i = 0; i < 16; i++) {
        o[2 * i] = (uint8_t)(t[i] & 0xff);
        o[2 * i + 1] = (uint8_t)(t[i] >> 8);
    }
}

inline void gf_add(gf o, const gf a, const gf b) {
    for (int i = 0; i < 16; i++) o[i] = a[i] + b[i];
}

inline void gf_sub(gf o, const gf a, const gf b) {
    for (int i = 0; i < 16; i++) o[i] = a[i] - b[i];
}

void gf_mul(gf o, const gf a, const gf b) {
    int64_t t[31] = {0};
    for (int i = 0; i < 16; i++) {
        for (int j = 0; j < 16; j++) {
            t[i + j] += a[i] * b[j];
        }
    }
    for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; i++) o[i] = t[i];
    gf_car(o);
    gf_car(o);
}

inline void gf_sq(gf o, const gf a) {
    gf_mul(o, a, a);
}

void gf_inv(gf o, const gf i) {
    gf c;
    for (int a = 0; a < 16; a++) c[a] = i[a];
    for (int a = 253; a >= 0; a--) {
        gf_sq(c, c);
        if (a != 2 && a != 4) gf_mul(c, c, i);
    }
    for (int a = 0; a < 16; a++) o[a] = c[a];
}

bool x25519_raw(const uint8_t scalar_in[32], const uint8_t point_in[32], uint8_t out_32[32]) {
    uint8_t z[32];
    memcpy(z, scalar_in, 32);
    clamp_x25519_scalar(z);

    gf x;
    gf_unpack(x, point_in);

    static const gf kA24 = {0xdb41, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    /* Clean explicit ladder implementation with named variables */
    gf x2, z2, x3, z3, A, AA, B, BB, E, C, D, DA, CB;
    gf_set(x2, 1);
    gf_set(z2, 0);
    for (int i = 0; i < 16; i++) x3[i] = x[i];
    gf_set(z3, 1);

    int swap = 0;
    for (int t = 254; t >= 0; t--) {
        int kt = (z[t >> 3] >> (t & 7)) & 1;
        swap ^= kt;
        gf_sel(x2, x3, swap);
        gf_sel(z2, z3, swap);
        swap = kt;

        gf_add(A, x2, z2);
        gf_sq(AA, A);
        gf_sub(B, x2, z2);
        gf_sq(BB, B);
        gf_sub(E, AA, BB);
        gf_add(C, x3, z3);
        gf_sub(D, x3, z3);
        gf_mul(DA, D, A);
        gf_mul(CB, C, B);

        gf_add(x3, DA, CB);
        gf_sq(x3, x3);

        gf_sub(z3, DA, CB);
        gf_sq(z3, z3);
        gf_mul(z3, z3, x);

        gf_mul(x2, AA, BB);

        gf_mul(z2, E, kA24);
        gf_add(z2, z2, AA);
        gf_mul(z2, E, z2);
    }
    gf_sel(x2, x3, swap);
    gf_sel(z2, z3, swap);

    gf inv_z2, res;
    gf_inv(inv_z2, z2);
    gf_mul(res, x2, inv_z2);
    gf_pack(out_32, res);

    loc_e2ee_zeroize(z, sizeof(z));
    if (is_all_zero_32(out_32)) {
        return false;
    }
    return true;
}

/* ── 2. FIPS 180-4 SHA-256 ── */
struct HostSha256 {
    uint32_t state[8];
    uint64_t count;
    uint8_t  buf[64];
};

inline uint32_t rotr32(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }

void sha256_transform(uint32_t state[8], const uint8_t block[64]) {
    static const uint32_t kK[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
    };
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) | (uint32_t)block[i * 4 + 3];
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
        uint32_t temp1 = h + S1 + ch + kK[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;
        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

void host_sha256_init(HostSha256* ctx) {
    ctx->state[0] = 0x6a09e667u; ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u; ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu; ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu; ctx->state[7] = 0x5be0cd19u;
    ctx->count = 0;
}

void host_sha256_update(HostSha256* ctx, const uint8_t* data, size_t len) {
    size_t idx = (size_t)(ctx->count & 63u);
    ctx->count += len;
    size_t i = 0;
    if (idx > 0 && idx + len >= 64) {
        memcpy(ctx->buf + idx, data, 64 - idx);
        sha256_transform(ctx->state, ctx->buf);
        i = 64 - idx;
        idx = 0;
    }
    while (i + 64 <= len) {
        sha256_transform(ctx->state, data + i);
        i += 64;
    }
    if (i < len) {
        memcpy(ctx->buf + idx, data + i, len - i);
    }
}

void host_sha256_finish(HostSha256* ctx, uint8_t out[32]) {
    uint64_t total_bits = ctx->count * 8ULL;
    uint8_t pad = 0x80;
    host_sha256_update(ctx, &pad, 1);
    uint8_t zero = 0x00;
    while ((ctx->count & 63u) != 56u) {
        host_sha256_update(ctx, &zero, 1);
    }
    uint8_t len_be[8];
    for (int i = 0; i < 8; i++) {
        len_be[i] = (uint8_t)((total_bits >> ((7 - i) * 8)) & 0xffu);
    }
    host_sha256_update(ctx, len_be, 8);
    for (int i = 0; i < 8; i++) {
        out[i * 4]     = (uint8_t)((ctx->state[i] >> 24) & 0xffu);
        out[i * 4 + 1] = (uint8_t)((ctx->state[i] >> 16) & 0xffu);
        out[i * 4 + 2] = (uint8_t)((ctx->state[i] >> 8) & 0xffu);
        out[i * 4 + 3] = (uint8_t)(ctx->state[i] & 0xffu);
    }
}

/* ── 3. FIPS 197 AES-256 + NIST SP 800-38D GCM ── */
static const uint8_t kAesSbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

inline uint8_t xtime(uint8_t x) {
    return (uint8_t)((x << 1) ^ ((x & 0x80u) ? 0x1bu : 0x00u));
}

void aes256_expand_key(const uint8_t key[32], uint8_t rk[240]) {
    static const uint8_t kRcon[8] = {0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80};
    memcpy(rk, key, 32);
    size_t bytes = 32;
    size_t rcon_idx = 0;
    while (bytes < 240) {
        uint8_t tmp[4];
        memcpy(tmp, rk + bytes - 4, 4);
        if ((bytes % 32) == 0) {
            uint8_t t = tmp[0];
            tmp[0] = kAesSbox[tmp[1]] ^ kRcon[rcon_idx++];
            tmp[1] = kAesSbox[tmp[2]];
            tmp[2] = kAesSbox[tmp[3]];
            tmp[3] = kAesSbox[t];
        } else if ((bytes % 32) == 16) {
            for (int j = 0; j < 4; j++) tmp[j] = kAesSbox[tmp[j]];
        }
        for (int j = 0; j < 4; j++) {
            rk[bytes + j] = rk[bytes - 32 + j] ^ tmp[j];
        }
        bytes += 4;
    }
}

void aes256_encrypt_block(const uint8_t rk[240], const uint8_t in[16], uint8_t out[16]) {
    uint8_t s[16];
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ rk[i];
    for (int rnd = 1; rnd <= 14; rnd++) {
        for (int i = 0; i < 16; i++) s[i] = kAesSbox[s[i]];
        uint8_t t;
        t = s[1]; s[1] = s[5]; s[5] = s[9]; s[9] = s[13]; s[13] = t;
        t = s[2]; s[2] = s[10]; s[10] = t;
        t = s[6]; s[6] = s[14]; s[14] = t;
        t = s[15]; s[15] = s[11]; s[11] = s[7]; s[7] = s[3]; s[3] = t;
        if (rnd < 14) {
            for (int c = 0; c < 4; c++) {
                int i = c * 4;
                uint8_t a0 = s[i], a1 = s[i + 1], a2 = s[i + 2], a3 = s[i + 3];
                uint8_t xr = a0 ^ a1 ^ a2 ^ a3;
                s[i]     = a0 ^ xr ^ xtime(a0 ^ a1);
                s[i + 1] = a1 ^ xr ^ xtime(a1 ^ a2);
                s[i + 2] = a2 ^ xr ^ xtime(a2 ^ a3);
                s[i + 3] = a3 ^ xr ^ xtime(a3 ^ a0);
            }
        }
        const uint8_t* r = rk + rnd * 16;
        for (int i = 0; i < 16; i++) s[i] ^= r[i];
    }
    memcpy(out, s, 16);
}

void gf128_mul(uint8_t out[16], const uint8_t x[16], const uint8_t y[16]) {
    uint8_t z[16] = {0};
    uint8_t v[16];
    memcpy(v, y, 16);
    for (int i = 0; i < 128; i++) {
        if ((x[i >> 3] >> (7 - (i & 7))) & 1u) {
            for (int j = 0; j < 16; j++) z[j] ^= v[j];
        }
        uint8_t lsb = v[15] & 1u;
        for (int j = 15; j > 0; j--) {
            v[j] = (uint8_t)((v[j] >> 1) | ((v[j - 1] & 1u) << 7));
        }
        v[0] >>= 1;
        if (lsb) v[0] ^= 0xe1u;
    }
    memcpy(out, z, 16);
}

void ghash_update(const uint8_t h[16], uint8_t tag[16], const uint8_t* data, size_t len) {
    size_t pos = 0;
    while (pos < len) {
        uint8_t blk[16] = {0};
        size_t chunk = (len - pos < 16) ? (len - pos) : 16;
        memcpy(blk, data + pos, chunk);
        for (int i = 0; i < 16; i++) tag[i] ^= blk[i];
        gf128_mul(tag, tag, h);
        pos += chunk;
    }
}

void inc32(uint8_t ctr[16]) {
    for (int i = 15; i >= 12; i--) {
        if (++ctr[i] != 0) break;
    }
}

void gcm_gctr(const uint8_t rk[240], const uint8_t icb[16],
              const uint8_t* in, size_t len, uint8_t* out) {
    if (len == 0) return;
    uint8_t cb[16];
    memcpy(cb, icb, 16);
    size_t pos = 0;
    while (pos < len) {
        uint8_t ks[16];
        aes256_encrypt_block(rk, cb, ks);
        size_t chunk = (len - pos < 16) ? (len - pos) : 16;
        for (size_t i = 0; i < chunk; i++) {
            out[pos + i] = in[pos + i] ^ ks[i];
        }
        inc32(cb);
        pos += chunk;
    }
}

void gcm_compute_tag(const uint8_t rk[240], const uint8_t h[16],
                     const uint8_t j0[16],
                     const uint8_t* aad, size_t aad_len,
                     const uint8_t* ct, size_t ct_len,
                     uint8_t out_tag[16]) {
    uint8_t s[16] = {0};
    if (aad && aad_len > 0) ghash_update(h, s, aad, aad_len);
    if (ct && ct_len > 0) ghash_update(h, s, ct, ct_len);

    uint8_t len_blk[16] = {0};
    uint64_t aad_bits = (uint64_t)aad_len * 8ULL;
    uint64_t ct_bits = (uint64_t)ct_len * 8ULL;
    for (int i = 0; i < 8; i++) {
        len_blk[i]     = (uint8_t)((aad_bits >> ((7 - i) * 8)) & 0xffu);
        len_blk[8 + i] = (uint8_t)((ct_bits  >> ((7 - i) * 8)) & 0xffu);
    }
    ghash_update(h, s, len_blk, 16);

    uint8_t ej0[16];
    aes256_encrypt_block(rk, j0, ej0);
    for (int i = 0; i < 16; i++) out_tag[i] = s[i] ^ ej0[i];
}

#endif /* CPET_HOST_TEST */

} /* namespace */

extern "C" void loc_e2ee_zeroize(void* ptr, size_t len) {
    if (!ptr || len == 0) return;
#ifndef CPET_HOST_TEST
    mbedtls_platform_zeroize(ptr, len);
#else
    volatile uint8_t* p = (volatile uint8_t*)ptr;
    while (len--) {
        *p++ = 0;
    }
#endif
}

extern "C" void loc_e2ee_random_bytes(uint8_t* out, size_t len) {
    if (!out || len == 0) return;
#ifndef CPET_HOST_TEST
    esp_fill_random(out, len);
#else
    static uint64_t s_counter = 0;
    std::random_device rd;
    uint64_t seed_buf[4] = {
        ((uint64_t)rd() << 32) ^ (uint64_t)rd(),
        (uint64_t)std::chrono::steady_clock::now().time_since_epoch().count(),
        ++s_counter,
        ((uint64_t)rd() << 32) ^ (uint64_t)rd(),
    };
    uint8_t digest[32];
    size_t pos = 0;
    while (pos < len) {
        seed_buf[2] = ++s_counter;
        loc_e2ee_sha256((const uint8_t*)seed_buf, sizeof(seed_buf), digest);
        size_t chunk = (len - pos < 32) ? (len - pos) : 32;
        memcpy(out + pos, digest, chunk);
        pos += chunk;
    }
    loc_e2ee_zeroize(digest, sizeof(digest));
#endif
}

extern "C" void loc_e2ee_sha256(const uint8_t* data, size_t len, uint8_t out_hash[32]) {
    if (!out_hash) return;
    static const uint8_t kEmpty = 0;
    const uint8_t* src = (data && len > 0) ? data : &kEmpty;
#ifndef CPET_HOST_TEST
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);
    if (len > 0) {
        mbedtls_sha256_update(&ctx, src, len);
    }
    mbedtls_sha256_finish(&ctx, out_hash);
    mbedtls_sha256_free(&ctx);
#else
    HostSha256 ctx;
    host_sha256_init(&ctx);
    if (len > 0) {
        host_sha256_update(&ctx, src, len);
    }
    host_sha256_finish(&ctx, out_hash);
#endif
}

extern "C" bool loc_e2ee_gen_keypair(uint8_t out_sk[LOC_E2EE_KEY_BYTES],
                                     uint8_t out_pk[LOC_E2EE_KEY_BYTES]) {
    if (!out_sk || !out_pk) return false;
    for (int attempt = 0; attempt < 8; attempt++) {
        loc_e2ee_random_bytes(out_sk, LOC_E2EE_KEY_BYTES);
        clamp_x25519_scalar(out_sk);
        if (loc_e2ee_pub_from_priv(out_sk, out_pk)) {
            return true;
        }
    }
    loc_e2ee_zeroize(out_sk, LOC_E2EE_KEY_BYTES);
    loc_e2ee_zeroize(out_pk, LOC_E2EE_KEY_BYTES);
    return false;
}

extern "C" bool loc_e2ee_pub_from_priv(const uint8_t sk[LOC_E2EE_KEY_BYTES],
                                       uint8_t out_pk[LOC_E2EE_KEY_BYTES]) {
    if (!sk || !out_pk) return false;
    static const uint8_t kBasepoint[32] = {9};
    return x25519_raw(sk, kBasepoint, out_pk);
}

extern "C" bool loc_e2ee_x25519(const uint8_t sk[LOC_E2EE_KEY_BYTES],
                                 const uint8_t peer_pk[LOC_E2EE_KEY_BYTES],
                                 uint8_t out_shared[LOC_E2EE_KEY_BYTES]) {
    if (!sk || !peer_pk || !out_shared) return false;
    return x25519_raw(sk, peer_pk, out_shared);
}

extern "C" bool loc_e2ee_derive_session_key(const uint8_t sk_self[LOC_E2EE_KEY_BYTES],
                                            const uint8_t pk_peer[LOC_E2EE_KEY_BYTES],
                                            uint8_t out_key[LOC_E2EE_KEY_BYTES]) {
    if (!sk_self || !pk_peer || !out_key) return false;
    uint8_t shared[32];
    if (!loc_e2ee_x25519(sk_self, pk_peer, shared)) {
        loc_e2ee_zeroize(out_key, LOC_E2EE_KEY_BYTES);
        return false;
    }

    static const char kKdfLabel[] = "cpet-e2ee-v1";
    uint8_t buf[sizeof(kKdfLabel) - 1 + 32];
    memcpy(buf, kKdfLabel, sizeof(kKdfLabel) - 1);
    memcpy(buf + sizeof(kKdfLabel) - 1, shared, 32);

    loc_e2ee_sha256(buf, sizeof(buf), out_key);
    loc_e2ee_zeroize(shared, sizeof(shared));
    loc_e2ee_zeroize(buf, sizeof(buf));
    return true;
}

extern "C" bool loc_e2ee_compute_sas(const uint8_t pk_a[LOC_E2EE_KEY_BYTES],
                                     const uint8_t pk_b[LOC_E2EE_KEY_BYTES],
                                     char out_sas[LOC_E2EE_SAS_MAX]) {
    if (!pk_a || !pk_b || !out_sas) return false;
    out_sas[0] = '\0';

    const uint8_t* lo = pk_a;
    const uint8_t* hi = pk_b;
    if (memcmp(pk_a, pk_b, LOC_E2EE_KEY_BYTES) > 0) {
        lo = pk_b;
        hi = pk_a;
    }

    static const char kSasLabel[] = "cpet-sas-v1";
    uint8_t buf[sizeof(kSasLabel) - 1 + 64];
    memcpy(buf, kSasLabel, sizeof(kSasLabel) - 1);
    memcpy(buf + sizeof(kSasLabel) - 1, lo, 32);
    memcpy(buf + sizeof(kSasLabel) - 1 + 32, hi, 32);

    uint8_t digest[32];
    loc_e2ee_sha256(buf, sizeof(buf), digest);
    uint16_t val = (uint16_t)(((uint16_t)digest[0] << 8) | (uint16_t)digest[1]);
    snprintf(out_sas, LOC_E2EE_SAS_MAX, "%04u", (unsigned)(val % 10000u));
    return true;
}

extern "C" bool loc_e2ee_pq_gen_seed(uint8_t out_seed[LOC_E2EE_PQ_SEED_BYTES]) {
    if (!out_seed) return false;
    loc_e2ee_random_bytes(out_seed, LOC_E2EE_PQ_SEED_BYTES);
    return true;
}

extern "C" bool loc_e2ee_pq_keygen_from_seed(const uint8_t seed[LOC_E2EE_PQ_SEED_BYTES],
                                             uint8_t out_ek[LOC_E2EE_PQ_EK_BYTES],
                                             uint8_t out_dk[LOC_E2EE_PQ_DK_BYTES]) {
    if (!seed || !out_ek || !out_dk) return false;
    if (mlkem512_keygen_derand(out_ek, out_dk, seed, seed + 32) != MLKEM512_OK) {
        loc_e2ee_zeroize(out_ek, LOC_E2EE_PQ_EK_BYTES);
        loc_e2ee_zeroize(out_dk, LOC_E2EE_PQ_DK_BYTES);
        return false;
    }
    return true;
}

extern "C" bool loc_e2ee_pq_encaps(const uint8_t ek[LOC_E2EE_PQ_EK_BYTES],
                                   uint8_t out_ct[LOC_E2EE_PQ_CT_BYTES],
                                   uint8_t out_ss[LOC_E2EE_PQ_SS_BYTES]) {
    if (!ek || !out_ct || !out_ss) return false;
    uint8_t rand32[MLKEM512_SYMBYTES];
    loc_e2ee_random_bytes(rand32, sizeof(rand32));
    int rc = mlkem512_encaps(out_ct, out_ss, ek, rand32);
    loc_e2ee_zeroize(rand32, sizeof(rand32));
    if (rc != MLKEM512_OK) {
        loc_e2ee_zeroize(out_ct, LOC_E2EE_PQ_CT_BYTES);
        loc_e2ee_zeroize(out_ss, LOC_E2EE_PQ_SS_BYTES);
        return false;
    }
    return true;
}

extern "C" bool loc_e2ee_pq_decaps(const uint8_t ct[LOC_E2EE_PQ_CT_BYTES],
                                   const uint8_t dk[LOC_E2EE_PQ_DK_BYTES],
                                   uint8_t out_ss[LOC_E2EE_PQ_SS_BYTES]) {
    if (!ct || !dk || !out_ss) return false;
    if (mlkem512_decaps(out_ss, ct, dk) != MLKEM512_OK) {
        loc_e2ee_zeroize(out_ss, LOC_E2EE_PQ_SS_BYTES);
        return false;
    }
    return true;
}

extern "C" bool loc_e2ee_derive_pq_hybrid_key(const uint8_t ss_x25519[LOC_E2EE_KEY_BYTES],
                                              const uint8_t ss_mlkem[LOC_E2EE_PQ_SS_BYTES],
                                              uint8_t out_key[LOC_E2EE_KEY_BYTES]) {
    if (!ss_x25519 || !ss_mlkem || !out_key) return false;
    if (is_all_zero_32(ss_x25519)) {
        loc_e2ee_zeroize(out_key, LOC_E2EE_KEY_BYTES);
        return false;
    }
    static const char kPqKdfLabel[] = "cpet-pq-v1";
    uint8_t buf[sizeof(kPqKdfLabel) - 1 + LOC_E2EE_KEY_BYTES + LOC_E2EE_PQ_SS_BYTES];
    memcpy(buf, kPqKdfLabel, sizeof(kPqKdfLabel) - 1);
    memcpy(buf + sizeof(kPqKdfLabel) - 1, ss_x25519, LOC_E2EE_KEY_BYTES);
    memcpy(buf + sizeof(kPqKdfLabel) - 1 + LOC_E2EE_KEY_BYTES, ss_mlkem, LOC_E2EE_PQ_SS_BYTES);

    loc_e2ee_sha256(buf, sizeof(buf), out_key);
    loc_e2ee_zeroize(buf, sizeof(buf));
    return true;
}

extern "C" bool loc_e2ee_compute_pq_sas(const uint8_t ss_x25519[LOC_E2EE_KEY_BYTES],
                                        const uint8_t ss_mlkem[LOC_E2EE_PQ_SS_BYTES],
                                        char out_sas[LOC_E2EE_SAS_MAX]) {
    if (!ss_x25519 || !ss_mlkem || !out_sas) return false;
    out_sas[0] = '\0';
    if (is_all_zero_32(ss_x25519)) return false;

    static const char kPqSasLabel[] = "cpet-pqsas-v1";
    uint8_t buf[sizeof(kPqSasLabel) - 1 + LOC_E2EE_KEY_BYTES + LOC_E2EE_PQ_SS_BYTES];
    memcpy(buf, kPqSasLabel, sizeof(kPqSasLabel) - 1);
    memcpy(buf + sizeof(kPqSasLabel) - 1, ss_x25519, LOC_E2EE_KEY_BYTES);
    memcpy(buf + sizeof(kPqSasLabel) - 1 + LOC_E2EE_KEY_BYTES, ss_mlkem, LOC_E2EE_PQ_SS_BYTES);

    uint8_t digest[32];
    loc_e2ee_sha256(buf, sizeof(buf), digest);
    uint16_t val = (uint16_t)(((uint16_t)digest[0] << 8) | (uint16_t)digest[1]);
    snprintf(out_sas, LOC_E2EE_SAS_MAX, "%04u", (unsigned)(val % 10000u));
    loc_e2ee_zeroize(buf, sizeof(buf));
    loc_e2ee_zeroize(digest, sizeof(digest));
    return true;
}

extern "C" void loc_e2ee_pk_fingerprint(const uint8_t pk[LOC_E2EE_KEY_BYTES],
                                        char* out_hex,
                                        size_t cap) {
    if (!out_hex || cap == 0) return;
    out_hex[0] = '\0';
    if (!pk || cap < 3) return;
    uint8_t digest[32];
    loc_e2ee_sha256(pk, LOC_E2EE_KEY_BYTES, digest);
    static const char kHex[] = "0123456789abcdef";
    size_t max_bytes = (cap - 1) / 2;
    if (max_bytes > 6) max_bytes = 6; /* 默认 12 位短指纹 */
    for (size_t i = 0; i < max_bytes; i++) {
        out_hex[i * 2]     = kHex[(digest[i] >> 4) & 0x0Fu];
        out_hex[i * 2 + 1] = kHex[digest[i] & 0x0Fu];
    }
    out_hex[max_bytes * 2] = '\0';
}

extern "C" bool loc_e2ee_aead_encrypt_with_nonce(const uint8_t key[LOC_E2EE_KEY_BYTES],
                                                 const uint8_t nonce[LOC_E2EE_NONCE_BYTES],
                                                 const char* aad, size_t aad_len,
                                                 const uint8_t* plaintext, size_t pt_len,
                                                 uint8_t* out_ct,
                                                 uint8_t out_tag[LOC_E2EE_TAG_BYTES]) {
    if (!key || !nonce || !out_tag) return false;
    if (pt_len > 0 && (!plaintext || !out_ct)) return false;

    static const uint8_t kEmpty = 0;
    const uint8_t* aad_ptr = (aad && aad_len > 0) ? (const uint8_t*)aad : &kEmpty;
    const uint8_t* pt_ptr  = (plaintext && pt_len > 0) ? plaintext : &kEmpty;
    uint8_t dummy_out = 0;
    uint8_t* ct_ptr = (out_ct && pt_len > 0) ? out_ct : &dummy_out;

#ifndef CPET_HOST_TEST
    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256);
    if (rc == 0) {
        rc = mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT, pt_len,
                                       nonce, LOC_E2EE_NONCE_BYTES,
                                       aad_ptr, aad_len,
                                       pt_ptr, ct_ptr,
                                       LOC_E2EE_TAG_BYTES, out_tag);
    }
    mbedtls_gcm_free(&gcm);
    return rc == 0;
#else
    uint8_t rk[240];
    aes256_expand_key(key, rk);
    uint8_t zero_blk[16] = {0};
    uint8_t h[16];
    aes256_encrypt_block(rk, zero_blk, h);

    uint8_t j0[16] = {0};
    memcpy(j0, nonce, 12);
    j0[15] = 1;

    uint8_t icb[16];
    memcpy(icb, j0, 16);
    inc32(icb);

    gcm_gctr(rk, icb, pt_ptr, pt_len, ct_ptr);
    gcm_compute_tag(rk, h, j0, aad_ptr, aad_len, ct_ptr, pt_len, out_tag);

    loc_e2ee_zeroize(rk, sizeof(rk));
    loc_e2ee_zeroize(h, sizeof(h));
    return true;
#endif
}

extern "C" bool loc_e2ee_aead_encrypt(const uint8_t key[LOC_E2EE_KEY_BYTES],
                                      const char* aad, size_t aad_len,
                                      const uint8_t* plaintext, size_t pt_len,
                                      uint8_t out_nonce[LOC_E2EE_NONCE_BYTES],
                                      uint8_t* out_ct,
                                      uint8_t out_tag[LOC_E2EE_TAG_BYTES]) {
    if (!out_nonce) return false;
    loc_e2ee_random_bytes(out_nonce, LOC_E2EE_NONCE_BYTES);
    return loc_e2ee_aead_encrypt_with_nonce(key, out_nonce, aad, aad_len,
                                            plaintext, pt_len, out_ct, out_tag);
}

extern "C" bool loc_e2ee_aead_decrypt(const uint8_t key[LOC_E2EE_KEY_BYTES],
                                      const uint8_t nonce[LOC_E2EE_NONCE_BYTES],
                                      const char* aad, size_t aad_len,
                                      const uint8_t* ct, size_t ct_len,
                                      const uint8_t tag[LOC_E2EE_TAG_BYTES],
                                      uint8_t* out_pt) {
    if (!key || !nonce || !tag) return false;
    if (ct_len > 0 && (!ct || !out_pt)) return false;

    static const uint8_t kEmpty = 0;
    const uint8_t* aad_ptr = (aad && aad_len > 0) ? (const uint8_t*)aad : &kEmpty;
    const uint8_t* ct_ptr  = (ct && ct_len > 0) ? ct : &kEmpty;
    uint8_t dummy_out = 0;
    uint8_t* pt_ptr = (out_pt && ct_len > 0) ? out_pt : &dummy_out;

#ifndef CPET_HOST_TEST
    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256);
    if (rc == 0) {
        rc = mbedtls_gcm_auth_decrypt(&gcm, ct_len,
                                      nonce, LOC_E2EE_NONCE_BYTES,
                                      aad_ptr, aad_len,
                                      tag, LOC_E2EE_TAG_BYTES,
                                      ct_ptr, pt_ptr);
    }
    mbedtls_gcm_free(&gcm);
    if (rc != 0) {
        if (out_pt && ct_len > 0) loc_e2ee_zeroize(out_pt, ct_len);
        return false;
    }
    return true;
#else
    uint8_t rk[240];
    aes256_expand_key(key, rk);
    uint8_t zero_blk[16] = {0};
    uint8_t h[16];
    aes256_encrypt_block(rk, zero_blk, h);

    uint8_t j0[16] = {0};
    memcpy(j0, nonce, 12);
    j0[15] = 1;

    uint8_t expected_tag[16];
    gcm_compute_tag(rk, h, j0, aad_ptr, aad_len, ct_ptr, ct_len, expected_tag);

    if (ct_memcmp_16(expected_tag, tag) != 0) {
        if (out_pt && ct_len > 0) loc_e2ee_zeroize(out_pt, ct_len);
        loc_e2ee_zeroize(rk, sizeof(rk));
        loc_e2ee_zeroize(h, sizeof(h));
        return false;
    }

    uint8_t icb[16];
    memcpy(icb, j0, 16);
    inc32(icb);
    gcm_gctr(rk, icb, ct_ptr, ct_len, pt_ptr);

    loc_e2ee_zeroize(rk, sizeof(rk));
    loc_e2ee_zeroize(h, sizeof(h));
    return true;
#endif
}

extern "C" bool loc_e2ee_format_aad(const char* sender_id, const char* peer_id,
                                    char* out_aad, size_t cap, size_t* out_len) {
    if (!sender_id || !sender_id[0] || !peer_id || !peer_id[0] || !out_aad || cap < 5) {
        return false;
    }
    int n = snprintf(out_aad, cap, "%s->%s", sender_id, peer_id);
    if (n <= 0 || (size_t)n >= cap) {
        out_aad[0] = '\0';
        return false;
    }
    if (out_len) *out_len = (size_t)n;
    return true;
}

extern "C" bool loc_e2ee_b64_encode(const uint8_t* in, size_t in_len, char* out, size_t out_cap) {
    if (!out || out_cap == 0) return false;
    if (in_len > 0 && !in) return false;

    size_t req = ((in_len + 2u) / 3u) * 4u + 1u;
    if (out_cap < req) {
        out[0] = '\0';
        return false;
    }

    static const char kB64[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t i = 0, o = 0;
    while (i + 3u <= in_len) {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8) | (uint32_t)in[i + 2];
        out[o++] = kB64[(v >> 18) & 0x3Fu];
        out[o++] = kB64[(v >> 12) & 0x3Fu];
        out[o++] = kB64[(v >> 6) & 0x3Fu];
        out[o++] = kB64[v & 0x3Fu];
        i += 3u;
    }
    size_t rem = in_len - i;
    if (rem == 1u) {
        uint32_t v = (uint32_t)in[i] << 16;
        out[o++] = kB64[(v >> 18) & 0x3Fu];
        out[o++] = kB64[(v >> 12) & 0x3Fu];
        out[o++] = '=';
        out[o++] = '=';
    } else if (rem == 2u) {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8);
        out[o++] = kB64[(v >> 18) & 0x3Fu];
        out[o++] = kB64[(v >> 12) & 0x3Fu];
        out[o++] = kB64[(v >> 6) & 0x3Fu];
        out[o++] = '=';
    }
    out[o] = '\0';
    return true;
}

extern "C" bool loc_e2ee_b64_decode(const char* in, size_t in_len,
                                    uint8_t* out, size_t out_cap, size_t* out_len) {
    if (!in || !out || !out_len) return false;
    *out_len = 0;
    if (in_len == 0) return true;
    if ((in_len % 4u) != 0) return false;

    auto dec_char = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };

    size_t pad = 0;
    if (in[in_len - 1] == '=') pad++;
    if (in[in_len - 2] == '=') pad++;

    size_t exact_len = (in_len / 4u) * 3u - pad;
    if (out_cap < exact_len) return false;

    size_t o = 0;
    for (size_t i = 0; i < in_len; i += 4u) {
        bool is_last = (i + 4u == in_len);
        int v0 = dec_char(in[i]);
        int v1 = dec_char(in[i + 1]);
        if (v0 < 0 || v1 < 0) return false;

        int v2 = 0, v3 = 0;
        if (in[i + 2] == '=') {
            if (!is_last || in[i + 3] != '=') return false;
        } else {
            v2 = dec_char(in[i + 2]);
            if (v2 < 0) return false;
        }
        if (in[i + 3] == '=') {
            if (!is_last) return false;
        } else {
            v3 = dec_char(in[i + 3]);
            if (v3 < 0) return false;
        }

        uint32_t v = ((uint32_t)v0 << 18) | ((uint32_t)v1 << 12) | ((uint32_t)v2 << 6) | (uint32_t)v3;
        out[o++] = (uint8_t)((v >> 16) & 0xFFu);
        if (in[i + 2] != '=') out[o++] = (uint8_t)((v >> 8) & 0xFFu);
        if (in[i + 3] != '=') out[o++] = (uint8_t)(v & 0xFFu);
    }
    *out_len = o;
    return true;
}
