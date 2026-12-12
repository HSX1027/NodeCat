/**
 * @file pin_lock.cpp
 * @brief 4-6 位数字 PIN 锁屏鉴权实现（内置轻量 FIPS 180-4 SHA-256）
 */

#include "pin_lock.h"
#include <string.h>

/* ── 内置轻量 SHA-256（零外部依赖，宿主与 ESP32 逐字节一致） ────────────── */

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
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static inline uint32_t rotr32(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
}

typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t  buf[64];
    size_t   buflen;
} sha256_ctx_t;

static void sha256_transform(sha256_ctx_t* ctx, const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
        w[i] = ((uint32_t)block[i * 4] << 24) |
               ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) |
               ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
        const uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
    uint32_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];

    for (int i = 0; i < 64; ++i) {
        const uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        const uint32_t ch = (e & f) ^ ((~e) & g);
        const uint32_t temp1 = h + S1 + ch + kSha256K[i] + w[i];
        const uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t temp2 = S0 + maj;

        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }

    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

static void sha256_init(sha256_ctx_t* ctx) {
    ctx->state[0] = 0x6a09e667u; ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u; ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu; ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu; ctx->state[7] = 0x5be0cd19u;
    ctx->bitlen = 0;
    ctx->buflen = 0;
}

static void sha256_update(sha256_ctx_t* ctx, const uint8_t* data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        ctx->buf[ctx->buflen++] = data[i];
        if (ctx->buflen == 64) {
            sha256_transform(ctx, ctx->buf);
            ctx->bitlen += 512u;
            ctx->buflen = 0;
        }
    }
}

static void sha256_final(sha256_ctx_t* ctx, uint8_t out[32]) {
    const uint64_t total_bits = ctx->bitlen + (uint64_t)ctx->buflen * 8u;
    ctx->buf[ctx->buflen++] = 0x80u;
    if (ctx->buflen > 56) {
        while (ctx->buflen < 64) ctx->buf[ctx->buflen++] = 0;
        sha256_transform(ctx, ctx->buf);
        ctx->buflen = 0;
    }
    while (ctx->buflen < 56) ctx->buf[ctx->buflen++] = 0;
    for (int i = 7; i >= 0; --i) {
        ctx->buf[ctx->buflen++] = (uint8_t)((total_bits >> (i * 8)) & 0xFFu);
    }
    sha256_transform(ctx, ctx->buf);
    for (int i = 0; i < 8; ++i) {
        out[i * 4]     = (uint8_t)((ctx->state[i] >> 24) & 0xFFu);
        out[i * 4 + 1] = (uint8_t)((ctx->state[i] >> 16) & 0xFFu);
        out[i * 4 + 2] = (uint8_t)((ctx->state[i] >> 8) & 0xFFu);
        out[i * 4 + 3] = (uint8_t)(ctx->state[i] & 0xFFu);
    }
}

void pin_sha256(const uint8_t* data, size_t len, uint8_t out_hash[32]) {
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    if (data && len > 0) sha256_update(&ctx, data, len);
    sha256_final(&ctx, out_hash);
}

/* ── PIN 派生与恒定时间比对 ──────────────────────────────────────────────── */

static void derive_pin_hash(const uint8_t salt[PIN_LOCK_SALT_LEN],
                            const char* pin, size_t pin_len,
                            uint8_t out[PIN_LOCK_HASH_LEN]) {
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, salt, PIN_LOCK_SALT_LEN);
    sha256_update(&ctx, (const uint8_t*)pin, pin_len);
    sha256_final(&ctx, out);

    for (uint32_t i = 1; i < PIN_LOCK_ITERATIONS; ++i) {
        pin_sha256(out, PIN_LOCK_HASH_LEN, out);
    }
}

static bool ct_memeq(const uint8_t* a, const uint8_t* b, size_t n) {
    uint8_t diff = 0;
    for (size_t i = 0; i < n; ++i) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return diff == 0;
}

