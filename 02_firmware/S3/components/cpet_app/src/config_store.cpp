/**
 * @file config_store.cpp
 * @brief 系统级配置存储实现（纯逻辑 + JSON 序列化，宿主可全分支测试）
 */

#include "config_store.h"
#include <ArduinoJson.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>

static cpet_config_t s_global_cfg;
static bool          s_global_inited = false;

static uint8_t clamp_u8(int v, uint8_t lo, uint8_t hi) {
    if (v < (int)lo) return lo;
    if (v > (int)hi) return hi;
    return (uint8_t)v;
}

static bool ascii_ieq(const char* a, const char* b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static bool parse_enum_or_int(JsonVariantConst v, const char* const* names, size_t n_names, uint8_t* out) {
    if (v.isNull() || !out) return false;
    if (v.is<const char*>()) {
        const char* s = v.as<const char*>();
        if (!s) return false;
        for (size_t i = 0; i < n_names; i++) {
            if (ascii_ieq(s, names[i])) {
                *out = (uint8_t)i;
                return true;
            }
        }
        return false;
    }
    if (v.is<int>() && !v.is<bool>()) {
        int val = v.as<int>();
        *out = clamp_u8(val, 0, (uint8_t)(n_names - 1));
        return true;
    }
    return false;
}

static bool parse_poke_rgb(JsonVariantConst v, uint32_t* out_rgb) {
    if (v.isNull() || !out_rgb) return false;
    if (v.is<const char*>()) {
        const char* s = v.as<const char*>();
        if (!s) return false;
        while (*s == ' ' || *s == '\t') s++;
        if (s[0] == '#') s++;
        else if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
        uint32_t val = 0;
        int digits = 0;
        while (s[digits] && isxdigit((unsigned char)s[digits])) {
            char c = s[digits];
            uint32_t nib = (c >= '0' && c <= '9') ? (uint32_t)(c - '0')
                         : (c >= 'a' && c <= 'f') ? (uint32_t)(c - 'a' + 10)
                                                  : (uint32_t)(c - 'A' + 10);
            val = (val << 4) | nib;
            digits++;
            if (digits > 6) return false;
        }
        if (digits != 6) return false;
        const char* tail = s + digits;
        while (*tail == ' ' || *tail == '\t') tail++;
        if (*tail != '\0') return false;
        *out_rgb = val & 0xFFFFFFu;
        return true;
    }
    if ((v.is<int64_t>() || v.is<uint32_t>()) && !v.is<bool>()) {
        int64_t val = v.as<int64_t>();
        if (val < 0) val = 0;
        if (val > 0xFFFFFFLL) val = 0xFFFFFFLL;
        *out_rgb = (uint32_t)val;
        return true;
    }
    return false;
}

static uint16_t clamp_min(int v, uint16_t def_val) {
    if (v < 0 || v >= 1440) return def_val;
    return (uint16_t)v;
}

static uint16_t normalize_screen_off_sec(int v) {
    if (v <= 0) return 0;
    if (v <= 15) return 15;
    if (v <= 30) return 30;
    if (v <= 60) return 60;
    return 120;
}

static uint16_t normalize_aod_timeout_sec(int v) {
    if (v <= 5) return 5;
    if (v <= 8) return 8;
    if (v <= 15) return 15;
    return 30;
}

static bool is_valid_pet_id(const char* s) {
    if (!s || strlen(s) != 17) return false;
    if (s[0] != 'C' || s[1] != 'P' || s[2] != '-' || s[7] != '-' || s[12] != '-') {
        return false;
    }
    for (int i = 3; i < 17; i++) {
        if (i == 7 || i == 12) continue;
        char c = s[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= '2' && c <= '7');
        if (!ok) return false;
    }
    return true;
}

static size_t utf8_char_len(const unsigned char* s) {
    unsigned char b0 = s[0];
    if (b0 < 0x80u) return 1u;
    if (b0 >= 0xC2u && b0 <= 0xDFu) {
        if ((s[1] & 0xC0u) == 0x80u) return 2u;
        return 0u;
    }
    if (b0 >= 0xE0u && b0 <= 0xEFu) {
        unsigned char b1 = s[1], b2 = s[2];
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return 0u;
        if (b0 == 0xE0u && b1 < 0xA0u) return 0u; /* overlong */
        if (b0 == 0xEDu && b1 >= 0xA0u) return 0u; /* UTF-16 surrogate */
        return 3u;
    }
    if (b0 >= 0xF0u && b0 <= 0xF4u) {
        unsigned char b1 = s[1], b2 = s[2], b3 = s[3];
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) return 0u;
        if (b0 == 0xF0u && b1 < 0x90u) return 0u; /* overlong */
        if (b0 == 0xF4u && b1 > 0x8Fu) return 0u; /* > U+10FFFF */
        return 4u;
    }
    return 0u;
}

