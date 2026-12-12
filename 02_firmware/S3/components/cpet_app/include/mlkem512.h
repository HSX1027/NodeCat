/**
 * @file mlkem512.h
 * @brief Standalone, zero-dependency NIST FIPS 203 ML-KEM-512 (Kyber-512) pure C API.
 *
 * Strictly conforms to NIST FIPS 203 (Final) parameter set ML-KEM-512:
 *   n = 256, q = 3329, k = 2, eta1 = 3, eta2 = 2, du = 10, dv = 4.
 * Designed for ESP32-S3 with low stack footprint and constant-time secret operations.
 */

#ifndef MLKEM512_H
#define MLKEM512_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** ML-KEM-512 parameter constants (NIST FIPS 203 Table 2). */
#define MLKEM512_K          2
#define MLKEM512_N          256
#define MLKEM512_Q          3329
#define MLKEM512_ETA1       3
#define MLKEM512_ETA2       2
#define MLKEM512_DU         10
#define MLKEM512_DV         4

#define MLKEM512_SYMBYTES   32
#define MLKEM512_EK_BYTES   800
#define MLKEM512_DK_BYTES   1632
#define MLKEM512_CT_BYTES   768
#define MLKEM512_SS_BYTES   32

/** Return codes. */
#define MLKEM512_OK         0
#define MLKEM512_ERR_ARG    (-1)
#define MLKEM512_ERR_EK     (-2)
#define MLKEM512_ERR_DK     (-3)

/**
 * @brief Deterministic ML-KEM-512 key generation (FIPS 203 Algorithm 16: ML-KEM.KeyGen_internal).
 *
 * @param[out] ek  Encapsulation key (public key), 800 bytes.
 * @param[out] dk  Decapsulation key (secret key), 1632 bytes.
 * @param[in]  d   32-byte random seed for K-PKE.KeyGen.
 * @param[in]  z   32-byte random seed for implicit rejection.
 * @return MLKEM512_OK (0) on success, negative on error.
 */
int mlkem512_keygen_derand(uint8_t ek[MLKEM512_EK_BYTES],
                           uint8_t dk[MLKEM512_DK_BYTES],
                           const uint8_t d[MLKEM512_SYMBYTES],
                           const uint8_t z[MLKEM512_SYMBYTES]);

/**
 * @brief Randomized ML-KEM-512 key generation (FIPS 203 Algorithm 19).
 *
 * @param[out] ek      Encapsulation key, 800 bytes.
 * @param[out] dk      Decapsulation key, 1632 bytes.
 * @param[in]  rand64  64-byte true random input (d = rand64[0..31], z = rand64[32..63]).
 * @return MLKEM512_OK (0) on success, negative on error.
 */
int mlkem512_keygen(uint8_t ek[MLKEM512_EK_BYTES],
                    uint8_t dk[MLKEM512_DK_BYTES],
                    const uint8_t rand64[64]);

/**
 * @brief Validate ML-KEM-512 encapsulation key modulus (FIPS 203 Section 7.2).
 *
 * Verifies all 512 12-bit coefficients in ek[0..767] are strictly less than q = 3329.
 *
 * @param[in] ek  Encapsulation key, 800 bytes.
 * @return MLKEM512_OK (0) if valid, MLKEM512_ERR_EK (-2) if any coefficient >= 3329.
 */
int mlkem512_check_ek(const uint8_t ek[MLKEM512_EK_BYTES]);

/**
 * @brief Deterministic ML-KEM-512 encapsulation (FIPS 203 Algorithm 17: ML-KEM.Encaps_internal).
 *
 * Performs FIPS 203 encapsulation key modulus check before encrypting.
 *
 * @param[out] ct  Ciphertext, 768 bytes.
 * @param[out] ss  Shared secret, 32 bytes.
 * @param[in]  ek  Encapsulation key, 800 bytes.
 * @param[in]  m   32-byte message seed.
 * @return MLKEM512_OK (0) on success, MLKEM512_ERR_EK (-2) if ek is invalid.
 */
int mlkem512_encaps_derand(uint8_t ct[MLKEM512_CT_BYTES],
                           uint8_t ss[MLKEM512_SS_BYTES],
                           const uint8_t ek[MLKEM512_EK_BYTES],
                           const uint8_t m[MLKEM512_SYMBYTES]);

/**
 * @brief Randomized ML-KEM-512 encapsulation (FIPS 203 Algorithm 20).
 *
 * @param[out] ct      Ciphertext, 768 bytes.
 * @param[out] ss      Shared secret, 32 bytes.
 * @param[in]  ek      Encapsulation key, 800 bytes.
 * @param[in]  rand32  32-byte true random input.
 * @return MLKEM512_OK (0) on success, negative on error.
 */
int mlkem512_encaps(uint8_t ct[MLKEM512_CT_BYTES],
                    uint8_t ss[MLKEM512_SS_BYTES],
                    const uint8_t ek[MLKEM512_EK_BYTES],
                    const uint8_t rand32[MLKEM512_SYMBYTES]);

/**
 * @brief ML-KEM-512 decapsulation with implicit rejection (FIPS 203 Algorithm 18 / 21).
 *
 * Validates dk hash consistency (H(ek) == dk[1568..1599]). On ciphertext mismatch,
 * returns MLKEM512_OK with pseudorandom shared secret J(z || ct) in constant time.
 *
 * @param[out] ss  Shared secret, 32 bytes.
 * @param[in]  ct  Ciphertext, 768 bytes.
 * @param[in]  dk  Decapsulation key, 1632 bytes.
 * @return MLKEM512_OK (0) on success, negative if arguments/dk hash check fail.
 */
int mlkem512_decaps(uint8_t ss[MLKEM512_SS_BYTES],
                    const uint8_t ct[MLKEM512_CT_BYTES],
                    const uint8_t dk[MLKEM512_DK_BYTES]);

/**
 * @brief Standalone FIPS 202 SHA3 / SHAKE primitives (exposed for testing and reuse).
 */
void mlkem512_sha3_256(uint8_t out[32], const uint8_t *in, size_t inlen);
void mlkem512_sha3_512(uint8_t out[64], const uint8_t *in, size_t inlen);
void mlkem512_shake128(uint8_t *out, size_t outlen, const uint8_t *in, size_t inlen);
void mlkem512_shake256(uint8_t *out, size_t outlen, const uint8_t *in, size_t inlen);

#ifdef __cplusplus
}
#endif

#endif /* MLKEM512_H */
