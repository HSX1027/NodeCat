/**
 * @file cpet_ota_guest.cpp
 * @brief TF 卡 / 16MB `/ailib` 动态客体固件槽（`ota_1` `.cpfw`）管理器实现
 */

#include "cpet_ota_guest.h"
#include <stdio.h>
#include <string.h>

void cpet_ota_guest_init(cpet_ota_guest_mgr_t* mgr) {
    if (!mgr) return;
    memset(mgr, 0, sizeof(*mgr));
    mgr->active_boot_slot = OTA_BOOT_SLOT_OTA0_BASE;
}

bool cpet_ota_guest_pack_header(const pet_identity_record_t* id,
                                const char* fw_name,
                                uint16_t hw_flags,
                                const uint8_t* payload,
                                uint32_t payload_size,
                                cpfw_header_t* out_hdr) {
    if (!id || !id->valid || !payload || payload_size == 0 ||
        payload_size > CPFW_MAX_PAYLOAD_BYTES || !out_hdr) {
        return false;
    }
    memset(out_hdr, 0, sizeof(*out_hdr));
    memcpy(out_hdr->magic, CPFW_MAGIC_STR, 4);
    out_hdr->version = CPFW_VERSION;
    out_hdr->hw_flags = hw_flags;
    snprintf(out_hdr->fw_name, sizeof(out_hdr->fw_name), "%s",
             (fw_name && fw_name[0]) ? fw_name : "guest_fw");
    out_hdr->payload_size = payload_size;

    pet_sha256(payload, payload_size, out_hdr->payload_sha256);
    if (!pet_identity_sign(id, out_hdr->payload_sha256, CPET_ID_HASH_LEN, out_hdr->signature)) {
        return false;
    }
    return true;
}

cpfw_err_t cpet_ota_guest_stage_and_activate(cpet_ota_guest_mgr_t* mgr,
                                             const pet_identity_record_t* id,
                                             const cpfw_header_t* hdr,
                                             const uint8_t* payload,
                                             uint32_t payload_size) {
    if (!mgr || !id || !id->valid || !hdr || !payload) {
        return CPFW_ERR_NULL;
    }
    if (memcmp(hdr->magic, CPFW_MAGIC_STR, 4) != 0 ||
        hdr->version != CPFW_VERSION ||
        hdr->payload_size == 0 ||
        hdr->payload_size > CPFW_MAX_PAYLOAD_BYTES ||
        hdr->payload_size != payload_size) {
        return CPFW_ERR_HEADER;
    }

    /* 1. 强制校验 rev A3 硬件共存契约（P5 保持 PICO 上电 + KEY3 长按回退 ota_0 + 引脚安全） */
    if ((hdr->hw_flags & CPFW_REQUIRED_FLAGS) != CPFW_REQUIRED_FLAGS) {
        return CPFW_ERR_HW_CONTRACT;
    }

    /* 2. 校验载荷 SHA-256 摘要 */
    uint8_t calc_hash[CPET_ID_HASH_LEN];
    pet_sha256(payload, payload_size, calc_hash);
    if (memcmp(calc_hash, hdr->payload_sha256, CPET_ID_HASH_LEN) != 0) {
        return CPFW_ERR_HASH_MISMATCH;
    }

    /* 3. 校验签名 */
    if (!pet_identity_verify(id->pubkey, hdr->payload_sha256, CPET_ID_HASH_LEN, hdr->signature)) {
        return CPFW_ERR_SIG_INVALID;
    }

    /* 4. SHA-256 缓存免擦写守卫：若 ota_1 中已有完全相同的固件镜像，跳过 Flash 擦写 */
    if (mgr->ota1_has_valid_image &&
        memcmp(mgr->ota1_cached_sha256, calc_hash, CPET_ID_HASH_LEN) == 0) {
        mgr->last_skipped_flash_write = true;
        mgr->cache_hit_count++;
    } else {
        mgr->last_skipped_flash_write = false;
        mgr->flash_erase_write_count++;
        memcpy(mgr->ota1_cached_sha256, calc_hash, CPET_ID_HASH_LEN);
        snprintf(mgr->ota1_fw_name, sizeof(mgr->ota1_fw_name), "%s", hdr->fw_name);
        mgr->ota1_has_valid_image = true;
    }

    mgr->active_boot_slot = OTA_BOOT_SLOT_OTA1_GUEST;
    return CPFW_OK;
}

void cpet_ota_guest_return_to_base(cpet_ota_guest_mgr_t* mgr, bool is_crash_rollback) {
    if (!mgr) return;
    mgr->active_boot_slot = OTA_BOOT_SLOT_OTA0_BASE;
    if (is_crash_rollback) {
        mgr->rollback_to_ota0_count++;
    }
}
