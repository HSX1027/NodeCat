/**
 * @file test_mlkem512.cpp
 * @brief Host unit tests & NIST FIPS 202/203 validation for ML-KEM-512 (Kyber-512).
 *
 * Build & run:
 *   g++ -O2 -std=c++17 -Wall -Wextra -Werror -I../include ../src/mlkem512.c test_mlkem512.cpp -o test_mlkem512
 */

#include "mlkem512.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

static int g_pass_count = 0;
static int g_fail_count = 0;

static void check(bool cond, const char *name) {
    if (cond) {
        ++g_pass_count;
    } else {
        ++g_fail_count;
        std::printf("[FAIL] %s\n", name);
    }
}

static std::vector<uint8_t> hex_to_bytes(const char *hex) {
    std::vector<uint8_t> out;
    size_t n = std::strlen(hex);
    out.reserve(n / 2);
    for (size_t i = 0; i + 1 < n; i += 2) {
        auto nibble = [](char c) -> uint8_t {
            if (c >= '0' && c <= '9') return static_cast<uint8_t>(c - '0');
            if (c >= 'a' && c <= 'f') return static_cast<uint8_t>(c - 'a' + 10);
            if (c >= 'A' && c <= 'F') return static_cast<uint8_t>(c - 'A' + 10);
            return 0;
        };
        out.push_back(static_cast<uint8_t>((nibble(hex[i]) << 4) | nibble(hex[i + 1])));
    }
    return out;
}

static bool bytes_eq_hex(const uint8_t *buf, size_t len, const char *hex) {
    auto expected = hex_to_bytes(hex);
    if (expected.size() != len) return false;
    return std::memcmp(buf, expected.data(), len) == 0;
}

/* ========================================================================== */
/* 1. NIST FIPS 202 SHA3-256 / SHA3-512 / SHAKE128 / SHAKE256 Vectors         */
/* ========================================================================== */

