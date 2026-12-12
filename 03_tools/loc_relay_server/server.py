#!/usr/bin/env python3
"""
CyberPet 校园好友端到端加密（E2EE）位置与短消息轻量中继服务端（零第三方依赖，仅 Python 3 标准库）。

安全与隐私设计（零明文接触）：
  1. 设备端使用 Curve25519 ECDH + SHA-256 KDF + AES-256-GCM 加密坐标与短消息；
  2. 服务器仅在 friends.json 中保存 device_token SHA-256 哈希、互为好友列表、昵称与 32B 公钥；
  3. 仅在纯内存保留 TTL 10 分钟（LOCATION_TTL_SEC = 600）的活跃状态与不透明密文信封 inbox，绝不落盘；
  4. 服务端彻底拒绝任何明文 lat / lon / msg / mood 字段（返回 400 plaintext_forbidden），服务器自己也解不开；
  5. 拍一拍内置 30s 冷却防刷屏；`/health` 不暴露任何用户标识、公钥或位置数据。
"""

import argparse
import base64
import binascii
import hashlib
import hmac
import json
import math
import os
import secrets
import signal
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlsplit

from ai_factory_v2 import AIFactoryV2Manager
from portal import PortalStore, verify_factory_auth

PAIR_CODE_TTL_SEC = 600
MAX_PAIR_FAILS_WINDOW = 10
PAIR_FAIL_WINDOW_SEC = 600
LOCATION_TTL_SEC = 600
ENVELOPE_TTL_SEC = 600
POKE_COOLDOWN_SEC = 30
MAX_FRIENDS = 8
MAX_INBOX_PER_DEVICE = 64
MAX_BODY_BYTES = 16384
FORBIDDEN_PLAINTEXT_KEYS = ("lat", "lon", "msg", "mood")


def _now_sec():
    return time.time()


def _hash_token(token):
    return hashlib.sha256(token.encode("utf-8")).hexdigest()


def _valid_device_id(did):
    if not isinstance(did, str):
        return False
    did = did.strip()
    if not (1 <= len(did) <= 32):
        return False
    return all(c.isalnum() or c in "-_:" for c in did)


def _decode_b64_exact(val, expected_len=None, max_len=2048):
    if not isinstance(val, str) or not val or len(val) > (max_len * 2 + 8):
        return None
    try:
        raw = base64.b64decode(val.encode("ascii"), validate=True)
    except (binascii.Error, UnicodeEncodeError):
        return None
    if expected_len is not None and len(raw) != expected_len:
        return None
    if len(raw) > max_len:
        return None
    return raw


def _valid_pubkey_b64(val):
    return _decode_b64_exact(val, expected_len=32, max_len=64) is not None


def _valid_pq_ek_b64(val):
    return _decode_b64_exact(val, expected_len=800, max_len=1200) is not None


def _valid_pq_ct_b64(val):
    return _decode_b64_exact(val, expected_len=768, max_len=1200) is not None


def _has_forbidden_plaintext(obj):
    if not isinstance(obj, dict):
        return False
    for k in FORBIDDEN_PLAINTEXT_KEYS:
        if k in obj:
            return True
    return False


def _validate_envelope(env):
    if not isinstance(env, dict):
        return False
    if _has_forbidden_plaintext(env):
        return False
    nonce_ok = _decode_b64_exact(env.get("nonce"), expected_len=12, max_len=32) is not None
    tag_ok = _decode_b64_exact(env.get("tag"), expected_len=16, max_len=32) is not None
    ct_raw = _decode_b64_exact(env.get("ct"), expected_len=None, max_len=1024)
    return nonce_ok and tag_ok and (ct_raw is not None and len(ct_raw) > 0)


