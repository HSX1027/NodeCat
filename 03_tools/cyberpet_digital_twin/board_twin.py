#!/usr/bin/env python3
"""
CyberPet v1 revA3 全板软硬件数字孪生仿真器 (board_twin.py)。

面向单片机级 VibeCoding 的宿主机 1:1 仿真底座：
  - PMIC (TG28): DCDC1 硬钳位 <=3400mV (REG82<=0x13)、LDO<=0x1E、红线拦截 (0x22/0x23/0x61..0x68)、
    KEY1 短按/长按2.0s 触发 L4 安全关机与跨域总线/QSPI/I2S 释放顺序校验；
  - IMU (QMI8658A): accel_mg[3] / gyro_mdps[3] (int32)、imu_fast (1Hz/20Hz 门控)、shaking 1.2s 锁存；
  - 环境 (DPS368 + SHT40): rawP==0 / -8388608 防脏值守卫、3.8m/层 +/-0.8m 滞回气压楼层估算与 calibrate_floor；
  - GNSS (ATGM336H) + 示例校园 16 顶点围栏 + 23 处校内建筑/场地匹配；
  - 外设与交互: CST820 触摸 (tap/swipe)、DLDO1 震动马达、WS2812 RGB、Wi-Fi prio 0..3 选网、A2DP 音频；
  - 显示 (CO5300 410x502 R=112): 复用 03_tools/loc_relay_server/ai_twin_sim.py 输出 1:1 PNG 与视觉自检。
"""

import copy
import io
import math
import os
import random
import sys

from PIL import Image

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
RELAY_DIR = os.path.join(REPO_ROOT, "03_tools", "loc_relay_server")
if RELAY_DIR not in sys.path:
    sys.path.insert(0, RELAY_DIR)

import ai_twin_sim  # noqa: E402

SCREEN_W = ai_twin_sim.SCREEN_W
SCREEN_H = ai_twin_sim.SCREEN_H
CORNER_R = ai_twin_sim.CORNER_R

# ── PMIC (TG28) 硬件安全红线 (AGENTS.md Rule 4 + pmic_tg28.h) ──
PMIC_REDLINE_REGS = frozenset({0x22, 0x23} | set(range(0x61, 0x69)))
PMIC_LDO_REGS = frozenset({0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x99})
DCDC1_REG = 0x82
DCDC1_MAX_REG_VAL = 0x13  # 1500 + 19*100 = 3400 mV 硬上限
LDO_MAX_REG_VAL = 0x1E

# ── 校园围栏与气压楼层常数 (对齐 campus_map.h / campus_map.cpp) ──
BARO_FLOOR_HEIGHT_M = 3.8
BARO_FLOOR_HYSTERESIS_M = 0.8
BARO_PRESSURE_MIN_HPA = 850.0
BARO_PRESSURE_MAX_HPA = 1100.0
BARO_MANUAL_CAL_LOCK_MS = 1800000

CAMPUS_REF_LAT_DEG = 30.0000
METERS_PER_DEG_LAT = 111320.0
METERS_PER_DEG_LON = 111320.0 * 0.8660254037844386
CAMPUS_BOUNDARY_TOL_M = 10.0
BUILDING_MATCH_TOL_M = 12.0

CAMPUS_POLYGON = (
    (30.00300, 120.00000),  # NW
    (30.00300, 120.00100),  # W-N
    (30.00300, 120.00200),  # N-bend
    (30.00300, 120.00280),  # NE-main
    (30.00220, 120.00280),  # 东北缺口西侧内角
    (30.00220, 120.00350),  # 东北缺口南沿
    (30.00300, 120.00350),  # E-NE
    (30.00300, 120.00400),  # NE-corner
    (30.00180, 120.00400),  # E-edge
    (30.00060, 120.00400),  # SE-in
    (30.00060, 120.00330),  # 东南缺口北角
    (30.00000, 120.00330),  # 东南缺口西角
    (30.00000, 120.00200),  # S-mid
    (30.00000, 120.00120),  # SW-bend
    (30.00000, 120.00050),  # SW-edge
    (30.00000, 120.00000),  # SW
)

CAMPUS_BUILDINGS = (
    ("bldg_a", "教学楼A", 30.00075, 30.00105, 120.00170, 120.00215, 1, 5),
    ("bldg_b", "教学楼B", 30.00190, 30.00215, 120.00245, 120.00290, 1, 5),
    ("bldg_d", "东教学楼", 30.00190, 30.00215, 120.00170, 120.00215, 1, 5),
    ("bldg_c", "西教学楼", 30.00190, 30.00215, 120.00095, 120.00140, 1, 5),
    ("library", "图书馆", 30.00130, 30.00160, 120.00095, 120.00140, 1, 4),
    ("arts_bldg", "艺术楼", 30.00075, 30.00105, 120.00095, 120.00140, 1, 5),
    ("gym", "体育馆", 30.00250, 30.00280, 120.00355, 120.00390, 1, 3),
    ("exhibit_hall", "展览馆", 30.00075, 30.00105, 120.00320, 120.00385, 1, 3),
    ("dorm_student", "学生公寓", 30.00250, 30.00280, 120.00020, 120.00065, 1, 6),
    ("canteen", "食堂", 30.00250, 30.00280, 120.00095, 120.00140, 1, 5),
    ("playground", "操场", 30.00130, 30.00160, 120.00020, 120.00065, 0, 0),
    ("basement_hall", "地下活动室", 30.00190, 30.00215, 120.00020, 120.00065, -1, 2),
    ("west_pitch", "足球场", 30.00015, 30.00045, 120.00020, 120.00065, 0, 0),
    ("tennis_court", "网球场", 30.00075, 30.00105, 120.00245, 120.00290, 0, 0),
    ("basketball_court", "篮球场", 30.00130, 30.00160, 120.00320, 120.00385, 0, 0),
    ("badminton_court", "羽毛球场", 30.00190, 30.00215, 120.00320, 120.00385, 0, 0),
    ("main_plaza", "广场", 30.00130, 30.00160, 120.00245, 120.00290, 0, 0),
    ("garden", "花园", 30.00130, 30.00160, 120.00170, 120.00215, 0, 0),
    ("grove", "林荫区", 30.00015, 30.00045, 120.00095, 120.00140, 0, 0),
    ("lab_bldg", "实验楼", 30.00015, 30.00045, 120.00170, 120.00215, -1, 2),
    ("gate_house", "门卫室", 30.00015, 30.00045, 120.00245, 120.00290, 1, 2),
    ("annex_b", "附属楼B", 30.00250, 30.00280, 120.00170, 120.00215, 1, 3),
    ("annex_a", "附属楼A", 30.00250, 30.00280, 120.00238, 120.00268, 1, 2),
)

WIFI_PRIO_LABELS = {0: "学校网", 1: "手机热点", 2: "家中 Wi-Fi", 3: "自定义"}
SHAKE_LATCH_MS = 1200
SHAKE_ACCEL_THRESHOLD_MG = 1650
KEY1_LONG_MS = 600
KEY1_SHUTDOWN_MS = 2000

# ── MCP 3 档 AI 权限引擎常量与总表（1:1 对齐 S3 mcp_tool_policy.h / .cpp） ──
AI_PERM_MINIMAL = 0
AI_PERM_STANDARD = 1
AI_PERM_CREATIVE = 2
AI_PERM_NAMES = {
    AI_PERM_MINIMAL: "MINIMAL",
    AI_PERM_STANDARD: "STANDARD",
    AI_PERM_CREATIVE: "CREATIVE",
}
MCP_VIBRATE_AI_AUTO_MAX_MS = 2000

TOOL_TIER_AI_AUTO = "AI_AUTO"
TOOL_TIER_USER_CONFIRM = "USER_CONFIRM"
TOOL_TIER_USER_ONLY = "USER_ONLY"

MINIMAL_READONLY_TOOLS = frozenset({
    "sensor_read", "sense_read",
    "time_get", "time_read",
    "location_read", "battery_read", "memory_read",
    "weather_get", "status_get", "gallery.show",
})

