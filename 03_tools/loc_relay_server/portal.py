#!/usr/bin/env python3
"""
CyberPet Mobile Portal SQLite 持久化状态引擎（零第三方依赖，仅 Python 3 标准库）。

设计原则：
  1. 严格与既有 E2EE 寻伴中继 (/v1/loc/*) 隔离，独立维护 SQLite (portal.db)；
  2. 遵循“板子=身体，手机=窗口”闭环：
     - 板子心跳/交互上报身体快照 (presence/track_title/place_label/mood/batt) 与猫回复；
     - 下发给板子的 pending_messages 严格控制序列化总字节 < 1500 B（匹配 HSPI MTU 2048 B），
       并采用 ack_msg_id 显式游标确认，杜绝读即焚丢记忆；
     - 音乐播放期间 (presence="DJ_BUSY" 且未超 TTL) 由服务端直接秒回打碟勿扰自动回复，
       不触发任何 LLM 调用也不唤醒板子射频，用户留言保留至播完切回 IDLE 后再拉取；
     - 超过 presence_ttl_sec 未收到心跳自动视为 OFFLINE，并由服务端秒回离线自动回复。
"""

import hashlib
import hmac
import json
import os
import re
import secrets
import sqlite3
import threading
import time

DEFAULT_PRESENCE_TTL_SEC = 90
MIN_PRESENCE_TTL_SEC = 15
MAX_PRESENCE_TTL_SEC = 600
VALID_PRESENCES = ("IDLE", "DJ_BUSY", "OFFLINE")
BOARD_SYNC_MAX_JSON_BYTES = 1500
MAX_USER_MSG_CHARS = 1000
MAX_PAIR_FAILS_WINDOW = 10
PAIR_FAIL_WINDOW_SEC = 600

DJ_REPLY_TEMPLATES_WITH_TRACK = (
    "【自动回复】正在打碟，勿扰～（正在放：《{track}》）耳机线都要蹦起来了，留言我先记在门口小黑板上，播完这轮就看喵！",
    "【自动回复】正在打碟，勿扰（当前曲目：《{track}》）🐾 本猫正全神贯注管 A2DP 节拍呢，等我摘下耳机就第一时间回你～",
    "【自动回复】正在打碟，勿扰！《{track}》正放到副歌部分，爪子腾不开，你的话我已经存进小黑板啦～",
)

DJ_REPLY_TEMPLATES_NO_TRACK = (
    "【自动回复】正在打碟，勿扰～ 本猫正专心通过蓝牙耳机放歌呢，留言已记在小黑板上，播完就看喵！",
    "【自动回复】正在打碟，勿扰🐾 音乐时间暂不碰聊天射频，你的留言我已收到，等停下来立刻回你～",
)

OFFLINE_AUTO_REPLY = (
    "【自动回复】猫在板子上打盹中（本体离线），等本体连上 Wi-Fi 会第一时间看到你的留言~"
)


def _hash_secret(secret):
    return hashlib.sha256(secret.encode("utf-8")).hexdigest()


def verify_factory_auth(factory_psk, device_id, header_sig):
    """校验出厂预置准入签名 X-Factory-Auth = hex(HMAC-SHA256(CPET_FACTORY_PSK, device_id))。"""
    if not factory_psk:
        return True
    if not isinstance(header_sig, str) or not header_sig.strip():
        return False
    expected = hmac.new(
        factory_psk.encode("utf-8"),
        device_id.strip().encode("utf-8"),
        hashlib.sha256,
    ).hexdigest()
    return hmac.compare_digest(expected, header_sig.strip().lower())


def _valid_device_id(did):
    if not isinstance(did, str):
        return False
    did = did.strip()
    if not (1 <= len(did) <= 32):
        return False
    return all(c.isalnum() or c in "-_:" for c in did)


def _normalize_pair_code(raw):
    if raw is None:
        return ""
    return re.sub(r"[\s-]+", "", str(raw).strip()).upper()


def _trim_utf8_ellipsis(text, max_bytes):
    if max_bytes <= 0:
        return ""
    raw = text.encode("utf-8")
    if len(raw) <= max_bytes:
        return text
    ell = "…".encode("utf-8")
    budget = max(0, max_bytes - len(ell))
    cut = raw[:budget]
    while cut:
        try:
            return cut.decode("utf-8") + "…"
        except UnicodeDecodeError:
            cut = cut[:-1]
    return ""