class RelayState:
    """线程安全的 E2EE 零明文中继状态容器（密文信封仅存内存，好友与公钥轻量存盘）。"""

    def __init__(self, friends_path, clock_fn=None, factory_psk=None):
        self._friends_path = os.path.abspath(friends_path)
        self._clock = clock_fn or _now_sec
        self._factory_psk = (os.environ.get("CPET_FACTORY_PSK", "") if factory_psk is None else factory_psk).strip()
        self._start_ts = self._clock()
        self._lock = threading.RLock()

        # 持久化部分（friends.json：仅存哈希/好友/昵称/公钥，绝无坐标或消息）
        self._token_hashes = {}    # device_id -> sha256(token)
        self._friends = {}         # device_id -> list[peer_id]
        self._pet_names = {}       # device_id -> pet_name
        self._pubkeys = {}         # device_id -> base64(32B Curve25519 pk)

        # 纯内存部分（绝不落盘，TTL 10 分钟）
        self._active_devices = {}  # device_id -> updated_ts
        self._inbox = {}           # peer_id -> list[dict(from, nonce, ct, tag, ts)]
        self._pair_codes = {}      # code6 -> dict(device_id, pet_name, pubkey, pq_ek, expires_ts)
        self._pair_fails = {}      # (ip, device_id_lower) -> list[ts]
        self._pending_pq_handshakes = {}  # peer_id -> list[dict(peer_id, pet_name, pubkey, pq_ct, ts)]
        self._pending_pokes = {}   # peer_id -> dict(sender_id -> poke_ts)
        self._poke_cooldowns = {}  # (sender_id, peer_id) -> last_poke_ts

        self._load_friends()

    def _load_friends(self):
        if not os.path.exists(self._friends_path):
            return
        try:
            with open(self._friends_path, "r", encoding="utf-8") as f:
                data = json.load(f)
            if isinstance(data, dict):
                self._token_hashes = dict(data.get("token_hashes", {}))
                self._friends = {
                    k: list(v)[:MAX_FRIENDS]
                    for k, v in data.get("friends", {}).items()
                    if isinstance(v, list)
                }
                self._pet_names = dict(data.get("pet_names", {}))
                self._pubkeys = {
                    k: v
                    for k, v in data.get("pubkeys", {}).items()
                    if isinstance(v, str) and _valid_pubkey_b64(v)
                }
        except Exception as exc:
            print("[WARN] Failed to load %s: %s" % (self._friends_path, exc), file=sys.stderr)

    def _save_friends_locked(self):
        parent = os.path.dirname(self._friends_path)
        if parent and not os.path.exists(parent):
            os.makedirs(parent, exist_ok=True)
        payload = {
            "version": 2,
            "token_hashes": self._token_hashes,
            "friends": self._friends,
            "pet_names": self._pet_names,
            "pubkeys": self._pubkeys,
        }
        tmp_path = "%s.tmp.%d" % (self._friends_path, os.getpid())
        with open(tmp_path, "w", encoding="utf-8") as f:
            json.dump(payload, f, ensure_ascii=False, indent=2)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp_path, self._friends_path)

    def _prune_pair_fails_locked(self, now_ts):
        cutoff = now_ts - PAIR_FAIL_WINDOW_SEC
        for k in list(self._pair_fails.keys()):
            kept = [t for t in self._pair_fails[k] if t >= cutoff]
            if kept:
                self._pair_fails[k] = kept
            else:
                del self._pair_fails[k]

    def _auth_device_locked(self, device_id, token, pet_name=None, pubkey=None, factory_auth=None):
        if not _valid_device_id(device_id):
            return False, (400, {"ok": False, "error": "invalid_device_id"})
        if not isinstance(token, str) or len(token) < 8 or len(token) > 128:
            return False, (401, {"ok": False, "error": "invalid_token"})

        th = _hash_token(token)
        existing = self._token_hashes.get(device_id)
        changed = False
        if existing is None:
            if not verify_factory_auth(self._factory_psk, device_id, factory_auth):
                return False, (403, {"ok": False, "error": "untrusted_device"})
            self._token_hashes[device_id] = th
            self._friends.setdefault(device_id, [])
            changed = True
        elif not hmac.compare_digest(existing, th):
            return False, (401, {"ok": False, "error": "invalid_token"})

        if isinstance(pet_name, str) and pet_name.strip():
            clean_name = pet_name.strip()[:31]
            if self._pet_names.get(device_id) != clean_name:
                self._pet_names[device_id] = clean_name
                changed = True

        if pubkey is not None and pubkey != "":
            if not _valid_pubkey_b64(pubkey):
                return False, (400, {"ok": False, "error": "invalid_pubkey"})
            bound_pk = self._pubkeys.get(device_id)
            if bound_pk is None:
                self._pubkeys[device_id] = pubkey
                changed = True
            elif bound_pk != pubkey:
                # device_id -> pubkey 一旦注册，严禁通过配对/同步接口改绑覆盖
                return False, (409, {"ok": False, "error": "pubkey_locked"})

        if changed:
            self._save_friends_locked()
        return True, None

    def _prune_expired_locked(self, now_ts):
        expired_devs = [
            did for did, ts in self._active_devices.items()
            if (now_ts - ts) > LOCATION_TTL_SEC
        ]
        for did in expired_devs:
            del self._active_devices[did]

        expired_codes = [
            code for code, info in self._pair_codes.items()
            if now_ts >= info["expires_ts"]
        ]
        for code in expired_codes:
            del self._pair_codes[code]

        for pid in list(self._inbox.keys()):
            kept = [
                item for item in self._inbox[pid]
                if (now_ts - item["ts"]) <= ENVELOPE_TTL_SEC
            ]
            if kept:
                self._inbox[pid] = kept[-MAX_INBOX_PER_DEVICE:]
            else:
                del self._inbox[pid]

        for pid in list(self._pending_pq_handshakes.keys()):
            kept = [
                item for item in self._pending_pq_handshakes[pid]
                if (now_ts - item["ts"]) <= PAIR_CODE_TTL_SEC
            ]
            if kept:
                self._pending_pq_handshakes[pid] = kept[-MAX_FRIENDS:]
            else:
                del self._pending_pq_handshakes[pid]

    def _are_mutual_friends_locked(self, a, b):
        return (b in self._friends.get(a, [])) and (a in self._friends.get(b, []))

    def _enqueue_envelope_locked(self, target_id, sender_id, env, now_ts):
        q = self._inbox.setdefault(target_id, [])
        q.append({
            "from": sender_id,
            "nonce": env["nonce"],
            "ct": env["ct"],
            "tag": env["tag"],
            "ts": int(now_ts),
        })
        if len(q) > MAX_INBOX_PER_DEVICE:
            del q[:-MAX_INBOX_PER_DEVICE]

    def handle_health(self):
        with self._lock:
            now_ts = self._clock()
            self._prune_expired_locked(now_ts)
            return 200, {
                "ok": True,
                "service": "cyberpet-loc-relay",
                "e2ee": True,
                "pqc": "X25519+ML-KEM-512",
                "uptime_sec": int(max(0, now_ts - self._start_ts)),
                "active_devices": len(self._active_devices),
            }

    def handle_pair_create(self, body, header_token=None, factory_auth=None):
        did = body.get("device_id", "")
        token = body.get("device_token") or header_token or ""
        pet_name = body.get("pet_name", "")
        pubkey = body.get("pubkey", "")
        pq_ek = body.get("pq_ek", "")

        if not _valid_pubkey_b64(pubkey):
            return 400, {"ok": False, "error": "invalid_pubkey"}
        if pq_ek is not None and pq_ek != "":
            if not isinstance(pq_ek, str) or not _valid_pq_ek_b64(pq_ek):
                return 400, {"ok": False, "error": "invalid_pq_ek"}
        else:
            pq_ek = ""

        with self._lock:
            ok, err = self._auth_device_locked(did, token, pet_name, pubkey=pubkey, factory_auth=factory_auth)
            if not ok:
                return err

            now_ts = self._clock()
            self._prune_expired_locked(now_ts)

            old_codes = [c for c, v in self._pair_codes.items() if v["device_id"] == did]
            for c in old_codes:
                del self._pair_codes[c]

            code = None
            for _ in range(32):
                cand = "%06d" % secrets.randbelow(1000000)
                if cand not in self._pair_codes:
                    code = cand
                    break
            if code is None:
                return 503, {"ok": False, "error": "code_exhausted"}

            self._pair_codes[code] = {
                "device_id": did,
                "pet_name": self._pet_names.get(did, did),
                "pubkey": self._pubkeys.get(did, pubkey),
                "pq_ek": pq_ek,
                "expires_ts": now_ts + PAIR_CODE_TTL_SEC,
            }
            return 200, {
                "ok": True,
                "pair_code": code,
                "expires_in": PAIR_CODE_TTL_SEC,
            }

    def handle_pair_info(self, body, header_token=None, client_ip="0.0.0.0", factory_auth=None):
        did = body.get("device_id", "")
        token = body.get("device_token") or header_token or ""
        pet_name = body.get("pet_name", "")
        pubkey = body.get("pubkey", "")
        code = str(body.get("pair_code") or body.get("code") or "").strip()

        with self._lock:
            ok, err = self._auth_device_locked(did, token, pet_name, pubkey=pubkey, factory_auth=factory_auth)
            if not ok:
                return err

            now_ts = self._clock()
            self._prune_expired_locked(now_ts)
            self._prune_pair_fails_locked(now_ts)

            fail_key = (str(client_ip), did.lower())
            if len(self._pair_fails.get(fail_key, [])) >= MAX_PAIR_FAILS_WINDOW:
                return 429, {"ok": False, "error": "too_many_attempts"}

            if len(code) != 6 or not code.isdigit():
                self._pair_fails.setdefault(fail_key, []).append(now_ts)
                return 400, {"ok": False, "error": "invalid_code"}

            info = self._pair_codes.get(code)
            if info is None or now_ts >= info["expires_ts"]:
                self._pair_codes.pop(code, None)
                self._pair_fails.setdefault(fail_key, []).append(now_ts)
                return 404, {"ok": False, "error": "code_not_found_or_expired"}

            target_id = info["device_id"]
            if target_id == did:
                return 400, {"ok": False, "error": "cannot_pair_self"}

            self._pair_fails.pop(fail_key, None)
            return 200, {
                "ok": True,
                "peer": {
                    "device_id": target_id,
                    "pet_name": self._pet_names.get(target_id, info.get("pet_name", target_id)),
                    "pubkey": self._pubkeys.get(target_id, info.get("pubkey", "")),
                    "pq_ek": info.get("pq_ek", ""),
                },
            }

    def handle_pair_bind(self, body, header_token=None, client_ip="0.0.0.0", factory_auth=None):
        did = body.get("device_id", "")
        token = body.get("device_token") or header_token or ""
        pet_name = body.get("pet_name", "")
        pubkey = body.get("pubkey", "")
        code = str(body.get("pair_code") or body.get("code") or "").strip()
        pq_ct = body.get("pq_ct", "")

        if not _valid_pubkey_b64(pubkey):
            return 400, {"ok": False, "error": "invalid_pubkey"}
        if pq_ct is not None and pq_ct != "":
            if not isinstance(pq_ct, str) or not _valid_pq_ct_b64(pq_ct):
                return 400, {"ok": False, "error": "invalid_pq_ct"}
        else:
            pq_ct = ""

        with self._lock:
            ok, err = self._auth_device_locked(did, token, pet_name, pubkey=pubkey, factory_auth=factory_auth)
            if not ok:
                return err

            now_ts = self._clock()
            self._prune_expired_locked(now_ts)
            self._prune_pair_fails_locked(now_ts)

            fail_key = (str(client_ip), did.lower())
            if len(self._pair_fails.get(fail_key, [])) >= MAX_PAIR_FAILS_WINDOW:
                return 429, {"ok": False, "error": "too_many_attempts"}

            if len(code) != 6 or not code.isdigit():
                self._pair_fails.setdefault(fail_key, []).append(now_ts)
                return 400, {"ok": False, "error": "invalid_code"}

            info = self._pair_codes.get(code)
            if info is None or now_ts >= info["expires_ts"]:
                self._pair_codes.pop(code, None)
                self._pair_fails.setdefault(fail_key, []).append(now_ts)
                return 404, {"ok": False, "error": "code_not_found_or_expired"}

            target_id = info["device_id"]
            if target_id == did:
                return 400, {"ok": False, "error": "cannot_pair_self"}

            my_list = self._friends.setdefault(did, [])
            peer_list = self._friends.setdefault(target_id, [])

            if target_id not in my_list and len(my_list) >= MAX_FRIENDS:
                return 409, {"ok": False, "error": "friend_list_full"}
            if did not in peer_list and len(peer_list) >= MAX_FRIENDS:
                return 409, {"ok": False, "error": "peer_friend_list_full"}

            if target_id not in my_list:
                my_list.append(target_id)
            if did not in peer_list:
                peer_list.append(did)

            self._pair_fails.pop(fail_key, None)
            self._pair_codes.pop(code, None)
            if pq_ct:
                hs_list = self._pending_pq_handshakes.setdefault(target_id, [])
                hs_list[:] = [h for h in hs_list if h.get("peer_id") != did]
                hs_list.append({
                    "peer_id": did,
                    "pet_name": self._pet_names.get(did, did),
                    "pubkey": self._pubkeys.get(did, pubkey),
                    "pq_ct": pq_ct,
                    "ts": int(now_ts),
                })
            self._save_friends_locked()

            return 200, {
                "ok": True,
                "peer": {
                    "device_id": target_id,
                    "pet_name": self._pet_names.get(target_id, info.get("pet_name", target_id)),
                    "pubkey": self._pubkeys.get(target_id, info.get("pubkey", "")),
                    "pq_ek": info.get("pq_ek", ""),
                },
            }

    def handle_friend_remove(self, body, header_token=None):
        did = body.get("device_id", "")
        token = body.get("device_token") or header_token or ""
        peer_id = body.get("peer_id", "")

        with self._lock:
            ok, err = self._auth_device_locked(did, token)
            if not ok:
                return err
            if not _valid_device_id(peer_id):
                return 400, {"ok": False, "error": "invalid_peer_id"}

            changed = False
            if peer_id in self._friends.get(did, []):
                self._friends[did].remove(peer_id)
                changed = True
            if did in self._friends.get(peer_id, []):
                self._friends[peer_id].remove(did)
                changed = True

            self._pending_pokes.get(did, {}).pop(peer_id, None)
            self._pending_pokes.get(peer_id, {}).pop(did, None)
            if did in self._inbox:
                self._inbox[did] = [e for e in self._inbox[did] if e.get("from") != peer_id]
            if peer_id in self._inbox:
                self._inbox[peer_id] = [e for e in self._inbox[peer_id] if e.get("from") != did]
            if did in self._pending_pq_handshakes:
                self._pending_pq_handshakes[did] = [
                    h for h in self._pending_pq_handshakes[did] if h.get("peer_id") != peer_id
                ]
            if peer_id in self._pending_pq_handshakes:
                self._pending_pq_handshakes[peer_id] = [
                    h for h in self._pending_pq_handshakes[peer_id] if h.get("peer_id") != did
                ]

            if changed:
                self._save_friends_locked()

            return 200, {"ok": True}

    def handle_poke(self, body, header_token=None):
        did = body.get("device_id", "")
        token = body.get("device_token") or header_token or ""
        peer_id = body.get("peer_id", "")

        with self._lock:
            ok, err = self._auth_device_locked(did, token)
            if not ok:
                return err
            if not _valid_device_id(peer_id):
                return 400, {"ok": False, "error": "invalid_peer_id"}
            if not self._are_mutual_friends_locked(did, peer_id):
                return 403, {"ok": False, "error": "not_friends"}

            now_ts = self._clock()
            cd_key = (did, peer_id)
            last_ts = self._poke_cooldowns.get(cd_key, 0.0)
            elapsed = now_ts - last_ts
            if last_ts > 0.0 and elapsed < POKE_COOLDOWN_SEC:
                retry_after = int(math.ceil(POKE_COOLDOWN_SEC - elapsed))
                return 429, {
                    "ok": False,
                    "error": "cooldown",
                    "retry_after": max(1, retry_after),
                }

            self._poke_cooldowns[cd_key] = now_ts
            inbox = self._pending_pokes.setdefault(peer_id, {})
            inbox[did] = int(now_ts)
            return 200, {"ok": True, "cooldown_sec": POKE_COOLDOWN_SEC}

    def handle_msg(self, body, header_token=None):
        if _has_forbidden_plaintext(body):
            return 400, {"ok": False, "error": "plaintext_forbidden"}

        did = body.get("device_id", "")
        token = body.get("device_token") or header_token or ""
        peer_id = body.get("to", "")
        env = body.get("envelope")

        with self._lock:
            ok, err = self._auth_device_locked(did, token)
            if not ok:
                return err
            if not _valid_device_id(peer_id):
                return 400, {"ok": False, "error": "invalid_peer_id"}
            if not self._are_mutual_friends_locked(did, peer_id):
                return 403, {"ok": False, "error": "not_friends"}
            if not _validate_envelope(env):
                return 400, {"ok": False, "error": "invalid_envelope"}

            now_ts = self._clock()
            self._prune_expired_locked(now_ts)
            self._enqueue_envelope_locked(peer_id, did, env, now_ts)
            return 200, {"ok": True}

    def handle_sync(self, body, header_token=None, factory_auth=None):
        if _has_forbidden_plaintext(body):
            return 400, {"ok": False, "error": "plaintext_forbidden"}

        did = body.get("device_id", "")
        token = body.get("device_token") or header_token or ""
        pet_name = body.get("pet_name", "")
        pubkey = body.get("pubkey")
        mode = str(body.get("mode", "offline")).lower()

        with self._lock:
            ok, err = self._auth_device_locked(did, token, pet_name, pubkey=pubkey, factory_auth=factory_auth)
            if not ok:
                return err

            now_ts = self._clock()
            self._prune_expired_locked(now_ts)

            if mode == "offline":
                self._active_devices.pop(did, None)
            elif mode in ("e2ee", "no_fix"):
                self._active_devices[did] = now_ts
                envelopes = body.get("envelopes")
                if envelopes is not None:
                    if not isinstance(envelopes, dict):
                        return 400, {"ok": False, "error": "invalid_envelopes"}
                    for peer_id, env in envelopes.items():
                        if _has_forbidden_plaintext(env):
                            return 400, {"ok": False, "error": "plaintext_forbidden"}
                        if not _valid_device_id(peer_id) or not self._are_mutual_friends_locked(did, peer_id):
                            continue
                        if not _validate_envelope(env):
                            return 400, {"ok": False, "error": "invalid_envelope"}
                        self._enqueue_envelope_locked(peer_id, did, env, now_ts)
            else:
                return 400, {"ok": False, "error": "invalid_mode"}

            poke_inbox = self._pending_pokes.pop(did, {})
            msg_inbox = self._inbox.pop(did, [])
            pq_hs_raw = self._pending_pq_handshakes.pop(did, [])
            pq_hs = [
                {
                    "peer_id": h["peer_id"],
                    "pet_name": h["pet_name"],
                    "pubkey": h["pubkey"],
                    "pq_ct": h["pq_ct"],
                }
                for h in pq_hs_raw
            ]

            peers_out = []
            for peer_id in self._friends.get(did, []):
                if not self._are_mutual_friends_locked(did, peer_id):
                    continue
                if len(peers_out) >= MAX_FRIENDS:
                    break

                active_ts = self._active_devices.get(peer_id)
                poke_ts = poke_inbox.get(peer_id, 0)
                poked_me = poke_ts > 0

                if active_ts is not None:
                    last_seen = int(max(0, now_ts - active_ts))
                    peers_out.append({
                        "device_id": peer_id,
                        "pet_name": self._pet_names.get(peer_id, peer_id),
                        "pubkey": self._pubkeys.get(peer_id, ""),
                        "online": True,
                        "last_seen_sec": last_seen,
                        "poked_me": poked_me,
                        "poke_ts": poke_ts,
                    })
                else:
                    peers_out.append({
                        "device_id": peer_id,
                        "pet_name": self._pet_names.get(peer_id, peer_id),
                        "pubkey": self._pubkeys.get(peer_id, ""),
                        "online": False,
                        "last_seen_sec": 0,
                        "poked_me": poked_me,
                        "poke_ts": poke_ts,
                    })

            return 200, {
                "ok": True,
                "server_ts": int(now_ts),
                "peers": peers_out,
                "inbox": msg_inbox,
                "pq_handshakes": pq_hs,
            }