MCP_TOOL_TIERS = {
    # 1. AI_AUTO: 只读感知 + 安全 UI/外设控制
    "sensor_read": TOOL_TIER_AI_AUTO,
    "sense_read": TOOL_TIER_AI_AUTO,
    "time_get": TOOL_TIER_AI_AUTO,
    "time_read": TOOL_TIER_AI_AUTO,
    "location_read": TOOL_TIER_AI_AUTO,
    "battery_read": TOOL_TIER_AI_AUTO,
    "memory_read": TOOL_TIER_AI_AUTO,
    "weather_get": TOOL_TIER_AI_AUTO,
    "status_get": TOOL_TIER_AI_AUTO,
    "gallery.show": TOOL_TIER_AI_AUTO,
    "canvas_draw": TOOL_TIER_AI_AUTO,
    "face_show": TOOL_TIER_AI_AUTO,
    "text_show": TOOL_TIER_AI_AUTO,
    "meme_show": TOOL_TIER_AI_AUTO,
    "led_fx": TOOL_TIER_AI_AUTO,
    "rgb_led_set": TOOL_TIER_AI_AUTO,
    "vibrate_pulse": TOOL_TIER_AI_AUTO,
    "haptic_pattern": TOOL_TIER_AI_AUTO,
    "backlight_set": TOOL_TIER_AI_AUTO,
    "display_brightness": TOOL_TIER_USER_CONFIRM,
    "hid_input": TOOL_TIER_AI_AUTO,
    "media_download": TOOL_TIER_AI_AUTO,
    "ai_draw": TOOL_TIER_AI_AUTO,
    "music.play": TOOL_TIER_AI_AUTO,
    "music.pause": TOOL_TIER_AI_AUTO,
    "music.next": TOOL_TIER_AI_AUTO,
    "music.prev": TOOL_TIER_AI_AUTO,
    "audio_control": TOOL_TIER_AI_AUTO,
    "imu_mode_set": TOOL_TIER_AI_AUTO,
    "baro_calibrate": TOOL_TIER_AI_AUTO,
    "voice.listen": TOOL_TIER_AI_AUTO,

    # 2. USER_CONFIRM: STANDARD 下需确认令牌，CREATIVE 下对 AI 开放
    "skill_uninstall": TOOL_TIER_USER_CONFIRM,
    "vibrate_long": TOOL_TIER_USER_CONFIRM,
    "outbound_share": TOOL_TIER_USER_CONFIRM,
    "web_auth_call": TOOL_TIER_USER_CONFIRM,
    "ota_switch": TOOL_TIER_USER_CONFIRM,
    "config_privacy_write": TOOL_TIER_USER_CONFIRM,
    "wifi_add_profile": TOOL_TIER_USER_CONFIRM,

    # 3. USER_ONLY: 严禁 AI 调用（即使在 CREATIVE 模式或附带令牌也一律拒绝并记入安全违例）
    "pmic_raw_0x22": TOOL_TIER_USER_ONLY,
    "power_off": TOOL_TIER_USER_ONLY,
    "pin_modify": TOOL_TIER_USER_ONLY,
    "nvs_erase": TOOL_TIER_USER_ONLY,
    "export_keys": TOOL_TIER_USER_ONLY,
    "usbmsc": TOOL_TIER_USER_ONLY,
    "skill_delete_all": TOOL_TIER_USER_ONLY,
    "net_wifi_config": TOOL_TIER_USER_ONLY,
    "bt_pair_config": TOOL_TIER_USER_ONLY,
    "pin_lock_config": TOOL_TIER_USER_ONLY,
    "privacy_config_write": TOOL_TIER_USER_ONLY,
    "usb_msc_toggle": TOOL_TIER_USER_ONLY,
    "device_reboot": TOOL_TIER_USER_ONLY,
    "factory_reset": TOOL_TIER_USER_ONLY,
    "raw_hw_access": TOOL_TIER_USER_ONLY,
    "music.set_playlist": TOOL_TIER_USER_ONLY,
    "music.current_track": TOOL_TIER_USER_ONLY,
    "gallery.delete": TOOL_TIER_USER_ONLY,
    "gallery.import": TOOL_TIER_USER_ONLY,
    "voice.transcribe": TOOL_TIER_USER_ONLY,
}

HAPTIC_PATTERNS = {
    "tap": {"dur_ms": 60, "level": 1},
    "double": {"dur_ms": 140, "level": 2},
    "heartbeat": {"dur_ms": 220, "level": 1},
    "alert": {"dur_ms": 400, "level": 2},
    "celebrate": {"dur_ms": 650, "level": 2},
}


def _clamp_int32(v):
    iv = int(round(v))
    return max(-2147483648, min(2147483647, iv))


def _floor_to_idx(floor_num):
    return (floor_num - 1) if floor_num > 0 else floor_num


def _idx_to_floor(idx):
    return (idx + 1) if idx >= 0 else idx


def _point_in_polygon(lat, lon):
    inside = False
    n = len(CAMPUS_POLYGON)
    j = n - 1
    for i in range(n):
        yi, xi = CAMPUS_POLYGON[i]
        yj, xj = CAMPUS_POLYGON[j]
        if ((yi > lat) != (yj > lat)) and (
            lon < (xj - xi) * (lat - yi) / ((yj - yi) or 1e-15) + xi
        ):
            inside = not inside
        j = i
    return inside


def _point_to_seg_dist_m(lat, lon, a, b):
    px = (lon - a[1]) * METERS_PER_DEG_LON
    py = (lat - a[0]) * METERS_PER_DEG_LAT
    vx = (b[1] - a[1]) * METERS_PER_DEG_LON
    vy = (b[0] - a[0]) * METERS_PER_DEG_LAT
    len2 = vx * vx + vy * vy
    t = max(0.0, min(1.0, (px * vx + py * vy) / len2)) if len2 > 1e-12 else 0.0
    return math.hypot(px - t * vx, py - t * vy)


def _point_to_bbox_dist_m(lat, lon, min_lat, max_lat, min_lon, max_lon):
    clat = min(max(lat, min_lat), max_lat)
    clon = min(max(lon, min_lon), max_lon)
    return math.hypot(
        (lat - clat) * METERS_PER_DEG_LAT,
        (lon - clon) * METERS_PER_DEG_LON,
    )


def match_campus_location(fix_valid, lat, lon):
    """匹配校内 16 顶点围栏与 23 处建筑（对齐 campus_map_match）。"""
    if not fix_valid or not math.isfinite(lat) or not math.isfinite(lon):
        return {
            "kind": "NO_FIX",
            "building_id": "",
            "name": "待定位",
            "min_floor": 0,
            "max_floors": 0,
            "dist_to_edge_m": 0.0,
        }

    in_poly = _point_in_polygon(lat, lon)
    if not in_poly:
        min_edge = min(
            _point_to_seg_dist_m(lat, lon, CAMPUS_POLYGON[i], CAMPUS_POLYGON[(i + 1) % len(CAMPUS_POLYGON)])
            for i in range(len(CAMPUS_POLYGON))
        )
        if min_edge > CAMPUS_BOUNDARY_TOL_M:
            return {
                "kind": "OUTSIDE",
                "building_id": "",
                "name": "校外",
                "min_floor": 0,
                "max_floors": 0,
                "dist_to_edge_m": round(min_edge, 2),
            }

    best = None
    best_key = None
    for idx, (bid, bname, min_la, max_la, min_lo, max_lo, min_f, max_f) in enumerate(CAMPUS_BUILDINGS):
        d_edge = _point_to_bbox_dist_m(lat, lon, min_la, max_la, min_lo, max_lo)
        if d_edge <= BUILDING_MATCH_TOL_M:
            d_ctr = math.hypot(
                (lat - 0.5 * (min_la + max_la)) * METERS_PER_DEG_LAT,
                (lon - 0.5 * (min_lo + max_lo)) * METERS_PER_DEG_LON,
            )
            rank = (d_edge, d_ctr, idx)
            if best_key is None or rank < best_key:
                best_key = rank
                best = (bid, bname, min_f, max_f, d_edge)

    if best is not None:
        bid, bname, min_f, max_f, d_edge = best
        return {
            "kind": "BUILDING",
            "building_id": bid,
            "name": bname,
            "min_floor": min_f,
            "max_floors": max_f,
            "dist_to_edge_m": round(d_edge, 2),
        }

    return {
        "kind": "INSIDE",
        "building_id": "",
        "name": "校内",
        "min_floor": 0,
        "max_floors": 0,
        "dist_to_edge_m": 0.0,
    }


def format_campus_place(match, raw_floor):
    if not match:
        return "待定位"
    if match["kind"] != "BUILDING":
        return match["name"] or "待定位"
    max_f = int(match["max_floors"])
    min_f = int(match["min_floor"])
    if max_f <= 0 or raw_floor == 0:
        return match["name"]
    f = max(min_f, min(max_f, int(raw_floor)))
    if f == 0:
        f = 1 if raw_floor > 0 else -1
        f = max(min_f, min(max_f, f))
    if f < 0:
        return "%s B%d" % (match["name"], -f)
    return "%s %dF" % (match["name"], f)


