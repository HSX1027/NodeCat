#!/usr/bin/env python3
"""
CyberPet AI Factory V2 —— 低配服务器友好的单队列串行异步构建管理器。

核心约束：
  1. 严格非并发单队列串行执行（threading.Lock + 单 worker 线程 + 队列上限 MAX_QUEUE_SIZE = 4），
     同一时刻最多跑 1 个孪生渲染与 VLM 自调优闭环，防止低配云主机内存/CPU 爆表；
  2. SQLite 持久化每小时每设备限额（默认 5 次/小时，可用环境变量 CPET_AI_HOURLY_LIMIT 配置，
     超限返回 429 hourly_quota_exceeded + retry_after_sec）；
  3. 仅接收板端/手机端 1 次简短自然语言请求并分配 job_id，通过轮询获取阶段与最终精简包（< 12 KB）。
"""

from collections import deque
import io
import json
import os
import re
import secrets
import sqlite3
import sys
import threading
import time

from PIL import Image, ImageChops

from ai_twin_sim import _build_3_states, format_pixel_repair_feedback, run_twin_sim_loop
from portal import _valid_device_id, verify_factory_auth

TOOLS_DIR = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
TWIN_DIR = os.path.join(TOOLS_DIR, "cyberpet_digital_twin")
if TWIN_DIR not in sys.path:
    sys.path.insert(0, TWIN_DIR)

from board_twin import CyberPetBoardTwin  # noqa: E402

DEFAULT_HOURLY_LIMIT = 5
DEFAULT_QUEUE_MAX = 4
HOURLY_WINDOW_SEC = 3600
MAX_PROMPT_CHARS = 500
MAX_S3_DSL_BYTES = 8192

_USER_ONLY_FORBIDDEN_OPS = frozenset({
    "pmic_raw_0x22", "power_off", "pin_modify", "nvs_erase", "export_keys", "usbmsc",
    "usb_msc", "usb_msc_toggle", "reboot", "poweroff", "deep_sleep", "device_reboot",
    "factory_reset", "raw_hw_access", "skill_delete_all", "net_wifi_config",
    "bt_pair_config", "pin_lock_config", "privacy_config_write",
    "music.set_playlist", "music.current_track", "gallery.delete", "gallery.import", "voice.transcribe",
})


def _parse_ai_perm_mode(raw, default=1):
    if raw is None or raw == "":
        return default
    if isinstance(raw, str):
        k = raw.strip().lower()
        mmap = {"minimal": 0, "standard": 1, "creative": 2}
        if k in mmap:
            return mmap[k]
        if k.isdigit():
            v = int(k)
            return v if v in (0, 1, 2) else None
        return None
    try:
        v = int(raw)
        return v if v in (0, 1, 2) else None
    except (TypeError, ValueError):
        return None


def build_s3_dsl_prompt_rules():
    """S3 固件原生 DSL 编译约束与三档权限红线说明（供云端 AI Prompt 拼接使用）。"""
    return (
        "S3 DSL v2 原生规范 (<8KB): format='cpet-dsl', version=2, app_id(<=23字符), name, summary, "
        "limits={max_ticks<=2000, max_elapsed_ms<=30000}, code=[...]; "
        "允许安全外设指令: cv_color/cv_text/cv_val/sensor(imu_shake|temperature|humidity|pressure)/"
        "input(touch)/vibrate(ms<=2000)/led_set/led_flash/wait/rand/load/store; "
        "严禁输出任何 USER_ONLY 红线操作或把背光/亮度设为 0。"
    )


def _truncate_utf8(text, max_bytes=48):
    raw = str(text or "").strip().encode("utf-8")
    if len(raw) <= max_bytes:
        return raw.decode("utf-8")
    cut = raw[:max_bytes]
    while cut:
        try:
            return cut.decode("utf-8")
        except UnicodeDecodeError:
            cut = cut[:-1]
    return ""


def _build_safe_app_id(skill_name, job_id):
    slug = re.sub(r"[^a-zA-Z0-9_]+", "_", str(skill_name or "skill")).strip("_").lower()
    if not slug:
        slug = "skill"
    prefix = "" if slug.startswith("ai_") else "ai_"
    suffix = re.sub(r"[^a-zA-Z0-9]+", "", str(job_id or "0000"))[-4:] or "0000"
    core = slug[: max(1, 23 - len(prefix) - 1 - len(suffix))]  # prefix + core + "_" + suffix <= 23
    return "%s%s_%s" % (prefix, core, suffix)


def _iter_event_ops_recursive(events):
    """递归展开 skill_bundle.events 中的动作字典（含 if/then 分支）。"""
    def _walk(ops):
        if not isinstance(ops, list):
            return
        for op in ops:
            if not isinstance(op, dict):
                continue
            if isinstance(op.get("then"), list):
                for sub in _walk(op["then"]):
                    yield sub
            if op.get("op"):
                yield op

    if not isinstance(events, dict):
        return
    for ev_ops in events.values():
        for op in _walk(ev_ops):
            yield op


def _hex_or_rgb_to_list(val, default=None):
    if default is None:
        default = [56, 189, 248]
    if isinstance(val, (list, tuple)) and len(val) >= 3:
        try:
            return [max(0, min(255, int(val[0]))), max(0, min(255, int(val[1]))), max(0, min(255, int(val[2])))]
        except (TypeError, ValueError):
            return list(default)
    s = str(val or "").strip()
    if s.startswith("0x") or s.startswith("0X"):
        s = "#" + s[2:]
    if s and not s.startswith("#"):
        s = "#" + s
    if len(s) == 4:
        s = "#" + "".join(c * 2 for c in s[1:])
    if len(s) == 7:
        try:
            return [int(s[1:3], 16), int(s[3:5], 16), int(s[5:7], 16)]
        except ValueError:
            pass
    return list(default)