static void test_nist_fips202_vectors() {
    uint8_t out32[32];
    uint8_t out64[64];
    uint8_t out200[200];

    const uint8_t abc[3] = {'a', 'b', 'c'};
    const char *msg56 = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    std::vector<uint8_t> msg200(200, 0xA3);

    /* SHA3-256 */
    mlkem512_sha3_256(out32, nullptr, 0);
    check(bytes_eq_hex(out32, 32,
          "a7ffc6f8bf1ed76651c14756a061d662f580ff4de43b49fa82d80a4b80f8434a"),
          "SHA3-256(\"\")");

    mlkem512_sha3_256(out32, abc, 3);
    check(bytes_eq_hex(out32, 32,
          "3a985da74fe225b2045c172d6bd390bd855f086e3e9d525b46bfe24511431532"),
          "SHA3-256(\"abc\")");

    mlkem512_sha3_256(out32, reinterpret_cast<const uint8_t *>(msg56), 56);
    check(bytes_eq_hex(out32, 32,
          "41c0dba2a9d6240849100376a8235e2c82e1b9998a999e21db32dd97496d3376"),
          "SHA3-256(56B)");

    mlkem512_sha3_256(out32, msg200.data(), msg200.size());
    check(bytes_eq_hex(out32, 32,
          "79f38adec5c20307a98ef76e8324afbfd46cfd81b22e3973c65fa1bd9de31787"),
          "SHA3-256(200B multi-block)");

    /* SHA3-512 */
    mlkem512_sha3_512(out64, nullptr, 0);
    check(bytes_eq_hex(out64, 64,
          "a69f73cca23a9ac5c8b567dc185a756e97c982164fe25859e0d1dcc1475c80a6"
          "15b2123af1f5f94c11e3e9402c3ac558f500199d95b6d3e301758586281dcd26"),
          "SHA3-512(\"\")");

    mlkem512_sha3_512(out64, abc, 3);
    check(bytes_eq_hex(out64, 64,
          "b751850b1a57168a5693cd924b6b096e08f621827444f70d884f5d0240d2712e"
          "10e116e9192af3c91a7ec57647e3934057340b4cf408d5a56592f8274eec53f0"),
          "SHA3-512(\"abc\")");

    mlkem512_sha3_512(out64, reinterpret_cast<const uint8_t *>(msg56), 56);
    check(bytes_eq_hex(out64, 64,
          "04a371e84ecfb5b8b77cb48610fca8182dd457ce6f326a0fd3d7ec2f1e91636d"
          "ee691fbe0c985302ba1b0d8dc78c086346b533b49c030d99a27daf1139d6e75e"),
          "SHA3-512(56B)");

    mlkem512_sha3_512(out64, msg200.data(), msg200.size());
    check(bytes_eq_hex(out64, 64,
          "e76dfad22084a8b1467fcf2ffa58361bec7628edf5f3fdc0e4805dc48caeeca8"
          "1b7c13c30adf52a3659584739a2df46be589c51ca1a4a8416df6545a1ce8ba00"),
          "SHA3-512(200B multi-block)");

    /* SHAKE128 */
    mlkem512_shake128(out32, 16, nullptr, 0);
    check(bytes_eq_hex(out32, 16, "7f9c2ba4e88f827d616045507605853e"),
          "SHAKE128(\"\")");

    mlkem512_shake128(out32, 16, abc, 3);
    check(bytes_eq_hex(out32, 16, "5881092dd818bf5cf8a3ddb793fbcba7"),
          "SHAKE128(\"abc\")");

    mlkem512_shake128(out32, 32, reinterpret_cast<const uint8_t *>(msg56), 56);
    check(bytes_eq_hex(out32, 32,
          "1a96182b50fb8c7e74e0a707788f55e98209b8d91fade8f32f8dd5cff7bf21f5"),
          "SHAKE128(56B)");

    mlkem512_shake128(out200, 200, msg200.data(), msg200.size());
    check(bytes_eq_hex(out200, 32,
          "131ab8d2b594946b9c81333f9bb6e0ce75c3b93104fa3469d3917457385da037"),
          "SHAKE128(200B first 32B)");
    check(bytes_eq_hex(out200 + 160, 40,
          "3f806445bf87f8b009ba9e94f7266122ed7ac24e5e266c42a82fa1bbefb7b8db0066e16a85e0493f"),
          "SHAKE128(200B multi-squeeze [160..199])");

    /* SHAKE256 */
    mlkem512_shake256(out32, 32, nullptr, 0);
    check(bytes_eq_hex(out32, 32,
          "46b9dd2b0ba88d13233b3feb743eeb243fcd52ea62b81b82b50c27646ed5762f"),
          "SHAKE256(\"\")");

    mlkem512_shake256(out32, 32, abc, 3);
    check(bytes_eq_hex(out32, 32,
          "483366601360a8771c6863080cc4114d8db44530f8f1e1ee4f94ea37e78b5739"),
          "SHAKE256(\"abc\")");

    mlkem512_shake256(out64, 64, reinterpret_cast<const uint8_t *>(msg56), 56);
    check(bytes_eq_hex(out64, 64,
          "4d8c2dd2435a0128eefbb8c36f6f87133a7911e18d979ee1ae6be5d4fd2e3329"
          "40d8688a4e6a59aa8060f1f9bc996c05aca3c696a8b66279dc672c740bb224ec"),
          "SHAKE256(56B)");

    mlkem512_shake256(out64, 64, msg200.data(), msg200.size());
    check(bytes_eq_hex(out64, 64,
          "cd8a920ed141aa0407a22d59288652e9d9f1a7ee0c1e7c1ca699424da84a904d"
          "2d700caae7396ece96604440577da4f3aa22aeb8857f961c4cd8e06f0ae6610b"),
          "SHAKE256(200B multi-block)");
}

