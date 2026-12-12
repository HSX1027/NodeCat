/**
 * @file mlkem512.c
 * @brief Standalone, zero-dependency NIST FIPS 203 ML-KEM-512 (Kyber-512) pure C implementation.
 *
 * Implements:
 *   - Keccak-f[1600], SHA3-256, SHA3-512, SHAKE128, SHAKE256 (FIPS 202)
 *   - 256-point NTT / INTT with zeta = 17, Montgomery & Barrett reductions
 *   - SampleNTT, SamplePolyCBD (eta1=3, eta2=2), Compress/Decompress, ByteEncode/ByteDecode
 *   - FIPS 203 Final ML-KEM-512 KeyGen_internal (G(d || 0x02)), Encaps_internal, Decaps_internal
 *     with J(z || c) implicit rejection and public-key modulus check (< 3329).
 */

#include "mlkem512.h"
#include <string.h>

/* ========================================================================== */
/* Constant-Time & Memory Hygiene Helpers                                     */
/* ========================================================================== */

static void secure_zero(void *ptr, size_t len) {
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    while (len--) {
        *p++ = 0;
    }
}

/* Returns 0 if a[0..len-1] == b[0..len-1], 1 otherwise (constant-time). */
static uint8_t ct_verify(const uint8_t *a, const uint8_t *b, size_t len) {
    uint32_t diff = 0;
    for (size_t i = 0; i < len; ++i) {
        diff |= (uint32_t)(a[i] ^ b[i]);
    }
    /* Map diff == 0 -> 0, diff != 0 -> 1 without branches. */
    diff = (diff | (uint32_t)(-(int32_t)diff)) >> 31;
    return (uint8_t)diff;
}

/* If cond == 1, copies src[0..len-1] into dst[0..len-1]; if cond == 0, leaves dst unchanged. */
static void ct_cmov(uint8_t *dst, const uint8_t *src, size_t len, uint8_t cond) {
    uint8_t mask = (uint8_t)(-(int8_t)(cond & 1U));
    for (size_t i = 0; i < len; ++i) {
        dst[i] ^= mask & (dst[i] ^ src[i]);
    }
}

/* ========================================================================== */
/* Keccak-f[1600] & FIPS 202 Sponge (SHA3-256, SHA3-512, SHAKE128, SHAKE256)  */
/* ========================================================================== */

#define KECCAK_RATE_SHA3_256 136U
#define KECCAK_RATE_SHA3_512 72U
#define KECCAK_RATE_SHAKE128 168U
#define KECCAK_RATE_SHAKE256 136U

#define ROTL64(x, y) (((x) << (y)) | ((x) >> (64U - (y))))

static const uint64_t KECCAK_RC[24] = {
    0x0000000000000001ULL, 0x0000000000008082ULL, 0x800000000000808aULL,
    0x8000000080008000ULL, 0x000000000000808bULL, 0x0000000080000001ULL,
    0x8000000080008081ULL, 0x8000000000008009ULL, 0x000000000000008aULL,
    0x0000000000000088ULL, 0x0000000080008009ULL, 0x000000008000000aULL,
    0x000000008000808bULL, 0x800000000000008bULL, 0x8000000000008089ULL,
    0x8000000000008003ULL, 0x8000000000008002ULL, 0x8000000000000080ULL,
    0x000000000000800aULL, 0x800000008000000aULL, 0x8000000080008081ULL,
    0x8000000000008080ULL, 0x0000000080000001ULL, 0x8000000080008008ULL
};

static const uint8_t KECCAK_ROTC[24] = {
    1,  3,  6,  10, 15, 21, 28, 36, 45, 55, 2,  14,
    27, 41, 56, 8,  25, 43, 62, 18, 39, 61, 20, 44
};

static const uint8_t KECCAK_PILN[24] = {
    10, 7,  11, 17, 18, 3, 5,  16, 8,  21, 24, 4,
    15, 23, 19, 13, 12, 2, 20, 14, 22, 9,  6,  1
};

static void keccak_f1600(uint64_t st[25]) {
    uint64_t bc[5];
    for (int round = 0; round < 24; ++round) {
        /* Theta */
        for (int i = 0; i < 5; ++i) {
            bc[i] = st[i] ^ st[i + 5] ^ st[i + 10] ^ st[i + 15] ^ st[i + 20];
        }
        for (int i = 0; i < 5; ++i) {
            uint64_t t = bc[(i + 4) % 5] ^ ROTL64(bc[(i + 1) % 5], 1U);
            for (int j = 0; j < 25; j += 5) {
                st[j + i] ^= t;
            }
        }
        /* Rho & Pi */
        uint64_t t = st[1];
        for (int i = 0; i < 24; ++i) {
            uint8_t j = KECCAK_PILN[i];
            bc[0] = st[j];
            st[j] = ROTL64(t, KECCAK_ROTC[i]);
            t = bc[0];
        }
        /* Chi */
        for (int j = 0; j < 25; j += 5) {
            for (int i = 0; i < 5; ++i) {
                bc[i] = st[j + i];
            }
            for (int i = 0; i < 5; ++i) {
                st[j + i] ^= (~bc[(i + 1) % 5]) & bc[(i + 2) % 5];
            }
        }
        /* Iota */
        st[0] ^= KECCAK_RC[round];
    }
}