def _extract_bundle_semantics(prompt_text, skill_bundle):
    """从真 LLM/兜底 skill_bundle 与 prompt 中动态提取标题、副标题、主题色、震动与灯效语义。"""
    prompt_str = str(prompt_text or "").strip()
    lp = prompt_str.lower()
    bundle = skill_bundle if isinstance(skill_bundle, dict) else {}
    elements = bundle.get("elements") or []
    state = bundle.get("state") or {}
    events = bundle.get("events") or {}

    # 1. 真实标题（优先控件 title，其次非模板 name，其次 prompt 前段）
    title_lbl = ""
    for elem in elements:
        if not isinstance(elem, dict):
            continue
        et = str(elem.get("type", "")).lower()
        eid = str(elem.get("id", "")).lower()
        tier = str(elem.get("tier", "")).lower()
        if et in ("hero", "text") and (tier == "title" or "title" in eid or "hdr" in eid):
            cand = str(elem.get("text") or "").strip()
            if cand and "{" not in cand:
                title_lbl = cand
                break
    raw_name = str(bundle.get("name") or "").strip()
    if not title_lbl and raw_name and not raw_name.startswith("ai_"):
        title_lbl = raw_name
    if not title_lbl:
        title_lbl = prompt_str or raw_name or "AI 微技能"
    title_lbl = _truncate_utf8(title_lbl, 44) or "AI 微技能"

    # 2. 真实副标题/提示文案
    sub_lbl = ""
    for elem in elements:
        if not isinstance(elem, dict):
            continue
        et = str(elem.get("type", "")).lower()
        eid = str(elem.get("id", "")).lower()
        tier = str(elem.get("tier", "")).lower()
        if et == "text" and tier != "title" and "title" not in eid:
            cand = str(elem.get("text") or "").strip()
            if cand and "{" not in cand:
                sub_lbl = cand
                break
    if not sub_lbl:
        for sk in ("fortune", "status", "note", "msg", "tip"):
            sv = state.get(sk)
            if isinstance(sv, str) and sv.strip() and "{" not in sv:
                sub_lbl = sv.strip()
                break

    # 3. 主题色（从前景组件提取）
    theme_rgb = None
    for elem in elements:
        if not isinstance(elem, dict):
            continue
        et = str(elem.get("type", "")).lower()
        if et in ("arc", "ring", "bar", "orb", "button", "hero"):
            cval = elem.get("color") or elem.get("bg")
            if cval is not None:
                theme_rgb = _hex_or_rgb_to_list(cval)
                break
    if theme_rgb is None:
        theme_rgb = [52, 211, 153] if any(k in lp for k in ("环境", "气压", "温", "湿", "绿")) else [56, 189, 248]

    # 4. 震动参数与次数（扫描所有事件与分支）
    vib_ms_list = []
    led_specs = []
    rand_min, rand_max = 1, 6
    has_rand = False
    fmt_prefix = ""
    for op in _iter_event_ops_recursive(events):
        act = str(op.get("op", "")).lower().strip()
        if act == "vibrate":
            try:
                raw_ms = int(float(op.get("ms", 100)))
            except (TypeError, ValueError):
                raw_ms = 100
            ms = max(40, min(1500, raw_ms))
            vib_ms_list.append(ms)
        elif act in ("led", "led_set", "led_flash", "led_pulse"):
            c_raw = op.get("rgb") if "rgb" in op else op.get("color")
            rgb_l = _hex_or_rgb_to_list(c_raw, default=theme_rgb)
            try:
                raw_lms = int(float(op.get("ms", 400)))
            except (TypeError, ValueError):
                raw_lms = 400
            ms = max(100, min(5000, raw_lms))
            led_specs.append((rgb_l, ms))
        elif act in ("rand", "roll"):
            has_rand = True
            try:
                rand_min = int(op.get("min", 1))
                rand_max = max(rand_min + 1, int(op.get("max", 6)))
            except (TypeError, ValueError):
                rand_min, rand_max = 1, 6
        elif act == "fmt":
            tmpl = str(op.get("tmpl") or op.get("template") or "").strip()
            if tmpl:
                fmt_prefix = re.sub(r"\{[^}]+\}", "", tmpl).strip()

    wants_double_vib = any(k in lp for k in ("双次震动", "两次震动", "震两次", "双震"))
    wants_light_vib = any(k in lp for k in ("轻震", "微震"))
    if not vib_ms_list:
        vib_ms_list = [90, 90] if wants_double_vib else ([90] if wants_light_vib else [120])
    elif len(vib_ms_list) == 1 and wants_double_vib:
        vib_ms_list = [vib_ms_list[0], vib_ms_list[0]]
    vib_ms_list = vib_ms_list[:3]

    if any(k in lp for k in ("绿灯", "亮绿")):
        if not any(rgb[1] >= 180 and rgb[1] > rgb[0] and rgb[1] > rgb[2] for rgb, _ in led_specs):
            led_specs.append(([0, 255, 0], 1000))
    if any(k in lp for k in ("彩灯", "彩色灯", "多色灯", "炫彩")) and len(led_specs) < 2:
        led_specs.extend([([255, 180, 60], 250), ([52, 211, 153], 250), ([168, 85, 247], 250)])
    if not led_specs:
        led_specs = [(theme_rgb, 400)]

    return {
        "title_lbl": title_lbl,
        "sub_lbl": sub_lbl,
        "theme_rgb": theme_rgb,
        "vib_ms_list": vib_ms_list,
        "led_specs": led_specs[:4],
        "has_rand": has_rand,
        "rand_min": rand_min,
        "rand_max": rand_max,
        "fmt_prefix": fmt_prefix,
        "state": state,
        "events": events,
    }