/* ========================================================================== */
/* 2. ML-KEM-512 Functional, Determinism, Implicit Rejection & Validation     */
/* ========================================================================== */

static void test_mlkem512_roundtrip_and_determinism() {
    std::mt19937_64 rng(0x20261208C0FFEEULL);
    auto fill_rand = [&](uint8_t *dst, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            dst[i] = static_cast<uint8_t>(rng() & 0xFFU);
        }
    };

    uint8_t prev_ss[MLKEM512_SS_BYTES] = {0};

    for (int round = 0; round < 10; ++round) {
        uint8_t d[32], z[32], m[32];
        uint8_t ek[MLKEM512_EK_BYTES], ek2[MLKEM512_EK_BYTES];
        uint8_t dk[MLKEM512_DK_BYTES], dk2[MLKEM512_DK_BYTES];
        uint8_t ct[MLKEM512_CT_BYTES], ct2[MLKEM512_CT_BYTES];
        uint8_t ss_enc[MLKEM512_SS_BYTES], ss_enc2[MLKEM512_SS_BYTES];
        uint8_t ss_dec[MLKEM512_SS_BYTES];

        fill_rand(d, sizeof(d));
        fill_rand(z, sizeof(z));
        fill_rand(m, sizeof(m));

        int rc_kg1 = mlkem512_keygen_derand(ek, dk, d, z);
        int rc_kg2 = mlkem512_keygen_derand(ek2, dk2, d, z);
        check(rc_kg1 == MLKEM512_OK && rc_kg2 == MLKEM512_OK, "KeyGen rc == 0");
        check(std::memcmp(ek, ek2, sizeof(ek)) == 0 &&
              std::memcmp(dk, dk2, sizeof(dk)) == 0,
              "KeyGen deterministic");
        check(mlkem512_check_ek(ek) == MLKEM512_OK, "Generated ek passes modulus check");

        int rc_enc1 = mlkem512_encaps_derand(ct, ss_enc, ek, m);
        int rc_enc2 = mlkem512_encaps_derand(ct2, ss_enc2, ek, m);
        check(rc_enc1 == MLKEM512_OK && rc_enc2 == MLKEM512_OK, "Encaps rc == 0");
        check(std::memcmp(ct, ct2, sizeof(ct)) == 0 &&
              std::memcmp(ss_enc, ss_enc2, sizeof(ss_enc)) == 0,
              "Encaps deterministic");

        int rc_dec = mlkem512_decaps(ss_dec, ct, dk);
        check(rc_dec == MLKEM512_OK, "Decaps rc == 0");
        check(std::memcmp(ss_enc, ss_dec, MLKEM512_SS_BYTES) == 0,
              "ML-KEM-512 roundtrip ss_enc == ss_dec");

        if (round > 0) {
            check(std::memcmp(ss_enc, prev_ss, MLKEM512_SS_BYTES) != 0,
                  "Distinct rounds yield distinct shared secrets");
        }
        std::memcpy(prev_ss, ss_enc, MLKEM512_SS_BYTES);
    }

    /* Also verify randomized wrapper API (rand64 / rand32) */
    uint8_t rand64[64], rand32[32];
    fill_rand(rand64, sizeof(rand64));
    fill_rand(rand32, sizeof(rand32));
    uint8_t ek[MLKEM512_EK_BYTES], dk[MLKEM512_DK_BYTES];
    uint8_t ct[MLKEM512_CT_BYTES], ss_e[MLKEM512_SS_BYTES], ss_d[MLKEM512_SS_BYTES];
    check(mlkem512_keygen(ek, dk, rand64) == MLKEM512_OK, "Random KeyGen API");
    check(mlkem512_encaps(ct, ss_e, ek, rand32) == MLKEM512_OK, "Random Encaps API");
    check(mlkem512_decaps(ss_d, ct, dk) == MLKEM512_OK, "Random Decaps API");
    check(std::memcmp(ss_e, ss_d, MLKEM512_SS_BYTES) == 0, "Random API roundtrip");
}