typedef struct {
    uint64_t s[25];
    size_t pos;
    size_t rate;
} keccak_ctx;

static void keccak_init(keccak_ctx *ctx, size_t rate) {
    memset(ctx->s, 0, sizeof(ctx->s));
    ctx->pos = 0;
    ctx->rate = rate;
}

static void keccak_absorb(keccak_ctx *ctx, const uint8_t *in, size_t inlen) {
    for (size_t i = 0; i < inlen; ++i) {
        ctx->s[ctx->pos >> 3] ^= (uint64_t)in[i] << ((ctx->pos & 7U) * 8U);
        ctx->pos++;
        if (ctx->pos == ctx->rate) {
            keccak_f1600(ctx->s);
            ctx->pos = 0;
        }
    }
}

static void keccak_finalize(keccak_ctx *ctx, uint8_t domain) {
    ctx->s[ctx->pos >> 3] ^= (uint64_t)domain << ((ctx->pos & 7U) * 8U);
    ctx->s[(ctx->rate - 1U) >> 3] ^= (uint64_t)0x80U << (((ctx->rate - 1U) & 7U) * 8U);
    keccak_f1600(ctx->s);
    ctx->pos = 0;
}

static void keccak_squeeze(keccak_ctx *ctx, uint8_t *out, size_t outlen) {
    for (size_t i = 0; i < outlen; ++i) {
        if (ctx->pos == ctx->rate) {
            keccak_f1600(ctx->s);
            ctx->pos = 0;
        }
        out[i] = (uint8_t)(ctx->s[ctx->pos >> 3] >> ((ctx->pos & 7U) * 8U));
        ctx->pos++;
    }
}

void mlkem512_sha3_256(uint8_t out[32], const uint8_t *in, size_t inlen) {
    keccak_ctx ctx;
    keccak_init(&ctx, KECCAK_RATE_SHA3_256);
    if (inlen > 0) {
        keccak_absorb(&ctx, in, inlen);
    }
    keccak_finalize(&ctx, 0x06U);
    keccak_squeeze(&ctx, out, 32U);
    secure_zero(&ctx, sizeof(ctx));
}

void mlkem512_sha3_512(uint8_t out[64], const uint8_t *in, size_t inlen) {
    keccak_ctx ctx;
    keccak_init(&ctx, KECCAK_RATE_SHA3_512);
    if (inlen > 0) {
        keccak_absorb(&ctx, in, inlen);
    }
    keccak_finalize(&ctx, 0x06U);
    keccak_squeeze(&ctx, out, 64U);
    secure_zero(&ctx, sizeof(ctx));
}

void mlkem512_shake128(uint8_t *out, size_t outlen, const uint8_t *in, size_t inlen) {
    keccak_ctx ctx;
    keccak_init(&ctx, KECCAK_RATE_SHAKE128);
    if (inlen > 0) {
        keccak_absorb(&ctx, in, inlen);
    }
    keccak_finalize(&ctx, 0x1FU);
    if (outlen > 0) {
        keccak_squeeze(&ctx, out, outlen);
    }
    secure_zero(&ctx, sizeof(ctx));
}

void mlkem512_shake256(uint8_t *out, size_t outlen, const uint8_t *in, size_t inlen) {
    keccak_ctx ctx;
    keccak_init(&ctx, KECCAK_RATE_SHAKE256);
    if (inlen > 0) {
        keccak_absorb(&ctx, in, inlen);
    }
    keccak_finalize(&ctx, 0x1FU);
    if (outlen > 0) {
        keccak_squeeze(&ctx, out, outlen);
    }
    secure_zero(&ctx, sizeof(ctx));
}

/* ========================================================================== */
/* Field Arithmetic & NTT (q = 3329, n = 256, zeta = 17, R = 2^16 mod q)      */
/* ========================================================================== */

#define MLKEM_QINV   (-3327) /* q^-1 mod 2^16 in signed 16-bit */
#define MLKEM_F_INV  1441    /* 128^-1 * R^2 mod 3329 */