static void clean_token(const char* src, char* dst, size_t cap) {
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (!src) return;
    while (*src && (unsigned char)*src <= 0x20) {
        src++;
    }
    size_t w = 0;
    const unsigned char* p = (const unsigned char*)src;
    while (*p != '\0' && w + 1 < cap) {
        unsigned char c = *p;
        if (c < 0x20u || c == 0x7Fu) {
            p++;
            continue;
        }
        size_t clen = utf8_char_len(p);
        if (clen == 0u) {
            /* 跳过非法/已被截断的 UTF-8 残字节，避免把损坏字节写入或传给服务端 */
            p++;
            continue;
        }
        if (w + clen >= cap) {
            /* 严禁在多字节 UTF-8 字符中间截断 */
            break;
        }
        for (size_t k = 0; k < clen; k++) {
            dst[w++] = (char)p[k];
        }
        p += clen;
    }
    while (w > 0 && (unsigned char)dst[w - 1] <= 0x20u) {
        w--;
    }
    dst[w] = '\0';
}

void config_store_poke_fx_init_defaults(cpet_poke_fx_t* fx) {
    if (!fx) return;
    memset(fx, 0, sizeof(*fx));
    fx->mode         = CPET_POKE_ALL;
    fx->vib_pattern  = CPET_VIB_SINGLE;
    fx->vib_level    = CPET_VIB_MEDIUM;
    fx->led_rgb      = 0x34D399u;
    fx->led_style    = CPET_POKE_LED_PULSE;
    fx->screen_style = CPET_POKE_SCR_STAR;
    fx->screen_text[0] = '\0';
}

uint8_t config_store_vib_level_from_mv(int64_t mv) {
    if (mv <= 2550) return CPET_VIB_SOFT;
    if (mv <= 3050) return CPET_VIB_MEDIUM;
    return CPET_VIB_STRONG;
}

uint16_t config_store_vib_level_mv(uint8_t level) {
    switch (level) {
        case CPET_VIB_SOFT:   return 2300u;
        case CPET_VIB_STRONG: return 3300u;
        case CPET_VIB_MEDIUM:
        default:              return 2800u;
    }
}

const char* config_store_vib_level_name(uint8_t level) {
    static const char* const kNames[] = { "soft", "medium", "strong" };
    return (level < 3) ? kNames[level] : "medium";
}