static void test_fips203_implicit_rejection() {
    uint8_t d[32], z[32], m[32];
    for (int i = 0; i < 32; ++i) {
        d[i] = static_cast<uint8_t>(i * 7 + 1);
        z[i] = static_cast<uint8_t>(i * 13 + 3);
        m[i] = static_cast<uint8_t>(i * 19 + 5);
    }

    uint8_t ek[MLKEM512_EK_BYTES], dk[MLKEM512_DK_BYTES];
    uint8_t ct[MLKEM512_CT_BYTES], ss_enc[MLKEM512_SS_BYTES];
    check(mlkem512_keygen_derand(ek, dk, d, z) == MLKEM512_OK, "IR KeyGen");
    check(mlkem512_encaps_derand(ct, ss_enc, ek, m) == MLKEM512_OK, "IR Encaps");

    /* Flip 1 bit in u (first byte), u (middle), and v (last byte) */
    const size_t flip_offsets[3] = {0, 320, MLKEM512_CT_BYTES - 1};
    for (size_t idx = 0; idx < 3; ++idx) {
        uint8_t ct_bad[MLKEM512_CT_BYTES];
        std::memcpy(ct_bad, ct, sizeof(ct_bad));
        ct_bad[flip_offsets[idx]] ^= static_cast<uint8_t>(1U << (idx * 3));

        uint8_t ss_bad1[MLKEM512_SS_BYTES];
        uint8_t ss_bad2[MLKEM512_SS_BYTES];
        int rc1 = mlkem512_decaps(ss_bad1, ct_bad, dk);
        int rc2 = mlkem512_decaps(ss_bad2, ct_bad, dk);

        check(rc1 == MLKEM512_OK && rc2 == MLKEM512_OK,
              "Implicit rejection returns 0 (no oracle error)");
        check(std::memcmp(ss_bad1, ss_enc, MLKEM512_SS_BYTES) != 0,
              "Implicit rejection ss_bad != ss_enc");
        check(std::memcmp(ss_bad1, ss_bad2, MLKEM512_SS_BYTES) == 0,
              "Implicit rejection deterministic for same bad ct");

        /* Verify FIPS 203 J(z || ct_bad) = SHAKE256(z || ct_bad, 32) */
        uint8_t j_in[32 + MLKEM512_CT_BYTES];
        std::memcpy(j_in, z, 32);
        std::memcpy(j_in + 32, ct_bad, MLKEM512_CT_BYTES);
        uint8_t expected_j[32];
        mlkem512_shake256(expected_j, 32, j_in, sizeof(j_in));
        check(std::memcmp(ss_bad1, expected_j, 32) == 0,
              "Implicit rejection matches FIPS 203 J(z || ct_bad)");
    }
}