/* Bit-reversed zetas: 17^{BitRev_7(i)} * 2^16 mod 3329 in [-1664, 1664]. */
static const int16_t ZETAS[128] = {
    -1044,  -758,  -359, -1517,  1493,  1422,   287,   202,
     -171,   622,  1577,   182,   962, -1202, -1474,  1468,
      573, -1325,   264,   383,  -829,  1458, -1602,  -130,
     -681,  1017,   732,   608, -1542,   411,  -205, -1571,
     1223,   652,  -552,  1015, -1293,  1491,  -282, -1544,
      516,    -8,  -320,  -666, -1618, -1162,   126,  1469,
     -853,   -90,  -271,   830,   107, -1421,  -247,  -951,
     -398,   961, -1508,  -725,   448, -1065,   677, -1275,
    -1103,   430,   555,   843, -1251,   871,  1550,   105,
      422,   587,   177,  -235,  -291,  -460,  1574,  1653,
     -246,   778,  1159,  -147,  -777,  1483,  -602,  1119,
    -1590,   644,  -872,   349,   418,   329,  -156,   -75,
      817,  1097,   603,   610,  1322, -1285, -1465,   384,
    -1215,  -136,  1218, -1335,  -874,   220, -1187, -1659,
    -1185, -1530, -1278,   794, -1510,  -854,  -870,   478,
     -108,  -308,   996,   991,   958, -1460,  1522,  1628
};

static int16_t montgomery_reduce(int32_t a) {
    int16_t t = (int16_t)((int32_t)(int16_t)a * MLKEM_QINV);
    t = (int16_t)((a - (int32_t)t * MLKEM512_Q) >> 16);
    return t;
}

static int16_t barrett_reduce(int16_t a) {
    const int32_t v = 20159; /* round(2^26 / 3329) */
    int16_t t = (int16_t)((v * (int32_t)a + (1 << 25)) >> 26);
    return (int16_t)(a - t * MLKEM512_Q);
}

/* Conditional add q if a < 0 (maps [-3328, 3328] -> [0, 3328]). */
static int16_t caddq(int16_t a) {
    uint16_t mask = (uint16_t)(-(int16_t)(a < 0));
    return (int16_t)(a + (int16_t)(mask & (uint16_t)MLKEM512_Q));
}

static int16_t fqmul(int16_t a, int16_t b) {
    return montgomery_reduce((int32_t)a * (int32_t)b);
}

typedef struct {
    int16_t coeffs[MLKEM512_N];
} poly;

typedef struct {
    poly vec[MLKEM512_K];
} polyvec;

static void poly_reduce(poly *r) {
    for (int i = 0; i < MLKEM512_N; ++i) {
        r->coeffs[i] = barrett_reduce(r->coeffs[i]);
    }
}

static void poly_add(poly *r, const poly *a, const poly *b) {
    for (int i = 0; i < MLKEM512_N; ++i) {
        r->coeffs[i] = (int16_t)(a->coeffs[i] + b->coeffs[i]);
    }
}

static void poly_sub(poly *r, const poly *a, const poly *b) {
    for (int i = 0; i < MLKEM512_N; ++i) {
        r->coeffs[i] = (int16_t)(a->coeffs[i] - b->coeffs[i]);
    }
}

static void poly_tomont(poly *r) {
    const int16_t f = (int16_t)((1ULL << 32) % MLKEM512_Q); /* R^2 mod q = 1353 */
    for (int i = 0; i < MLKEM512_N; ++i) {
        r->coeffs[i] = montgomery_reduce((int32_t)r->coeffs[i] * (int32_t)f);
    }
}

static void poly_ntt(poly *r) {
    int k = 1;
    for (int len = 128; len >= 2; len >>= 1) {
        for (int start = 0; start < MLKEM512_N; start += 2 * len) {
            int16_t zeta = ZETAS[k++];
            for (int j = start; j < start + len; ++j) {
                int16_t t = fqmul(zeta, r->coeffs[j + len]);
                r->coeffs[j + len] = (int16_t)(r->coeffs[j] - t);
                r->coeffs[j]       = (int16_t)(r->coeffs[j] + t);
            }
        }
    }
    poly_reduce(r);
}

static void poly_invntt_tomont(poly *r) {
    int k = 127;
    for (int len = 2; len <= 128; len <<= 1) {
        for (int start = 0; start < MLKEM512_N; start += 2 * len) {
            int16_t zeta = ZETAS[k--];
            for (int j = start; j < start + len; ++j) {
                int16_t t = r->coeffs[j];
                r->coeffs[j]       = barrett_reduce((int16_t)(t + r->coeffs[j + len]));
                r->coeffs[j + len] = (int16_t)(r->coeffs[j + len] - t);
                r->coeffs[j + len] = fqmul(zeta, r->coeffs[j + len]);
            }
        }
    }
    for (int j = 0; j < MLKEM512_N; ++j) {
        r->coeffs[j] = fqmul(r->coeffs[j], MLKEM_F_INV);
    }
}

static void basemul(int16_t r[2], const int16_t a[2], const int16_t b[2], int16_t zeta) {
    int32_t t0 = (int32_t)fqmul(a[1], b[1]);
    t0 = (int32_t)fqmul((int16_t)t0, zeta) + (int32_t)fqmul(a[0], b[0]);
    int32_t t1 = (int32_t)fqmul(a[0], b[1]) + (int32_t)fqmul(a[1], b[0]);
    r[0] = (int16_t)t0;
    r[1] = (int16_t)t1;
}