static void parse_poke_fx_object(JsonObjectConst obj, cpet_poke_fx_patch_t* out) {
    if (!out || obj.isNull()) return;
    memset(out, 0, sizeof(*out));

    static const char* const kModes[] = {
        "vib_only", "led_only", "screen_only", "vib_led", "vib_screen", "led_screen", "all"
    };
    static const char* const kVibPatterns[] = { "single", "double", "long", "triple" };
    static const char* const kVibLevels[]   = { "soft", "medium", "strong" };
    static const char* const kLedStyles[]   = { "pulse", "flash", "solid" };
    static const char* const kScrStyles[]   = { "none", "star", "paw", "text" };

    JsonVariantConst mv_var = obj["mode"];
    if (parse_enum_or_int(mv_var, kModes, 7, &out->mode)) {
        out->has_mode = true;
    } else if (mv_var.is<const char*>() && ascii_ieq(mv_var.as<const char*>(), "vib_and_led")) {
        out->mode = CPET_POKE_VIB_LED;
        out->has_mode = true;
    }

    if (parse_enum_or_int(obj["vib_pattern"], kVibPatterns, 4, &out->vib_pattern)) {
        out->has_vib_pattern = true;
    }

    if (parse_enum_or_int(obj["vib_level"], kVibLevels, 3, &out->vib_level)) {
        out->has_vib_level = true;
    } else {
        /* 兼容旧字段 vib_mv：就近映射到离散档位 0/1/2，绝不透传任意电压 */
        JsonVariantConst vmv = obj["vib_mv"];
        if (!vmv.isNull() && vmv.is<int64_t>() && !vmv.is<bool>()) {
            out->vib_level = config_store_vib_level_from_mv(vmv.as<int64_t>());
            out->has_vib_level = true;
        }
    }

    if (parse_poke_rgb(obj["led_rgb"], &out->led_rgb)) {
        out->has_led_rgb = true;
    }

    if (parse_enum_or_int(obj["led_style"], kLedStyles, 3, &out->led_style)) {
        out->has_led_style = true;
    }

    JsonVariantConst stv_style = obj["screen_style"];
    if (parse_enum_or_int(stv_style, kScrStyles, 4, &out->screen_style)) {
        out->has_screen_style = true;
    } else if (stv_style.is<const char*>() && ascii_ieq(stv_style.as<const char*>(), "heart")) {
        /* 兼容历史 JSON 值 "heart" -> 统一映射至 STAR */
        out->screen_style = CPET_POKE_SCR_STAR;
        out->has_screen_style = true;
    }

    JsonVariantConst stv = obj["screen_text"];
    if (!stv.isNull() && stv.is<const char*>()) {
        clean_token(stv.as<const char*>(), out->screen_text, sizeof(out->screen_text));
        out->has_screen_text = true;
    }

    out->has_poke_fx = out->has_mode || out->has_vib_pattern || out->has_vib_level ||
                       out->has_led_rgb || out->has_led_style || out->has_screen_style ||
                       out->has_screen_text;
}

bool config_store_poke_fx_parse_patch(const char* json, size_t len, cpet_poke_fx_patch_t* out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!json || len == 0) return false;
    JsonDocument doc;
    if (deserializeJson(doc, json, len) || !doc.is<JsonObject>()) {
        return false;
    }
    parse_poke_fx_object(doc.as<JsonObjectConst>(), out);
    return out->has_poke_fx;
}

bool config_store_poke_fx_apply_patch(cpet_poke_fx_t* fx, const cpet_poke_fx_patch_t* patch) {
    if (!fx || !patch || !patch->has_poke_fx) return false;
    bool applied = false;
    if (patch->has_mode) {
        fx->mode = clamp_u8(patch->mode, 0, CPET_POKE_ALL);
        applied = true;
    }
    if (patch->has_vib_pattern) {
        fx->vib_pattern = clamp_u8(patch->vib_pattern, 0, CPET_VIB_TRIPLE);
        applied = true;
    }
    if (patch->has_vib_level) {
        fx->vib_level = clamp_u8(patch->vib_level, 0, CPET_VIB_STRONG);
        applied = true;
    }
    if (patch->has_led_rgb) {
        fx->led_rgb = patch->led_rgb & 0xFFFFFFu;
        applied = true;
    }
    if (patch->has_led_style) {
        fx->led_style = clamp_u8(patch->led_style, 0, CPET_POKE_LED_SOLID);
        applied = true;
    }
    if (patch->has_screen_style) {
        fx->screen_style = clamp_u8(patch->screen_style, 0, CPET_POKE_SCR_TEXT);
        applied = true;
    }
    if (patch->has_screen_text) {
        clean_token(patch->screen_text, fx->screen_text, sizeof(fx->screen_text));
        applied = true;
    }
    return applied;
}

const char* config_store_poke_mode_name(uint8_t mode) {
    static const char* const kNames[] = {
        "vib_only", "led_only", "screen_only", "vib_led", "vib_screen", "led_screen", "all"
    };
    return (mode < 7) ? kNames[mode] : "all";
}

const char* config_store_vib_pattern_name(uint8_t pattern) {
    static const char* const kNames[] = { "single", "double", "long", "triple" };
    return (pattern < 4) ? kNames[pattern] : "single";
}