static void test_ek_and_dk_validation() {
    uint8_t d[32] = {0x11}, z[32] = {0x22}, m[32] = {0x33};
    uint8_t ek[MLKEM512_EK_BYTES], dk[MLKEM512_DK_BYTES];
    uint8_t ct[MLKEM512_CT_BYTES], ss[MLKEM512_SS_BYTES];
    check(mlkem512_keygen_derand(ek, dk, d, z) == MLKEM512_OK, "Validation KeyGen");

    /* Test boundary coefficient == 3329 (0x0D01) in even slot (t0) */
    {
        uint8_t ek_bad[MLKEM512_EK_BYTES];
        std::memcpy(ek_bad, ek, sizeof(ek_bad));
        ek_bad[0] = 0x01;
        ek_bad[1] = static_cast<uint8_t>((ek_bad[1] & 0xF0U) | 0x0DU); /* t0 = 3329 */
        check(mlkem512_check_ek(ek_bad) == MLKEM512_ERR_EK, "check_ek rejects t0 == 3329");
        check(mlkem512_encaps_derand(ct, ss, ek_bad, m) == MLKEM512_ERR_EK,
              "encaps rejects ek with t0 == 3329");
    }

    /* Test boundary coefficient == 3329 (0x0D01) in odd slot (t1) near end of ek[0..767] */
    {
        uint8_t ek_bad[MLKEM512_EK_BYTES];
        std::memcpy(ek_bad, ek, sizeof(ek_bad));
        size_t base = 765; /* last 3-byte triplet in ek[0..767] */
        /* t1 = (ek[base+1] >> 4) | (ek[base+2] << 4) = 0xD01 = 3329 */
        ek_bad[base + 1] = static_cast<uint8_t>((ek_bad[base + 1] & 0x0FU) | 0x10U);
        ek_bad[base + 2] = 0xD0U;
        check(mlkem512_check_ek(ek_bad) == MLKEM512_ERR_EK, "check_ek rejects t1 == 3329");
        check(mlkem512_encaps_derand(ct, ss, ek_bad, m) == MLKEM512_ERR_EK,
              "encaps rejects ek with t1 == 3329");
    }

    /* Test coefficient == 4095 (0x0FFF) */
    {
        uint8_t ek_bad[MLKEM512_EK_BYTES];
        std::memcpy(ek_bad, ek, sizeof(ek_bad));
        ek_bad[30] = 0xFF;
        ek_bad[31] |= 0x0FU;
        check(mlkem512_encaps_derand(ct, ss, ek_bad, m) == MLKEM512_ERR_EK,
              "encaps rejects ek with coeff == 4095");
    }

    /* Test dk H(ek) mismatch check */
    {
        check(mlkem512_encaps_derand(ct, ss, ek, m) == MLKEM512_OK, "Valid encaps before dk test");
        uint8_t dk_bad[MLKEM512_DK_BYTES];
        std::memcpy(dk_bad, dk, sizeof(dk_bad));
        dk_bad[1568] ^= 0x01U; /* corrupt H(ek) */
        check(mlkem512_decaps(ss, ct, dk_bad) == MLKEM512_ERR_DK,
              "decaps rejects corrupted H(ek) in dk");
    }

    /* Test NULL argument guards */
    check(mlkem512_keygen_derand(nullptr, dk, d, z) == MLKEM512_ERR_ARG, "keygen null guard");
    check(mlkem512_encaps_derand(ct, ss, nullptr, m) == MLKEM512_ERR_ARG, "encaps null guard");
    check(mlkem512_decaps(ss, nullptr, dk) == MLKEM512_ERR_ARG, "decaps null guard");
}

static void benchmark_mlkem512() {
    constexpr int ITERS = 200;
    uint8_t d[32] = {0x42}, z[32] = {0x24}, m[32] = {0x88};
    uint8_t ek[MLKEM512_EK_BYTES], dk[MLKEM512_DK_BYTES];
    uint8_t ct[MLKEM512_CT_BYTES], ss[MLKEM512_SS_BYTES];

    using clk = std::chrono::steady_clock;

    auto t0 = clk::now();
    for (int i = 0; i < ITERS; ++i) {
        d[0] = static_cast<uint8_t>(i);
        mlkem512_keygen_derand(ek, dk, d, z);
    }
    auto t1 = clk::now();

    auto t2 = clk::now();
    for (int i = 0; i < ITERS; ++i) {
        m[0] = static_cast<uint8_t>(i);
        mlkem512_encaps_derand(ct, ss, ek, m);
    }
    auto t3 = clk::now();

    auto t4 = clk::now();
    for (int i = 0; i < ITERS; ++i) {
        mlkem512_decaps(ss, ct, dk);
    }
    auto t5 = clk::now();

    double kg_us  = std::chrono::duration<double, std::micro>(t1 - t0).count() / ITERS;
    double enc_us = std::chrono::duration<double, std::micro>(t3 - t2).count() / ITERS;
    double dec_us = std::chrono::duration<double, std::micro>(t5 - t4).count() / ITERS;

    std::printf("\n[BENCH] ML-KEM-512 Host Latency (%d iters, -O2):\n", ITERS);
    std::printf("  KeyGen : %8.2f us\n", kg_us);
    std::printf("  Encaps : %8.2f us\n", enc_us);
    std::printf("  Decaps : %8.2f us\n", dec_us);
}

