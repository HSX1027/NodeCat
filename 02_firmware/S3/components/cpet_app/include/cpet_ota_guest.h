/**
 * @file cpet_ota_guest.h
 * @brief TF 卡 / 16MB `/ailib` 动态客体固件槽（`ota_1` `.cpfw`）管理器（v0.19.0）
 *
 * 架构与安全设计：
 *   1. 双分区隔离：
 *      - `ota_0` (`0x020000`, 4MB)：永不覆写的黄金 CyberPet 主猫系统。
 *      - `ota_1` (`0x420000`, 4MB)：动态客体固件槽（存放从 `/sdcard/firmwares/` 或 `/ailib/firmwares/` 载入的 `.cpfw` 专属固件）。
 *   2. Flash 寿命保护（SHA-256 缓存比对）：
 *      - 每次请求启动 `.cpfw` 前，先计算镜像 SHA-256 并与当前 `ota_1` 已烧录的缓存摘要对比；
 *      - 若 SHA-256 一致，**跳过 Flash 擦写**（`skipped_flash_write = true`），直接切换启动槽，彻底避免频繁擦穿 Flash。
 *   3. rev A3 硬件共存契约与一键回家（回退 `ota_0`）：
 *      - 强制校验 `.cpfw` 头部声明遵守 `rev A3` 硬件铁律（保持 `TCA9534.P5 = 0` 不给 PICO 断电、知晓无蜂鸣器/无喇叭、支持 `KEY3` 长按返回 `ota_0`）；
 *      - 任何客体固件崩溃重启或用户长按 `KEY3 >= 3s`，立即调用 `cpet_ota_guest_return_to_base()` 切回 `ota_0` 主猫系统。
 */

#ifndef CPET_OTA_GUEST_H
#define CPET_OTA_GUEST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "pet_identity.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CPFW_MAGIC_STR         "CPFW"
#define CPFW_VERSION           1u
#define CPFW_MAX_PAYLOAD_BYTES (4u * 1024u * 1024u)
#define CPFW_NAME_MAX          32
#ifndef CPET_ID_HASH_LEN
#define CPET_ID_HASH_LEN       32u
#endif

/* `.cpfw` 硬件共存标志位（必须全部置位才允许刷入 ota_1） */
#define CPFW_FLAG_KEEP_PICO_PWR_ON  (1u << 0) /**< 承诺保持 TCA9534 P5=0（PICO 不断电） */
#define CPFW_FLAG_KEY3_RETURN_OTA0  (1u << 1) /**< 承诺响应 KEY3 长按切回 ota_0 */
#define CPFW_FLAG_REV_A3_PIN_SAFE   (1u << 2) /**< 承诺遵守 rev A3 引脚与无蜂鸣器边界 */
#define CPFW_REQUIRED_FLAGS         (CPFW_FLAG_KEEP_PICO_PWR_ON | CPFW_FLAG_KEY3_RETURN_OTA0 | CPFW_FLAG_REV_A3_PIN_SAFE)

#pragma pack(push, 1)
typedef struct {
    char     magic[4];                      /**< "CPFW" */
    uint16_t version;                       /**< 1 */
    uint16_t hw_flags;                      /**< 必须包含 CPFW_REQUIRED_FLAGS */
    char     fw_name[CPFW_NAME_MAX];        /**< 客体固件名称 */
    uint32_t payload_size;                  /**< 固件载荷字节数 (<= 4MB) */
    uint8_t  payload_sha256[CPET_ID_HASH_LEN]; /**< 载荷 SHA-256 摘要 */
    uint8_t  signature[CPET_ID_SIG_LEN];    /**< 设备/开发者签名 */
} cpfw_header_t;
#pragma pack(pop)

typedef enum {
    CPFW_OK                    = 0,
    CPFW_ERR_NULL              = -1,
    CPFW_ERR_HEADER            = -2, /**< 魔数、版本或尺寸非法 */
    CPFW_ERR_HW_CONTRACT       = -3, /**< 未满足 rev A3 硬件共存标志（如未承诺保持 P5 低电平） */
    CPFW_ERR_HASH_MISMATCH     = -4, /**< 载荷 SHA-256 摘要不匹配 */
    CPFW_ERR_SIG_INVALID       = -5, /**< 签名校验失败 */
} cpfw_err_t;

typedef enum {
    OTA_BOOT_SLOT_OTA0_BASE  = 0, /**< 主猫系统槽 (ota_0) */
    OTA_BOOT_SLOT_OTA1_GUEST = 1, /**< 动态客体固件槽 (ota_1) */
} ota_boot_slot_t;

typedef struct {
    ota_boot_slot_t active_boot_slot;
    bool            ota1_has_valid_image;
    char            ota1_fw_name[CPFW_NAME_MAX];
    uint8_t         ota1_cached_sha256[CPET_ID_HASH_LEN];
    uint32_t        flash_erase_write_count;
    uint32_t        cache_hit_count;
    uint32_t        rollback_to_ota0_count;
    bool            last_skipped_flash_write;
} cpet_ota_guest_mgr_t;

void cpet_ota_guest_init(cpet_ota_guest_mgr_t* mgr);

/**
 * @brief 打包并签名生成 `.cpfw` 头部（供工具或测试构造合法客体固件包）。
 */
bool cpet_ota_guest_pack_header(const pet_identity_record_t* id,
                                const char* fw_name,
                                uint16_t hw_flags,
                                const uint8_t* payload,
                                uint32_t payload_size,
                                cpfw_header_t* out_hdr);

/**
 * @brief 校验 `.cpfw` 镜像并将载荷按需刷入 `ota_1`（带 SHA-256 缓存免擦写保护），随后将下次启动槽设为 `ota_1`。
 */
cpfw_err_t cpet_ota_guest_stage_and_activate(cpet_ota_guest_mgr_t* mgr,
                                             const pet_identity_record_t* id,
                                             const cpfw_header_t* hdr,
                                             const uint8_t* payload,
                                             uint32_t payload_size);

/**
 * @brief 紧急或主动切回 `ota_0` 主猫基座系统（由 KEY3 长按 >=3s 或客体崩溃看门狗触发）。
 */
void cpet_ota_guest_return_to_base(cpet_ota_guest_mgr_t* mgr, bool is_crash_rollback);

#ifdef __cplusplus
}
#endif

#endif /* CPET_OTA_GUEST_H */