static void poly_basemul_montgomery(poly *r, const poly *a, const poly *b) {
    for (int i = 0; i < MLKEM512_N / 4; ++i) {
        int16_t zeta = ZETAS[64 + i];
        basemul(&r->coeffs[4 * i],     &a->coeffs[4 * i],     &b->coeffs[4 * i],     zeta);
        basemul(&r->coeffs[4 * i + 2], &a->coeffs[4 * i + 2], &b->coeffs[4 * i + 2], (int16_t)(-zeta));
    }
}

/* r += a * b (in NTT domain, Montgomery scaled) using caller-provided tmp poly. */
static void poly_basemul_acc(poly *r, const poly *a, const poly *b, poly *tmp) {
    poly_basemul_montgomery(tmp, a, b);
    poly_add(r, r, tmp);
    poly_reduce(r);
}

/* ========================================================================== */
/* Serialization, Compression & Sampling (FIPS 203 Algorithms 5-8)            */
/* ========================================================================== */

static void poly_tobytes(uint8_t r[384], const poly *a) {
    for (int i = 0; i < MLKEM512_N / 2; ++i) {
        uint16_t t0 = (uint16_t)caddq(barrett_reduce(a->coeffs[2 * i]));
        uint16_t t1 = (uint16_t)caddq(barrett_reduce(a->coeffs[2 * i + 1]));
        r[3 * i + 0] = (uint8_t)(t0 & 0xFFU);
        r[3 * i + 1] = (uint8_t)((t0 >> 8) | ((t1 & 0x0FU) << 4));
        r[3 * i + 2] = (uint8_t)(t1 >> 4);
    }
}

static void poly_frombytes(poly *r, const uint8_t a[384]) {
    for (int i = 0; i < MLKEM512_N / 2; ++i) {
        r->coeffs[2 * i]     = (int16_t)((uint16_t)a[3 * i + 0] | (((uint16_t)a[3 * i + 1] & 0x0FU) << 8));
        r->coeffs[2 * i + 1] = (int16_t)(((uint16_t)a[3 * i + 1] >> 4) | ((uint16_t)a[3 * i + 2] << 4));
    }
}

static void poly_compress_10(uint8_t r[320], const poly *a) {
    for (int i = 0; i < MLKEM512_N / 4; ++i) {
        uint16_t t[4];
        for (int k = 0; k < 4; ++k) {
            uint16_t x = (uint16_t)caddq(barrett_reduce(a->coeffs[4 * i + k]));
            uint32_t d0 = ((uint32_t)x << 10) + 1665U;
            t[k] = (uint16_t)(((uint64_t)d0 * 1290167ULL >> 32) & 0x3FFU);
        }
        r[5 * i + 0] = (uint8_t)(t[0] & 0xFFU);
        r[5 * i + 1] = (uint8_t)((t[0] >> 8) | ((t[1] & 0x3FU) << 2));
        r[5 * i + 2] = (uint8_t)((t[1] >> 6) | ((t[2] & 0x0FU) << 4));
        r[5 * i + 3] = (uint8_t)((t[2] >> 4) | ((t[3] & 0x03U) << 6));
        r[5 * i + 4] = (uint8_t)(t[3] >> 2);
    }
}

static void poly_decompress_10(poly *r, const uint8_t a[320]) {
    for (int i = 0; i < MLKEM512_N / 4; ++i) {
        uint16_t t[4];
        t[0] = (uint16_t)((uint16_t)a[5 * i + 0]       | (((uint16_t)a[5 * i + 1] & 0x03U) << 8));
        t[1] = (uint16_t)(((uint16_t)a[5 * i + 1] >> 2) | (((uint16_t)a[5 * i + 2] & 0x0FU) << 6));
        t[2] = (uint16_t)(((uint16_t)a[5 * i + 2] >> 4) | (((uint16_t)a[5 * i + 3] & 0x3FU) << 4));
        t[3] = (uint16_t)(((uint16_t)a[5 * i + 3] >> 6) | ((uint16_t)a[5 * i + 4] << 2));
        for (int k = 0; k < 4; ++k) {
            r->coeffs[4 * i + k] = (int16_t)(((uint32_t)t[k] * (uint32_t)MLKEM512_Q + 512U) >> 10);
        }
    }
}

static void poly_compress_4(uint8_t r[128], const poly *a) {
    for (int i = 0; i < MLKEM512_N / 2; ++i) {
        uint32_t x0 = (uint32_t)caddq(barrett_reduce(a->coeffs[2 * i]));
        uint32_t x1 = (uint32_t)caddq(barrett_reduce(a->coeffs[2 * i + 1]));
        uint32_t t0 = ((((x0 << 4) + 1665U) * 80635U) >> 28) & 0x0FU;
        uint32_t t1 = ((((x1 << 4) + 1665U) * 80635U) >> 28) & 0x0FU;
        r[i] = (uint8_t)(t0 | (t1 << 4));
    }
}

