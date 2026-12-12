/**
 * @file test_config_store.cpp
 * @brief 宿主单测：系统级配置存储（默认自称“猫”、对用户恒称“人”、JSON 序列化与 setup.json 导入）
 */

#include <stdio.h>
#include <string.h>
#include "config_store.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

int main(void) {
    cpet_config_t cfg;
    config_store_init_defaults(&cfg);

    /* 1. 默认人设契约：未取名时自称“猫”，对用户恒称“人” */
    CHECK(cfg.pet_name[0] == '\0', "默认 pet_name 为空");
    CHECK(strcmp(config_store_effective_pet_name(&cfg), "猫") == 0, "未取名时自称单字'猫'");
    CHECK(strcmp(config_store_owner_call(&cfg), "人") == 0, "对用户称呼恒为单字'人'");
    CHECK(strcmp(config_store_owner_call(nullptr), "人") == 0, "空指针亦返回'人'");
    CHECK(cfg.first_meet_done == false, "默认未完成首次见面");
    CHECK(cfg.tts_enabled == true, "默认开启蓝牙 TTS");
    CHECK(cfg.bt_chime_enabled == true, "默认开启蓝牙连机提示音");
    CHECK(cfg.led_enabled == true, "默认开启全局 LED 开关");
    CHECK(cfg.ai_enabled == true, "默认开启全局 AI 开关");
    CHECK(cfg.show_build_trace == true, "默认开启自编程进度展示");
    CHECK(cfg.brightness == 200, "默认亮度 200");
    CHECK(cfg.daily_proactive_cap == 12, "默认每日主动上限 12");
    CHECK(cfg.daily_daydream_cap == 6, "默认每日白日梦上限 6");
    CHECK(cfg.poke_fx.mode == CPET_POKE_ALL, "默认 poke_fx.mode 为 ALL(6)");
    CHECK(cfg.poke_fx.vib_pattern == CPET_VIB_SINGLE, "默认 poke_fx.vib_pattern 为 SINGLE(0)");
    CHECK(cfg.poke_fx.vib_level == CPET_VIB_MEDIUM, "默认 poke_fx.vib_level 为 MEDIUM(1)");
    CHECK(config_store_vib_level_mv(cfg.poke_fx.vib_level) == 2800, "默认 MEDIUM 对应 2800mV");
    CHECK(cfg.poke_fx.led_rgb == 0x34D399u, "默认 poke_fx.led_rgb 为 0x34D399");
    CHECK(cfg.poke_fx.led_style == CPET_POKE_LED_PULSE, "默认 poke_fx.led_style 为 PULSE(0)");
    CHECK(cfg.poke_fx.screen_style == CPET_POKE_SCR_STAR, "默认 poke_fx.screen_style 为 STAR(1)");
    CHECK(cfg.poke_fx.screen_text[0] == '\0', "默认 poke_fx.screen_text 为空串");
    CHECK(cfg.pet_pal == 1, "默认 pet_pal 为 1 (奶油白)");
    CHECK(cfg.ai_perm_mode == 1, "默认 ai_perm_mode 为 1 (标准)");

    /* 2. 取名与空白清理 */
    CHECK(config_store_set_pet_name(&cfg, "  煤球\r\n "), "设置名字成功");
    CHECK(strcmp(cfg.pet_name, "煤球") == 0, "去除首尾空白与控制字符");
    CHECK(strcmp(config_store_effective_pet_name(&cfg), "煤球") == 0, "取名后自称新名字");
    CHECK(config_store_set_pet_name(&cfg, "   "), "设纯空白名字");
    CHECK(strcmp(config_store_effective_pet_name(&cfg), "猫") == 0, "清空后退回自称'猫'");

    /* 3. Pet ID 格式守卫与只写保护 */
    CHECK(!config_store_set_pet_id(&cfg, "INVALID-ID", false), "拒绝非法格式 Pet ID");
    CHECK(!config_store_set_pet_id(&cfg, "CP-1234-5678-9012", false), "拒绝含 0/1/8/9 的非 Base32 字符");
    CHECK(config_store_set_pet_id(&cfg, "CP-ABCD-EFGH-2345", false), "接受合法 Base32 Pet ID");
    CHECK(!config_store_set_pet_id(&cfg, "CP-ZZZZ-ZZZZ-ZZZZ", false), "已有 Pet ID 时 force=false 拒绝覆盖");
    CHECK(strcmp(cfg.pet_id, "CP-ABCD-EFGH-2345") == 0, "原 Pet ID 保持不变");
    CHECK(config_store_set_pet_id(&cfg, "CP-ZZZZ-ZZZZ-ZZZZ", true), "force=true 允许恢复备份覆盖");

    /* 4. JSON 往返与防篡改（企图将 owner_call 改为“主人”必须被强制拉回“人”） */
    config_store_set_pet_name(&cfg, "小黑");
    cfg.first_meet_done = true;
    cfg.apikey_verified = true;
    cfg.bt_chime_enabled = false;
    cfg.led_enabled = false;
    cfg.ai_enabled = false;
    cfg.show_build_trace = false;
    cfg.poke_fx.mode = CPET_POKE_VIB_LED;
    cfg.poke_fx.vib_pattern = CPET_VIB_DOUBLE;
    cfg.poke_fx.vib_level = CPET_VIB_STRONG;
    cfg.poke_fx.led_rgb = 0x38BDF8u;
    cfg.poke_fx.led_style = CPET_POKE_LED_FLASH;
    cfg.poke_fx.screen_style = CPET_POKE_SCR_PAW;
    snprintf(cfg.poke_fx.screen_text, sizeof(cfg.poke_fx.screen_text), "自习加油");
    cfg.pet_pal = 2;
    cfg.ai_perm_mode = 2;
    char jbuf[1024];
    CHECK(config_store_to_json(&cfg, jbuf, sizeof(jbuf)), "序列化 JSON 成功");
    cpet_config_t rt;
    CHECK(config_store_from_json(&rt, jbuf, strlen(jbuf)), "往返反序列化 JSON 成功");
    CHECK(rt.pet_pal == 2, "往返保留 pet_pal=2");
    CHECK(rt.ai_perm_mode == 2, "往返保留 ai_perm_mode=2");
    CHECK(rt.bt_chime_enabled == false, "往返保留 bt_chime_enabled=false");
    CHECK(rt.led_enabled == false, "往返保留 led_enabled=false");
    CHECK(rt.ai_enabled == false, "往返保留 ai_enabled=false");
    CHECK(rt.show_build_trace == false, "往返保留 show_build_trace=false");
    CHECK(rt.poke_fx.mode == CPET_POKE_VIB_LED, "往返保留 poke_fx.mode");
    CHECK(rt.poke_fx.vib_pattern == CPET_VIB_DOUBLE, "往返保留 poke_fx.vib_pattern");
    CHECK(rt.poke_fx.vib_level == CPET_VIB_STRONG, "往返保留 poke_fx.vib_level");
    CHECK(rt.poke_fx.led_rgb == 0x38BDF8u, "往返保留 poke_fx.led_rgb");
    CHECK(rt.poke_fx.led_style == CPET_POKE_LED_FLASH, "往返保留 poke_fx.led_style");
    CHECK(rt.poke_fx.screen_style == CPET_POKE_SCR_PAW, "往返保留 poke_fx.screen_style");
    CHECK(strcmp(rt.poke_fx.screen_text, "自习加油") == 0, "往返保留 poke_fx.screen_text");

    const char* tampered =
        "{\"pet_id\":\"CP-ABCD-EFGH-2345\",\"pet_name\":\"咪咪\","
        "\"owner_call\":\"主人\",\"brightness\":999,\"daily_proactive_cap\":0,\"ai_perm_mode\":99}";
    cpet_config_t restored;
    CHECK(config_store_from_json(&restored, tampered, strlen(tampered)), "反序列化篡改 JSON 成功");
    CHECK(strcmp(restored.owner_call, "人") == 0, "owner_call 强制锁定为'人'，拒绝'主人'");
    CHECK(strcmp(config_store_owner_call(&restored), "人") == 0, "访问器恒为'人'");
    CHECK(strcmp(config_store_effective_pet_name(&restored), "咪咪") == 0, "恢复名字咪咪");
    CHECK(restored.brightness == 255, "越界亮度夹紧到 255");
    CHECK(restored.daily_proactive_cap == 1, "过低配额夹紧到 1");

    /* 5. TF 卡 setup.json 解析 */
    const char* setup_txt =
        "{\"ssid\":\"HomeWiFi\",\"pass\":\"12345678\","
        "\"apikey\":\"sk-deepseek-test\",\"asr_key\":\"sf-test\",\"pet_name\":\"年糕\"}";
    cpet_setup_import_t imp;
    CHECK(config_store_parse_setup_json(setup_txt, strlen(setup_txt), &imp), "解析 setup.json 成功");
    CHECK(imp.has_ssid && strcmp(imp.ssid, "HomeWiFi") == 0, "提取 SSID");
    CHECK(strcmp(imp.pass, "12345678") == 0, "提取密码");
    CHECK(imp.has_apikey && strcmp(imp.apikey, "sk-deepseek-test") == 0, "提取 DeepSeek Key");
    CHECK(imp.has_asr_key && strcmp(imp.asr_key, "sf-test") == 0, "提取 ASR/TTS Key");
    CHECK(imp.has_pet_name && strcmp(imp.pet_name, "年糕") == 0, "提取预设猫名");

    CHECK(!config_store_parse_setup_json("{}", 2, &imp), "空对象返回 false（无任何有效导入项）");
    CHECK(!config_store_parse_setup_json("not-json", 8, &imp), "坏 JSON 返回 false");

    /* 6. 超长/损坏 UTF-8 宠物名边界截断防护 */
    CHECK(config_store_set_pet_name(&cfg, "你现在有点走神，脑子里在想"), "设置超长中文名");
    CHECK(strcmp(cfg.pet_name, "你现在有点走神，脑子") == 0, "按 UTF-8 边界截断为完整汉字");
    const char broken_json[] = "{\"pet_name\":\"\xE4\xBD\xA0\xE7\x8E\xB0\xE5\x9C\xA8\xE6\x9C\x89\xE7\x82\xB9\xE8\xB5\xB0\xE7\xA5\x9E\xEF\xBC\x8C\xE8\x84\x91\xE5\xAD\x90\xE9\"}";
    CHECK(config_store_from_json(&restored, broken_json, sizeof(broken_json) - 1), "加载含半截 UTF-8 的历史 JSON");
    CHECK(strcmp(restored.pet_name, "你现在有点走神，脑子") == 0, "历史 NVS 损坏 UTF-8 自动清洗恢复");
    CHECK(restored.poke_fx.mode == CPET_POKE_ALL && restored.poke_fx.vib_level == CPET_VIB_MEDIUM,
          "无 poke_fx 的旧 NVS JSON 兼容回退默认值");
    CHECK(restored.ai_perm_mode == 1, "旧 JSON 缺失 ai_perm_mode 回退默认 1 (标准)");

    const char* min_json = "{\"ai_perm_mode\":0}";
    CHECK(config_store_from_json(&restored, min_json, strlen(min_json)) && restored.ai_perm_mode == 0,
          "反序列化保留 ai_perm_mode=0 (极简)");
    const char* oob_json = "{\"ai_perm_mode\":99}";
    CHECK(config_store_from_json(&restored, oob_json, strlen(oob_json)) && restored.ai_perm_mode == 2,
          "越界 ai_perm_mode=99 钳位到 2 (创造)");
    CHECK(restored.led_enabled == true && restored.ai_enabled == true && restored.show_build_trace == true,
          "无新开关字段的旧 NVS JSON 兼容回退 true");

    /* 7. poke_fx 局部更新、离散 3 档映射与 UTF-8 安全截断 */
    cpet_config_t pcfg;
    config_store_init_defaults(&pcfg);
    cpet_poke_fx_patch_t patch;
    const char* p1 = "{\"mode\":\"vib_only\",\"vib_pattern\":\"triple\",\"vib_mv\":900}";
    CHECK(config_store_poke_fx_parse_patch(p1, strlen(p1), &patch), "解析 poke_fx 局部补丁 1 (兼容旧 vib_mv)");
    CHECK(config_store_poke_fx_apply_patch(&pcfg.poke_fx, &patch), "应用 poke_fx 局部补丁 1");
    CHECK(pcfg.poke_fx.mode == CPET_POKE_VIB_ONLY, "局部更新 mode=vib_only");
    CHECK(pcfg.poke_fx.vib_pattern == CPET_VIB_TRIPLE, "局部更新 vib_pattern=triple");
    CHECK(pcfg.poke_fx.vib_level == CPET_VIB_SOFT && config_store_vib_level_mv(pcfg.poke_fx.vib_level) == 2300,
          "旧 vib_mv=900 自动就近映射到 SOFT(0=2300mV)");
    CHECK(pcfg.poke_fx.led_rgb == 0x34D399u && pcfg.poke_fx.screen_style == CPET_POKE_SCR_STAR,
          "未提及字段保留默认薄荷青与星芒样式");

    const char* p2 = "{\"vib_mv\":5000,\"led_rgb\":\"#34D399\",\"led_style\":\"flash\",\"screen_style\":\"paw\",\"screen_text\":\"今天也要开心呀！一二三四五六七八九十甲乙丙丁\"}";
    CHECK(config_store_poke_fx_parse_patch(p2, strlen(p2), &patch), "解析 poke_fx 局部补丁 2");
    CHECK(config_store_poke_fx_apply_patch(&pcfg.poke_fx, &patch), "应用 poke_fx 局部补丁 2");
    CHECK(pcfg.poke_fx.mode == CPET_POKE_VIB_ONLY, "未提及 mode 仍保留 vib_only");
    CHECK(pcfg.poke_fx.vib_level == CPET_VIB_STRONG && config_store_vib_level_mv(pcfg.poke_fx.vib_level) == 3300,
          "旧 vib_mv=5000 自动就近映射到 STRONG(2=3300mV)");
    CHECK(pcfg.poke_fx.led_rgb == 0x34D399u, "解析 #RRGGBB 颜色");
    CHECK(pcfg.poke_fx.led_style == CPET_POKE_LED_FLASH, "更新 led_style=flash");
    CHECK(pcfg.poke_fx.screen_style == CPET_POKE_SCR_PAW, "更新 screen_style=paw");
    CHECK(strlen(pcfg.poke_fx.screen_text) < CPET_POKE_TEXT_MAX, "超长文案不越界");
    CHECK(strcmp(pcfg.poke_fx.screen_text, "今天也要开心呀！一二三四五六七") == 0,
          "screen_text 按 UTF-8 字符边界安全截断");

    const char* p2b = "{\"vib_level\":\"soft\",\"screen_style\":\"heart\"}";
    CHECK(config_store_poke_fx_parse_patch(p2b, strlen(p2b), &patch) &&
          config_store_poke_fx_apply_patch(&pcfg.poke_fx, &patch), "解析并应用 vib_level=\"soft\" 与兼容别名 \"heart\"");
    CHECK(pcfg.poke_fx.vib_level == CPET_VIB_SOFT, "字符串档位 soft -> 0");
    CHECK(pcfg.poke_fx.screen_style == CPET_POKE_SCR_STAR &&
          strcmp(config_store_poke_screen_style_name(pcfg.poke_fx.screen_style), "star") == 0,
          "历史 screen_style=\"heart\" 兼容映射到 STAR");

    const char* p3 = "{\"mode\":99,\"vib_pattern\":9,\"vib_level\":9,\"led_style\":8,\"screen_style\":7,\"led_rgb\":16711680,\"screen_text\":\"\"}";
    CHECK(config_store_poke_fx_parse_patch(p3, strlen(p3), &patch), "解析越界枚举与清空文案补丁");
    CHECK(config_store_poke_fx_apply_patch(&pcfg.poke_fx, &patch), "应用越界钳位补丁");
    CHECK(pcfg.poke_fx.mode == CPET_POKE_ALL && pcfg.poke_fx.vib_pattern == CPET_VIB_TRIPLE &&
          pcfg.poke_fx.vib_level == CPET_VIB_STRONG &&
          pcfg.poke_fx.led_style == CPET_POKE_LED_SOLID && pcfg.poke_fx.screen_style == CPET_POKE_SCR_TEXT,
          "枚举越界安全钳位");
    CHECK(pcfg.poke_fx.led_rgb == 0xFF0000u, "整数形式 led_rgb 正确解析");
    CHECK(pcfg.poke_fx.screen_text[0] == '\0', "显式空串可清空自定义文案");

    printf("    PASS **owner_call 恒定为'人'且未取名时自称'猫'**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