static uint32_t next_prng(uint32_t* s) {
    uint32_t x = (*s == 0) ? 0x9E3779B9u : *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static void put_u32_le(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t get_u32_le(const uint8_t* p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

/* ── 公开 API ───────────────────────────────────────────────────────────── */

void pin_lock_init(pin_lock_t* st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->pin_len = PIN_LOCK_MAX_LEN;
    st->prng_state = 0xC0FFEE42u;
}

void pin_lock_seed(pin_lock_t* st, uint32_t seed) {
    if (!st) return;
    st->prng_state ^= seed ^ 0xA5A55A5Au;
    if (st->prng_state == 0) st->prng_state = 0x13579BDFu;
}

bool pin_lock_is_valid_format(const char* pin) {
    if (!pin) return false;
    size_t len = strlen(pin);
    if (len < PIN_LOCK_MIN_LEN || len > PIN_LOCK_MAX_LEN) return false;
    for (size_t i = 0; i < len; ++i) {
        if (pin[i] < '0' || pin[i] > '9') return false;
    }
    return true;
}

bool pin_lock_set(pin_lock_t* st, const char* pin, const uint8_t salt_override[PIN_LOCK_SALT_LEN]) {
    if (!st || !pin_lock_is_valid_format(pin)) return false;

    if (salt_override) {
        memcpy(st->salt, salt_override, PIN_LOCK_SALT_LEN);
    } else {
        for (size_t i = 0; i < PIN_LOCK_SALT_LEN; i += 4) {
            const uint32_t r = next_prng(&st->prng_state);
            put_u32_le(st->salt + i, r);
        }
    }

    derive_pin_hash(st->salt, pin, strlen(pin), st->hash);
    st->enabled = true;
    st->pin_len = (uint8_t)strlen(pin);
    st->fail_cnt = 0;
    st->lockout_rem_ms = 0;
    return true;
}

pin_verify_result_t pin_lock_verify(pin_lock_t* st, const char* pin) {
    if (!st) return PIN_VERIFY_BAD_FORMAT;
    if (!st->enabled) return PIN_VERIFY_DISABLED;
    if (st->lockout_rem_ms > 0) return PIN_VERIFY_LOCKED_OUT;
    if (!pin_lock_is_valid_format(pin)) return PIN_VERIFY_BAD_FORMAT;

    uint8_t cand[PIN_LOCK_HASH_LEN];
    derive_pin_hash(st->salt, pin, strlen(pin), cand);
    const bool ok = ct_memeq(cand, st->hash, PIN_LOCK_HASH_LEN);
    memset(cand, 0, sizeof(cand));

    if (ok) {
        st->fail_cnt = 0;
        st->lockout_rem_ms = 0;
        return PIN_VERIFY_OK;
    }

    st->fail_cnt++;
    if (st->fail_cnt >= PIN_LOCK_MAX_FAIL) {
        st->lockout_rem_ms = PIN_LOCK_LOCKOUT_MS;
    }
    return PIN_VERIFY_WRONG;
}

void pin_lock_tick(pin_lock_t* st, uint32_t dt_ms) {
    if (!st || st->lockout_rem_ms == 0) return;
    if (dt_ms >= st->lockout_rem_ms) {
        st->lockout_rem_ms = 0;
        st->fail_cnt = 0;
    } else {
        st->lockout_rem_ms -= dt_ms;
    }
}

void pin_lock_force_clear(pin_lock_t* st) {
    if (!st) return;
    const uint32_t saved_prng = st->prng_state;
    memset(st, 0, sizeof(*st));
    st->pin_len = PIN_LOCK_MAX_LEN;
    st->prng_state = saved_prng ? saved_prng : 0xC0FFEE42u;
}

bool pin_lock_is_enabled(const pin_lock_t* st) {
    return st && st->enabled;
}

uint8_t pin_lock_length(const pin_lock_t* st) {
    if (!st || st->pin_len < PIN_LOCK_MIN_LEN || st->pin_len > PIN_LOCK_MAX_LEN) {
        return PIN_LOCK_MAX_LEN;
    }
    return st->pin_len;
}

bool pin_lock_is_locked_out(const pin_lock_t* st) {
    return st && st->lockout_rem_ms > 0;
}

uint32_t pin_lock_lockout_rem_ms(const pin_lock_t* st) {
    return st ? st->lockout_rem_ms : 0;
}

uint32_t pin_lock_fail_count(const pin_lock_t* st) {
    return st ? st->fail_cnt : 0;
}

bool pin_lock_serialize(const pin_lock_t* st, uint8_t* out, size_t cap, size_t* out_len) {
    if (!st || !out || cap < PIN_AUTH_BLOB_SIZE) return false;
    memset(out, 0, PIN_AUTH_BLOB_SIZE);
    put_u32_le(out + 0, PIN_AUTH_MAGIC);
    out[4] = PIN_AUTH_VERSION;
    out[5] = st->enabled ? 1u : 0u;
    out[6] = pin_lock_length(st);
    out[7] = 0;
    memcpy(out + 8, st->salt, PIN_LOCK_SALT_LEN);
    memcpy(out + 24, st->hash, PIN_LOCK_HASH_LEN);
    put_u32_le(out + 56, st->fail_cnt);
    put_u32_le(out + 60, st->lockout_rem_ms);
    /* 64..67 保留校验/对齐位（置 0） */
    if (out_len) *out_len = PIN_AUTH_BLOB_SIZE;
    return true;
}

bool pin_lock_deserialize(pin_lock_t* st, const uint8_t* data, size_t len) {
    if (!st || !data || len < PIN_AUTH_BLOB_SIZE) return false;
    const uint32_t magic = get_u32_le(data + 0);
    if (magic != PIN_AUTH_MAGIC) return false;
    if (data[4] != PIN_AUTH_VERSION) return false;
    if (data[5] > 1u) return false;

    const uint32_t saved_prng = st->prng_state;
    memset(st, 0, sizeof(*st));
    st->prng_state = saved_prng ? saved_prng : 0xC0FFEE42u;
    st->enabled = (data[5] == 1u);
    {
        const uint8_t plen = data[6];
        if (plen >= PIN_LOCK_MIN_LEN && plen <= PIN_LOCK_MAX_LEN) {
            st->pin_len = plen;
        } else {
            /* 兼容旧版未记录长度的 4 位 PIN blob */
            st->pin_len = st->enabled ? PIN_LOCK_MIN_LEN : PIN_LOCK_MAX_LEN;
        }
    }
    memcpy(st->salt, data + 8, PIN_LOCK_SALT_LEN);
    memcpy(st->hash, data + 24, PIN_LOCK_HASH_LEN);
    st->fail_cnt = get_u32_le(data + 56);
    st->lockout_rem_ms = get_u32_le(data + 60);
    if (st->lockout_rem_ms > PIN_LOCK_LOCKOUT_MS) {
        st->lockout_rem_ms = PIN_LOCK_LOCKOUT_MS;
    }
    return true;
}
