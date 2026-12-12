#ifndef CPET_PIN_LOCK_H
#define CPET_PIN_LOCK_H

/**
 * @file pin_lock.h
 * @brief 4-6 位数字 PIN 锁屏鉴权核心（纯 C/C++，零外部依赖，宿主/ESP32 逐字节一致）
 *
 * 安全红线：
 *   1. 严禁明文存储 PIN：采用 SHA256_iter(salt[16] || pin, 1000) 单向派生；
 *   2. 严禁进入 cpet_config_t JSON、SandboxVM、HardwareHal 或 AI 上下文；
 *   3. 仅通过定长二进制 blob（pin_auth_blob_t）供 S3/main 独立存入 NVS "cpet_cfg"/"pin_auth"；
 *   4. 恒定时间比对，连错 5 次触发 30s 冷却锁定，提供串口救援清除接口。
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PIN_LOCK_MIN_LEN     4u
#define PIN_LOCK_MAX_LEN     6u
#define PIN_LOCK_SALT_LEN    16u
#define PIN_LOCK_HASH_LEN    32u
#define PIN_LOCK_ITERATIONS  1000u
#define PIN_LOCK_MAX_FAIL    5u
#define PIN_LOCK_LOCKOUT_MS  30000u

#define PIN_AUTH_MAGIC       0x50494E31u /* "PIN1" */
#define PIN_AUTH_VERSION     1u
#define PIN_AUTH_BLOB_SIZE   68u

typedef enum {
    PIN_VERIFY_OK = 0,          /* 密码校验通过 */
    PIN_VERIFY_DISABLED,        /* 未启用 PIN（可直接解锁） */
    PIN_VERIFY_BAD_FORMAT,      /* 格式非法（非 4-6 位纯数字，不计失败次数） */
    PIN_VERIFY_WRONG,           /* 密码错误（已累加 fail_cnt） */
    PIN_VERIFY_LOCKED_OUT       /* 处于 30s 冷却锁定中 */
} pin_verify_result_t;

typedef struct {
    uint32_t magic;
    uint8_t  version;
    uint8_t  enabled;
    uint8_t  reserved[2];
    uint8_t  salt[PIN_LOCK_SALT_LEN];
    uint8_t  hash[PIN_LOCK_HASH_LEN];
    uint32_t fail_cnt;
    uint32_t lockout_rem_ms;
} pin_auth_blob_t;

typedef struct {
    bool     enabled;
    uint8_t  pin_len;           /* 4..6 位（默认 6） */
    uint8_t  salt[PIN_LOCK_SALT_LEN];
    uint8_t  hash[PIN_LOCK_HASH_LEN];
    uint32_t fail_cnt;
    uint32_t lockout_rem_ms;
    uint32_t prng_state;
} pin_lock_t;

/** 初始化为默认关闭状态 */
void pin_lock_init(pin_lock_t* st);

/** 注入额外随机熵（设备侧可传入 esp_random()，宿主测试可传固定种子） */
void pin_lock_seed(pin_lock_t* st, uint32_t seed);

/** 校验格式：长度 4..6 且全为 ASCII '0'..'9' */
bool pin_lock_is_valid_format(const char* pin);

/**
 * @brief 设置或修改 PIN（4-6 位数字），启用 PIN 保护并重置失败计数。
 * @param salt_override 若非 NULL 则使用指定 16B salt（便于确定性测试）；NULL 时内部生成。
 */
bool pin_lock_set(pin_lock_t* st, const char* pin, const uint8_t salt_override[PIN_LOCK_SALT_LEN]);

/** 验证 PIN（恒定时间比对；连错 5 次触发 30s 冷却锁定） */
pin_verify_result_t pin_lock_verify(pin_lock_t* st, const char* pin);

/** 推进冷却倒计时（毫秒）；归零后自动解除锁定并清零 fail_cnt */
void pin_lock_tick(pin_lock_t* st, uint32_t dt_ms);

/** 强制清除 PIN 与锁定状态（供串口救援通道防锁死，或用户校验后关闭 PIN） */
void pin_lock_force_clear(pin_lock_t* st);

/** 状态查询 */
bool     pin_lock_is_enabled(const pin_lock_t* st);
uint8_t  pin_lock_length(const pin_lock_t* st);
bool     pin_lock_is_locked_out(const pin_lock_t* st);
uint32_t pin_lock_lockout_rem_ms(const pin_lock_t* st);
uint32_t pin_lock_fail_count(const pin_lock_t* st);

/** 定长二进制 blob（68 字节，小端）序列化/反序列化，供 NVS 持久化 */
bool pin_lock_serialize(const pin_lock_t* st, uint8_t* out, size_t cap, size_t* out_len);
bool pin_lock_deserialize(pin_lock_t* st, const uint8_t* data, size_t len);

/** 暴露纯 C SHA-256 供测试向量核验 */
void pin_sha256(const uint8_t* data, size_t len, uint8_t out_hash[32]);

#ifdef __cplusplus
}
#endif

#endif /* CPET_PIN_LOCK_H */