static void poly_decompress_4(poly *r, const uint8_t a[128]) {
    for (int i = 0; i < MLKEM512_N / 2; ++i) {
        uint32_t t0 = (uint32_t)(a[i] & 0x0FU);
        uint32_t t1 = (uint32_t)(a[i] >> 4);
        r->coeffs[2 * i]     = (int16_t)((t0 * (uint32_t)MLKEM512_Q + 8U) >> 4);
        r->coeffs[2 * i + 1] = (int16_t)((t1 * (uint32_t)MLKEM512_Q + 8U) >> 4);
    }
}

static void poly_frommsg(poly *r, const uint8_t msg[32]) {
    for (int i = 0; i < 32; ++i) {
        for (int j = 0; j < 8; ++j) {
            int16_t mask = (int16_t)(-((int16_t)((msg[i] >> j) & 1U)));
            r->coeffs[8 * i + j] = (int16_t)(mask & ((MLKEM512_Q + 1) / 2));
        }
    }
}

static void poly_tomsg(uint8_t msg[32], const poly *a) {
    for (int i = 0; i < 32; ++i) {
        uint8_t byte = 0;
        for (int j = 0; j < 8; ++j) {
            uint32_t t = (uint32_t)caddq(barrett_reduce(a->coeffs[8 * i + j]));
            uint32_t bit = ((((t << 1) + 1665U) * 80635U) >> 28) & 1U;
            byte |= (uint8_t)(bit << j);
        }
        msg[i] = byte;
    }
}

/* SamplePolyCBD_2 (128 bytes -> 256 coefficients in [-2, 2]). */
static void poly_cbd_eta2(poly *r, const uint8_t buf[128]) {
    for (int i = 0; i < MLKEM512_N / 8; ++i) {
        uint32_t t = (uint32_t)buf[4 * i + 0]
                   | ((uint32_t)buf[4 * i + 1] << 8)
                   | ((uint32_t)buf[4 * i + 2] << 16)
                   | ((uint32_t)buf[4 * i + 3] << 24);
        uint32_t d = t & 0x55555555U;
        d += (t >> 1) & 0x55555555U;
        for (int j = 0; j < 8; ++j) {
            int16_t a = (int16_t)((d >> (4 * j)) & 0x03U);
            int16_t b = (int16_t)((d >> (4 * j + 2)) & 0x03U);
            r->coeffs[8 * i + j] = (int16_t)(a - b);
        }
    }
}

/* SamplePolyCBD_3 (192 bytes -> 256 coefficients in [-3, 3]). */
static void poly_cbd_eta3(poly *r, const uint8_t buf[192]) {
    for (int i = 0; i < MLKEM512_N / 4; ++i) {
        uint32_t t = (uint32_t)buf[3 * i + 0]
                   | ((uint32_t)buf[3 * i + 1] << 8)
                   | ((uint32_t)buf[3 * i + 2] << 16);
        uint32_t d = t & 0x00249249U;
        d += (t >> 1) & 0x00249249U;
        d += (t >> 2) & 0x00249249U;
        for (int j = 0; j < 4; ++j) {
            int16_t a = (int16_t)((d >> (6 * j)) & 0x07U);
            int16_t b = (int16_t)((d >> (6 * j + 3)) & 0x07U);
            r->coeffs[4 * i + j] = (int16_t)(a - b);
        }
    }
}

/* PRF(s, b) = SHAKE256(s || b, 64 * eta) */
static void poly_getnoise_eta1(poly *r, const uint8_t seed[32], uint8_t nonce,
                               keccak_ctx *kctx, uint8_t buf[192]) {
    keccak_init(kctx, KECCAK_RATE_SHAKE256);
    keccak_absorb(kctx, seed, 32U);
    keccak_absorb(kctx, &nonce, 1U);
    keccak_finalize(kctx, 0x1FU);
    keccak_squeeze(kctx, buf, 192U);
    poly_cbd_eta3(r, buf);
}

static void poly_getnoise_eta2(poly *r, const uint8_t seed[32], uint8_t nonce,
                               keccak_ctx *kctx, uint8_t buf[192]) {
    keccak_init(kctx, KECCAK_RATE_SHAKE256);
    keccak_absorb(kctx, seed, 32U);
    keccak_absorb(kctx, &nonce, 1U);
    keccak_finalize(kctx, 0x1FU);
    keccak_squeeze(kctx, buf, 128U);
    poly_cbd_eta2(r, buf);
}