static void test_fips203_reference_kat() {
    uint8_t d[32], z[32], m[32];
    for (int i = 0; i < 32; ++i) {
        d[i] = static_cast<uint8_t>(i);
        z[i] = static_cast<uint8_t>(i + 32);
        m[i] = static_cast<uint8_t>(i + 64);
    }

    uint8_t ek[MLKEM512_EK_BYTES], dk[MLKEM512_DK_BYTES];
    uint8_t ct[MLKEM512_CT_BYTES], ss_enc[MLKEM512_SS_BYTES], ss_dec[MLKEM512_SS_BYTES];
    uint8_t h[32];

    check(mlkem512_keygen_derand(ek, dk, d, z) == MLKEM512_OK, "KAT KeyGen rc == 0");
    mlkem512_sha3_256(h, ek, sizeof(ek));
    check(bytes_eq_hex(h, 32,
          "82f101ff648063b376e2bb6c5b7455f655a50c2feadade150efa0e0e6f365aea"),
          "KAT SHA3-256(ek) matches FIPS 203");
    mlkem512_sha3_256(h, dk, sizeof(dk));
    check(bytes_eq_hex(h, 32,
          "0bd3f5df01098ac9c29d687c7f1bd0588a5573feeef8f1e3b4573fa7f6ab57c8"),
          "KAT SHA3-256(dk) matches FIPS 203");

    check(mlkem512_encaps_derand(ct, ss_enc, ek, m) == MLKEM512_OK, "KAT Encaps rc == 0");
    mlkem512_sha3_256(h, ct, sizeof(ct));
    check(bytes_eq_hex(h, 32,
          "e3fdddb90255869185c07cdf1c1880b2efe08b6f04da4997b693c0dea61503bd"),
          "KAT SHA3-256(ct) matches FIPS 203");
    check(bytes_eq_hex(ss_enc, 32,
          "14cace3e48771b316676afad2cfcfe8488daaa4fad954e57236caa3f24a42cf7"),
          "KAT ss_enc matches FIPS 203");

    check(mlkem512_decaps(ss_dec, ct, dk) == MLKEM512_OK, "KAT Decaps rc == 0");
    check(std::memcmp(ss_enc, ss_dec, 32) == 0, "KAT ss_dec == ss_enc");

    uint8_t ct_bad[MLKEM512_CT_BYTES];
    std::memcpy(ct_bad, ct, sizeof(ct_bad));
    ct_bad[0] ^= 0x01U;
    uint8_t ss_bad[MLKEM512_SS_BYTES];
    check(mlkem512_decaps(ss_bad, ct_bad, dk) == MLKEM512_OK, "KAT bad ct Decaps rc == 0");
    check(bytes_eq_hex(ss_bad, 32,
          "32ee1fb3f7bd2915218e9c1b2d0d2da88f0edce6804278bab3a6123c5bb64fc4"),
          "KAT ss_bad matches FIPS 203 J(z || ct_bad)");
}

int main() {
    test_nist_fips202_vectors();
    test_fips203_reference_kat();
    test_mlkem512_roundtrip_and_determinism();
    test_fips203_implicit_rejection();
    test_ek_and_dk_validation();
    benchmark_mlkem512();

    std::printf("\n[SUMMARY] Passed: %d, Failed: %d\n", g_pass_count, g_fail_count);
    return (g_fail_count == 0) ? 0 : 1;
}
