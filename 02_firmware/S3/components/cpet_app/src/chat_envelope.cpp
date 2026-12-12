/**
 * @file chat_envelope.cpp
 * @brief 结构化对话 JSON 信封解析与回退实现（v0.18.0 多短句连发、自定义称呼约定与主动休息）
 */

#include "chat_envelope.h"
#include "utf8_safe.h"
#include "chat_expression.h"
#include "build_payload.h"
#include <ArduinoJson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static size_t utf8_char_len(const unsigned char* s) {
    unsigned char b0 = s[0];
    if (b0 < 0x80u) return 1u;
    if (b0 >= 0xC2u && b0 <= 0xDFu) {
        return ((s[1] & 0xC0u) == 0x80u) ? 2u : 0u;
    }
    if (b0 >= 0xE0u && b0 <= 0xEFu) {
        unsigned char b1 = s[1], b2 = s[2];
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return 0u;
        if (b0 == 0xE0u && b1 < 0xA0u) return 0u;
        if (b0 == 0xEDu && b1 >= 0xA0u) return 0u;
        return 3u;
    }
    if (b0 >= 0xF0u && b0 <= 0xF4u) {
        unsigned char b1 = s[1], b2 = s[2], b3 = s[3];
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) return 0u;
        if (b0 == 0xF0u && b1 < 0x90u) return 0u;
        if (b0 == 0xF4u && b1 > 0x8Fu) return 0u;
        return 4u;
    }
    return 0u;
}

static void trim_copy(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (!src) return;
    while (*src && (unsigned char)*src <= 0x20) src++;
    size_t w = 0;
    const unsigned char* p = (const unsigned char*)src;
    while (*p != '\0' && w + 1 < cap) {
        size_t clen = utf8_char_len(p);
        if (clen == 0u) {
            p++;
            continue;
        }
        if (w + clen >= cap) break;
        for (size_t k = 0; k < clen; k++) {
            dst[w++] = (char)p[k];
        }
        p += clen;
    }
    while (w > 0 && (unsigned char)dst[w - 1] <= 0x20) {
        w--;
    }
    dst[w] = '\0';
}