_WIFI_PRIO_LABELS = {
    "0": "学校网",
    "1": "手机热点",
    "2": "家中 Wi-Fi",
    "3": "自定义",
}


def _extract_kv_tokens(text):
    """解析形如 `key=val key2="quoted val" pass=` 的键值序列，返回 (key, val, val_start, val_end) 列表。"""
    tokens = []
    n = len(text)
    i = 0
    while i < n:
        while i < n and text[i].isspace():
            i += 1
        if i >= n:
            break
        eq = text.find("=", i)
        if eq == -1 or any(ch.isspace() for ch in text[i:eq]):
            while i < n and not text[i].isspace():
                i += 1
            continue
        key = text[i:eq].strip().lower()
        v_start = eq + 1
        j = v_start
        if j < n and text[j] in ('"', "'"):
            quote = text[j]
            j += 1
            chars = []
            while j < n:
                ch = text[j]
                if ch == "\\" and j + 1 < n:
                    chars.append(text[j + 1])
                    j += 2
                    continue
                if ch == quote:
                    j += 1
                    break
                chars.append(ch)
                j += 1
            val = "".join(chars)
            v_end = j
        else:
            while j < n and not text[j].isspace():
                j += 1
            val = text[v_start:j]
            v_end = j
        tokens.append((key, val, v_start, v_end))
        i = v_end
    return tokens


_NL_WIFI_PASS_RE = re.compile(
    r'(?i)(wi-?fi.*?密码(?:\s*(?:是|为|:|：|=))?\s*)("([^"]*)"|\'([^\']*)\'|([^\s,，。;；!！?？]+))'
)


def _sanitize_wifi_message_for_mobile(content):
    """对 /wifi_add 及自然语言配网密码做手机端/落盘脱敏，绝不回显或滞留密码明文。"""
    m = re.match(r"^\s*/wifi_add(?:\s+(.*))?$", content, flags=re.IGNORECASE | re.DOTALL)
    if not m:
        nl = _NL_WIFI_PASS_RE.search(content)
        if not nl:
            return content, content
        pwd_val = nl.group(3) or nl.group(4) or nl.group(5) or ""
        if not pwd_val:
            return content, content
        masked_nl = _NL_WIFI_PASS_RE.sub(r"\1******", content)
        return masked_nl, "📶 Wi-Fi 配网消息（密码已隐藏）"

    rest = m.group(1) or ""
    offset = m.start(1) if m.group(1) is not None else len(content)
    tokens = _extract_kv_tokens(rest)

    ssid = ""
    has_pass = False
    prio = ""
    masked_parts = []
    cursor = 0

    for key, val, vs, ve in tokens:
        if key == "ssid":
            ssid = val
        elif key in ("pass", "password", "pwd", "psk"):
            if val != "":
                has_pass = True
                masked_parts.append(content[cursor:offset + vs])
                masked_parts.append("******")
                cursor = offset + ve
        elif key in ("prio", "priority"):
            prio = val

    masked_parts.append(content[cursor:])
    masked_content = "".join(masked_parts) if masked_parts else content

    prio_tag = _WIFI_PRIO_LABELS.get(prio, ("优先级 %s" % prio) if prio else "")
    pass_tag = "密码已隐藏" if has_pass else "开放网络"
    meta_parts = [p for p in (prio_tag, pass_tag) if p]
    meta_str = "（%s）" % "，".join(meta_parts)

    if ssid:
        display_content = "📶 发送 Wi-Fi 配置：%s%s" % (ssid, meta_str)
    else:
        display_content = "📶 发送 Wi-Fi 配置%s" % meta_str
    return masked_content, display_content


def _format_mobile_message(msg_id, sender, content, created_ts, acked_by_board):
    masked_content, display_content = _sanitize_wifi_message_for_mobile(content)
    return {
        "id": int(msg_id),
        "sender": sender,
        "content": masked_content,
        "display_content": display_content,
        "created_ts": int(created_ts),
        "acked_by_board": int(acked_by_board),
    }