/* SampleNTT(rho || x || y) using SHAKE128 in-place block squeeze. */
static void sample_ntt(poly *a, const uint8_t rho[32], uint8_t x, uint8_t y,
                       keccak_ctx *kctx, uint8_t buf[168]) {
    uint8_t ext[2];
    ext[0] = x;
    ext[1] = y;

    keccak_init(kctx, KECCAK_RATE_SHAKE128);
    keccak_absorb(kctx, rho, 32U);
    keccak_absorb(kctx, ext, 2U);
    keccak_finalize(kctx, 0x1FU);

    int ctr = 0;
    while (ctr < MLKEM512_N) {
        keccak_squeeze(kctx, buf, KECCAK_RATE_SHAKE128);
        for (size_t pos = 0; pos + 3U <= KECCAK_RATE_SHAKE128 && ctr < MLKEM512_N; pos += 3U) {
            uint16_t d1 = (uint16_t)buf[pos] | (((uint16_t)buf[pos + 1] & 0x0FU) << 8);
            uint16_t d2 = ((uint16_t)buf[pos + 1] >> 4) | ((uint16_t)buf[pos + 2] << 4);
            if (d1 < (uint16_t)MLKEM512_Q) {
                a->coeffs[ctr++] = (int16_t)d1;
            }
            if (d2 < (uint16_t)MLKEM512_Q && ctr < MLKEM512_N) {
                a->coeffs[ctr++] = (int16_t)d2;
            }
        }
    }
}

/* ========================================================================== */
/* K-PKE Internal Operations (FIPS 203 Algorithms 13-15)                      */
/* ========================================================================== */

#if defined(__GNUC__) || defined(__clang__)
#define MLKEM_NOINLINE __attribute__((noinline))
#else
#define MLKEM_NOINLINE
#endif

static MLKEM_NOINLINE void indcpa_keypair(uint8_t pk[MLKEM512_EK_BYTES],
                                          uint8_t sk[768],
                                          const uint8_t d[32]) {
    uint8_t g_out[64];
    keccak_ctx kctx;
    uint8_t shake_buf[192];
    polyvec skpv, pkpv;
    poly a_ij, tmp;
    uint8_t k_byte = (uint8_t)MLKEM512_K;

    /* (rho, sigma) = G(d || k) per FIPS 203 Algorithm 13 line 1 */
    keccak_init(&kctx, KECCAK_RATE_SHA3_512);
    keccak_absorb(&kctx, d, 32U);
    keccak_absorb(&kctx, &k_byte, 1U);
    keccak_finalize(&kctx, 0x06U);
    keccak_squeeze(&kctx, g_out, 64U);

    const uint8_t *rho   = g_out;
    const uint8_t *sigma = g_out + 32;
    uint8_t nonce = 0;

    /* Sample secret vector s and transform to NTT */
    for (int i = 0; i < MLKEM512_K; ++i) {
        poly_getnoise_eta1(&skpv.vec[i], sigma, nonce++, &kctx, shake_buf);
        poly_ntt(&skpv.vec[i]);
    }

    /* Compute t_hat = A_hat * s_hat + e_hat streaming A_hat[i][j] = SampleNTT(rho || j || i) */
    for (int i = 0; i < MLKEM512_K; ++i) {
        memset(&pkpv.vec[i], 0, sizeof(poly));
        for (int j = 0; j < MLKEM512_K; ++j) {
            sample_ntt(&a_ij, rho, (uint8_t)j, (uint8_t)i, &kctx, shake_buf);
            poly_basemul_acc(&pkpv.vec[i], &a_ij, &skpv.vec[j], &tmp);
        }
        poly_tomont(&pkpv.vec[i]);

        /* Reuse a_ij for e[i] */
        poly_getnoise_eta1(&a_ij, sigma, nonce++, &kctx, shake_buf);
        poly_ntt(&a_ij);
        poly_add(&pkpv.vec[i], &pkpv.vec[i], &a_ij);
        poly_reduce(&pkpv.vec[i]);
    }

    for (int i = 0; i < MLKEM512_K; ++i) {
        poly_tobytes(sk + 384 * i, &skpv.vec[i]);
        poly_tobytes(pk + 384 * i, &pkpv.vec[i]);
    }
    memcpy(pk + 384 * MLKEM512_K, rho, 32U);

    secure_zero(g_out, sizeof(g_out));
    secure_zero(&kctx, sizeof(kctx));
    secure_zero(shake_buf, sizeof(shake_buf));
    secure_zero(&skpv, sizeof(skpv));
    secure_zero(&a_ij, sizeof(a_ij));
    secure_zero(&tmp, sizeof(tmp));
}