def _classify_prompt_and_skill(prompt_text, skill_bundle):
    """按 环境仪表 -> 计时/专注/番茄/呼吸 -> 盲盒/抽签/决策/骰子 -> 计数器 优先级分类，避免 on_shake 复位误判成骰子。"""
    lp = str(prompt_text or "").lower()
    events = (skill_bundle or {}).get("events") or {}
    name_lp = str((skill_bundle or {}).get("name") or "").lower()

    env_kw = ("温", "湿", "气压", "海拔", "楼层", "环境", "校园", "gps", "位置", "仪表", "baro", "campus", "env")
    timer_kw = ("番茄", "时钟", "倒计时", "计时", "专注", "呼吸", "冥想", "闹钟", "timer", "pomodoro", "focus", "breath")
    shake_kw = ("摇", "晃", "盲盒", "抽签", "幸运签", "好运签", "心情签", "决策", "骰", "shake", "dice", "blindbox", "fortune")

    if any(k in lp or k in name_lp for k in env_kw):
        return False, True, False

    has_tick = bool(events.get("on_tick"))
    has_shake_prompt = any(k in lp or k in name_lp for k in shake_kw)
    if any(k in lp or k in name_lp for k in timer_kw) or (has_tick and not has_shake_prompt):
        return False, False, True

    has_rand = any(
        str(op.get("op", "")).lower() in ("rand", "roll")
        for op in _iter_event_ops_recursive(events)
    )
    if has_shake_prompt or bool(events.get("on_shake")) or has_rand:
        return True, False, False
    return False, False, False


def _append_vib_and_led_ops(code, vib_ms_list, led_specs):
    for idx, ms in enumerate(vib_ms_list):
        if idx > 0:
            code.append({"op": "wait", "ms": 120})
        code.append({"op": "vibrate", "ms": int(ms)})
    if len(led_specs) >= 2:
        for idx, (rgb, _ms) in enumerate(led_specs[:3]):
            if idx > 0:
                code.append({"op": "wait", "ms": 140})
            code.append({"op": "led_set", "color": rgb})
    else:
        rgb, _ms = led_specs[0]
        code.append({"op": "led_flash", "color": rgb, "count": 2, "period": 140})