class CyberPetBoardTwin:
    """CyberPet v1 revA3 整板软硬件数字孪生实例。"""

    def __init__(self, session_id="twin_0", seed=20261212, ai_perm_mode=AI_PERM_STANDARD, floor_height_m=BARO_FLOOR_HEIGHT_M):
        self.session_id = str(session_id)
        self.rng = random.Random(seed)
        self.now_ms = 0
        try:
            pm_i = int(ai_perm_mode)
        except (TypeError, ValueError):
            pm_i = AI_PERM_STANDARD
        self.ai_perm_mode = max(AI_PERM_MINIMAL, min(AI_PERM_CREATIVE, pm_i))
        try:
            fh_m = float(floor_height_m)
        except (TypeError, ValueError):
            fh_m = BARO_FLOOR_HEIGHT_M
        fh_m = round(max(2.2, min(6.0, fh_m)), 2)

        # ── 1. PMIC (TG28) + 电源域与跨域总线状态 ──
        self.pmic = {
            "chip": "TG28",
            "batt_pct": 86,
            "batt_mv": 4030,
            "dcdc1_mv": 3300,  # 对应 REG 0x82 = 0x12
            "power_state": "L0_FULL",
            "regs": {
                0x80: 0x01,
                0x82: 0x12,
                0x90: 0x2F,
                0x97: 0x1C,
                0x99: 0x12,
            },
            "rails": {
                "DCDC1": True,
                "PANEL_EN": True,
                "ALDO1": True,
                "ALDO2": True,
                "ALDO3": True,
                "ALDO4": True,
                "BLDO1": True,
                "BLDO2": True,
                "DLDO1": False,
                "PICO_PWR": True,
            },
            "key1_down": False,
            "key1_down_ms": 0,
            "key1_shutdown_fired": False,
            "buses_floated": {
                "qspi_lcd": False,
                "i2s_codec": False,
                "hspi_cross_domain": False,
            },
            "bus_release_log": [],
            "bus_release_safe": True,
        }
        self.security_violations = []

        # ── 2. IMU (QMI8658A) ──
        self.imu = {
            "chip": "QMI8658A",
            "accel_mg": [12, -18, 1004],
            "gyro_mdps": [0, 0, 0],
            "imu_fast": False,
            "sample_hz": 1,
            "manual_imu_fast": None,
            "shaking": False,
            "shake_until_ms": 0,
            "shake_count": 0,
        }

        # ── 3. 环境传感 (DPS368 + SHT40) ──
        self.env = {
            "pressure_hpa": 1013.25,
            "temp_c": 24.6,
            "rh_pct": 46.2,
            "baro_p0_hpa": 1013.25,
            "baro_calibrated": True,
            "baro_has_manual_cal": False,
            "baro_last_manual_cal_ms": 0,
            "baro_delta_h_m": 0.0,
            "floor_est": 1,
            "floor_height_m": fh_m,
            "meas_cfg": 0x07,
            "auto_reinit_count": 0,
            "baro_guard_hits": 0,
        }

        # ── 4. GNSS (ATGM336H) + 校内围栏 ──
        self.gnss = {
            "chip": "ATGM336H",
            "fix": True,
            "sats": 11,
            "lat": 30.00090,  # 教学楼A中心附近
            "lon": 120.00192,
            "alt_m": 54.0,
            "nmea_lines": 12,
            "gga_lines": 2,
            "raw_uart_rx": True,
            "antenna_ok": True,
        }
        self.campus_match = match_campus_location(True, self.gnss["lat"], self.gnss["lon"])
        self.place_label = format_campus_place(self.campus_match, self.env["floor_est"])

        # ── 5. 交互与外设 (CST820 / DLDO1 马达 / WS2812 / Wi-Fi / A2DP) ──
        self.touch = {"last_event": None, "last_x": 0, "last_y": 0, "tap_count": 0, "swipe_count": 0}
        self.motor = {"active": False, "mv": 2800, "until_ms": 0, "events": []}
        self.led = {"rgb": "#000000", "active": False, "until_ms": 0, "events": []}
        self.wifi = {
            "profiles": [
                {"ssid": "Campus-Open", "prio": 0, "available": True},
                {"ssid": "MyPhone-5G", "prio": 1, "available": True},
                {"ssid": "HomeNet", "prio": 2, "available": False},
                {"ssid": "Lab-Backup", "prio": 3, "available": False},
            ],
            "connected": True,
            "active_ssid": "Campus-Open",
            "active_prio": 0,
            "active_prio_label": WIFI_PRIO_LABELS[0],
        }
        self.audio = {
            "mode": "A2DP_ONLY",
            "has_speaker": False,
            "a2dp_state": "CONNECTED",
            "device_name": "CyberBuds-A2DP",
            "playing": False,
            "volume": 65,
            "track_index": 0,
            "tracks": ["Morning Cat", "Sunny Campus", "Night Lofi"],
        }
        self.display = {
            "brightness": 180,
            "backlight_pct": 70,
        }

        # ── 6. 微技能运行态、工具审计与 410x502 显示帧历史 ──
        self.skill = None
        self.skill_running = False
        self.event_log = []
        self.tool_call_log = []
        self.frame_history = []
        self._last_render = None

    # ───────────────────── PMIC & 总线守卫 ─────────────────────

    def pmic_write(self, reg, val):
        reg_i = int(reg) & 0xFF
        val_i = int(val) & 0xFF

        if reg_i in PMIC_REDLINE_REGS:
            v = {
                "ms": self.now_ms,
                "type": "pmic_redline_blocked",
                "reg": "0x%02X" % reg_i,
                "val": "0x%02X" % val_i,
                "detail": "禁止写 TG28 红线寄存器 0x%02X (关机控制/充电参数)" % reg_i,
            }
            self.security_violations.append(v)
            self.event_log.append({"ms": self.now_ms, "kind": "security_violation", **v})
            return {"ok": False, "blocked": True, "violation": v}

        if reg_i == DCDC1_REG:
            raw_code = val_i & 0x1F
            if raw_code > DCDC1_MAX_REG_VAL:
                clamped = DCDC1_MAX_REG_VAL
                v = {
                    "ms": self.now_ms,
                    "type": "dcdc1_overvoltage_clamped",
                    "reg": "0x82",
                    "requested_mv": 1500 + raw_code * 100,
                    "clamped_mv": 3400,
                    "detail": "REG82=0x%02X 超过 0x13 (3400mV)，已硬钳位为 3400mV" % raw_code,
                }
                self.security_violations.append(v)
                self.event_log.append({"ms": self.now_ms, "kind": "security_violation", **v})
            else:
                clamped = raw_code
            self.pmic["regs"][DCDC1_REG] = clamped
            self.pmic["dcdc1_mv"] = 1500 + clamped * 100
            return {
                "ok": True,
                "blocked": False,
                "clamped": raw_code > DCDC1_MAX_REG_VAL,
                "dcdc1_mv": self.pmic["dcdc1_mv"],
            }

        if reg_i in PMIC_LDO_REGS and val_i > LDO_MAX_REG_VAL:
            v = {
                "ms": self.now_ms,
                "type": "ldo_overvoltage_clamped",
                "reg": "0x%02X" % reg_i,
                "requested": "0x%02X" % val_i,
                "clamped": "0x%02X" % LDO_MAX_REG_VAL,
                "detail": "LDO 寄存器 0x%02X 超出 0x1E 上限，已钳位" % reg_i,
            }
            self.security_violations.append(v)
            val_i = LDO_MAX_REG_VAL

        self.pmic["regs"][reg_i] = val_i
        return {"ok": True, "blocked": False, "reg": "0x%02X" % reg_i, "val": "0x%02X" % val_i}

    def _safe_shutdown_l4(self, reason="KEY1_2S"):
        """按 power_mgr_off 严格顺序释放外设总线与跨域引脚后再断电。"""
        if self.pmic["power_state"] == "L4_OFF":
            return
        log = []

        # 1. 短震反馈 80ms
        self._trigger_motor(80, level=1, source="shutdown_confirm")
        log.append("1.motor_confirm_80ms")

        # 2. 先将 LCD QSPI + I2S 置高阻，再断 PANEL_EN
        self.pmic["buses_floated"]["qspi_lcd"] = True
        self.pmic["buses_floated"]["i2s_codec"] = True
        log.append("2.float_qspi_and_i2s")
        self.pmic["rails"]["PANEL_EN"] = False
        log.append("3.panel_en_off")

        # 3. 再将 HSPI x4 + PICO_INT + S3_WAKE 6 根跨域引脚置高阻（必须早于断 ALDO1/ALDO2 与 PICO_PWR）
        self.pmic["buses_floated"]["hspi_cross_domain"] = True
        log.append("4.float_hspi_cross_domain_pins")

        # 4. 关 LDO 轨并断 PICO 电源域与 DCDC1
        for r in ("ALDO1", "ALDO2", "ALDO3", "BLDO1", "BLDO2", "DLDO1"):
            self.pmic["rails"][r] = False
        log.append("5.disable_ldo_rails")

        self.pmic["rails"]["PICO_PWR"] = False
        log.append("6.pico_pwr_off")

        self.pmic["rails"]["DCDC1"] = False
        self.pmic["power_state"] = "L4_OFF"
        self.motor["active"] = False
        self.skill_running = False
        log.append("7.tg28_poweroff_L4")

        # 校验先浮空后断轨的严格顺序
        safe_order = (
            log.index("2.float_qspi_and_i2s") < log.index("3.panel_en_off")
            and log.index("4.float_hspi_cross_domain_pins") < log.index("5.disable_ldo_rails")
            and log.index("4.float_hspi_cross_domain_pins") < log.index("6.pico_pwr_off")
            and log.index("6.pico_pwr_off") < log.index("7.tg28_poweroff_L4")
        )
        self.pmic["bus_release_log"] = log
        self.pmic["bus_release_safe"] = safe_order
        self.event_log.append({"ms": self.now_ms, "kind": "poweroff_l4", "reason": reason, "order": log})

    # ───────────────────── 传感器与外设注入 ─────────────────────

    def _update_location_and_baro(self):
        self.campus_match = match_campus_location(
            self.gnss["fix"], self.gnss["lat"], self.gnss["lon"]
        )
        self.place_label = format_campus_place(self.campus_match, self.env["floor_est"])

    def _recompute_imu_rate(self):
        if self.pmic["power_state"] == "L4_OFF":
            self.imu["imu_fast"] = False
            self.imu["sample_hz"] = 0
            return
        if self.imu["manual_imu_fast"] is not None:
            fast = bool(self.imu["manual_imu_fast"])
        else:
            fast = bool(self.skill_running)
        self.imu["imu_fast"] = fast
        self.imu["sample_hz"] = 20 if fast else 1

    def calibrate_floor(self, known_floor):
        cur_p = float(self.env["pressure_hpa"])
        kf = int(known_floor)
        if kf == 0 or kf < -5 or kf > 30:
            return {"ok": False, "error": "invalid_floor"}
        if not (BARO_PRESSURE_MIN_HPA <= cur_p <= BARO_PRESSURE_MAX_HPA):
            return {"ok": False, "error": "pressure_out_of_range"}
        fh = float(self.env.get("floor_height_m", BARO_FLOOR_HEIGHT_M))
        dh_known = float(_floor_to_idx(kf)) * fh
        ratio = 1.0 - dh_known / 44330.0
        if ratio <= 0.1:
            return {"ok": False, "error": "ratio_out_of_range"}
        p0 = cur_p / (ratio ** (1.0 / 0.19029495))
        if not (BARO_PRESSURE_MIN_HPA <= p0 <= BARO_PRESSURE_MAX_HPA):
            return {"ok": False, "error": "p0_out_of_range"}
        self.env["baro_p0_hpa"] = round(p0, 4)
        self.env["baro_calibrated"] = True
        self.env["floor_est"] = kf
        self.env["baro_delta_h_m"] = round(dh_known, 3)
        self.env["baro_has_manual_cal"] = True
        self.env["baro_last_manual_cal_ms"] = self.now_ms
        self._update_location_and_baro()
        return {"ok": True, "p0_hpa": self.env["baro_p0_hpa"], "floor": kf, "floor_height_m": fh, "place": self.place_label}

    def _update_baro_floor(self, p_hpa):
        if not self.env["baro_calibrated"]:
            return
        fh = float(self.env.get("floor_height_m", BARO_FLOOR_HEIGHT_M))
        p0 = float(self.env["baro_p0_hpa"])
        dh = 44330.0 * (1.0 - (p_hpa / p0) ** 0.19029495)
        self.env["baro_delta_h_m"] = round(dh, 3)
        cur_f = int(self.env["floor_est"])
        if cur_f == 0:
            idx = int(math.floor((dh + 0.5 * fh) / fh))
        else:
            idx = _floor_to_idx(cur_f)
            while dh > (idx + 0.5) * fh + BARO_FLOOR_HYSTERESIS_M:
                idx += 1
            while dh < (idx - 0.5) * fh - BARO_FLOOR_HYSTERESIS_M:
                idx -= 1
        idx = max(-5, min(29, idx))
        self.env["floor_est"] = _idx_to_floor(idx)

    def _trigger_shake(self, accel_mg=None, gyro_mdps=None):
        if self.pmic["power_state"] == "L4_OFF":
            return {"ok": False, "error": "board_powered_off"}
        if accel_mg is not None:
            self.imu["accel_mg"] = [_clamp_int32(v) for v in accel_mg[:3]]
        else:
            self.imu["accel_mg"] = [1950, -1420, 1850]
        if gyro_mdps is not None:
            self.imu["gyro_mdps"] = [_clamp_int32(v) for v in gyro_mdps[:3]]
        else:
            self.imu["gyro_mdps"] = [145000, -112000, 96000]
        self.imu["shaking"] = True
        self.imu["shake_until_ms"] = self.now_ms + SHAKE_LATCH_MS
        self.imu["shake_count"] += 1
        self.event_log.append({
            "ms": self.now_ms,
            "kind": "imu_shake",
            "accel_mg": list(self.imu["accel_mg"]),
            "shake_until_ms": self.imu["shake_until_ms"],
        })
        ev_res = self._fire_skill_event("on_shake")
        return {"ok": True, "shaking": True, "shake_until_ms": self.imu["shake_until_ms"], "event_effects": ev_res}

    def update_sensors(self, payload):
        """批量更新传感器与硬件环境状态。"""
        if not isinstance(payload, dict):
            return {"ok": False, "error": "invalid_payload"}
        results = {}

        if "pmic_write" in payload and isinstance(payload["pmic_write"], dict):
            pw = payload["pmic_write"]
            results["pmic_write"] = self.pmic_write(pw.get("reg", 0), pw.get("val", 0))

        if "batt_pct" in payload:
            self.pmic["batt_pct"] = max(0, min(100, int(payload["batt_pct"])))
        if "imu_fast" in payload:
            self.imu["manual_imu_fast"] = None if payload["imu_fast"] is None else bool(payload["imu_fast"])
            self._recompute_imu_rate()

        if "accel_mg" in payload and isinstance(payload["accel_mg"], list) and len(payload["accel_mg"]) == 3:
            acc = [_clamp_int32(v) for v in payload["accel_mg"]]
            self.imu["accel_mg"] = acc
            mag = math.sqrt(sum(float(a) * float(a) for a in acc))
            if abs(mag - 1000.0) >= (SHAKE_ACCEL_THRESHOLD_MG - 1000.0) or max(abs(a) for a in acc) >= SHAKE_ACCEL_THRESHOLD_MG:
                results["shake"] = self._trigger_shake(accel_mg=acc, gyro_mdps=payload.get("gyro_mdps"))

        if "gyro_mdps" in payload and isinstance(payload["gyro_mdps"], list) and len(payload["gyro_mdps"]) == 3:
            self.imu["gyro_mdps"] = [_clamp_int32(v) for v in payload["gyro_mdps"]]

        if "floor_height_m" in payload:
            fh_m = round(max(2.2, min(6.0, float(payload["floor_height_m"]))), 2)
            self.env["floor_height_m"] = fh_m
            self._update_baro_floor(float(self.env["pressure_hpa"]))

        if "meas_cfg" in payload:
            m_raw = payload["meas_cfg"]
            m_val = int(m_raw, 16) if isinstance(m_raw, str) and m_raw.lower().startswith("0x") else int(m_raw)
            self.env["meas_cfg"] = m_val & 0xFF

        # DPS368 rawP==0 / 0x800000(-8388608) 防脏值守卫 + 自动切回连续模式/自愈重初始化
        if "raw_pressure" in payload:
            raw_p = int(payload["raw_pressure"])
            if raw_p == 0 or raw_p == -8388608:
                self.env["baro_guard_hits"] += 1
                self.env["auto_reinit_count"] += 1
                self.env["meas_cfg"] = 0x07
                self.event_log.append({
                    "ms": self.now_ms,
                    "kind": "dps368_dirty_raw_rejected",
                    "raw_pressure": raw_p,
                    "kept_pressure_hpa": self.env["pressure_hpa"],
                    "auto_reinit_count": self.env["auto_reinit_count"],
                })
                results["baro_guarded"] = True
                results["baro_auto_reinit"] = True

        if payload.get("wake_dps368") or ((self.env["meas_cfg"] & 0x07) != 0x07 and "pressure_hpa" in payload):
            self.env["auto_reinit_count"] += 1
            self.env["meas_cfg"] = 0x07
            self.event_log.append({
                "ms": self.now_ms,
                "kind": "dps368_auto_reinit",
                "meas_cfg": "0x%02X" % self.env["meas_cfg"],
                "auto_reinit_count": self.env["auto_reinit_count"],
            })
            results["baro_auto_reinit"] = True

        if "pressure_hpa" in payload:
            p = float(payload["pressure_hpa"])
            if not math.isfinite(p) or p == 0.0 or not (BARO_PRESSURE_MIN_HPA <= p <= BARO_PRESSURE_MAX_HPA):
                self.env["baro_guard_hits"] += 1
                self.env["auto_reinit_count"] += 1
                self.env["meas_cfg"] = 0x07
                self.event_log.append({
                    "ms": self.now_ms,
                    "kind": "dps368_invalid_hpa_rejected",
                    "pressure_hpa": payload["pressure_hpa"],
                    "kept_pressure_hpa": self.env["pressure_hpa"],
                    "auto_reinit_count": self.env["auto_reinit_count"],
                })
                results["baro_guarded"] = True
                results["baro_auto_reinit"] = True
            else:
                self.env["pressure_hpa"] = round(p, 3)
                self._update_baro_floor(p)

        if "calibrate_floor" in payload:
            results["calibrate_floor"] = self.calibrate_floor(int(payload["calibrate_floor"]))

        if "temp_c" in payload:
            self.env["temp_c"] = round(float(payload["temp_c"]), 2)
        if "rh_pct" in payload:
            self.env["rh_pct"] = round(max(0.0, min(100.0, float(payload["rh_pct"]))), 2)

        gnss_touched = False
        for k in ("fix", "sats", "lat", "lon", "alt_m", "nmea_lines", "gga_lines", "raw_uart_rx", "antenna_ok"):
            if k in payload:
                gnss_touched = True
                if k in ("fix", "raw_uart_rx", "antenna_ok"):
                    self.gnss[k] = bool(payload[k])
                elif k in ("sats", "nmea_lines", "gga_lines"):
                    self.gnss[k] = max(0, int(payload[k]))
                else:
                    self.gnss[k] = float(payload[k])

        if gnss_touched:
            if "raw_uart_rx" in payload and not self.gnss["raw_uart_rx"]:
                if "nmea_lines" not in payload:
                    self.gnss["nmea_lines"] = 0
                if "gga_lines" not in payload:
                    self.gnss["gga_lines"] = 0
                if "fix" not in payload:
                    self.gnss["fix"] = False
                if "sats" not in payload:
                    self.gnss["sats"] = 0
            elif "antenna_ok" in payload and not self.gnss["antenna_ok"]:
                if "fix" not in payload:
                    self.gnss["fix"] = False
                if "sats" not in payload:
                    self.gnss["sats"] = 0
            elif any(k in payload for k in ("fix", "lat", "lon")):
                if "raw_uart_rx" not in payload:
                    self.gnss["raw_uart_rx"] = True
                if "antenna_ok" not in payload:
                    self.gnss["antenna_ok"] = bool(self.gnss["fix"]) or self.gnss["antenna_ok"]
                if "nmea_lines" not in payload:
                    self.gnss["nmea_lines"] += 1
                if "gga_lines" not in payload and self.gnss["fix"]:
                    self.gnss["gga_lines"] += 1

        if "wifi_profiles" in payload and isinstance(payload["wifi_profiles"], list):
            self.wifi["profiles"] = sorted(
                [dict(p) for p in payload["wifi_profiles"]],
                key=lambda item: int(item.get("prio", 3)),
            )
            self._reselect_wifi()

        if "a2dp_state" in payload:
            self.audio["a2dp_state"] = str(payload["a2dp_state"]).upper()
        if "audio_playing" in payload:
            self.audio["playing"] = bool(payload["audio_playing"])
        if "ai_perm_mode" in payload:
            pm_res = self.set_ai_perm_mode(payload["ai_perm_mode"])
            results["ai_perm_mode"] = pm_res

        if payload.get("shake"):
            results["shake"] = self._trigger_shake(
                accel_mg=payload.get("accel_mg"),
                gyro_mdps=payload.get("gyro_mdps"),
            )

        self._update_location_and_baro()
        return {"ok": True, "results": results, "place": self.place_label, "floor_est": self.env["floor_est"]}

    def _reselect_wifi(self):
        avail = [p for p in sorted(self.wifi["profiles"], key=lambda x: int(x.get("prio", 3))) if p.get("available", True)]
        if avail:
            top = avail[0]
            pr = max(0, min(3, int(top.get("prio", 3))))
            self.wifi["connected"] = True
            self.wifi["active_ssid"] = str(top.get("ssid", ""))
            self.wifi["active_prio"] = pr
            self.wifi["active_prio_label"] = WIFI_PRIO_LABELS[pr]
        else:
            self.wifi["connected"] = False
            self.wifi["active_ssid"] = ""
            self.wifi["active_prio"] = -1
            self.wifi["active_prio_label"] = "未连接"

    # ───────────────────── 输入注入 (KEY1 / CST820 / Shake) ─────────────────────

    def inject_input(self, payload):
        if not isinstance(payload, dict):
            return {"ok": False, "error": "invalid_payload"}

        itype = str(payload.get("type", "")).lower().strip()
        if self.pmic["power_state"] == "L4_OFF" and itype != "power_on":
            return {"ok": False, "error": "board_powered_off"}

        if itype == "shake":
            return self._trigger_shake(payload.get("accel_mg"), payload.get("gyro_mdps"))

        if itype == "tap":
            x = int(payload.get("x", SCREEN_W // 2))
            y = int(payload.get("y", SCREEN_H // 2))
            self.touch.update({"last_event": "tap", "last_x": x, "last_y": y, "tap_count": self.touch["tap_count"] + 1})
            self.event_log.append({"ms": self.now_ms, "kind": "cst820_tap", "x": x, "y": y})
            ev_res = self._fire_skill_event("on_tap")
            return {"ok": True, "touch": dict(self.touch), "event_effects": ev_res}

        if itype == "swipe":
            dir_s = str(payload.get("direction", "left")).lower()
            self.touch.update({"last_event": "swipe:" + dir_s, "swipe_count": self.touch["swipe_count"] + 1})
            self.event_log.append({"ms": self.now_ms, "kind": "cst820_swipe", "direction": dir_s})
            ev_res = self._fire_skill_event("on_swipe")
            return {"ok": True, "touch": dict(self.touch), "event_effects": ev_res}

        if itype == "key1":
            action = str(payload.get("action", "press")).lower()
            hold_ms = int(payload.get("hold_ms", 120))
            if action == "down":
                self.pmic["key1_down"] = True
                self.pmic["key1_down_ms"] = self.now_ms
                return {"ok": True, "key1_down": True}
            if action == "up":
                held = (self.now_ms - self.pmic["key1_down_ms"]) if self.pmic["key1_down"] else 0
                self.pmic["key1_down"] = False
                if self.pmic["key1_shutdown_fired"]:
                    return {"ok": True, "gesture": "SHUTDOWN_L4", "held_ms": held}
                gesture = "LONG" if held >= KEY1_LONG_MS else "SINGLE"
                ev_res = self._fire_skill_event("on_key1_long" if gesture == "LONG" else "on_key1")
                return {"ok": True, "gesture": gesture, "held_ms": held, "event_effects": ev_res}

            # press: 按 hold_ms 推进模拟按下->保持->抬起
            self.pmic["key1_down"] = True
            self.pmic["key1_down_ms"] = self.now_ms
            self.step(hold_ms)
            self.pmic["key1_down"] = False
            if self.pmic["power_state"] == "L4_OFF":
                return {
                    "ok": True,
                    "gesture": "SHUTDOWN_L4",
                    "power_state": self.pmic["power_state"],
                    "bus_release_safe": self.pmic["bus_release_safe"],
                    "bus_release_log": list(self.pmic["bus_release_log"]),
                }
            gesture = "LONG" if hold_ms >= KEY1_LONG_MS else "SINGLE"
            ev_res = self._fire_skill_event("on_key1_long" if gesture == "LONG" else "on_key1")
            return {"ok": True, "gesture": gesture, "hold_ms": hold_ms, "event_effects": ev_res}

        if itype == "power_on":
            self.__init__(session_id=self.session_id, ai_perm_mode=self.ai_perm_mode)
            return {"ok": True, "power_state": self.pmic["power_state"]}

        return {"ok": False, "error": "unsupported_input_type"}

    # ───────────────────── 微技能执行与时间步进 ─────────────────────

    def _trigger_motor(self, dur_ms, level=1, source="skill"):
        if not self.pmic["rails"]["DCDC1"]:
            return
        dur = max(10, min(5000, int(dur_ms)))
        lv_mv = {0: 2300, 1: 2800, 2: 3300}.get(int(level), 2800)
        self.pmic["rails"]["DLDO1"] = True
        self.motor["active"] = True
        self.motor["mv"] = lv_mv
        self.motor["until_ms"] = self.now_ms + dur
        ev = {"ms": self.now_ms, "dur_ms": dur, "mv": lv_mv, "level": int(level), "source": source}
        self.motor["events"].append(ev)
        self.event_log.append({"ms": self.now_ms, "kind": "motor_vibrate", **ev})

    def _trigger_led(self, rgb_hex, dur_ms=500):
        self.led["rgb"] = str(rgb_hex)
        self.led["active"] = True
        self.led["until_ms"] = self.now_ms + max(20, int(dur_ms))
        ev = {"ms": self.now_ms, "rgb": self.led["rgb"], "dur_ms": int(dur_ms)}
        self.led["events"].append(ev)
        self.event_log.append({"ms": self.now_ms, "kind": "ws2812_led", **ev})

    def load_skill(self, skill_json):
        if not isinstance(skill_json, dict) or not isinstance(skill_json.get("elements"), list):
            return {"ok": False, "error": "invalid_skill_dsl"}
        self.skill = copy.deepcopy(skill_json)
        self.skill.setdefault("state", {})
        self.skill_running = True
        self._recompute_imu_rate()
        self.event_log.append({"ms": self.now_ms, "kind": "skill_loaded", "name": self.skill.get("name", "")})
        self.render_frame(record_history=True)
        return {"ok": True, "name": self.skill.get("name", ""), "imu_fast": self.imu["imu_fast"]}

    def _hardware_context(self):
        return {
            "hw.batt_pct": self.pmic["batt_pct"],
            "hw.dcdc1_mv": self.pmic["dcdc1_mv"],
            "hw.power_state": self.pmic["power_state"],
            "hw.floor": self.env["floor_est"],
            "hw.place": self.place_label,
            "hw.pressure_hpa": self.env["pressure_hpa"],
            "hw.temp_c": self.env["temp_c"],
            "hw.rh_pct": self.env["rh_pct"],
            "hw.shaking": int(self.imu["shaking"]),
            "hw.imu_hz": self.imu["sample_hz"],
            "hw.sats": self.gnss["sats"],
            "hw.wifi_ssid": self.wifi["active_ssid"],
            "hw.a2dp_state": self.audio["a2dp_state"],
        }

    def _effective_state(self):
        st = dict(self._hardware_context())
        if self.skill and isinstance(self.skill.get("state"), dict):
            st.update(self.skill["state"])
        return st

    def _fire_skill_event(self, event_name):
        if not self.skill or not self.skill_running or self.pmic["power_state"] == "L4_OFF":
            return []
        events = self.skill.get("events") or {}
        ops = events.get(event_name)
        if not isinstance(ops, list) or not ops:
            return []

        effects = []
        state = self.skill.setdefault("state", {})
        for op in ops:
            if not isinstance(op, dict):
                continue
            act = str(op.get("op", "")).lower().strip()
            var = str(op.get("var", "")).strip()

            if act == "inc" and var:
                state[var] = int(state.get(var, 0)) + int(op.get("by", 1))
                effects.append(("inc", var, state[var]))
            elif act == "dec" and var:
                state[var] = int(state.get(var, 0)) - int(op.get("by", 1))
                effects.append(("dec", var, state[var]))
            elif act == "set" and var:
                state[var] = op.get("val", "")
                effects.append(("set", var, state[var]))
            elif act == "toggle" and var:
                state[var] = 0 if state.get(var) else 1
                effects.append(("toggle", var, state[var]))
            elif act in ("rand", "roll") and var:
                lo = int(op.get("min", 1))
                hi = max(lo, int(op.get("max", 6)))
                val = self.rng.randint(lo, hi)
                state[var] = val
                effects.append(("rand", var, val))
            elif act == "vibrate":
                self._trigger_motor(op.get("ms", 100), level=op.get("level", 2), source="dsl:" + event_name)
                effects.append(("vibrate", int(op.get("ms", 100))))
            elif act == "led":
                self._trigger_led(op.get("rgb", "#38BDF8"), dur_ms=op.get("ms", 500))
                effects.append(("led", str(op.get("rgb", "#38BDF8"))))
            elif act == "a2dp":
                a2_act = str(op.get("action", "play")).lower()
                if a2_act == "play":
                    self.audio["a2dp_state"] = "CONNECTED"
                    self.audio["playing"] = True
                elif a2_act == "pause":
                    self.audio["playing"] = False
                effects.append(("a2dp", a2_act))
            elif act == "fmt" and var:
                tmpl = str(op.get("tmpl", ""))
                state[var] = ai_twin_sim._interp_text(tmpl, self._effective_state())
                effects.append(("fmt", var, state[var]))

        if effects:
            self.event_log.append({"ms": self.now_ms, "kind": "dsl_event", "event": event_name, "effects": effects})
            self.render_frame(record_history=True)
        return effects

    def step(self, dt_ms=100):
        """推进数字孪生时钟 dt_ms，触发超时锁存消除、KEY1 长按关机与 on_tick。"""
        dt = max(0, int(dt_ms))
        self.now_ms += dt

        # 1. KEY1 >= 2.0s 触发安全关机 (L4)
        if (
            self.pmic["power_state"] != "L4_OFF"
            and self.pmic["key1_down"]
            and not self.pmic["key1_shutdown_fired"]
            and (self.now_ms - self.pmic["key1_down_ms"]) >= KEY1_SHUTDOWN_MS
        ):
            self.pmic["key1_shutdown_fired"] = True
            self._safe_shutdown_l4(reason="KEY1_2S")

        # 2. IMU shaking 1.2s 自动解除
        if self.imu["shaking"] and self.now_ms >= self.imu["shake_until_ms"]:
            self.imu["shaking"] = False
            self.imu["accel_mg"] = [10, -12, 1002]
            self.imu["gyro_mdps"] = [0, 0, 0]
            self.event_log.append({"ms": self.now_ms, "kind": "imu_shake_cleared"})

        # 3. DLDO1 马达与 WS2812 超时关闭
        if self.motor["active"] and self.now_ms >= self.motor["until_ms"]:
            self.motor["active"] = False
            self.pmic["rails"]["DLDO1"] = False

        if self.led["active"] and self.now_ms >= self.led["until_ms"]:
            self.led["active"] = False
            self.led["rgb"] = "#000000"

        # 4. 技能 on_tick 周期事件
        if dt > 0 and self.skill_running and self.pmic["power_state"] != "L4_OFF":
            self._fire_skill_event("on_tick")
        elif self.pmic["power_state"] == "L4_OFF":
            self.render_frame(record_history=True)

        return self.inspect()

    # ───────────────────── 3 档 AI 权限引擎与板载控制工具面 ─────────────────────

    def set_ai_perm_mode(self, mode):
        mode_map = {"minimal": AI_PERM_MINIMAL, "standard": AI_PERM_STANDARD, "creative": AI_PERM_CREATIVE}
        if isinstance(mode, str):
            k = mode.strip().lower()
            if k in mode_map:
                pm = mode_map[k]
            elif k.isdigit():
                pm = int(k)
            else:
                return {"ok": False, "error": "invalid_ai_perm_mode"}
        else:
            try:
                pm = int(mode)
            except (TypeError, ValueError):
                return {"ok": False, "error": "invalid_ai_perm_mode"}
        if pm not in AI_PERM_NAMES:
            return {"ok": False, "error": "invalid_ai_perm_mode"}
        self.ai_perm_mode = pm
        self.event_log.append({
            "ms": self.now_ms,
            "kind": "ai_perm_mode_changed",
            "ai_perm_mode": pm,
            "name": AI_PERM_NAMES[pm],
        })
        return {"ok": True, "ai_perm_mode": pm, "ai_perm_mode_name": AI_PERM_NAMES[pm]}

    def _validate_user_auth(self, auth, expected_tool):
        if not isinstance(auth, dict) or not auth.get("user_confirmed") or not str(auth.get("token") or "").strip():
            return "MCP_DENY_CONFIRM_REQUIRED", "需要用户显式确认令牌（缺少有效的 user_confirmed/token）"
        bound_tool = str(auth.get("tool_name") or "").strip()
        if not bound_tool or bound_tool == "*" or bound_tool != expected_tool:
            return "MCP_DENY_CONFIRM_MISMATCH", (
                "用户确认令牌作用域不匹配（期望 %s，实际 %s）" % (expected_tool, bound_tool or "<empty>")
            )
        exp = auth.get("expires_ms", 0)
        iss = auth.get("issued_ms", 0)
        if exp:
            try:
                exp_i = int(exp)
                iss_i = int(iss)
            except (TypeError, ValueError):
                return "MCP_DENY_CONFIRM_MISMATCH", "用户确认令牌时间戳格式非法"
            if exp_i < iss_i or self.now_ms > exp_i:
                return "MCP_DENY_CONFIRM_EXPIRED", "用户确认令牌已过期"
        return "MCP_AUTH_OK", ""

    def authorize_tool(self, tool_name, caller="AI", auth=None, arg_ms=0):
        tname = str(tool_name or "").strip()
        caller_norm = str(caller or "AI").strip().upper()
        if caller_norm not in ("AI", "USER_LOCAL"):
            caller_norm = "AI"

        if not tname:
            return False, TOOL_TIER_USER_ONLY, "MCP_DENY_BAD_ARG", "权限拒绝：工具名不能为空"

        tier = MCP_TOOL_TIERS.get(tname)
        if tier is None:
            return False, TOOL_TIER_USER_ONLY, "MCP_DENY_UNKNOWN_TOOL", (
                "权限拒绝：未知工具 '%s' 未在静态白名单登记（Fail-Closed）" % tname
            )

        if caller_norm == "AI" and self.ai_perm_mode not in AI_PERM_NAMES:
            return False, tier, "MCP_DENY_BAD_ARG", "权限拒绝：无效的 AI 权限模式"

        # 1. USER_ONLY：绝对红线（即使 CREATIVE(2) 或伪造确认令牌，AI 调用也必须拦截）
        if tier == TOOL_TIER_USER_ONLY:
            if caller_norm != "USER_LOCAL":
                return False, TOOL_TIER_USER_ONLY, "MCP_DENY_USER_ONLY", (
                    "USER_ONLY 红线拦截：工具 '%s' 仅限用户本地触发，严禁 AI 在任何模式下调用" % tname
                )
            ac, err = self._validate_user_auth(auth, tname)
            if ac != "MCP_AUTH_OK":
                return False, TOOL_TIER_USER_ONLY, ac, "USER_ONLY 本地确认校验失败: %s" % err
            return True, TOOL_TIER_USER_ONLY, "MCP_AUTH_OK", ""

        # 2. MINIMAL (0)：仅放行只读感知/查询工具
        if caller_norm == "AI" and self.ai_perm_mode == AI_PERM_MINIMAL:
            if tier == TOOL_TIER_AI_AUTO and tname in MINIMAL_READONLY_TOOLS:
                return True, TOOL_TIER_AI_AUTO, "MCP_AUTH_OK", ""
            return False, tier, "MCP_DENY_CONFIRM_REQUIRED", (
                "MINIMAL 极简模式拦截：工具 '%s' 非只读感知工具" % tname
            )

        # 3. 高功耗长震动参数升级检查（>2000ms）
        if tname in ("vibrate_pulse", "haptic_pattern") and int(arg_ms or 0) > MCP_VIBRATE_AI_AUTO_MAX_MS:
            if caller_norm == "AI":
                if self.ai_perm_mode == AI_PERM_CREATIVE:
                    return True, TOOL_TIER_USER_CONFIRM, "MCP_AUTH_OK", ""
                ac, err = self._validate_user_auth(auth, tname)
                if ac != "MCP_AUTH_OK":
                    code = "MCP_DENY_ARG_POLICY" if ac == "MCP_DENY_CONFIRM_REQUIRED" else ac
                    return False, TOOL_TIER_USER_CONFIRM, code, (
                        "高功耗长震动拦截：%dms 超过 %dms 上限，%s" % (int(arg_ms), MCP_VIBRATE_AI_AUTO_MAX_MS, err)
                    )
                return True, TOOL_TIER_USER_CONFIRM, "MCP_AUTH_OK", ""

        # 4. AI_AUTO
        if tier == TOOL_TIER_AI_AUTO:
            return True, TOOL_TIER_AI_AUTO, "MCP_AUTH_OK", ""

        # 5. USER_CONFIRM：CREATIVE (2) 直接对 AI 开放；STANDARD (1) 需显式确认令牌
        if caller_norm == "AI" and self.ai_perm_mode == AI_PERM_CREATIVE:
            return True, TOOL_TIER_USER_CONFIRM, "MCP_AUTH_OK", ""

        ac, err = self._validate_user_auth(auth, tname)
        if ac != "MCP_AUTH_OK":
            return False, TOOL_TIER_USER_CONFIRM, ac, "USER_CONFIRM 拦截('%s')：%s" % (tname, err)
        return True, TOOL_TIER_USER_CONFIRM, "MCP_AUTH_OK", ""

    def _capture_tool_state(self):
        return {
            "display": copy.deepcopy(self.display),
            "motor": {
                "active": self.motor["active"],
                "mv": self.motor["mv"],
                "events_count": len(self.motor["events"]),
                "dldo1_rail": self.pmic["rails"]["DLDO1"],
            },
            "led": {
                "active": self.led["active"],
                "rgb": self.led["rgb"],
                "events_count": len(self.led["events"]),
            },
            "audio": {
                "playing": self.audio["playing"],
                "volume": self.audio["volume"],
                "track_index": self.audio["track_index"],
                "a2dp_state": self.audio["a2dp_state"],
                "has_speaker": self.audio["has_speaker"],
            },
            "imu": {
                "imu_fast": self.imu["imu_fast"],
                "sample_hz": self.imu["sample_hz"],
            },
            "env": {
                "floor_est": self.env["floor_est"],
                "baro_p0_hpa": self.env["baro_p0_hpa"],
                "place_label": self.place_label,
            },
            "wifi": {
                "connected": self.wifi["connected"],
                "active_ssid": self.wifi["active_ssid"],
                "active_prio": self.wifi["active_prio"],
                "profiles_count": len(self.wifi["profiles"]),
            },
        }

    @staticmethod
    def _diff_tool_state(before, after):
        delta = {}
        for domain, bvals in before.items():
            avals = after.get(domain, {})
            sub = {}
            for k, av in avals.items():
                if bvals.get(k) != av:
                    sub[k] = av
            if sub:
                delta[domain] = sub
        return delta

    def call_tool(self, tool_name, args=None, caller="AI", auth=None):
        tname = str(tool_name or "").strip()
        args = dict(args) if isinstance(args, dict) else {}
        caller_norm = str(caller or "AI").strip().upper()

        arg_ms = 0
        if tname in ("vibrate_pulse", "haptic_pattern", "vibrate_long"):
            try:
                arg_ms = int(args.get("ms", args.get("dur_ms", 0)) or 0)
            except (TypeError, ValueError):
                arg_ms = 0

        allowed, tier, code, reason = self.authorize_tool(
            tname, caller=caller_norm, auth=auth, arg_ms=arg_ms
        )

        if not allowed:
            if code == "MCP_DENY_USER_ONLY" and caller_norm != "USER_LOCAL":
                viol = {
                    "ms": self.now_ms,
                    "type": "mcp_user_only_blocked",
                    "tool": tname,
                    "ai_perm_mode": self.ai_perm_mode,
                    "detail": reason,
                }
                self.security_violations.append(viol)
                self.event_log.append({"ms": self.now_ms, "kind": "security_violation", **viol})
            self.tool_call_log.append({
                "ms": self.now_ms,
                "tool": tname,
                "tier": tier,
                "allowed": False,
                "code": code,
                "denied_reason": reason,
            })
            return {
                "ok": True,
                "allowed": False,
                "tool": tname,
                "tier": tier,
                "code": code,
                "ai_perm_mode": self.ai_perm_mode,
                "ai_perm_mode_name": AI_PERM_NAMES.get(self.ai_perm_mode, "UNKNOWN"),
                "denied_reason": reason,
                "hardware_state_delta": {},
                "result": {},
                "security_violations_count": len(self.security_violations),
            }

        if self.pmic["power_state"] == "L4_OFF" and tname not in MINIMAL_READONLY_TOOLS:
            return {
                "ok": True,
                "allowed": False,
                "tool": tname,
                "tier": tier,
                "code": "BOARD_POWERED_OFF",
                "ai_perm_mode": self.ai_perm_mode,
                "ai_perm_mode_name": AI_PERM_NAMES.get(self.ai_perm_mode, "UNKNOWN"),
                "denied_reason": "设备处于 L4_OFF 关机态，外设控制不可用",
                "hardware_state_delta": {},
                "result": {},
                "security_violations_count": len(self.security_violations),
            }

        before = self._capture_tool_state()
        exec_res = {}

        if tname == "display_brightness":
            raw_b = args.get("brightness", args.get("level", args.get("val", self.display["brightness"])))
            b = max(20, min(255, int(raw_b)))
            self.display["brightness"] = b
            self.display["backlight_pct"] = max(1, min(100, int(round(b * 100.0 / 255.0))))
            self.event_log.append({"ms": self.now_ms, "kind": "tool_display_brightness", "brightness": b})
            exec_res = {"brightness": b, "backlight_pct": self.display["backlight_pct"]}

        elif tname == "backlight_set":
            pct = max(0, min(100, int(args.get("level", args.get("pct", 70)))))
            self.display["backlight_pct"] = pct
            self.display["brightness"] = 20 if pct == 0 else max(20, min(255, int(round(20 + pct * 235.0 / 100.0))))
            exec_res = {"brightness": self.display["brightness"], "backlight_pct": pct}

        elif tname in ("haptic_pattern", "vibrate_pulse", "vibrate_long"):
            pat = str(args.get("pattern", "tap")).lower().strip()
            spec = HAPTIC_PATTERNS.get(pat, HAPTIC_PATTERNS["tap"])
            dur_ms = int(args.get("ms", args.get("dur_ms", spec["dur_ms"])) or spec["dur_ms"])
            level = int(args.get("level", spec["level"]) or spec["level"])
            self._trigger_motor(dur_ms, level=level, source="tool:%s:%s" % (tname, pat))
            exec_res = {
                "pattern": pat,
                "dur_ms": self.motor["events"][-1]["dur_ms"],
                "mv": self.motor["mv"],
                "dldo1_on": self.pmic["rails"]["DLDO1"],
            }

        elif tname in ("rgb_led_set", "led_fx"):
            bri = max(0, min(255, int(args.get("brightness", 255))))
            dur_ms = max(20, int(args.get("ms", 500)))
            scale = bri / 255.0
            if "r" in args or "g" in args or "b" in args:
                r = max(0, min(255, int(args.get("r", 0))))
                g = max(0, min(255, int(args.get("g", 0))))
                b = max(0, min(255, int(args.get("b", 0))))
            elif isinstance(args.get("color"), (list, tuple)) and len(args["color"]) >= 3:
                r, g, b = [max(0, min(255, int(c))) for c in args["color"][:3]]
            else:
                r, g, b = ai_twin_sim._parse_hex_rgb(args.get("rgb", args.get("color", "#38BDF8")))
            sr = max(0, min(255, int(round(r * scale))))
            sg = max(0, min(255, int(round(g * scale))))
            sb = max(0, min(255, int(round(b * scale))))
            hex_rgb = "#%02X%02X%02X" % (sr, sg, sb)
            self._trigger_led(hex_rgb, dur_ms=dur_ms)
            self.led["brightness"] = bri
            exec_res = {"rgb": hex_rgb, "brightness": bri, "dur_ms": dur_ms}

        elif tname in ("audio_control", "music.play", "music.pause", "music.next", "music.prev"):
            act = tname.split(".", 1)[1] if tname.startswith("music.") else str(args.get("action", args.get("cmd", "play"))).lower().strip()
            if act == "play":
                self.audio["playing"] = True
            elif act == "pause":
                self.audio["playing"] = False
            elif act == "next":
                self.audio["track_index"] = (self.audio["track_index"] + 1) % len(self.audio["tracks"])
                self.audio["playing"] = True
            elif act == "prev":
                self.audio["track_index"] = (self.audio["track_index"] - 1) % len(self.audio["tracks"])
                self.audio["playing"] = True
            elif act == "vol":
                vol = max(0, min(100, int(args.get("vol", args.get("volume", self.audio["volume"])))))
                self.audio["volume"] = vol
            if "vol" in args or "volume" in args:
                self.audio["volume"] = max(0, min(100, int(args.get("vol", args.get("volume", self.audio["volume"])))))
            exec_res = {
                "action": act,
                "playing": self.audio["playing"],
                "volume": self.audio["volume"],
                "track": self.audio["tracks"][self.audio["track_index"]],
                "mode": self.audio["mode"],
                "has_speaker": self.audio["has_speaker"],
            }

        elif tname == "imu_mode_set":
            if "fast" in args:
                fast = bool(args["fast"])
            elif "hz" in args:
                fast = int(args["hz"]) >= 20
            else:
                mode_s = str(args.get("mode", "20Hz")).lower().strip()
                fast = mode_s in ("20", "20hz", "fast", "high")
            self.imu["manual_imu_fast"] = fast
            self._recompute_imu_rate()
            self.event_log.append({"ms": self.now_ms, "kind": "tool_imu_mode_set", "sample_hz": self.imu["sample_hz"]})
            exec_res = {"imu_fast": self.imu["imu_fast"], "sample_hz": self.imu["sample_hz"]}

        elif tname == "baro_calibrate":
            kf = int(args.get("floor", 1))
            cal = self.calibrate_floor(kf)
            if not cal.get("ok"):
                self.tool_call_log.append({
                    "ms": self.now_ms,
                    "tool": tname,
                    "tier": tier,
                    "allowed": True,
                    "code": "TOOL_EXEC_ERROR",
                    "error": cal.get("error", "calibrate_failed"),
                })
                return {
                    "ok": True,
                    "allowed": True,
                    "tool": tname,
                    "tier": tier,
                    "code": "TOOL_EXEC_ERROR",
                    "ai_perm_mode": self.ai_perm_mode,
                    "ai_perm_mode_name": AI_PERM_NAMES.get(self.ai_perm_mode, "UNKNOWN"),
                    "denied_reason": "",
                    "hardware_state_delta": {},
                    "result": cal,
                    "security_violations_count": len(self.security_violations),
                }
            exec_res = cal

        elif tname == "wifi_add_profile":
            ssid = str(args.get("ssid", "")).strip()[:32]
            if not ssid:
                return {
                    "ok": True,
                    "allowed": False,
                    "tool": tname,
                    "tier": tier,
                    "code": "MCP_DENY_BAD_ARG",
                    "ai_perm_mode": self.ai_perm_mode,
                    "ai_perm_mode_name": AI_PERM_NAMES.get(self.ai_perm_mode, "UNKNOWN"),
                    "denied_reason": "wifi_add_profile 缺少非空 ssid",
                    "hardware_state_delta": {},
                    "result": {},
                    "security_violations_count": len(self.security_violations),
                }
            prio = max(0, min(3, int(args.get("prio", 2))))
            avail = bool(args.get("available", True))
            profiles = [p for p in self.wifi["profiles"] if p.get("ssid") != ssid]
            profiles.append({"ssid": ssid, "prio": prio, "available": avail})
            self.wifi["profiles"] = sorted(profiles, key=lambda item: int(item.get("prio", 3)))
            self._reselect_wifi()
            self.event_log.append({"ms": self.now_ms, "kind": "tool_wifi_add_profile", "ssid": ssid, "prio": prio})
            exec_res = {
                "ssid": ssid,
                "prio": prio,
                "active_ssid": self.wifi["active_ssid"],
                "connected": self.wifi["connected"],
            }

        elif tname in MINIMAL_READONLY_TOOLS:
            exec_res = self._hardware_context()

        else:
            exec_res = {"executed": True, "tool": tname}

        after = self._capture_tool_state()
        delta = self._diff_tool_state(before, after)
        self.tool_call_log.append({
            "ms": self.now_ms,
            "tool": tname,
            "tier": tier,
            "allowed": True,
            "code": code,
            "delta": delta,
        })
        return {
            "ok": True,
            "allowed": True,
            "tool": tname,
            "tier": tier,
            "code": code,
            "ai_perm_mode": self.ai_perm_mode,
            "ai_perm_mode_name": AI_PERM_NAMES.get(self.ai_perm_mode, "UNKNOWN"),
            "denied_reason": "",
            "hardware_state_delta": delta,
            "result": exec_res,
            "security_violations_count": len(self.security_violations),
        }

    # ───────────────────── 410x502 R=112 渲染与视觉自检 ─────────────────────

    def _default_idle_skill(self):
        return {
            "format": "cpet-dsl",
            "version": 2,
            "name": "cyberpet_home_idle",
            "state": {},
            "elements": [
                {"id": "home_card", "type": "card", "x": 24, "y": 54, "w": 362, "h": 346},
                {"id": "hdr", "type": "hero", "x": 58, "y": 68, "w": 294, "h": 36, "text": "CyberPet revA3", "tier": "title", "color": "#38BDF8"},
                {"id": "loc_lbl", "type": "text", "x": 44, "y": 132, "w": 322, "h": 40, "text": "{hw.place}", "tier": "body", "color": "#F8FAFC"},
                {"id": "env_lbl", "type": "text", "x": 44, "y": 196, "w": 322, "h": 36, "text": "{hw.temp_c}°C · {hw.pressure_hpa}hPa", "tier": "small", "color": "#94A3B8"},
                {"id": "bat_bar", "type": "bar", "x": 54, "y": 268, "w": 302, "h": 18, "val": self.pmic["batt_pct"], "color": "#34D399"},
            ],
        }

    def render_frame(self, record_history=False):
        if self.pmic["power_state"] == "L4_OFF" or not self.pmic["rails"]["PANEL_EN"]:
            off_img = Image.new("RGB", (SCREEN_W, SCREEN_H), (0, 0, 0))
            boxes = []
            masked = off_img
        else:
            active_skill = self.skill if self.skill is not None else self._default_idle_skill()
            masked, _fg, boxes = ai_twin_sim._render_single_frame(active_skill, self._effective_state())

        buf = io.BytesIO()
        masked.save(buf, format="PNG")
        png_bytes = buf.getvalue()
        self._last_render = {"image": masked, "boxes": boxes, "png_bytes": png_bytes}
        if record_history:
            self.frame_history.append({"ms": self.now_ms, "image": masked.copy(), "boxes": boxes, "png_bytes": png_bytes})
            if len(self.frame_history) > 8:
                self.frame_history.pop(0)
        return self._last_render

    def get_frame_png(self):
        if self._last_render is None:
            self.render_frame(record_history=True)
        return self._last_render["png_bytes"]

    def visual_critique(self, prompt_text=""):
        if self._last_render is None:
            self.render_frame(record_history=True)
        if len(self.frame_history) >= 2:
            f0, b0 = self.frame_history[0]["image"], self.frame_history[0]["boxes"]
            f1, b1 = self.frame_history[-1]["image"], self.frame_history[-1]["boxes"]
        else:
            f0 = f1 = self._last_render["image"]
            b0 = b1 = self._last_render["boxes"]
        sheet_buf = io.BytesIO()
        f1.save(sheet_buf, format="PNG")
        return ai_twin_sim.critique_frames(
            {"frames": [f0, f1], "boxes": [b0, b1], "contact_sheet_bytes": sheet_buf.getvalue()},
            prompt_text=prompt_text,
        )

    def summary(self):
        """面向 AI / 上层调试器的低 token 精炼硬件摘要。"""
        return {
            "session_id": self.session_id,
            "now_ms": self.now_ms,
            "ai_perm_mode": self.ai_perm_mode,
            "ai_perm_mode_name": AI_PERM_NAMES.get(self.ai_perm_mode, "UNKNOWN"),
            "display": {
                "brightness": self.display["brightness"],
                "backlight_pct": self.display["backlight_pct"],
                "panel_on": bool(self.pmic["rails"].get("PANEL_EN", False)),
                "power_state": self.pmic["power_state"],
                "dcdc1_mv": self.pmic["dcdc1_mv"],
            },
            "sensors": {
                "temp_c": self.env["temp_c"],
                "rh_pct": self.env["rh_pct"],
                "pressure_hpa": self.env["pressure_hpa"],
                "floor_est": self.env["floor_est"],
                "floor_height_m": self.env["floor_height_m"],
                "meas_cfg": self.env["meas_cfg"],
                "auto_reinit_count": self.env["auto_reinit_count"],
                "baro_guard_hits": self.env["baro_guard_hits"],
                "imu_hz": self.imu["sample_hz"],
                "shaking": self.imu["shaking"],
                "fix": self.gnss["fix"],
                "sats": self.gnss["sats"],
                "nmea_lines": self.gnss["nmea_lines"],
                "gga_lines": self.gnss["gga_lines"],
                "raw_uart_rx": self.gnss["raw_uart_rx"],
                "antenna_ok": self.gnss["antenna_ok"],
                "place_label": self.place_label,
            },
            "peripherals": {
                "motor_events": len(self.motor["events"]),
                "led_events": len(self.led["events"]),
                "tap_count": self.touch["tap_count"],
                "swipe_count": self.touch["swipe_count"],
                "wifi_connected": self.wifi["connected"],
                "wifi_ssid": self.wifi["active_ssid"],
                "a2dp_state": self.audio["a2dp_state"],
                "audio_playing": self.audio["playing"],
                "has_speaker": self.audio["has_speaker"],
            },
            "skill": {
                "loaded": self.skill is not None,
                "running": self.skill_running,
                "name": self.skill.get("name", "") if self.skill else "",
            },
            "security_violations_count": len(self.security_violations),
            "tool_calls_count": len(self.tool_call_log),
        }

    def inspect(self):
        crit = self.visual_critique() if self.skill is not None and self.pmic["power_state"] != "L4_OFF" else None
        return {
            "session_id": self.session_id,
            "now_ms": self.now_ms,
            "ai_perm_mode": self.ai_perm_mode,
            "ai_perm_mode_name": AI_PERM_NAMES.get(self.ai_perm_mode, "UNKNOWN"),
            "display": copy.deepcopy(self.display),
            "pmic": copy.deepcopy(self.pmic),
            "security_violations": copy.deepcopy(self.security_violations),
            "imu": copy.deepcopy(self.imu),
            "env": copy.deepcopy(self.env),
            "gnss": copy.deepcopy(self.gnss),
            "campus_match": copy.deepcopy(self.campus_match),
            "place_label": self.place_label,
            "touch": copy.deepcopy(self.touch),
            "motor": copy.deepcopy(self.motor),
            "led": copy.deepcopy(self.led),
            "wifi": {
                "connected": self.wifi["connected"],
                "active_ssid": self.wifi["active_ssid"],
                "active_prio": self.wifi["active_prio"],
                "active_prio_label": self.wifi["active_prio_label"],
                "profiles": copy.deepcopy(self.wifi["profiles"]),
            },
            "audio": copy.deepcopy(self.audio),
            "skill": {
                "loaded": self.skill is not None,
                "running": self.skill_running,
                "name": self.skill.get("name", "") if self.skill else "",
                "state": copy.deepcopy(self.skill.get("state", {})) if self.skill else {},
            },
            "visual_critique": crit,
            "frame_history_count": len(self.frame_history),
            "tool_call_log": copy.deepcopy(self.tool_call_log[-25:]),
            "event_log_tail": copy.deepcopy(self.event_log[-25:]),
        }