def make_handler(state, portal=None, static_dir=None, ai_factory=None):
    static_root = os.path.abspath(static_dir) if static_dir else None

    class LocRelayHandler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt, *args):
            sys.stdout.write("[LOC-RELAY] %s - %s\n" % (self.address_string(), fmt % args))
            sys.stdout.flush()

        def _send_json(self, status_code, obj):
            raw = json.dumps(obj, ensure_ascii=False).encode("utf-8")
            self.send_response(status_code)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(raw)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(raw)

        def _send_static(self, rel_name, content_type):
            if not static_root:
                self._send_json(404, {"ok": False, "error": "not_found"})
                return
            target = os.path.abspath(os.path.join(static_root, rel_name))
            if not target.startswith(static_root + os.sep) or not os.path.isfile(target):
                self._send_json(404, {"ok": False, "error": "not_found"})
                return
            with open(target, "rb") as f:
                raw = f.read()
            self.send_response(200)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(len(raw)))
            self.send_header("Cache-Control", "no-cache")
            self.end_headers()
            self.wfile.write(raw)

        def _extract_portal_token(self, body=None, query=None):
            auth = self.headers.get("Authorization") or ""
            if auth.lower().startswith("bearer "):
                return auth[7:].strip()
            hdr = self.headers.get("X-Portal-Token")
            if hdr:
                return hdr.strip()
            if isinstance(body, dict) and isinstance(body.get("portal_token"), str):
                return body["portal_token"].strip()
            if isinstance(query, dict) and query.get("portal_token"):
                return str(query["portal_token"][0]).strip()
            return ""

        def _read_json_body(self):
            try:
                length = int(self.headers.get("Content-Length", "0"))
            except ValueError:
                return None, (400, {"ok": False, "error": "bad_content_length"}), "bad_content_length", 0
            if length < 0 or length > MAX_BODY_BYTES:
                return None, (413, {"ok": False, "error": "payload_too_large"}), "payload_too_large", length
            raw = self.rfile.read(length) if length > 0 else b"{}"
            try:
                text = raw.decode("utf-8")
            except UnicodeDecodeError:
                return None, (400, {"ok": False, "error": "invalid_json"}), "invalid_utf8", len(raw)
            try:
                obj = json.loads(text)
            except Exception:
                return None, (400, {"ok": False, "error": "invalid_json"}), "invalid_json", len(raw)
            if not isinstance(obj, dict):
                return None, (400, {"ok": False, "error": "json_must_be_object"}), "json_must_be_object", len(raw)
            return obj, None, None, len(raw)

        def do_GET(self):
            parsed = urlsplit(self.path)
            path = parsed.path
            query = parse_qs(parsed.query)

            if path == "/health":
                code, resp = state.handle_health()
                self._send_json(code, resp)
            elif path in ("/", "/index.html"):
                self._send_static("index.html", "text/html; charset=utf-8")
            elif path == "/manifest.json":
                self._send_static("manifest.json", "application/manifest+json; charset=utf-8")
            elif path == "/icon.svg":
                self._send_static("icon.svg", "image/svg+xml; charset=utf-8")
            elif portal is not None and path == "/v1/portal/mobile/state":
                tok = self._extract_portal_token(query=query)
                did = query.get("device_id", [None])[0]
                code, resp = portal.handle_mobile_state(tok, device_id=did)
                self._send_json(code, resp)
            elif portal is not None and path == "/v1/portal/mobile/messages":
                tok = self._extract_portal_token(query=query)
                did = query.get("device_id", [None])[0]
                after_id = query.get("after_id", [0])[0]
                limit = query.get("limit", [100])[0]
                code, resp = portal.handle_mobile_messages(tok, after_id=after_id, limit=limit, device_id=did)
                self._send_json(code, resp)
            elif ai_factory is not None and path.startswith("/v1/ai/build_job/"):
                job_id = path[len("/v1/ai/build_job/"):].strip("/")
                did = query.get("device_id", [None])[0]
                hdr_tok = self.headers.get("X-Device-Token") or query.get("device_token", [None])[0]
                ptok = self._extract_portal_token(query=query)
                hdr_factory = self.headers.get("X-Factory-Auth")
                code, resp = ai_factory.handle_get_job(
                    job_id,
                    device_id=did,
                    header_token=hdr_tok,
                    portal_token=ptok,
                    factory_auth=hdr_factory,
                )
                self._send_json(code, resp)
            else:
                self._send_json(404, {"ok": False, "error": "not_found"})

        def do_POST(self):
            path = urlsplit(self.path).path
            body, err, err_reason, body_len = self._read_json_body()
            if err is not None:
                if err[0] == 400:
                    sys.stdout.write("[LOC-RELAY] 400 path=%s reason=%s len=%d\n" %
                                     (path, err_reason or err[1].get("error", "unknown"), body_len))
                    sys.stdout.flush()
                self._send_json(err[0], err[1])
                return

            hdr_token = self.headers.get("X-Device-Token")
            hdr_factory = self.headers.get("X-Factory-Auth")
            client_ip = self.client_address[0]
            if path == "/v1/loc/sync":
                code, resp = state.handle_sync(body, hdr_token, factory_auth=hdr_factory)
            elif path == "/v1/loc/msg":
                code, resp = state.handle_msg(body, hdr_token)
            elif path == "/v1/loc/pair/create":
                code, resp = state.handle_pair_create(body, hdr_token, factory_auth=hdr_factory)
            elif path == "/v1/loc/pair/info":
                code, resp = state.handle_pair_info(body, hdr_token, client_ip=client_ip, factory_auth=hdr_factory)
            elif path == "/v1/loc/pair/bind":
                code, resp = state.handle_pair_bind(body, hdr_token, client_ip=client_ip, factory_auth=hdr_factory)
            elif path == "/v1/loc/friend/remove":
                code, resp = state.handle_friend_remove(body, hdr_token)
            elif path == "/v1/loc/poke":
                code, resp = state.handle_poke(body, hdr_token)
            elif portal is not None and path == "/v1/portal/board/sync":
                code, resp = portal.handle_board_sync(body, hdr_token, factory_auth=hdr_factory)
            elif portal is not None and path == "/v1/portal/mobile/pair":
                code, resp = portal.handle_mobile_pair(body, client_ip=self.client_address[0])
            elif portal is not None and path == "/v1/portal/mobile/send":
                tok = self._extract_portal_token(body=body)
                code, resp = portal.handle_mobile_send(body, tok)
            elif ai_factory is not None and path == "/v1/ai/build_job":
                ptok = self._extract_portal_token(body=body)
                code, resp = ai_factory.handle_submit_job(
                    body,
                    header_token=hdr_token,
                    portal_token=ptok,
                    factory_auth=hdr_factory,
                )
            else:
                code, resp = 404, {"ok": False, "error": "not_found"}

            if code == 400:
                sys.stdout.write("[LOC-RELAY] 400 path=%s reason=%s len=%d\n" %
                                 (path, resp.get("error", "bad_request"), body_len))
                sys.stdout.flush()
            self._send_json(code, resp)

    return LocRelayHandler