static MLKEM_NOINLINE void indcpa_enc(uint8_t c[MLKEM512_CT_BYTES],
                                      const uint8_t m[32],
                                      const uint8_t pk[MLKEM512_EK_BYTES],
                                      const uint8_t coins[32]) {
    keccak_ctx kctx;
    uint8_t shake_buf[192];
    polyvec sp;
    poly acc, a_ij, tmp;
    const uint8_t *rho = pk + 384 * MLKEM512_K;
    uint8_t nonce = 0;

    /* Sample y and transform to NTT */
    for (int i = 0; i < MLKEM512_K; ++i) {
        poly_getnoise_eta1(&sp.vec[i], coins, nonce++, &kctx, shake_buf);
        poly_ntt(&sp.vec[i]);
    }

    /* Compute u = INTT(A_hat^T * y_hat) + e1, compressing directly into c */
    for (int i = 0; i < MLKEM512_K; ++i) {
        memset(&acc, 0, sizeof(acc));
        for (int j = 0; j < MLKEM512_K; ++j) {
            /* A_hat^T[i][j] = A_hat[j][i] = SampleNTT(rho || i || j) */
            sample_ntt(&a_ij, rho, (uint8_t)i, (uint8_t)j, &kctx, shake_buf);
            poly_basemul_acc(&acc, &a_ij, &sp.vec[j], &tmp);
        }
        poly_invntt_tomont(&acc);

        poly_getnoise_eta2(&a_ij, coins, nonce++, &kctx, shake_buf);
        poly_add(&acc, &acc, &a_ij);
        poly_reduce(&acc);
        poly_compress_10(c + 320 * i, &acc);
    }

    /* Compute v = INTT(t_hat^T * y_hat) + e2 + Decompress_1(m) */
    memset(&acc, 0, sizeof(acc));
    for (int i = 0; i < MLKEM512_K; ++i) {
        poly_frombytes(&a_ij, pk + 384 * i);
        poly_basemul_acc(&acc, &a_ij, &sp.vec[i], &tmp);
    }
    poly_invntt_tomont(&acc);

    poly_getnoise_eta2(&a_ij, coins, nonce, &kctx, shake_buf);
    poly_add(&acc, &acc, &a_ij);
    poly_frommsg(&tmp, m);
    poly_add(&acc, &acc, &tmp);
    poly_reduce(&acc);
    poly_compress_4(c + 640, &acc);

    secure_zero(&kctx, sizeof(kctx));
    secure_zero(shake_buf, sizeof(shake_buf));
    secure_zero(&sp, sizeof(sp));
    secure_zero(&acc, sizeof(acc));
    secure_zero(&a_ij, sizeof(a_ij));
    secure_zero(&tmp, sizeof(tmp));
}

static MLKEM_NOINLINE void indcpa_dec(uint8_t m[32],
                                      const uint8_t c[MLKEM512_CT_BYTES],
                                      const uint8_t sk[768]) {
    poly mp, u_i, s_i, tmp;
    memset(&mp, 0, sizeof(mp));

    for (int i = 0; i < MLKEM512_K; ++i) {
        poly_decompress_10(&u_i, c + 320 * i);
        poly_ntt(&u_i);
        poly_frombytes(&s_i, sk + 384 * i);
        poly_basemul_acc(&mp, &s_i, &u_i, &tmp);
    }
    poly_invntt_tomont(&mp);

    poly_decompress_4(&u_i, c + 640);
    poly_sub(&mp, &u_i, &mp);
    poly_reduce(&mp);
    poly_tomsg(m, &mp);

    secure_zero(&mp, sizeof(mp));
    secure_zero(&u_i, sizeof(u_i));
    secure_zero(&s_i, sizeof(s_i));
    secure_zero(&tmp, sizeof(tmp));
}

/* ========================================================================== */
/* Public ML-KEM-512 API (FIPS 203 Algorithms 16-21)                          */
/* ========================================================================== */

int mlkem512_check_ek(const uint8_t ek[MLKEM512_EK_BYTES]) {
    if (ek == NULL) {
        return MLKEM512_ERR_ARG;
    }
    for (int i = 0; i < (384 * MLKEM512_K) / 3; ++i) {
        uint16_t t0 = (uint16_t)ek[3 * i + 0] | (((uint16_t)ek[3 * i + 1] & 0x0FU) << 8);
        uint16_t t1 = ((uint16_t)ek[3 * i + 1] >> 4) | ((uint16_t)ek[3 * i + 2] << 4);
        if (t0 >= (uint16_t)MLKEM512_Q || t1 >= (uint16_t)MLKEM512_Q) {
            return MLKEM512_ERR_EK;
        }
    }
    return MLKEM512_OK;
}

int mlkem512_keygen_derand(uint8_t ek[MLKEM512_EK_BYTES],
                           uint8_t dk[MLKEM512_DK_BYTES],
                           const uint8_t d[MLKEM512_SYMBYTES],
                           const uint8_t z[MLKEM512_SYMBYTES]) {
    if (ek == NULL || dk == NULL || d == NULL || z == NULL) {
        return MLKEM512_ERR_ARG;
    }
    indcpa_keypair(ek, dk, d);
    memcpy(dk + 768, ek, MLKEM512_EK_BYTES);
    mlkem512_sha3_256(dk + 1568, ek, MLKEM512_EK_BYTES);
    memcpy(dk + 1600, z, MLKEM512_SYMBYTES);
    return MLKEM512_OK;
}

int mlkem512_keygen(uint8_t ek[MLKEM512_EK_BYTES],
                    uint8_t dk[MLKEM512_DK_BYTES],
                    const uint8_t rand64[64]) {
    if (rand64 == NULL) {
        return MLKEM512_ERR_ARG;
    }
    return mlkem512_keygen_derand(ek, dk, rand64, rand64 + 32);
}