const char* config_store_poke_led_style_name(uint8_t style) {
    static const char* const kNames[] = { "pulse", "flash", "solid" };
    return (style < 3) ? kNames[style] : "pulse";
}

const char* config_store_poke_screen_style_name(uint8_t style) {
    static const char* const kNames[] = { "none", "star", "paw", "text" };
    return (style < 4) ? kNames[style] : "star";
}

void config_store_init_defaults(cpet_config_t* cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->pet_id[0]             = '\0';
    cfg->pet_name[0]           = '\0';
    snprintf(cfg->owner_call, sizeof(cfg->owner_call), "人");
    cfg->pending_owner_call[0] = '\0';
    cfg->owner_call_confirmed  = false;
    cfg->first_meet_done       = false;
    cfg->apikey_verified       = false;
    cfg->tts_enabled           = true;
    cfg->bt_chime_enabled      = true;
    cfg->led_enabled           = true;
    cfg->ai_enabled            = true;
    cfg->show_build_trace      = true;
    cfg->brightness            = 200;
    cfg->quiet_start_min       = 1380; /* 23:00 */
    cfg->quiet_end_min         = 480;  /* 08:00 */
    cfg->daily_proactive_cap   = 12;
    cfg->daily_daydream_cap    = 6;
    cfg->rest_until_ms         = 0;
    cfg->lock_enabled          = true;
    cfg->screen_off_sec        = 30;
    cfg->aod_timeout_sec       = 8;
    cfg->wallpaper_id          = 0;
    snprintf(cfg->wallpaper_path, sizeof(cfg->wallpaper_path), "/sdcard/wallpapers/default.cwp");
    cfg->pet_pal               = 1; /* CPET_CAT_PAL_CREAM */
    cfg->ai_perm_mode          = 1; /* STANDARD */
    config_store_poke_fx_init_defaults(&cfg->poke_fx);
}

bool config_store_set_pet_id(cpet_config_t* cfg, const char* pet_id, bool force) {
    if (!cfg || !is_valid_pet_id(pet_id)) return false;
    if (cfg->pet_id[0] != '\0' && !force) return false;
    snprintf(cfg->pet_id, sizeof(cfg->pet_id), "%s", pet_id);
    return true;
}

bool config_store_set_pet_name(cpet_config_t* cfg, const char* name) {
    if (!cfg) return false;
    if (!name) {
        cfg->pet_name[0] = '\0';
        return true;
    }
    char cleaned[CPET_PET_NAME_MAX];
    clean_token(name, cleaned, sizeof(cleaned));
    snprintf(cfg->pet_name, sizeof(cfg->pet_name), "%s", cleaned);
    return true;
}

bool config_store_set_owner_call(cpet_config_t* cfg, const char* call, bool confirmed) {
    if (!cfg) return false;
    char cleaned[CPET_OWNER_CALL_MAX];
    clean_token(call, cleaned, sizeof(cleaned));
    if (cleaned[0] == '\0') {
        snprintf(cfg->owner_call, sizeof(cfg->owner_call), "人");
        cfg->pending_owner_call[0] = '\0';
        cfg->owner_call_confirmed  = false;
        return true;
    }
    /* 若要求称呼“主人”，必须经过用户显式二次确认（守护平等伙伴基调，同时尊重用户明确意愿） */
    if (strcmp(cleaned, "主人") == 0) {
        if (!confirmed) {
            snprintf(cfg->pending_owner_call, sizeof(cfg->pending_owner_call), "主人");
            return false;
        }
        snprintf(cfg->owner_call, sizeof(cfg->owner_call), "主人");
        cfg->pending_owner_call[0] = '\0';
        cfg->owner_call_confirmed  = true;
        return true;
    }
    snprintf(cfg->owner_call, sizeof(cfg->owner_call), "%s", cleaned);
    cfg->pending_owner_call[0] = '\0';
    cfg->owner_call_confirmed  = false;
    return true;
}

const char* config_store_effective_pet_name(const cpet_config_t* cfg) {
    if (!cfg || cfg->pet_name[0] == '\0') {
        return "猫";
    }
    return cfg->pet_name;
}