bool chat_envelope_parse(const char* raw_reply, chat_envelope_t* out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    out->face = Face::IDLE;

    if (!raw_reply) return false;
    while (*raw_reply && (unsigned char)*raw_reply <= 0x20) raw_reply++;
    if (*raw_reply == '\0') return false;

    /* 1. 尝试提取并解析 JSON 对象。
     * v0.21.0：带 ui 字段（尤其是 16 行像素画 sprite）的回复会超过原来的 1 KB，缓冲改为 3 KB。
     * 放堆上而不是栈上：本函数会在 3.5 KB 栈的主任务里被调用。 */
    const size_t json_cap = 3072;
    char* json_buf = (char*)malloc(json_cap);
    if (!json_buf) return false;
    bool parsed_json = false;
    if (build_payload::extract_json_object(raw_reply, json_buf, json_cap)) {
        JsonDocument doc;
        if (!deserializeJson(doc, json_buf) && doc.is<JsonObject>()) {
            const char* say_str = doc["say"] | "";

            /* 解析 msgs 多短句数组（可选） */
            if (doc["msgs"].is<JsonArray>()) {
                JsonArray arr = doc["msgs"].as<JsonArray>();
                for (JsonVariant v : arr) {
                    if (out->msg_count >= CHAT_ENVELOPE_MAX_MSGS) break;
                    const char* m = v | "";
                    char cleaned[CHAT_ENVELOPE_MSG_LEN];
                    trim_copy(cleaned, sizeof(cleaned), m);
                    if (cleaned[0] != '\0') {
                        snprintf(out->msgs[out->msg_count], CHAT_ENVELOPE_MSG_LEN, "%s", cleaned);
                        out->msg_count++;
                    }
                }
            }

            if (say_str[0] != '\0' || out->msg_count > 0) {
                out->is_json = true;
                if (say_str[0] != '\0') {
                    trim_copy(out->say, sizeof(out->say), say_str);
                } else {
                    snprintf(out->say, sizeof(out->say), "%s", out->msgs[0]);
                }
                if (out->msg_count == 0 && out->say[0] != '\0') {
                    trim_copy(out->msgs[0], CHAT_ENVELOPE_MSG_LEN, out->say);
                    out->msg_count = 1;
                }

                trim_copy(out->mem, sizeof(out->mem), doc["mem"] | "");
                trim_copy(out->topic, sizeof(out->topic), doc["topic"] | "");
                trim_copy(out->build, sizeof(out->build), doc["build"] | "");
                trim_copy(out->draw, sizeof(out->draw), doc["draw"] | "");
                trim_copy(out->web_tool, sizeof(out->web_tool), doc["web_tool"] | "");
                trim_copy(out->rename, sizeof(out->rename), doc["rename"] | "");
                trim_copy(out->owner_call, sizeof(out->owner_call), doc["owner_call"] | "");

                int rmin = doc["rest_min"] | 0;
                if (rmin < 0) rmin = 0;
                if (rmin > 30) rmin = 30;
                out->rest_min = (uint8_t)rmin;

                out->end_conversation = doc["end"] | false;

                const char* face_str = doc["face"] | "";
                Face f = Face::IDLE;
                if (face_str[0] != '\0' && chat_expression_parse_face(face_str, &f)) {
                    out->has_face = true;
                    out->face     = f;
                }

                /* ui：对象原样序列化保存，字符串当命令 */
                JsonVariantConst uiv = doc["ui"];
                if (uiv.is<JsonObjectConst>()) {
                    if (uiv.as<JsonObjectConst>().size() > 0 &&
                        measureJson(uiv) < sizeof(out->ui)) {
                        serializeJson(uiv, out->ui, sizeof(out->ui));
                    }
                } else if (uiv.is<const char*>()) {
                    trim_copy(out->ui, sizeof(out->ui), uiv.as<const char*>());
                }

                /* tool_call / hw_ctrl：可选结构化硬件控制调用 JSON */
                JsonVariantConst tcv = doc["tool_call"];
                if (tcv.isNull()) tcv = doc["hw_ctrl"];
                if (tcv.is<JsonObjectConst>() && tcv.as<JsonObjectConst>().size() > 0 &&
                    measureJson(tcv) < sizeof(out->tool_call)) {
                    serializeJson(tcv, out->tool_call, sizeof(out->tool_call));
                }

                /* poke_fx：支持局部更新拍一拍反馈配置 */
                JsonVariantConst pfxv = doc["poke_fx"];
                if (pfxv.is<JsonObjectConst>() && pfxv.as<JsonObjectConst>().size() > 0) {
                    char pfx_buf[384];
                    if (measureJson(pfxv) < sizeof(pfx_buf)) {
                        size_t pn = serializeJson(pfxv, pfx_buf, sizeof(pfx_buf));
                        if (pn > 0 && pn < sizeof(pfx_buf)) {
                            (void)config_store_poke_fx_parse_patch(pfx_buf, pn, &out->poke_fx);
                        }
                    }
                }
                parsed_json = out->say[0] != '\0';
                free(json_buf);
                return parsed_json;
            }
        }
    }

    free(json_buf);

    /* 2. 回退：按 `[face] 纯文本` 解析 */
    chat_expression_t expr;
    int has_f = chat_expression_parse(raw_reply, &expr);
    out->is_json  = false;
    out->has_face = (has_f != 0);
    out->face     = out->has_face ? expr.face : Face::IDLE;
    trim_copy(out->say, sizeof(out->say), expr.text ? expr.text : raw_reply);
    if (out->say[0] != '\0') {
        trim_copy(out->msgs[0], CHAT_ENVELOPE_MSG_LEN, out->say);
        out->msg_count = 1;
        return true;
    }
    return false;
}

bool chat_envelope_apply_config(const chat_envelope_t* env, cpet_config_t* cfg) {
    if (!env || !cfg) return false;
    bool changed = false;
    if (env->rename[0] != '\0') {
        if (strcmp(env->rename, "猫") == 0) {
            changed = config_store_set_pet_name(cfg, "") || changed;
        } else {
            changed = config_store_set_pet_name(cfg, env->rename) || changed;
        }
    }
    if (env->owner_call[0] != '\0') {
        /* 对话信封中自动提取的称呼默认 confirmed=false（若为“主人”则挂入 pending_owner_call 待用户二次确认） */
        if (config_store_set_owner_call(cfg, env->owner_call, false)) {
            changed = true;
        }
    }
    if (env->poke_fx.has_poke_fx) {
        if (config_store_poke_fx_apply_patch(&cfg->poke_fx, &env->poke_fx)) {
            changed = true;
        }
    }
    return changed;
}

size_t chat_envelope_build_persona_prefix(const cpet_config_t* cfg, char* out, size_t cap) {
    if (!out || cap == 0) return 0;
    const char* self_name  = config_store_effective_pet_name(cfg);
    const char* owner_call = config_store_owner_call(cfg);
    int n = snprintf(out, cap,
                     "【身份设定】你是住在掌机里的电子小猫（独立、灵动、真挚的朋友），你的自称是“%s”，你对用户的称呼是“%s”。",
                     self_name, owner_call);
    if (n < 0) {
        out[0] = '\0';
        return 0;
    }
    return cpet_utf8_sanitize_inplace(out, true);
}
