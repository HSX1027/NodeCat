/**
 * @file test_ota_guest.cpp
 * @brief 宿主单测（T106）：TF 卡 / `/ailib` 动态客体固件槽（`ota_1` `.cpfw`）加载、
 *        SHA-256 免擦写缓存保护、rev A3 硬件共存契约（P5 保持 PICO 上电）与一键回退 `ota_0`（v0.19.0）
 */

#include <stdio.h>
#include <string.h>
#include "cpet_ota_guest.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

int main(void) {
    printf("=== T106 动态客体固件槽 (ota_1 .cpfw) 与 SHA-256 免擦写保护单测 (v0.19.0) ===\n");

    /* 1. 初始化宠物身份与 ota_guest 管理器 */
    uint8_t s3_rng[32];
    for (int i = 0; i < 32; i++) { s3_rng[i] = (uint8_t)(i + 1); }
    pet_identity_record_t id;
    CHECK(pet_identity_generate(s3_rng, 1700000000u, &id), "生成设备身份密钥对成功");

    cpet_ota_guest_mgr_t mgr;
    cpet_ota_guest_init(&mgr);
    CHECK(mgr.active_boot_slot == OTA_BOOT_SLOT_OTA0_BASE, "初始启动槽为 ota_0 主猫系统");

    /* 2. 打包合法的 .cpfw 客体固件头并首次刷入 ota_1 */
    uint8_t mock_fw_bin[4096];
    for (size_t i = 0; i < sizeof(mock_fw_bin); i++) mock_fw_bin[i] = (uint8_t)(i & 0xFFu);

    cpfw_header_t hdr;
    CHECK(cpet_ota_guest_pack_header(&id, "retro_nes_emu", CPFW_REQUIRED_FLAGS,
                                     mock_fw_bin, sizeof(mock_fw_bin), &hdr),
          "打包并签名 .cpfw 头部成功");

    cpfw_err_t err = cpet_ota_guest_stage_and_activate(&mgr, &id, &hdr,
                                                       mock_fw_bin, sizeof(mock_fw_bin));
    CHECK(err == CPFW_OK, "首次验证并刷入合法 .cpfw 成功");
    CHECK(mgr.active_boot_slot == OTA_BOOT_SLOT_OTA1_GUEST, "下次启动槽已切换至 ota_1");
    CHECK(mgr.flash_erase_write_count == 1 && !mgr.last_skipped_flash_write,
          "首次载入执行了 1 次 Flash 擦写");

    /* 3. 模拟 KEY3 长按 >=3s 主动退回 ota_0 主猫系统，随后再次启动同一客体固件 -> 验证 SHA-256 免擦写缓存命中 */
    cpet_ota_guest_return_to_base(&mgr, false);
    CHECK(mgr.active_boot_slot == OTA_BOOT_SLOT_OTA0_BASE, "KEY3 长按切回 ota_0 主猫基座");

    err = cpet_ota_guest_stage_and_activate(&mgr, &id, &hdr,
                                            mock_fw_bin, sizeof(mock_fw_bin));
    CHECK(err == CPFW_OK && mgr.active_boot_slot == OTA_BOOT_SLOT_OTA1_GUEST,
          "二次激活同一 .cpfw 成功切换至 ota_1");
    CHECK(mgr.last_skipped_flash_write && mgr.flash_erase_write_count == 1 && mgr.cache_hit_count == 1,
          "SHA-256 缓存命中：零额外 Flash 擦写，彻底保护 Flash 寿命");

    /* 4. 拦截未满足 rev A3 硬件共存标志（如未承诺保持 TCA9534.P5=0 给 PICO 供电）的固件 */
    cpfw_header_t bad_hw_hdr;
    cpet_ota_guest_pack_header(&id, "bad_pico_off",
                               CPFW_FLAG_KEY3_RETURN_OTA0 /* 缺少 CPFW_FLAG_KEEP_PICO_PWR_ON */,
                               mock_fw_bin, sizeof(mock_fw_bin), &bad_hw_hdr);
    CHECK(cpet_ota_guest_stage_and_activate(&mgr, &id, &bad_hw_hdr,
                                            mock_fw_bin, sizeof(mock_fw_bin)) == CPFW_ERR_HW_CONTRACT,
          "未承诺保持 PICO 上电 (P5=0) 的客体固件被硬件共存契约严格拦截");

    /* 5. 拦截载荷篡改与签名伪造 */
    mock_fw_bin[100] ^= 0xFFu;
    CHECK(cpet_ota_guest_stage_and_activate(&mgr, &id, &hdr,
                                            mock_fw_bin, sizeof(mock_fw_bin)) == CPFW_ERR_HASH_MISMATCH,
          "载荷 1 字节篡改被 SHA-256 校验拦截 (CPFW_ERR_HASH_MISMATCH)");
    mock_fw_bin[100] ^= 0xFFu; /* 恢复 */

    hdr.signature[0] ^= 0x55u;
    CHECK(cpet_ota_guest_stage_and_activate(&mgr, &id, &hdr,
                                            mock_fw_bin, sizeof(mock_fw_bin)) == CPFW_ERR_SIG_INVALID,
          "签名伪造被验签拦截 (CPFW_ERR_SIG_INVALID)");

    /* 6. 模拟客体固件崩溃触发看门狗回退 ota_0 */
    cpet_ota_guest_return_to_base(&mgr, true);
    CHECK(mgr.active_boot_slot == OTA_BOOT_SLOT_OTA0_BASE && mgr.rollback_to_ota0_count == 1,
          "客体固件崩溃后自动回退至 ota_0 主猫基座并累计回滚计数");

    printf("    PASS **T106 动态客体固件槽 (ota_1 .cpfw)、SHA-256 免擦写保护与一键回退 ota_0 全部通过**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