int mlkem512_encaps_derand(uint8_t ct[MLKEM512_CT_BYTES],
                           uint8_t ss[MLKEM512_SS_BYTES],
                           const uint8_t ek[MLKEM512_EK_BYTES],
                           const uint8_t m[MLKEM512_SYMBYTES]) {
    if (ct == NULL || ss == NULL || ek == NULL || m == NULL) {
        return MLKEM512_ERR_ARG;
    }
    if (mlkem512_check_ek(ek) != MLKEM512_OK) {
        return MLKEM512_ERR_EK;
    }

    uint8_t h_ek[32];
    uint8_t kr[64];
    keccak_ctx kctx;

    mlkem512_sha3_256(h_ek, ek, MLKEM512_EK_BYTES);

    /* (K, r) = G(m || H(ek)) per FIPS 203 Algorithm 17 */
    keccak_init(&kctx, KECCAK_RATE_SHA3_512);
    keccak_absorb(&kctx, m, MLKEM512_SYMBYTES);
    keccak_absorb(&kctx, h_ek, 32U);
    keccak_finalize(&kctx, 0x06U);
    keccak_squeeze(&kctx, kr, 64U);

    indcpa_enc(ct, m, ek, kr + 32);
    memcpy(ss, kr, MLKEM512_SS_BYTES);

    secure_zero(h_ek, sizeof(h_ek));
    secure_zero(kr, sizeof(kr));
    secure_zero(&kctx, sizeof(kctx));
    return MLKEM512_OK;
}

int mlkem512_encaps(uint8_t ct[MLKEM512_CT_BYTES],
                    uint8_t ss[MLKEM512_SS_BYTES],
                    const uint8_t ek[MLKEM512_EK_BYTES],
                    const uint8_t rand32[MLKEM512_SYMBYTES]) {
    return mlkem512_encaps_derand(ct, ss, ek, rand32);
}

int mlkem512_decaps(uint8_t ss[MLKEM512_SS_BYTES],
                    const uint8_t ct[MLKEM512_CT_BYTES],
                    const uint8_t dk[MLKEM512_DK_BYTES]) {
    if (ss == NULL || ct == NULL || dk == NULL) {
        return MLKEM512_ERR_ARG;
    }

    const uint8_t *ek = dk + 768;
    const uint8_t *h  = dk + 1568;
    const uint8_t *z  = dk + 1600;

    /* FIPS 203 Section 7.3 decapsulation key consistency & modulus checks */
    uint8_t h_check[32];
    mlkem512_sha3_256(h_check, ek, MLKEM512_EK_BYTES);
    uint8_t dk_bad = ct_verify(h_check, h, 32U);
    secure_zero(h_check, sizeof(h_check));
    if (dk_bad != 0U || mlkem512_check_ek(ek) != MLKEM512_OK) {
        return MLKEM512_ERR_DK;
    }

    uint8_t m_prime[32];
    uint8_t kr[64];
    uint8_t k_bar[32];
    uint8_t ct_cmp[MLKEM512_CT_BYTES];
    keccak_ctx kctx;

    /* m' = K-PKE.Decrypt(dk_PKE, ct) */
    indcpa_dec(m_prime, ct, dk);

    /* (K', r') = G(m' || h) */
    keccak_init(&kctx, KECCAK_RATE_SHA3_512);
    keccak_absorb(&kctx, m_prime, 32U);
    keccak_absorb(&kctx, h, 32U);
    keccak_finalize(&kctx, 0x06U);
    keccak_squeeze(&kctx, kr, 64U);

    /* K_bar = J(z || ct) = SHAKE256(z || ct, 32) */
    keccak_init(&kctx, KECCAK_RATE_SHAKE256);
    keccak_absorb(&kctx, z, 32U);
    keccak_absorb(&kctx, ct, MLKEM512_CT_BYTES);
    keccak_finalize(&kctx, 0x1FU);
    keccak_squeeze(&kctx, k_bar, 32U);

    /* Re-encrypt c' = K-PKE.Encrypt(ek, m', r') */
    indcpa_enc(ct_cmp, m_prime, ek, kr + 32);

    /* Constant-time implicit rejection: if ct != ct_cmp, ss <- K_bar */
    uint8_t fail = ct_verify(ct, ct_cmp, MLKEM512_CT_BYTES);
    ct_cmov(kr, k_bar, MLKEM512_SS_BYTES, fail);
    memcpy(ss, kr, MLKEM512_SS_BYTES);

    secure_zero(m_prime, sizeof(m_prime));
    secure_zero(kr, sizeof(kr));
    secure_zero(k_bar, sizeof(k_bar));
    secure_zero(ct_cmp, sizeof(ct_cmp));
    secure_zero(&kctx, sizeof(kctx));
    return MLKEM512_OK;
}