const char* config_store_owner_call(const cpet_config_t* cfg) {
    if (!cfg || cfg->owner_call[0] == '\0') {
        return "人";
    }
    return cfg->owner_call;
}

bool config_store_to_json(const cpet_config_t* cfg, char* out, size_t cap) {
    if (!cfg || !out || cap < 32) return false;
    JsonDocument doc;
    doc["pet_id"]               = cfg->pet_id;
    doc["pet_name"]             = cfg->pet_name;
    doc["owner_call"]           = config_store_owner_call(cfg);
    if (cfg->owner_call_confirmed) {
        doc["owner_call_confirmed"] = true;
    }
    doc["first_meet_done"]      = cfg->first_meet_done;
    doc["apikey_verified"]      = cfg->apikey_verified;
    doc["tts_enabled"]          = cfg->tts_enabled;
    doc["bt_chime_enabled"]     = cfg->bt_chime_enabled;
    doc["led_enabled"]          = cfg->led_enabled;
    doc["ai_enabled"]           = cfg->ai_enabled;
    doc["show_build_trace"]     = cfg->show_build_trace;
    doc["brightness"]           = cfg->brightness;
    doc["quiet_start_min"]      = cfg->quiet_start_min;
    doc["quiet_end_min"]        = cfg->quiet_end_min;
    doc["daily_proactive_cap"]  = cfg->daily_proactive_cap;
    doc["daily_daydream_cap"]   = cfg->daily_daydream_cap;
    doc["lock_enabled"]         = cfg->lock_enabled;
    doc["screen_off_sec"]       = cfg->screen_off_sec;
    doc["aod_timeout_sec"]      = cfg->aod_timeout_sec;
    doc["wallpaper_id"]         = cfg->wallpaper_id;
    doc["wallpaper_path"]       = cfg->wallpaper_path;
    doc["pet_pal"]              = cfg->pet_pal;
    doc["ai_perm_mode"]         = cfg->ai_perm_mode;

    JsonObject pfx = doc["poke_fx"].to<JsonObject>();
    pfx["mode"]         = cfg->poke_fx.mode;
    pfx["vib_pattern"]  = cfg->poke_fx.vib_pattern;
    pfx["vib_level"]    = cfg->poke_fx.vib_level;
    pfx["led_rgb"]      = cfg->poke_fx.led_rgb;
    pfx["led_style"]    = cfg->poke_fx.led_style;
    pfx["screen_style"] = cfg->poke_fx.screen_style;
    pfx["screen_text"]  = cfg->poke_fx.screen_text;

    size_t n = serializeJson(doc, out, cap);
    if (n == 0 || n >= cap) {
        out[0] = '\0';
        return false;
    }
    return true;
}