class _PortalHTTPServer(ThreadingHTTPServer):
    """确保 server_close() 同步释放 SQLite 连接与后台 worker（Windows 临时目录清理不报 WinError 32）。"""

    def __init__(self, server_address, RequestHandlerClass, portal_store=None, ai_factory=None):
        self.portal_store = portal_store
        self.ai_factory = ai_factory
        super().__init__(server_address, RequestHandlerClass)

    def server_close(self):
        if self.ai_factory is not None:
            self.ai_factory.close()
        if self.portal_store is not None:
            self.portal_store.close()
        super().server_close()


def create_server(host="0.0.0.0", port=8765, friends_path="friends.json", clock_fn=None,
                  portal_db_path=None, static_dir=None, factory_psk=None,
                  ai_hourly_limit=None, ai_max_queue=4, ai_sim_out_root=None,
                  ai_generator_fn=None, ai_max_rounds=2):
    state = RelayState(friends_path=friends_path, clock_fn=clock_fn, factory_psk=factory_psk)
    if portal_db_path is None:
        portal_db_path = os.path.join(os.path.dirname(os.path.abspath(friends_path)), "portal.db")
    if static_dir is None:
        static_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "static")
    portal = PortalStore(db_path=portal_db_path, clock_fn=clock_fn, factory_psk=factory_psk)
    ai_factory = AIFactoryV2Manager(
        db_path=portal_db_path,
        portal_store=portal,
        clock_fn=clock_fn,
        hourly_limit=ai_hourly_limit,
        max_queue_size=ai_max_queue,
        factory_psk=factory_psk,
        sim_out_root=ai_sim_out_root,
        generator_fn=ai_generator_fn,
        max_rounds=ai_max_rounds,
    )
    handler = make_handler(state, portal=portal, static_dir=static_dir, ai_factory=ai_factory)
    httpd = _PortalHTTPServer((host, port), handler, portal_store=portal, ai_factory=ai_factory)
    httpd.daemon_threads = True
    return httpd, state