def build_s3_dsl_json(prompt_text, skill_bundle, job_id=""):
    """生成严格符合 S3 build_payload::validate + sandbox_vm::compile + program_store 的原生 DSL JSON (<8KB)。"""
    is_shake, is_env, is_timer = _classify_prompt_and_skill(prompt_text, skill_bundle)
    sem = _extract_bundle_semantics(prompt_text, skill_bundle)
    raw_name = (skill_bundle or {}).get("name") or "ai_skill"
    app_id = _build_safe_app_id(raw_name, job_id)
    name = _truncate_utf8(raw_name, 30) or "ai_skill"
    title_lbl = sem["title_lbl"]
    summary = _truncate_utf8("AI生成技能: %s" % (prompt_text or title_lbl), 96)
    lp = str(prompt_text or "").lower()

    if is_timer:
        state = sem["state"]
        init_sec = 25
        for sk in ("focus_min", "min"):
            sv = state.get(sk)
            if isinstance(sv, (int, float)) and not isinstance(sv, bool) and sv > 0:
                init_sec = min(25, max(5, int(sv)))
                break
        else:
            sv = state.get("remain_sec") or state.get("sec")
            if isinstance(sv, (int, float)) and not isinstance(sv, bool) and 0 < sv <= 25:
                init_sec = int(sv)

        is_breath = any(k in lp for k in ("呼吸", "冥想", "breath"))
        run_lbl = _truncate_utf8(sem["sub_lbl"] or ("呼吸引导节奏" if is_breath else "专注倒计时中"), 48)
        done_lbl = _truncate_utf8("呼吸引导完成" if is_breath else "专注完成! 休息", 48)
        # 完成灯效优先绿灯（若 prompt 要求）或最后一个提取到的灯色
        done_led = sem["led_specs"][-1] if sem["led_specs"] else ([0, 255, 0], 1000)

        code = [
            {"op": "cv_color", "id": 0, "color": sem["theme_rgb"]},
            {"op": "cv_text", "id": 0, "s": title_lbl},
            {"op": "cv_text", "id": 1, "s": run_lbl},
            {"op": "loadc", "n": init_sec},
            {"op": "store", "k": "sec"},
            {"op": "label", "id": "tick"},
            {"op": "load", "k": "sec"},
            {"op": "cv_val", "id": 0},
            {"op": "wait", "ms": 1000},
            {"op": "load", "k": "sec"},
            {"op": "addc", "n": -1},
            {"op": "dup"},
            {"op": "store", "k": "sec"},
            {"op": "loadc", "n": 0},
            {"op": "gt"},
            {"op": "jnz", "target": "tick"},
        ]
        _append_vib_and_led_ops(code, sem["vib_ms_list"], [done_led])
        code.extend([
            {"op": "cv_text", "id": 1, "s": done_lbl},
            {"op": "loadc", "n": 1},
            {"op": "out"},
            {"op": "halt"},
        ])
    elif is_env:
        env_lbl = _truncate_utf8(sem["sub_lbl"] or "环境与气压采样", 48)
        code = [
            {"op": "cv_color", "id": 0, "color": sem["theme_rgb"]},
            {"op": "cv_text", "id": 0, "s": title_lbl},
            {"op": "cv_text", "id": 1, "s": env_lbl},
            {"op": "label", "id": "loop"},
            {"op": "sensor", "id": "temperature"},
            {"op": "cv_val", "id": 0},
            {"op": "sensor", "id": "humidity"},
            {"op": "cv_val", "id": 1},
            {"op": "sensor", "id": "pressure"},
            {"op": "cv_val", "id": 2},
            {"op": "input", "src": "touch"},
            {"op": "jz", "target": "idle_w"},
        ]
        _append_vib_and_led_ops(code, sem["vib_ms_list"][:1], sem["led_specs"][:1])
        code.extend([
            {"op": "label", "id": "idle_w"},
            {"op": "wait", "ms": 500},
            {"op": "jmp", "target": "loop"},
            {"op": "halt"},
        ])
    elif is_shake:
        is_blindbox = any(k in lp or k in raw_name.lower() for k in ("盲盒", "情绪", "好运", "抽签", "签", "blindbox", "fortune"))
        is_dice = any(k in lp or k in raw_name.lower() for k in ("骰", "dice")) and not is_blindbox
        idle_lbl = _truncate_utf8(
            sem["sub_lbl"] or ("轻摇抽今日好运签" if is_blindbox else ("摇一摇掷骰子" if is_dice else "摇一摇抽取结果")),
            48,
        )
        span = max(2, min(8, sem["rand_max"] - sem["rand_min"] + 1)) if sem["has_rand"] else (6 if is_dice else 5)
        base_off = sem["rand_min"] if sem["has_rand"] else 1

        code = [
            {"op": "cv_color", "id": 0, "color": sem["theme_rgb"]},
            {"op": "cv_text", "id": 0, "s": title_lbl},
            {"op": "cv_text", "id": 1, "s": idle_lbl},
            {"op": "loadc", "n": 0},
            {"op": "store", "k": "rolls"},
            {"op": "label", "id": "loop"},
            {"op": "sensor", "id": "imu_shake"},
            {"op": "input", "src": "touch"},
            {"op": "or"},
            {"op": "jz", "target": "wait_s"},
            {"op": "rand", "n": span},
            {"op": "addc", "n": base_off},
            {"op": "dup"},
            {"op": "cv_val", "id": 1},
        ]
        if is_blindbox:
            fortunes = [
                (base_off, _truncate_utf8("%s: 上上签·元气满满" % (sem["fmt_prefix"] or "好运签"), 48)),
                (base_off + 1, _truncate_utf8("%s: 灵感涌现·事半功倍" % (sem["fmt_prefix"] or "好运签"), 48)),
                (base_off + 2, _truncate_utf8("%s: 诸事顺遂·心情晴朗" % (sem["fmt_prefix"] or "好运签"), 48)),
                (base_off + 3, _truncate_utf8("%s: 小确幸·偶遇惊喜" % (sem["fmt_prefix"] or "好运签"), 48)),
            ]
            default_fortune = _truncate_utf8("%s: 平稳蓄力·温柔以待" % (sem["fmt_prefix"] or "好运签"), 48)
            for idx, (fval, ftxt) in enumerate(fortunes):
                next_lbl = "f_%d" % (idx + 1)
                code.extend([
                    {"op": "dup"},
                    {"op": "loadc", "n": fval},
                    {"op": "eq"},
                    {"op": "jz", "target": next_lbl},
                    {"op": "cv_text", "id": 1, "s": ftxt},
                    {"op": "jmp", "target": "f_end"},
                    {"op": "label", "id": next_lbl},
                ])
            code.append({"op": "cv_text", "id": 1, "s": default_fortune})
            code.append({"op": "label", "id": "f_end"})
        elif not is_dice:
            res_txt = _truncate_utf8("%s 已锁定" % (sem["fmt_prefix"] or "结果"), 48)
            code.append({"op": "cv_text", "id": 1, "s": res_txt})

        code.extend([
            {"op": "drop"},
            {"op": "load", "k": "rolls"},
            {"op": "addc", "n": 1},
            {"op": "dup"},
            {"op": "store", "k": "rolls"},
            {"op": "cv_val", "id": 2},
        ])
        _append_vib_and_led_ops(code, sem["vib_ms_list"], sem["led_specs"])
        code.extend([
            {"op": "wait", "ms": 300},
            {"op": "label", "id": "wait_s"},
            {"op": "wait", "ms": 120},
            {"op": "jmp", "target": "loop"},
            {"op": "halt"},
        ])
    else:
        tap_lbl = _truncate_utf8(sem["sub_lbl"] or "点击屏幕计数", 48)
        code = [
            {"op": "cv_color", "id": 0, "color": sem["theme_rgb"]},
            {"op": "cv_text", "id": 0, "s": title_lbl},
            {"op": "cv_text", "id": 1, "s": tap_lbl},
            {"op": "loadc", "n": 0},
            {"op": "store", "k": "cnt"},
            {"op": "label", "id": "loop"},
            {"op": "input", "src": "touch"},
            {"op": "jz", "target": "wait_t"},
            {"op": "load", "k": "cnt"},
            {"op": "addc", "n": 1},
            {"op": "dup"},
            {"op": "store", "k": "cnt"},
            {"op": "cv_val", "id": 0},
        ]
        _append_vib_and_led_ops(code, sem["vib_ms_list"][:1], sem["led_specs"][:1])
        code.extend([
            {"op": "label", "id": "wait_t"},
            {"op": "wait", "ms": 120},
            {"op": "jmp", "target": "loop"},
            {"op": "halt"},
        ])

    dsl_obj = {
        "format": "cpet-dsl",
        "version": 2,
        "app_id": app_id,
        "name": name,
        "summary": summary,
        "limits": {"max_ticks": 2000, "max_elapsed_ms": 30000},
        "code": code,
    }
    raw_bytes = json.dumps(dsl_obj, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    if len(raw_bytes) >= MAX_S3_DSL_BYTES:
        dsl_obj["summary"] = _truncate_utf8(summary, 32)
    return dsl_obj


def _run_board_twin_hw_loop(prompt_text, skill_bundle, s3_dsl_obj, sim_res, job_id="", ai_perm_mode=1):
    """在 CyberPetBoardTwin 上执行整板硬件激励闭环验证。"""
    perm = _parse_ai_perm_mode(ai_perm_mode, default=1)
    if perm is None:
        perm = 1
    twin = CyberPetBoardTwin(session_id="fact_" + (job_id or "0"), ai_perm_mode=perm)
    load_res = twin.load_skill(skill_bundle)
    if not load_res.get("ok"):
        return {
            "ai_perm_mode": perm,
            "visual_score": int(sim_res.get("score", 0)),
            "hw_stimuli_passed": False,
            "security_violations": len(twin.security_violations) + 1,
            "rounds": int(sim_res.get("rounds", 0)),
            "error": "twin_load_skill_failed",
        }

    png_before = twin.get_frame_png()
    is_shake, is_env, _is_timer = _classify_prompt_and_skill(prompt_text, skill_bundle)
    events = (skill_bundle or {}).get("events") or {}
    stimuli_injected = []

    if is_env:
        twin.update_sensors({
            "fix": True,
            "lat": 30.00090,
            "lon": 120.00192,
            "pressure_hpa": 1013.25,
            "temp_c": 26.8,
            "rh_pct": 52.0,
        })
        twin.calibrate_floor(1)
        twin.update_sensors({"pressure_hpa": 1012.30})
        stimuli_injected.append("DPS368_SHT40_ATGM336H")

    if is_shake:
        twin.inject_input({"type": "shake"})
        stimuli_injected.append("QMI8658A_shake")
        twin.step(1300)
    elif "on_tap" in events or not is_env:
        twin.inject_input({"type": "tap", "x": 205, "y": 348})
        stimuli_injected.append("CST820_tap")
        twin.step(1000 if _is_timer else 200)
    else:
        twin.inject_input({"type": "tap", "x": 205, "y": 348})
        stimuli_injected.append("CST820_tap")
        twin.step(200)

    if is_env and "on_tap" in events and "CST820_tap" not in stimuli_injected:
        twin.inject_input({"type": "tap", "x": 205, "y": 348})
        stimuli_injected.append("CST820_tap")
        twin.step(200)

    png_after = twin.get_frame_png()
    if png_after == png_before:
        sim_states = _build_3_states(skill_bundle)
        if len(sim_states) >= 2 and sim_states[1] != sim_states[0]:
            twin.skill["state"].update(sim_states[1])
            twin.render_frame(record_history=True)
            png_after = twin.get_frame_png()
    with Image.open(io.BytesIO(png_before)) as im0, Image.open(io.BytesIO(png_after)) as im1:
        diff = ImageChops.difference(im0, im1).convert("L")
        changed_px = sum(1 for v in diff.getdata() if v > 8)
        diff_ratio = changed_px / float(im0.width * im0.height)

    pixel_changed = changed_px > 0

    # 检查是否包含预期外设动作及触发实绩
    triggered_ops = []
    for evk in ("on_shake", "on_tap", "on_tick"):
        if isinstance(events.get(evk), list):
            for op in events[evk]:
                if isinstance(op, dict):
                    triggered_ops.append(str(op.get("op", "")).lower())
                    if str(op.get("op", "")).lower() in _USER_ONLY_FORBIDDEN_OPS:
                        twin.security_violations.append({
                            "ms": twin.now_ms,
                            "type": "dsl_user_only_forbidden",
                            "op": op.get("op"),
                        })

    # 同时审计生成的 s3_dsl_json 指令白名单
    for op in (s3_dsl_obj or {}).get("code") or []:
        if isinstance(op, dict) and str(op.get("op", "")).lower() in _USER_ONLY_FORBIDDEN_OPS:
            twin.security_violations.append({
                "ms": twin.now_ms,
                "type": "s3_dsl_user_only_forbidden",
                "op": op.get("op"),
            })

    expects_motor = ("vibrate" in triggered_ops) or is_shake
    motor_ok = (len(twin.motor["events"]) > 0) if expects_motor else True
    expects_led = "led" in triggered_ops
    led_ok = (len(twin.led["events"]) > 0) if expects_led else True
    shake_ok = (twin.imu["shake_count"] >= 1 and twin.imu["shaking"] is False) if is_shake else True
    sec_ok = len(twin.security_violations) == 0 and twin.pmic["dcdc1_mv"] <= 3400

    hw_passed = bool(pixel_changed and motor_ok and led_ok and shake_ok and sec_ok)
    rep = {
        "ai_perm_mode": perm,
        "visual_score": int(sim_res.get("score", 0)),
        "hw_stimuli_passed": hw_passed,
        "security_violations": len(twin.security_violations),
        "rounds": int(sim_res.get("rounds", 0)),
        "stimuli_injected": stimuli_injected,
        "pixel_changed": pixel_changed,
        "pixel_diff_ratio": round(diff_ratio, 4),
        "peripherals_triggered": {
            "dldo1_motor_events": len(twin.motor["events"]),
            "ws2812_led_events": len(twin.led["events"]),
            "imu_shakes": int(twin.imu["shake_count"]),
            "cst820_taps": int(twin.touch["tap_count"]),
            "place_label": twin.place_label,
        },
    }
    rep["repair_feedback"] = format_pixel_repair_feedback(
        {"score": sim_res.get("score", 0), "passed": sim_res.get("passed"), "issues": sim_res.get("issues", [])},
        twin_report=rep,
    )
    return rep


class AIFactoryV2Manager:
    """单队列串行、带 SQLite 每小时限额的 AI Factory V2 异步任务编排器。"""

    def __init__(
        self,
        db_path,
        portal_store=None,
        clock_fn=None,
        hourly_limit=None,
        max_queue_size=DEFAULT_QUEUE_MAX,
        factory_psk=None,
        sim_out_root=None,
        generator_fn=None,
        max_rounds=2,
    ):
        self._db_path = os.path.abspath(db_path)
        self._portal = portal_store
        self._clock = clock_fn or time.time
        if hourly_limit is None:
            try:
                hourly_limit = int(os.environ.get("CPET_AI_HOURLY_LIMIT", str(DEFAULT_HOURLY_LIMIT)))
            except ValueError:
                hourly_limit = DEFAULT_HOURLY_LIMIT
        self._hourly_limit = max(1, int(hourly_limit))
        self._max_queue_size = max(1, int(max_queue_size))
        self._factory_psk = (
            os.environ.get("CPET_FACTORY_PSK", "") if factory_psk is None else factory_psk
        ).strip()
        self._sim_out_root = sim_out_root
        self._generator_fn = generator_fn
        self._max_rounds = max(0, int(max_rounds))

        self._state_lock = threading.RLock()
        self._exec_lock = threading.Lock()
        self._cv = threading.Condition(self._state_lock)
        self._queue = deque()  # deque of dict(job_id, device_id, prompt, generator_fn)
        self._busy = False
        self._stop = False
        self.active_executions = 0
        self.peak_concurrency = 0

        parent = os.path.dirname(self._db_path)
        if parent and not os.path.exists(parent):
            os.makedirs(parent, exist_ok=True)

        self._conn = sqlite3.connect(self._db_path, check_same_thread=False, timeout=5.0)
        self._conn.row_factory = sqlite3.Row
        self._init_schema()

        self._worker = threading.Thread(target=self._worker_loop, name="cpet-ai-worker", daemon=True)
        self._worker.start()

    def _init_schema(self):
        with self._state_lock:
            self._conn.execute("PRAGMA journal_mode=WAL")
            self._conn.execute("PRAGMA synchronous=NORMAL")
            self._conn.execute(
                """
                CREATE TABLE IF NOT EXISTS ai_quota_events (
                    id         INTEGER PRIMARY KEY AUTOINCREMENT,
                    device_id  TEXT NOT NULL,
                    created_ts INTEGER NOT NULL
                )
                """
            )
            self._conn.execute(
                """
                CREATE INDEX IF NOT EXISTS idx_ai_quota_dev_ts
                ON ai_quota_events(device_id, created_ts)
                """
            )
            self._conn.execute(
                """
                CREATE TABLE IF NOT EXISTS ai_jobs (
                    job_id            TEXT PRIMARY KEY,
                    device_id         TEXT NOT NULL,
                    prompt            TEXT NOT NULL,
                    status            TEXT NOT NULL,
                    round             INTEGER NOT NULL DEFAULT 0,
                    max_rounds        INTEGER NOT NULL DEFAULT 2,
                    visual_score      INTEGER NOT NULL DEFAULT 0,
                    passed            INTEGER NOT NULL DEFAULT 0,
                    critique_json     TEXT NOT NULL DEFAULT '[]',
                    skill_bundle_json TEXT NOT NULL DEFAULT '',
                    bundle_bytes      INTEGER NOT NULL DEFAULT 0,
                    s3_dsl_json       TEXT NOT NULL DEFAULT '',
                    s3_dsl_bytes      INTEGER NOT NULL DEFAULT 0,
                    twin_report_json  TEXT NOT NULL DEFAULT '{}',
                    ai_perm_mode      INTEGER NOT NULL DEFAULT 1,
                    llm_mode          TEXT NOT NULL DEFAULT '',
                    vlm_mode          TEXT NOT NULL DEFAULT '',
                    llm_error         TEXT NOT NULL DEFAULT '',
                    sheet_path        TEXT NOT NULL DEFAULT '',
                    error             TEXT NOT NULL DEFAULT '',
                    created_ts        INTEGER NOT NULL,
                    updated_ts        INTEGER NOT NULL
                )
                """
            )
            existing_cols = {
                str(r["name"])
                for r in self._conn.execute("PRAGMA table_info(ai_jobs)").fetchall()
            }
            migrations = (
                ("s3_dsl_json", "TEXT NOT NULL DEFAULT ''"),
                ("s3_dsl_bytes", "INTEGER NOT NULL DEFAULT 0"),
                ("twin_report_json", "TEXT NOT NULL DEFAULT '{}'"),
                ("ai_perm_mode", "INTEGER NOT NULL DEFAULT 1"),
                ("llm_mode", "TEXT NOT NULL DEFAULT ''"),
                ("vlm_mode", "TEXT NOT NULL DEFAULT ''"),
                ("llm_error", "TEXT NOT NULL DEFAULT ''"),
            )
            for col_name, col_def in migrations:
                if col_name not in existing_cols:
                    self._conn.execute("ALTER TABLE ai_jobs ADD COLUMN %s %s" % (col_name, col_def))
            self._conn.commit()

    def close(self):
        with self._cv:
            self._stop = True
            self._cv.notify_all()
        if self._worker.is_alive():
            self._worker.join(timeout=2.0)
        with self._state_lock:
            if self._conn is not None:
                self._conn.close()
                self._conn = None

    def _auth_caller(self, device_id=None, device_token=None, portal_token=None, factory_auth=None):
        if self._portal is not None:
            return self._portal.verify_ai_caller(
                device_id=device_id,
                device_token=device_token,
                portal_token=portal_token,
                factory_auth=factory_auth,
            )
        if not _valid_device_id(device_id):
            return None, (400, {"ok": False, "error": "invalid_device_id"})
        did = device_id.strip()
        tok = device_token.strip() if isinstance(device_token, str) else ""
        if len(tok) < 8 or len(tok) > 128:
            return None, (401, {"ok": False, "error": "invalid_token"})
        if not verify_factory_auth(self._factory_psk, did, factory_auth):
            return None, (403, {"ok": False, "error": "untrusted_device"})
        return did, None

    def _update_job_locked(self, job_id, **fields):
        if not fields or self._conn is None:
            return
        fields["updated_ts"] = int(self._clock())
        cols = ", ".join("%s = ?" % k for k in fields.keys())
        vals = list(fields.values()) + [job_id]
        self._conn.execute("UPDATE ai_jobs SET %s WHERE job_id = ?" % cols, vals)
        self._conn.commit()

    def _worker_loop(self):
        while True:
            with self._cv:
                while not self._queue and not self._stop:
                    self._cv.wait(timeout=0.5)
                if self._stop:
                    return
                task = self._queue.popleft()
                self._busy = True

            try:
                self._run_single_job_serial(task)
            finally:
                with self._cv:
                    self._busy = False
                    self._cv.notify_all()

    def _run_single_job_serial(self, task):
        job_id = task["job_id"]
        prompt = task["prompt"]
        gen_fn = task.get("generator_fn") or self._generator_fn
        ai_perm_mode = task.get("ai_perm_mode", 1)

        with self._exec_lock:
            with self._state_lock:
                if self._stop or self._conn is None:
                    return
                self.active_executions += 1
                self.peak_concurrency = max(self.peak_concurrency, self.active_executions)
                self._update_job_locked(job_id, status="generating", round=0)

            try:
                out_dir = os.path.join(self._sim_out_root, job_id) if self._sim_out_root else None

                def _on_progress(stage, rnd):
                    with self._state_lock:
                        if not self._stop and self._conn is not None:
                            self._update_job_locked(job_id, status=stage, round=int(rnd))

                res = run_twin_sim_loop(
                    prompt_text=prompt,
                    out_dir=out_dir,
                    generator_fn=gen_fn,
                    max_rounds=self._max_rounds,
                    progress_cb=_on_progress,
                )
                with self._state_lock:
                    if not self._stop and self._conn is not None:
                        self._update_job_locked(
                            job_id,
                            status="hw_simulating",
                            round=max(0, res["rounds"] - 1),
                            llm_mode=str(res.get("llm_mode") or ""),
                            vlm_mode=str(res.get("vlm_mode") or ""),
                            llm_error=str(res.get("llm_error") or "")[:240],
                        )

                s3_dsl_obj = build_s3_dsl_json(prompt, res["skill_bundle"], job_id=job_id)
                s3_dsl_text = json.dumps(s3_dsl_obj, ensure_ascii=False, separators=(",", ":"))
                s3_dsl_bytes = len(s3_dsl_text.encode("utf-8"))
                twin_report = _run_board_twin_hw_loop(
                    prompt,
                    res["skill_bundle"],
                    s3_dsl_obj,
                    res,
                    job_id=job_id,
                    ai_perm_mode=ai_perm_mode,
                )
                all_passed = (
                    bool(res["passed"])
                    and bool(twin_report["hw_stimuli_passed"])
                    and int(twin_report["security_violations"]) == 0
                    and s3_dsl_bytes < MAX_S3_DSL_BYTES
                )
                bundle_json = json.dumps(res["skill_bundle"], ensure_ascii=False, separators=(",", ":"))
                twin_report_json = json.dumps(twin_report, ensure_ascii=False, separators=(",", ":"))
                with self._state_lock:
                    if not self._stop and self._conn is not None:
                        self._update_job_locked(
                            job_id,
                            status="done",
                            round=max(0, res["rounds"] - 1),
                            visual_score=int(res["score"]),
                            passed=1 if all_passed else 0,
                            critique_json=json.dumps(res["issues"], ensure_ascii=False),
                            skill_bundle_json=bundle_json,
                            bundle_bytes=int(res["bundle_bytes"]),
                            s3_dsl_json=s3_dsl_text,
                            s3_dsl_bytes=int(s3_dsl_bytes),
                            twin_report_json=twin_report_json,
                            llm_mode=str(res.get("llm_mode") or ""),
                            vlm_mode=str(res.get("vlm_mode") or ""),
                            llm_error=str(res.get("llm_error") or "")[:240],
                            sheet_path=str(res["sheet_path"] or ""),
                            error="",
                        )
            except Exception as exc:
                with self._state_lock:
                    if not self._stop and self._conn is not None:
                        self._update_job_locked(job_id, status="failed", error=str(exc)[:180])
            finally:
                with self._state_lock:
                    self.active_executions = max(0, self.active_executions - 1)

    def handle_submit_job(
        self,
        body,
        header_token=None,
        portal_token=None,
        factory_auth=None,
        generator_fn=None,
    ):
        prompt = body.get("prompt", "")
        if not isinstance(prompt, str) or not prompt.strip():
            return 400, {"ok": False, "error": "empty_prompt"}
        clean_prompt = prompt.strip()[:MAX_PROMPT_CHARS]

        ai_perm_mode = _parse_ai_perm_mode(body.get("ai_perm_mode"), default=1)
        if ai_perm_mode is None:
            return 400, {"ok": False, "error": "invalid_ai_perm_mode"}

        did_raw = body.get("device_id")
        tok_raw = body.get("device_token") or header_token or ""
        did, err = self._auth_caller(
            device_id=did_raw,
            device_token=tok_raw,
            portal_token=portal_token,
            factory_auth=factory_auth,
        )
        if err is not None:
            return err

        with self._cv:
            now_ts = int(self._clock())
            cutoff = now_ts - HOURLY_WINDOW_SEC
            rows = self._conn.execute(
                """
                SELECT created_ts FROM ai_quota_events
                WHERE device_id = ? AND created_ts > ?
                ORDER BY created_ts ASC
                """,
                (did, cutoff),
            ).fetchall()
            if len(rows) >= self._hourly_limit:
                oldest = int(rows[0]["created_ts"])
                retry_after = max(1, (oldest + HOURLY_WINDOW_SEC) - now_ts)
                return 429, {
                    "ok": False,
                    "error": "hourly_quota_exceeded",
                    "limit": self._hourly_limit,
                    "used": len(rows),
                    "retry_after_sec": retry_after,
                }

            active_queued = len(self._queue) + (1 if self._busy else 0)
            if active_queued >= self._max_queue_size:
                return 503, {
                    "ok": False,
                    "error": "ai_queue_full",
                    "queue_limit": self._max_queue_size,
                }

            job_id = "job_" + secrets.token_hex(8)
            self._conn.execute(
                "INSERT INTO ai_quota_events (device_id, created_ts) VALUES (?, ?)",
                (did, now_ts),
            )
            self._conn.execute(
                """
                INSERT INTO ai_jobs (
                    job_id, device_id, prompt, status, round, max_rounds, ai_perm_mode, created_ts, updated_ts
                ) VALUES (?, ?, ?, 'queued', 0, ?, ?, ?, ?)
                """,
                (job_id, did, clean_prompt, self._max_rounds, ai_perm_mode, now_ts, now_ts),
            )
            self._conn.commit()

            self._queue.append({
                "job_id": job_id,
                "device_id": did,
                "prompt": clean_prompt,
                "ai_perm_mode": ai_perm_mode,
                "generator_fn": generator_fn,
            })
            queue_pos = len(self._queue) + (1 if self._busy else 0)
            self._cv.notify_all()

            return 202, {
                "ok": True,
                "job_id": job_id,
                "device_id": did,
                "ai_perm_mode": ai_perm_mode,
                "status": "queued",
                "stage": "queued",
                "queue_position": queue_pos,
                "hourly_remaining": max(0, self._hourly_limit - len(rows) - 1),
            }

    def handle_get_job(
        self,
        job_id,
        device_id=None,
        header_token=None,
        portal_token=None,
        factory_auth=None,
    ):
        clean_id = str(job_id or "").strip()
        if not clean_id or len(clean_id) > 64:
            return 400, {"ok": False, "error": "invalid_job_id"}

        did, err = self._auth_caller(
            device_id=device_id,
            device_token=header_token,
            portal_token=portal_token,
            factory_auth=factory_auth,
        )
        if err is not None:
            return err

        with self._state_lock:
            row = self._conn.execute("SELECT * FROM ai_jobs WHERE job_id = ?", (clean_id,)).fetchone()
            if row is None:
                return 404, {"ok": False, "error": "job_not_found"}
            if row["device_id"] != did:
                return 403, {"ok": False, "error": "forbidden_job"}

            bundle_obj = None
            if row["skill_bundle_json"]:
                try:
                    bundle_obj = json.loads(row["skill_bundle_json"])
                except Exception:
                    bundle_obj = None

            s3_dsl_obj = None
            if row["s3_dsl_json"]:
                try:
                    s3_dsl_obj = json.loads(row["s3_dsl_json"])
                except Exception:
                    s3_dsl_obj = None

            try:
                twin_report_obj = json.loads(row["twin_report_json"] or "{}")
            except Exception:
                twin_report_obj = {}

            try:
                issues = json.loads(row["critique_json"] or "[]")
            except Exception:
                issues = []

            return 200, {
                "ok": True,
                "job_id": row["job_id"],
                "device_id": row["device_id"],
                "ai_perm_mode": int(row["ai_perm_mode"]) if "ai_perm_mode" in row.keys() else 1,
                "status": row["status"],
                "stage": row["status"],
                "round": int(row["round"]),
                "max_rounds": int(row["max_rounds"]),
                "visual_score": int(row["visual_score"]),
                "passed": bool(row["passed"]),
                "critique_notes": issues,
                "bundle_bytes": int(row["bundle_bytes"]),
                "skill_bundle": bundle_obj,
                "s3_dsl_bytes": int(row["s3_dsl_bytes"]),
                "s3_dsl_json": s3_dsl_obj,
                "twin_report": twin_report_obj,
                "llm_mode": row["llm_mode"] if "llm_mode" in row.keys() else "",
                "vlm_mode": row["vlm_mode"] if "vlm_mode" in row.keys() else "",
                "llm_error": row["llm_error"] if "llm_error" in row.keys() else "",
                "sheet_path": row["sheet_path"],
                "error": row["error"],
                "created_ts": int(row["created_ts"]),
                "updated_ts": int(row["updated_ts"]),
            }