bool config_store_from_json(cpet_config_t* cfg, const char* json, size_t len) {
    if (!cfg || !json || len == 0) return false;
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, json, len);
    if (err || !doc.is<JsonObject>()) return false;

    config_store_init_defaults(cfg);

    const char* pid = doc["pet_id"] | "";
    if (is_valid_pet_id(pid)) {
        snprintf(cfg->pet_id, sizeof(cfg->pet_id), "%s", pid);
    }
    const char* pname = doc["pet_name"] | "";
    config_store_set_pet_name(cfg, pname);

    /* 恢复 owner_call：若未带 owner_call_confirmed=true 而企图篡改为“主人”，强制拉回“人” */
    const char* ocall = doc["owner_call"] | "人";
    bool ocall_conf   = doc["owner_call_confirmed"] | false;
    if (!config_store_set_owner_call(cfg, ocall, ocall_conf)) {
        snprintf(cfg->owner_call, sizeof(cfg->owner_call), "人");
        cfg->pending_owner_call[0] = '\0';
    }

    cfg->first_meet_done     = doc["first_meet_done"] | false;
    cfg->apikey_verified     = doc["apikey_verified"] | false;
    cfg->tts_enabled         = doc["tts_enabled"].is<bool>() ? doc["tts_enabled"].as<bool>() : true;
    cfg->bt_chime_enabled    = doc["bt_chime_enabled"].is<bool>() ? doc["bt_chime_enabled"].as<bool>() : true;
    cfg->led_enabled         = doc["led_enabled"].is<bool>() ? doc["led_enabled"].as<bool>() : true;
    cfg->ai_enabled          = doc["ai_enabled"].is<bool>() ? doc["ai_enabled"].as<bool>() : true;
    cfg->show_build_trace    = doc["show_build_trace"].is<bool>() ? doc["show_build_trace"].as<bool>() : true;
    cfg->brightness          = clamp_u8(doc["brightness"] | 200, 10, 255);
    cfg->quiet_start_min     = clamp_min(doc["quiet_start_min"] | 1380, 1380);
    cfg->quiet_end_min       = clamp_min(doc["quiet_end_min"] | 480, 480);
    cfg->daily_proactive_cap = clamp_u8(doc["daily_proactive_cap"] | 12, 1, 50);
    cfg->daily_daydream_cap  = clamp_u8(doc["daily_daydream_cap"] | 6, 1, 24);
    cfg->lock_enabled        = doc["lock_enabled"] | false;
    cfg->screen_off_sec      = doc["screen_off_sec"].is<int>()
                                   ? normalize_screen_off_sec(doc["screen_off_sec"].as<int>())
                                   : 30;
    cfg->aod_timeout_sec     = doc["aod_timeout_sec"].is<int>()
                                   ? normalize_aod_timeout_sec(doc["aod_timeout_sec"].as<int>())
                                   : 8;
    cfg->wallpaper_id        = clamp_u8(doc["wallpaper_id"] | 0, 0, 4);
    cfg->pet_pal             = clamp_u8(doc["pet_pal"] | 1, 0, 4);
    cfg->ai_perm_mode        = clamp_u8(doc["ai_perm_mode"] | 1, 0, 2);
    if (doc["wallpaper_path"].is<const char*>()) {
        char wp_clean[CPET_WALLPAPER_PATH_MAX];
        clean_token(doc["wallpaper_path"].as<const char*>(), wp_clean, sizeof(wp_clean));
        if (wp_clean[0] != '\0') {
            snprintf(cfg->wallpaper_path, sizeof(cfg->wallpaper_path), "%s", wp_clean);
        }
    }
    if (doc["poke_fx"].is<JsonObjectConst>()) {
        cpet_poke_fx_patch_t patch;
        parse_poke_fx_object(doc["poke_fx"].as<JsonObjectConst>(), &patch);
        (void)config_store_poke_fx_apply_patch(&cfg->poke_fx, &patch);
    }
    return true;
}

bool config_store_parse_setup_json(const char* json, size_t len, cpet_setup_import_t* out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!json || len == 0) return false;

    JsonDocument doc;
    if (deserializeJson(doc, json, len) || !doc.is<JsonObject>()) {
        return false;
    }

    const char* ssid = doc["ssid"] | "";
    const char* pass = doc["pass"] | "";
    const char* apikey = doc["apikey"] | "";
    const char* asr_key = doc["asr_key"] | "";
    const char* pet_name = doc["pet_name"] | "";

    if (ssid[0] != '\0') {
        out->has_ssid = true;
        snprintf(out->ssid, sizeof(out->ssid), "%s", ssid);
        snprintf(out->pass, sizeof(out->pass), "%s", pass);
    }
    if (apikey[0] != '\0') {
        out->has_apikey = true;
        snprintf(out->apikey, sizeof(out->apikey), "%s", apikey);
    }
    if (asr_key[0] != '\0') {
        out->has_asr_key = true;
        snprintf(out->asr_key, sizeof(out->asr_key), "%s", asr_key);
    }
    if (pet_name[0] != '\0') {
        cpet_config_t tmp;
        config_store_init_defaults(&tmp);
        config_store_set_pet_name(&tmp, pet_name);
        if (tmp.pet_name[0] != '\0') {
            out->has_pet_name = true;
            snprintf(out->pet_name, sizeof(out->pet_name), "%s", tmp.pet_name);
        }
    }

    return out->has_ssid || out->has_apikey || out->has_asr_key || out->has_pet_name;
}

cpet_config_t* config_store_global(void) {
    if (!s_global_inited) {
        config_store_init_defaults(&s_global_cfg);
        s_global_inited = true;
    }
    return &s_global_cfg;
}