class PortalStore:
    """线程安全的 Mobile Portal SQLite 状态与消息游标存储。"""

    def __init__(self, db_path, clock_fn=None, factory_psk=None):
        self._db_path = os.path.abspath(db_path)
        self._clock = clock_fn or time.time
        self._factory_psk = (os.environ.get("CPET_FACTORY_PSK", "") if factory_psk is None else factory_psk).strip()
        self._lock = threading.RLock()
        self._pair_fails = {}  # (ip, device_id) -> list[ts]

        parent = os.path.dirname(self._db_path)
        if parent and not os.path.exists(parent):
            os.makedirs(parent, exist_ok=True)

        self._conn = sqlite3.connect(self._db_path, check_same_thread=False)
        self._conn.row_factory = sqlite3.Row
        self._init_schema()

    def close(self):
        with self._lock:
            if self._conn is not None:
                self._conn.close()
                self._conn = None

    def _init_schema(self):
        with self._lock:
            self._conn.execute("PRAGMA journal_mode=WAL")
            self._conn.execute("PRAGMA synchronous=NORMAL")
            self._conn.execute(
                """
                CREATE TABLE IF NOT EXISTS portal_devices (
                    device_id         TEXT PRIMARY KEY,
                    device_token_hash TEXT NOT NULL DEFAULT '',
                    pair_code         TEXT NOT NULL,
                    portal_token      TEXT NOT NULL DEFAULT '',
                    pet_name          TEXT NOT NULL DEFAULT 'CyberPet',
                    presence          TEXT NOT NULL DEFAULT 'IDLE',
                    track_title       TEXT NOT NULL DEFAULT '',
                    place_label       TEXT NOT NULL DEFAULT '',
                    mood              TEXT NOT NULL DEFAULT '',
                    batt              INTEGER NOT NULL DEFAULT -1,
                    last_seen_ts      INTEGER NOT NULL DEFAULT 0,
                    presence_ttl_sec  INTEGER NOT NULL DEFAULT 90
                )
                """
            )
            self._conn.execute(
                """
                CREATE TABLE IF NOT EXISTS portal_messages (
                    id             INTEGER PRIMARY KEY AUTOINCREMENT,
                    device_id      TEXT NOT NULL,
                    sender         TEXT NOT NULL,
                    content        TEXT NOT NULL,
                    created_ts     INTEGER NOT NULL,
                    acked_by_board INTEGER NOT NULL DEFAULT 0
                )
                """
            )
            self._conn.execute(
                """
                CREATE INDEX IF NOT EXISTS idx_portal_msgs_dev_id
                ON portal_messages (device_id, id)
                """
            )
            self._conn.commit()

    def _effective_presence(self, row, now_ts):
        raw_p = (row["presence"] or "OFFLINE").upper()
        if raw_p not in VALID_PRESENCES:
            raw_p = "OFFLINE"
        ttl = int(row["presence_ttl_sec"] or DEFAULT_PRESENCE_TTL_SEC)
        last_seen = int(row["last_seen_ts"] or 0)
        ago = max(0, int(now_ts) - last_seen) if last_seen > 0 else 0
        if raw_p == "OFFLINE" or last_seen <= 0 or (now_ts - last_seen) > ttl:
            return "OFFLINE", ago, ttl
        return raw_p, ago, ttl

    def _gen_pair_code(self):
        return "%06d" % secrets.randbelow(1000000)

    def _auth_mobile_locked(self, token, device_id=None):
        if not isinstance(token, str) or len(token.strip()) < 16:
            return None, (401, {"ok": False, "error": "unauthorized"})
        th = _hash_secret(token.strip())
        if device_id and _valid_device_id(device_id):
            row = self._conn.execute(
                "SELECT * FROM portal_devices WHERE lower(device_id) = lower(?)",
                (device_id.strip(),),
            ).fetchone()
            if row is None or not row["portal_token"] or not hmac.compare_digest(row["portal_token"], th):
                return None, (401, {"ok": False, "error": "unauthorized"})
            return row, None

        rows = self._conn.execute(
            "SELECT * FROM portal_devices WHERE portal_token != ''"
        ).fetchall()
        for row in rows:
            if hmac.compare_digest(row["portal_token"], th):
                return row, None
        return None, (401, {"ok": False, "error": "unauthorized"})

    def verify_ai_caller(self, device_id=None, device_token=None, portal_token=None, factory_auth=None):
        """供 AI Factory V2 复用的双端鉴权：允许已绑定手机 portal_token 或合法板端 device_token。"""
        with self._lock:
            if isinstance(portal_token, str) and portal_token.strip():
                row, err = self._auth_mobile_locked(portal_token, device_id)
                if err is not None:
                    return None, err
                return row["device_id"], None

            if not _valid_device_id(device_id):
                return None, (400, {"ok": False, "error": "invalid_device_id"})
            did = device_id.strip()
            tok = device_token.strip() if isinstance(device_token, str) else ""
            if len(tok) < 8 or len(tok) > 128:
                return None, (401, {"ok": False, "error": "invalid_token"})

            row = self._conn.execute(
                "SELECT device_id, device_token_hash FROM portal_devices WHERE device_id = ?",
                (did,),
            ).fetchone()
            if row is None:
                if not verify_factory_auth(self._factory_psk, did, factory_auth):
                    return None, (403, {"ok": False, "error": "untrusted_device"})
                return did, None

            stored_hash = row["device_token_hash"] or ""
            if not stored_hash or not hmac.compare_digest(stored_hash, _hash_secret(tok)):
                return None, (401, {"ok": False, "error": "invalid_token"})
            return did, None

    def _prune_pair_fails_locked(self, now_ts):
        cutoff = now_ts - PAIR_FAIL_WINDOW_SEC
        for k in list(self._pair_fails.keys()):
            kept = [t for t in self._pair_fails[k] if t >= cutoff]
            if kept:
                self._pair_fails[k] = kept
            else:
                del self._pair_fails[k]

    def _scrub_acked_wifi_secrets_locked(self, did, ack_msg_id):
        """设备确认收到消息后，立即把库内对应 /wifi_add 及自然语言密码原地覆写为脱敏版本。"""
        rows = self._conn.execute(
            """
            SELECT id, content
            FROM portal_messages
            WHERE device_id = ? AND sender = 'user' AND id <= ?
            """,
            (did, ack_msg_id),
        ).fetchall()
        for r in rows:
            masked, _ = _sanitize_wifi_message_for_mobile(r["content"])
            if masked != r["content"]:
                self._conn.execute(
                    "UPDATE portal_messages SET content = ? WHERE id = ?",
                    (masked, r["id"]),
                )

    def handle_board_sync(self, body, header_token=None, factory_auth=None):
        did = body.get("device_id", "")
        if not _valid_device_id(did):
            return 400, {"ok": False, "error": "invalid_device_id"}
        did = did.strip()

        token = body.get("device_token") or header_token or ""
        if not isinstance(token, str):
            return 400, {"ok": False, "error": "invalid_token"}
        token = token.strip()
        # 严格禁止空 device_token 建档或事后接管
        if len(token) < 8 or len(token) > 128:
            return 401, {"ok": False, "error": "invalid_token"}

        presence_raw = body.get("presence")
        if presence_raw is not None:
            presence = str(presence_raw).strip().upper()
            if presence not in VALID_PRESENCES:
                return 400, {"ok": False, "error": "invalid_presence"}
        else:
            presence = None

        ttl_raw = body.get("presence_ttl_sec")
        ttl_val = None
        if ttl_raw is not None:
            try:
                ttl_val = int(ttl_raw)
            except (TypeError, ValueError):
                return 400, {"ok": False, "error": "invalid_ttl"}
            ttl_val = max(MIN_PRESENCE_TTL_SEC, min(MAX_PRESENCE_TTL_SEC, ttl_val))

        batt_raw = body.get("batt")
        batt_val = None
        if batt_raw is not None:
            try:
                batt_val = int(batt_raw)
            except (TypeError, ValueError):
                return 400, {"ok": False, "error": "invalid_batt"}
            if batt_val < -1:
                batt_val = -1
            elif batt_val > 100:
                batt_val = 100

        ack_raw = body.get("ack_msg_id")
        ack_msg_id = 0
        if ack_raw is not None:
            try:
                ack_msg_id = int(ack_raw)
            except (TypeError, ValueError):
                return 400, {"ok": False, "error": "invalid_ack_msg_id"}

        replies_raw = body.get("replies")
        if replies_raw is not None and not isinstance(replies_raw, list):
            return 400, {"ok": False, "error": "invalid_replies"}

        with self._lock:
            now_ts = int(self._clock())
            row = self._conn.execute(
                "SELECT * FROM portal_devices WHERE device_id = ?",
                (did,),
            ).fetchone()

            if row is None:
                if not verify_factory_auth(self._factory_psk, did, factory_auth):
                    return 403, {"ok": False, "error": "untrusted_device"}
                tok_hash = _hash_secret(token)
                pair_code = self._gen_pair_code()
                pet_name = str(body.get("pet_name") or "CyberPet").strip()[:32] or "CyberPet"
                eff_p = presence or "IDLE"
                track = str(body.get("track_title") or "").strip()[:120] if eff_p == "DJ_BUSY" else ""
                place = str(body.get("place_label") or "").strip()[:64]
                mood = str(body.get("mood") or "平静").strip()[:32]
                batt = batt_val if batt_val is not None else -1
                ttl = ttl_val if ttl_val is not None else DEFAULT_PRESENCE_TTL_SEC
                self._conn.execute(
                    """
                    INSERT INTO portal_devices (
                        device_id, device_token_hash, pair_code, portal_token,
                        pet_name, presence, track_title, place_label, mood, batt,
                        last_seen_ts, presence_ttl_sec
                    ) VALUES (?, ?, ?, '', ?, ?, ?, ?, ?, ?, ?, ?)
                    """,
                    (did, tok_hash, pair_code, pet_name, eff_p, track, place, mood, batt, now_ts, ttl),
                )
            else:
                stored_hash = row["device_token_hash"] or ""
                if not stored_hash or not hmac.compare_digest(stored_hash, _hash_secret(token)):
                    return 401, {"ok": False, "error": "invalid_token"}

                pair_code = self._gen_pair_code() if body.get("refresh_pair_code") else row["pair_code"]
                pet_name = (
                    str(body["pet_name"]).strip()[:32]
                    if isinstance(body.get("pet_name"), str) and body["pet_name"].strip()
                    else row["pet_name"]
                )
                eff_p = presence if presence is not None else row["presence"]
                if "track_title" in body:
                    track = str(body.get("track_title") or "").strip()[:120]
                elif eff_p != "DJ_BUSY":
                    track = ""
                else:
                    track = row["track_title"]
                if eff_p != "DJ_BUSY" and presence is not None:
                    track = ""

                place = (
                    str(body["place_label"]).strip()[:64]
                    if "place_label" in body and body["place_label"] is not None
                    else row["place_label"]
                )
                mood = (
                    str(body["mood"]).strip()[:32]
                    if "mood" in body and body["mood"] is not None
                    else row["mood"]
                )
                batt = batt_val if batt_val is not None else row["batt"]
                ttl = ttl_val if ttl_val is not None else row["presence_ttl_sec"]

                self._conn.execute(
                    """
                    UPDATE portal_devices SET
                        device_token_hash = ?,
                        pair_code = ?,
                        pet_name = ?,
                        presence = ?,
                        track_title = ?,
                        place_label = ?,
                        mood = ?,
                        batt = ?,
                        last_seen_ts = ?,
                        presence_ttl_sec = ?
                    WHERE device_id = ?
                    """,
                    (stored_hash, pair_code, pet_name, eff_p, track, place, mood, batt, now_ts, ttl, did),
                )

            if ack_msg_id > 0:
                self._scrub_acked_wifi_secrets_locked(did, ack_msg_id)
                self._conn.execute(
                    """
                    UPDATE portal_messages
                    SET acked_by_board = 1
                    WHERE device_id = ? AND sender = 'user' AND id <= ?
                    """,
                    (did, ack_msg_id),
                )

            if replies_raw:
                for item in replies_raw[:8]:
                    if isinstance(item, dict):
                        txt = str(item.get("content") or "").strip()
                    elif isinstance(item, str):
                        txt = item.strip()
                    else:
                        continue
                    if not txt:
                        continue
                    self._conn.execute(
                        """
                        INSERT INTO portal_messages (device_id, sender, content, created_ts, acked_by_board)
                        VALUES (?, 'cat', ?, ?, 1)
                        """,
                        (did, txt[:MAX_USER_MSG_CHARS], now_ts),
                    )

            self._conn.commit()

            unacked_rows = self._conn.execute(
                """
                SELECT id, sender, content, created_ts
                FROM portal_messages
                WHERE device_id = ? AND sender = 'user' AND acked_by_board = 0
                ORDER BY id ASC
                LIMIT 32
                """,
                (did,),
            ).fetchall()

            # DJ_BUSY 期间板子暂停拉取正文，切回 IDLE 后按 <1500B 游标分页下发
            base_resp = {
                "ok": True,
                "device_id": did,
                "pair_code": pair_code,
                "presence": eff_p,
                "server_ts": now_ts,
                "pending_messages": [],
                "has_more": False,
            }

            if eff_p == "DJ_BUSY":
                base_resp["has_more"] = len(unacked_rows) > 0
                return 200, base_resp

            pending = []
            has_more = False
            for idx, r in enumerate(unacked_rows):
                entry = {
                    "id": int(r["id"]),
                    "sender": r["sender"],
                    "content": r["content"],
                    "created_ts": int(r["created_ts"]),
                }
                cand = dict(base_resp)
                cand["pending_messages"] = pending + [entry]
                cand["has_more"] = (idx + 1) < len(unacked_rows)
                raw_bytes = len(json.dumps(cand, ensure_ascii=False).encode("utf-8"))
                if raw_bytes < BOARD_SYNC_MAX_JSON_BYTES:
                    pending.append(entry)
                    continue

                if not pending:
                    # 第一条就超预算时做安全截断，保证响应必定 < 1500 B
                    empty_bytes = len(json.dumps(base_resp, ensure_ascii=False).encode("utf-8"))
                    shell_entry = dict(entry, content="")
                    shell_bytes = len(json.dumps(shell_entry, ensure_ascii=False).encode("utf-8"))
                    budget = max(32, BOARD_SYNC_MAX_JSON_BYTES - empty_bytes - shell_bytes - 48)
                    entry["content"] = _trim_utf8_ellipsis(entry["content"], budget)
                    entry["truncated"] = True
                    cand["pending_messages"] = [entry]
                    if len(json.dumps(cand, ensure_ascii=False).encode("utf-8")) < BOARD_SYNC_MAX_JSON_BYTES:
                        pending.append(entry)
                        has_more = (idx + 1) < len(unacked_rows)
                        break

                has_more = True
                break

            base_resp["pending_messages"] = pending
            base_resp["has_more"] = has_more
            return 200, base_resp

    def handle_mobile_pair(self, body, client_ip="0.0.0.0"):
        did = str(body.get("device_id") or "").strip()
        code = _normalize_pair_code(body.get("pair_code") or body.get("code"))
        if not _valid_device_id(did):
            return 400, {"ok": False, "error": "invalid_device_id"}
        if len(code) != 6 or not code.isdigit():
            return 400, {"ok": False, "error": "invalid_pair_code"}

        with self._lock:
            now_ts = int(self._clock())
            self._prune_pair_fails_locked(now_ts)
            fail_key = (str(client_ip), did.lower())
            fails = self._pair_fails.get(fail_key, [])
            if len(fails) >= MAX_PAIR_FAILS_WINDOW:
                return 429, {"ok": False, "error": "too_many_attempts"}

            row = self._conn.execute(
                "SELECT * FROM portal_devices WHERE lower(device_id) = lower(?)",
                (did,),
            ).fetchone()
            if row is None:
                self._pair_fails.setdefault(fail_key, []).append(now_ts)
                return 404, {"ok": False, "error": "device_not_found"}

            expected = _normalize_pair_code(row["pair_code"])
            if not expected or not hmac.compare_digest(expected, code):
                self._pair_fails.setdefault(fail_key, []).append(now_ts)
                return 403, {"ok": False, "error": "pair_code_mismatch"}

            self._pair_fails.pop(fail_key, None)
            portal_token = secrets.token_urlsafe(24)
            token_hash = _hash_secret(portal_token)
            self._conn.execute(
                "UPDATE portal_devices SET portal_token = ? WHERE device_id = ?",
                (token_hash, row["device_id"]),
            )
            self._conn.commit()
            return 200, {
                "ok": True,
                "device_id": row["device_id"],
                "portal_token": portal_token,
                "pet_name": row["pet_name"],
            }

    def handle_mobile_state(self, portal_token, device_id=None):
        with self._lock:
            row, err = self._auth_mobile_locked(portal_token, device_id)
            if err is not None:
                return err
            now_ts = int(self._clock())
            eff_p, ago, ttl = self._effective_presence(row, now_ts)
            return 200, {
                "ok": True,
                "device_id": row["device_id"],
                "pet_name": row["pet_name"],
                "presence": eff_p,
                "raw_presence": row["presence"],
                "track_title": row["track_title"] if eff_p == "DJ_BUSY" else "",
                "place_label": row["place_label"],
                "mood": row["mood"],
                "batt": int(row["batt"]),
                "last_seen_ts": int(row["last_seen_ts"]),
                "last_seen_ago_sec": ago,
                "presence_ttl_sec": ttl,
                "server_ts": now_ts,
            }

    def handle_mobile_send(self, body, portal_token):
        content = body.get("content", "")
        if not isinstance(content, str) or not content.strip():
            return 400, {"ok": False, "error": "empty_content"}
        clean_content = content.strip()[:MAX_USER_MSG_CHARS]
        did_hint = body.get("device_id")

        with self._lock:
            row, err = self._auth_mobile_locked(portal_token, did_hint)
            if err is not None:
                return err

            now_ts = int(self._clock())
            did = row["device_id"]
            cur = self._conn.execute(
                """
                INSERT INTO portal_messages (device_id, sender, content, created_ts, acked_by_board)
                VALUES (?, 'user', ?, ?, 0)
                """,
                (did, clean_content, now_ts),
            )
            user_msg_id = int(cur.lastrowid)

            eff_p, ago, _ = self._effective_presence(row, now_ts)
            auto_reply_obj = None
            auto_text = None

            if eff_p == "DJ_BUSY":
                track = (row["track_title"] or "").strip()
                if track:
                    tmpl = DJ_REPLY_TEMPLATES_WITH_TRACK[user_msg_id % len(DJ_REPLY_TEMPLATES_WITH_TRACK)]
                    auto_text = tmpl.format(track=track)
                else:
                    tmpl = DJ_REPLY_TEMPLATES_NO_TRACK[user_msg_id % len(DJ_REPLY_TEMPLATES_NO_TRACK)]
                    auto_text = tmpl
            elif eff_p == "OFFLINE":
                auto_text = OFFLINE_AUTO_REPLY

            if auto_text is not None:
                cur2 = self._conn.execute(
                    """
                    INSERT INTO portal_messages (device_id, sender, content, created_ts, acked_by_board)
                    VALUES (?, 'auto', ?, ?, 1)
                    """,
                    (did, auto_text, now_ts),
                )
                auto_reply_obj = _format_mobile_message(
                    cur2.lastrowid, "auto", auto_text, now_ts, 1
                )

            self._conn.commit()
            return 200, {
                "ok": True,
                "device_id": did,
                "presence": eff_p,
                "last_seen_ago_sec": ago,
                "user_message": _format_mobile_message(
                    user_msg_id, "user", clean_content, now_ts, 0
                ),
                "auto_reply": auto_reply_obj,
            }

    def handle_mobile_messages(self, portal_token, after_id=0, limit=100, device_id=None):
        try:
            after_id = max(0, int(after_id))
        except (TypeError, ValueError):
            after_id = 0
        try:
            limit = max(1, min(200, int(limit)))
        except (TypeError, ValueError):
            limit = 100

        with self._lock:
            row, err = self._auth_mobile_locked(portal_token, device_id)
            if err is not None:
                return err

            did = row["device_id"]
            rows = self._conn.execute(
                """
                SELECT id, sender, content, created_ts, acked_by_board
                FROM portal_messages
                WHERE device_id = ? AND id > ?
                ORDER BY id ASC
                LIMIT ?
                """,
                (did, after_id, limit),
            ).fetchall()

            msgs = [
                _format_mobile_message(
                    r["id"], r["sender"], r["content"], r["created_ts"], r["acked_by_board"]
                )
                for r in rows
            ]
            last_id = msgs[-1]["id"] if msgs else after_id
            return 200, {
                "ok": True,
                "device_id": did,
                "messages": msgs,
                "last_id": last_id,
            }