def main():
    parser = argparse.ArgumentParser(description="CyberPet Campus E2EE Location & Portal Relay Server")
    parser.add_argument("--host", default=os.environ.get("CPET_LOC_HOST", "0.0.0.0"))
    parser.add_argument("--port", type=int, default=int(os.environ.get("CPET_LOC_PORT", "8765")))
    parser.add_argument(
        "--data-file",
        default=os.environ.get(
            "CPET_LOC_FRIENDS_FILE",
            os.path.join(os.path.dirname(os.path.abspath(__file__)), "friends.json"),
        ),
    )
    parser.add_argument(
        "--portal-db",
        default=os.environ.get("CPET_PORTAL_DB", ""),
    )
    args = parser.parse_args()

    portal_db = args.portal_db.strip() or os.path.join(
        os.path.dirname(os.path.abspath(args.data_file)), "portal.db"
    )
    ai_sim_out_root = os.environ.get("CPET_AI_SIM_OUT_DIR", "").strip() or os.path.join(
        os.path.dirname(os.path.abspath(portal_db)), "ai_sim_frames"
    )
    httpd, _ = create_server(
        host=args.host,
        port=args.port,
        friends_path=args.data_file,
        portal_db_path=portal_db,
        ai_sim_out_root=ai_sim_out_root,
    )

    def _shutdown(signum, frame):
        del signum, frame
        threading.Thread(target=httpd.shutdown, daemon=True).start()

    signal.signal(signal.SIGINT, _shutdown)
    signal.signal(signal.SIGTERM, _shutdown)

    print("CyberPet E2EE loc_relay_server + Mobile Portal listening on http://%s:%d (friends=%s, portal_db=%s)" %
          (args.host, args.port, os.path.abspath(args.data_file), os.path.abspath(portal_db)))
    sys.stdout.flush()
    try:
        httpd.serve_forever()
    finally:
        httpd.portal_store.close()
        httpd.server_close()


if __name__ == "__main__":
    main()
