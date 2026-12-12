#!/usr/bin/env python3
"""
CyberPet 校园位置共享 E2EE 零明文中继服务端端到端自动化自测脚本（仅 Python 3 标准库）。
"""

import base64
import hashlib
import json
import os
import secrets
import sys
import tempfile
import threading
import urllib.error
import urllib.request

THIS_DIR = os.path.dirname(os.path.abspath(__file__))
if THIS_DIR not in sys.path:
    sys.path.insert(0, THIS_DIR)

from server import create_server


# ── 轻量纯 Python AES-256-GCM 辅助（仅用于单测端到端加密与 1-byte 篡改校验，零第三方依赖） ──
_SBOX = (
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16,
)
_RCON = (0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80)


def _xtime(x):
    return ((x << 1) ^ 0x1b) & 0xff if (x & 0x80) else ((x << 1) & 0xff)


def _aes256_expand(key):
    rk = bytearray(key)
    ri = 0
    while len(rk) < 240:
        t = bytearray(rk[-4:])
        if len(rk) % 32 == 0:
            t = bytearray((_SBOX[t[1]] ^ _RCON[ri], _SBOX[t[2]], _SBOX[t[3]], _SBOX[t[0]]))
            ri += 1
        elif len(rk) % 32 == 16:
            t = bytearray(_SBOX[b] for b in t)
        for j in range(4):
            rk.append(rk[-32] ^ t[j])
    return bytes(rk)


def _aes256_block(rk, blk):
    s = [blk[i] ^ rk[i] for i in range(16)]
    for rnd in range(1, 15):
        s = [_SBOX[b] for b in s]
        s[1], s[5], s[9], s[13] = s[5], s[9], s[13], s[1]
        s[2], s[10] = s[10], s[2]
        s[6], s[14] = s[14], s[6]
        s[15], s[11], s[7], s[3] = s[11], s[7], s[3], s[15]
        if rnd < 14:
            for c in range(0, 16, 4):
                a0, a1, a2, a3 = s[c], s[c+1], s[c+2], s[c+3]
                xr = a0 ^ a1 ^ a2 ^ a3
                s[c]   = a0 ^ xr ^ _xtime(a0 ^ a1)
                s[c+1] = a1 ^ xr ^ _xtime(a1 ^ a2)
                s[c+2] = a2 ^ xr ^ _xtime(a2 ^ a3)
                s[c+3] = a3 ^ xr ^ _xtime(a3 ^ a0)
        off = rnd * 16
        for i in range(16):
            s[i] ^= rk[off + i]
    return bytes(s)


def _gf128_mul(x_bytes, y_bytes):
    z = 0
    v = int.from_bytes(y_bytes, "big")
    x = int.from_bytes(x_bytes, "big")
    r = 0xE1 << 120
    for i in range(128):
        if (x >> (127 - i)) & 1:
            z ^= v
        lsb = v & 1
        v >>= 1
        if lsb:
            v ^= r
    return z.to_bytes(16, "big")


def _ghash(h, aad, ct):
    s = b"\x00" * 16
    for buf in (aad, ct):
        for off in range(0, len(buf), 16):
            blk = buf[off:off+16].ljust(16, b"\x00")
            s = _gf128_mul(bytes(a ^ b for a, b in zip(s, blk)), h)
    lblk = (len(aad) * 8).to_bytes(8, "big") + (len(ct) * 8).to_bytes(8, "big")
    return _gf128_mul(bytes(a ^ b for a, b in zip(s, lblk)), h)


def _gctr(rk, icb, data):
    out = bytearray()
    cb = bytearray(icb)
    for off in range(0, len(data), 16):
        ks = _aes256_block(rk, cb)
        chunk = data[off:off+16]
        out.extend(a ^ b for a, b in zip(chunk, ks))
        cnt = (int.from_bytes(cb[12:16], "big") + 1) & 0xffffffff
        cb[12:16] = cnt.to_bytes(4, "big")
    return bytes(out)


def gcm_encrypt(key, nonce, aad, pt):
    rk = _aes256_expand(key)
    h = _aes256_block(rk, b"\x00" * 16)
    j0 = nonce + b"\x00\x00\x00\x01"
    icb = nonce + b"\x00\x00\x00\x02"
    ct = _gctr(rk, icb, pt)
    s = _ghash(h, aad, ct)
    ej0 = _aes256_block(rk, j0)
    tag = bytes(a ^ b for a, b in zip(s, ej0))
    return ct, tag


def gcm_decrypt(key, nonce, aad, ct, tag):
    rk = _aes256_expand(key)
    h = _aes256_block(rk, b"\x00" * 16)
    j0 = nonce + b"\x00\x00\x00\x01"
    s = _ghash(h, aad, ct)
    ej0 = _aes256_block(rk, j0)
    expected = bytes(a ^ b for a, b in zip(s, ej0))
    if expected != tag:
        return None
    icb = nonce + b"\x00\x00\x00\x02"
    return _gctr(rk, icb, ct)


class FakeClock:
    def __init__(self, start=1700000000.0):
        self.now = float(start)

    def __call__(self):
        return self.now

    def advance(self, sec):
        self.now += float(sec)


def http_json(base_url, method, path, payload=None):
    url = base_url + path
    data = None
    headers = {}
    if payload is not None:
        data = json.dumps(payload).encode("utf-8")
        headers["Content-Type"] = "application/json"
    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    try:
        with urllib.request.urlopen(req, timeout=5) as resp:
            return resp.status, json.loads(resp.read().decode("utf-8"))
    except urllib.error.HTTPError as exc:
        return exc.code, json.loads(exc.read().decode("utf-8"))


def run_tests():
    passed = 0
    failed = 0

    def check(cond, msg):
        nonlocal passed, failed
        if cond:
            passed += 1
        else:
            failed += 1
            print("  FAIL: %s" % msg)

    with tempfile.TemporaryDirectory() as tmpdir:
        friends_path = os.path.join(tmpdir, "friends.json")
        clock = FakeClock(1700000000.0)
        httpd, state = create_server(
            host="127.0.0.1",
            port=0,
            friends_path=friends_path,
            clock_fn=clock,
        )
        port = httpd.server_address[1]
        base_url = "http://127.0.0.1:%d" % port
        t = threading.Thread(target=httpd.serve_forever, daemon=True)
        t.start()

        try:
            print("========================================")
            print("  CyberPet E2EE loc_relay_server 自测")
            print("========================================")

            dev_a = {
                "id": "CP-AAAA00000001",
                "tok": "tok_a_9f8e7d6c5b4a",
                "name": "煤球",
                "pk": base64.b64encode(os.urandom(32)).decode("ascii"),
            }
            dev_b = {
                "id": "CP-BBBB00000002",
                "tok": "tok_b_1a2b3c4d5e6f",
                "name": "年糕",
                "pk": base64.b64encode(os.urandom(32)).decode("ascii"),
            }
            dev_c = {
                "id": "CP-CCCC00000003",
                "tok": "tok_c_778899aabbcc",
                "name": "路人甲",
                "pk": base64.b64encode(os.urandom(32)).decode("ascii"),
            }
            kab = hashlib.sha256(b"cpet-e2ee-v1" + b"shared_secret_32_bytes_test_key!").digest()

            # 1. /health 检查
            st, h = http_json(base_url, "GET", "/health")
            check(st == 200 and h.get("ok") is True and h.get("e2ee") is True and
                  h.get("pqc") == "X25519+ML-KEM-512",
                  "/health 返回 200 ok 且声明 e2ee=True 与 pqc=X25519+ML-KEM-512")
            check("lat" not in h and "lon" not in h and "friends" not in h and "pubkeys" not in h,
                  "/health 不暴露任何坐标、公钥或用户数据")

            # 2. 缺失或非法公钥被 pair/create 拒绝
            st, r_badpk = http_json(base_url, "POST", "/v1/loc/pair/create", {
                "device_id": dev_a["id"],
                "device_token": dev_a["tok"],
                "pet_name": dev_a["name"],
                "pubkey": "not_32_bytes",
            })
            check(st == 400 and r_badpk.get("error") == "invalid_pubkey",
                  "非法 pubkey 被 pair/create 拒绝 (400)")

            # 2a. A 生成 6 位配对码（带公钥），B 绑定（带公钥）
            st, r = http_json(base_url, "POST", "/v1/loc/pair/create", {
                "device_id": dev_a["id"],
                "device_token": dev_a["tok"],
                "pet_name": dev_a["name"],
                "pubkey": dev_a["pk"],
            })
            code_ab = r.get("pair_code", "")
            check(st == 200 and len(code_ab) == 6 and code_ab.isdigit(),
                  "设备 A 生成 6 位配对码并上报公钥: %s" % code_ab)

            # 2b. 伪造 token 冒充 A 被拒绝
            st, _ = http_json(base_url, "POST", "/v1/loc/pair/create", {
                "device_id": dev_a["id"],
                "device_token": "wrong_attacker_token",
                "pet_name": "黑客猫",
                "pubkey": dev_c["pk"],
            })
            check(st == 401, "错误 device_token 冒充设备 A 返回 401")

            # 2c. B 绑定并返回 A 的公钥
            st, r = http_json(base_url, "POST", "/v1/loc/pair/bind", {
                "device_id": dev_b["id"],
                "device_token": dev_b["tok"],
                "pet_name": dev_b["name"],
                "pair_code": code_ab,
                "pubkey": dev_b["pk"],
            })
            check(st == 200 and r.get("peer", {}).get("device_id") == dev_a["id"] and
                  r.get("peer", {}).get("pubkey") == dev_a["pk"],
                  "设备 B 绑定成功并收到设备 A 公钥")

            # 2d. 同一配对码用过即废 & 过期码失效
            st, _ = http_json(base_url, "POST", "/v1/loc/pair/bind", {
                "device_id": dev_c["id"],
                "device_token": dev_c["tok"],
                "pair_code": code_ab,
                "pubkey": dev_c["pk"],
            })
            check(st == 404, "已消费配对码无法二次使用")

            st, r_exp = http_json(base_url, "POST", "/v1/loc/pair/create", {
                "device_id": dev_c["id"],
                "device_token": dev_c["tok"],
                "pet_name": dev_c["name"],
                "pubkey": dev_c["pk"],
            })
            clock.advance(601)
            st, _ = http_json(base_url, "POST", "/v1/loc/pair/bind", {
                "device_id": dev_b["id"],
                "device_token": dev_b["tok"],
                "pair_code": r_exp.get("pair_code", ""),
                "pubkey": dev_b["pk"],
            })
            check(st == 404, "超过 10 分钟的配对码自动失效 (404)")

            # 3. 零明文强制策略：任何明文 lat/lon/msg/mood 立即拒绝 (400 plaintext_forbidden)
            for bad_field in ({"lat": 31.2304, "lon": 121.4737}, {"msg": "hello"}, {"mood": "happy"}):
                payload = {
                    "device_id": dev_a["id"],
                    "device_token": dev_a["tok"],
                    "mode": "e2ee",
                }
                payload.update(bad_field)
                st, r_pt = http_json(base_url, "POST", "/v1/loc/sync", payload)
                check(st == 400 and r_pt.get("error") == "plaintext_forbidden",
                      "sync 拒绝明文字段 %s (400 plaintext_forbidden)" % list(bad_field.keys()))

            st, r_pt_msg = http_json(base_url, "POST", "/v1/loc/msg", {
                "device_id": dev_a["id"],
                "device_token": dev_a["tok"],
                "to": dev_b["id"],
                "msg": "明文拒收测试",
            })
            check(st == 400 and r_pt_msg.get("error") == "plaintext_forbidden",
                  "/v1/loc/msg 拒绝明文 msg 字段")

            # 4. E2EE 位置同步信封投递 + 设备端解密 + 1-byte 篡改被设备端 GCM Tag 拒绝
            nonce = secrets.token_bytes(12)
            aad_ab = ("%s->%s" % (dev_a["id"], dev_b["id"])).encode("utf-8")
            pt_loc = json.dumps({
                "lat": 31.230416,
                "lon": 121.473701,
                "alt": 0.0,
                "cached": False,
                "mood": "happy",
                "msg": "",
                "seq": 1,
            }).encode("utf-8")
            ct, tag = gcm_encrypt(kab, nonce, aad_ab, pt_loc)

            st, _ = http_json(base_url, "POST", "/v1/loc/sync", {
                "device_id": dev_a["id"],
                "device_token": dev_a["tok"],
                "pet_name": dev_a["name"],
                "pubkey": dev_a["pk"],
                "mode": "e2ee",
                "envelopes": {
                    dev_b["id"]: {
                        "nonce": base64.b64encode(nonce).decode("ascii"),
                        "ct": base64.b64encode(ct).decode("ascii"),
                        "tag": base64.b64encode(tag).decode("ascii"),
                    }
                },
            })
            check(st == 200, "设备 A 上传 E2EE 位置密文信封成功")

            # 确认内存与 friends.json 中零明文坐标/消息
            with open(friends_path, "r", encoding="utf-8") as f:
                disk_text = f.read()
            mem_dump = repr(state._active_devices) + repr(state._inbox) + repr(state._pubkeys)
            check("31.230416" not in disk_text and "121.473701" not in disk_text and
                  "31.230416" not in mem_dump and "121.473701" not in mem_dump,
                  "服务端内存与 friends.json 均 0 明文坐标")

            # B 同步拉取 inbox 并解密
            st, sync_b = http_json(base_url, "POST", "/v1/loc/sync", {
                "device_id": dev_b["id"],
                "device_token": dev_b["tok"],
                "pet_name": dev_b["name"],
                "mode": "e2ee",
                "envelopes": {},
            })
            check(st == 200 and len(sync_b.get("peers", [])) == 1 and len(sync_b.get("inbox", [])) == 1,
                  "设备 B 拉取 1 位好友与 1 条密文信封")
            check(sync_b["peers"][0].get("pubkey") == dev_a["pk"] and "lat" not in sync_b["peers"][0],
                  "sync peers 返回好友公钥且绝无明文坐标")

            env_b = sync_b["inbox"][0]
            dec = gcm_decrypt(
                kab,
                base64.b64decode(env_b["nonce"]),
                ("%s->%s" % (env_b["from"], dev_b["id"])).encode("utf-8"),
                base64.b64decode(env_b["ct"]),
                base64.b64decode(env_b["tag"]),
            )
            check(dec is not None and abs(json.loads(dec.decode("utf-8"))["lat"] - 31.230416) < 1e-6,
                  "设备 B 解密出精确坐标 31.230416")

            # 篡改 1 字节密文后设备端 GCM Tag 立即拒绝
            tampered_ct = bytearray(base64.b64decode(env_b["ct"]))
            tampered_ct[0] ^= 0x01
            dec_bad = gcm_decrypt(
                kab,
                base64.b64decode(env_b["nonce"]),
                ("%s->%s" % (env_b["from"], dev_b["id"])).encode("utf-8"),
                bytes(tampered_ct),
                base64.b64decode(env_b["tag"]),
            )
            check(dec_bad is None, "篡改 1 字节密文被设备端 GCM Tag 立即拒绝")

            # 非好友 C 绝对拿不到 A/B 信息
            st, sync_c = http_json(base_url, "POST", "/v1/loc/sync", {
                "device_id": dev_c["id"],
                "device_token": dev_c["tok"],
                "mode": "e2ee",
            })
            check(st == 200 and sync_c.get("peers") == [] and sync_c.get("inbox") == [],
                  "非好友 C sync 返回空 peers 与空 inbox")

            # 5. E2EE 短消息 /v1/loc/msg 中继与内存 0 明文校验
            nonce_m = secrets.token_bytes(12)
            secret_text = "秘密暗号: 晚八点操场见"
            pt_msg = json.dumps({
                "lat": 0.0, "lon": 0.0, "alt": 0.0, "cached": False,
                "mood": "happy", "msg": secret_text, "seq": 2,
            }, ensure_ascii=False).encode("utf-8")
            ct_m, tag_m = gcm_encrypt(kab, nonce_m, aad_ab, pt_msg)
            st, _ = http_json(base_url, "POST", "/v1/loc/msg", {
                "device_id": dev_a["id"],
                "device_token": dev_a["tok"],
                "to": dev_b["id"],
                "envelope": {
                    "nonce": base64.b64encode(nonce_m).decode("ascii"),
                    "ct": base64.b64encode(ct_m).decode("ascii"),
                    "tag": base64.b64encode(tag_m).decode("ascii"),
                },
            })
            check(st == 200, "设备 A 通过 /v1/loc/msg 发送密文短消息成功")
            mem_msg_dump = repr(state._inbox) + open(friends_path, "r", encoding="utf-8").read()
            check("秘密暗号" not in mem_msg_dump and "操场" not in mem_msg_dump,
                  "服务端内存与磁盘均 0 明文短消息")

            st, sync_b_msg = http_json(base_url, "POST", "/v1/loc/sync", {
                "device_id": dev_b["id"],
                "device_token": dev_b["tok"],
                "mode": "e2ee",
            })
            check(st == 200 and len(sync_b_msg.get("inbox", [])) == 1,
                  "设备 B 在 sync inbox 中收到 E2EE 短消息信封")
            env_m = sync_b_msg["inbox"][0]
            dec_m = gcm_decrypt(
                kab,
                base64.b64decode(env_m["nonce"]),
                aad_ab,
                base64.b64decode(env_m["ct"]),
                base64.b64decode(env_m["tag"]),
            )
            check(dec_m is not None and json.loads(dec_m.decode("utf-8"))["msg"] == secret_text,
                  "设备 B 解密还原中文短消息成功")

            # 非好友 C 尝试向 A 发消息被拒绝 (403)
            st, _ = http_json(base_url, "POST", "/v1/loc/msg", {
                "device_id": dev_c["id"],
                "device_token": dev_c["tok"],
                "to": dev_a["id"],
                "envelope": {
                    "nonce": base64.b64encode(nonce_m).decode("ascii"),
                    "ct": base64.b64encode(ct_m).decode("ascii"),
                    "tag": base64.b64encode(tag_m).decode("ascii"),
                },
            })
            check(st == 403, "非好友 C 尝试发 E2EE 消息被拒绝 (403)")

            # 6. 隐身 offline + 拍一拍冷却 + 10 分钟 TTL 清理 + 解除好友
            st, _ = http_json(base_url, "POST", "/v1/loc/sync", {
                "device_id": dev_a["id"],
                "device_token": dev_a["tok"],
                "mode": "offline",
            })
            st, sync_b_off = http_json(base_url, "POST", "/v1/loc/sync", {
                "device_id": dev_b["id"],
                "device_token": dev_b["tok"],
                "mode": "e2ee",
            })
            check(st == 200 and sync_b_off["peers"][0]["online"] is False,
                  "设备 A 切入 offline 后好友视角立即可见为离线")

            st, r_poke = http_json(base_url, "POST", "/v1/loc/poke", {
                "device_id": dev_b["id"],
                "device_token": dev_b["tok"],
                "peer_id": dev_a["id"],
            })
            check(st == 200 and r_poke.get("cooldown_sec") == 30, "好友拍一拍成功")
            clock.advance(10)
            st, r_cd = http_json(base_url, "POST", "/v1/loc/poke", {
                "device_id": dev_b["id"],
                "device_token": dev_b["tok"],
                "peer_id": dev_a["id"],
            })
            check(st == 429 and r_cd.get("retry_after") == 20, "拍一拍 30s 冷却拦截生效 (429)")

            # 10 分钟 TTL 清理测试（包含未消费 inbox 信封）
            http_json(base_url, "POST", "/v1/loc/msg", {
                "device_id": dev_a["id"],
                "device_token": dev_a["tok"],
                "to": dev_b["id"],
                "envelope": {
                    "nonce": base64.b64encode(nonce_m).decode("ascii"),
                    "ct": base64.b64encode(ct_m).decode("ascii"),
                    "tag": base64.b64encode(tag_m).decode("ascii"),
                },
            })
            clock.advance(605)
            st, health_after = http_json(base_url, "GET", "/health")
            check(st == 200 and health_after.get("active_devices") == 0 and len(state._inbox) == 0,
                  "超过 10 分钟活跃设备与未读密文信封均从内存自动清除")

            # 6b. PQC 1-RTT 配对握手流程：pair/create(pq_ek) -> pair/info(不消费) -> pair/bind(pq_ct) -> sync(pq_handshakes)
            pq_ek_a = base64.b64encode(os.urandom(800)).decode("ascii")
            pq_ct_b = base64.b64encode(os.urandom(768)).decode("ascii")

            st, r_bad_ek = http_json(base_url, "POST", "/v1/loc/pair/create", {
                "device_id": dev_a["id"],
                "device_token": dev_a["tok"],
                "pet_name": dev_a["name"],
                "pubkey": dev_a["pk"],
                "pq_ek": base64.b64encode(b"too_short").decode("ascii"),
            })
            check(st == 400 and r_bad_ek.get("error") == "invalid_pq_ek",
                  "非法 pq_ek 被 pair/create 拒绝 (400 invalid_pq_ek)")

            st, r_pq_create = http_json(base_url, "POST", "/v1/loc/pair/create", {
                "device_id": dev_a["id"],
                "device_token": dev_a["tok"],
                "pet_name": dev_a["name"],
                "pubkey": dev_a["pk"],
                "pq_ek": pq_ek_a,
            })
            code_pq = r_pq_create.get("pair_code", "")
            check(st == 200 and len(code_pq) == 6, "PQC pair/create 生成配对码: %s" % code_pq)

            st, r_info = http_json(base_url, "POST", "/v1/loc/pair/info", {
                "device_id": dev_b["id"],
                "device_token": dev_b["tok"],
                "pair_code": code_pq,
            })
            check(st == 200 and r_info.get("peer", {}).get("device_id") == dev_a["id"] and
                  r_info.get("peer", {}).get("pubkey") == dev_a["pk"] and
                  r_info.get("peer", {}).get("pq_ek") == pq_ek_a,
                  "pair/info 返回 A 的 pubkey 与 800B pq_ek")

            # pair/info 不消费配对码，可重复查询
            st, r_info2 = http_json(base_url, "POST", "/v1/loc/pair/info", {
                "device_id": dev_b["id"],
                "device_token": dev_b["tok"],
                "pair_code": code_pq,
            })
            check(st == 200 and r_info2.get("peer", {}).get("pq_ek") == pq_ek_a,
                  "pair/info 不消费配对码，二次查询仍有效")

            st, r_bad_ct = http_json(base_url, "POST", "/v1/loc/pair/bind", {
                "device_id": dev_b["id"],
                "device_token": dev_b["tok"],
                "pet_name": dev_b["name"],
                "pair_code": code_pq,
                "pubkey": dev_b["pk"],
                "pq_ct": base64.b64encode(b"bad_ct").decode("ascii"),
            })
            check(st == 400 and r_bad_ct.get("error") == "invalid_pq_ct",
                  "非法 pq_ct 被 pair/bind 拒绝 (400 invalid_pq_ct)")

            st, r_pq_bind = http_json(base_url, "POST", "/v1/loc/pair/bind", {
                "device_id": dev_b["id"],
                "device_token": dev_b["tok"],
                "pet_name": dev_b["name"],
                "pair_code": code_pq,
                "pubkey": dev_b["pk"],
                "pq_ct": pq_ct_b,
            })
            check(st == 200 and r_pq_bind.get("peer", {}).get("pq_ek") == pq_ek_a,
                  "PQC pair/bind 成功并提交 768B pq_ct")

            st, sync_a_pq = http_json(base_url, "POST", "/v1/loc/sync", {
                "device_id": dev_a["id"],
                "device_token": dev_a["tok"],
                "mode": "e2ee",
            })
            hs_list = sync_a_pq.get("pq_handshakes", [])
            check(st == 200 and len(hs_list) == 1 and
                  hs_list[0].get("peer_id") == dev_b["id"] and
                  hs_list[0].get("pubkey") == dev_b["pk"] and
                  hs_list[0].get("pq_ct") == pq_ct_b,
                  "设备 A sync 收到并匹配 B 的 pq_handshakes")

            st, sync_a_pq2 = http_json(base_url, "POST", "/v1/loc/sync", {
                "device_id": dev_a["id"],
                "device_token": dev_a["tok"],
                "mode": "e2ee",
            })
            check(st == 200 and sync_a_pq2.get("pq_handshakes") == [],
                  "pq_handshakes 下发后即从服务端弹出（稳态 0 PQ 开销）")

            # 解除好友
            st, _ = http_json(base_url, "POST", "/v1/loc/friend/remove", {
                "device_id": dev_a["id"],
                "device_token": dev_a["tok"],
                "peer_id": dev_b["id"],
            })
            check(st == 200, "解除好友成功")
            st, sync_a_rm = http_json(base_url, "POST", "/v1/loc/sync", {
                "device_id": dev_a["id"],
                "device_token": dev_a["tok"],
                "mode": "e2ee",
            })
            check(sync_a_rm.get("peers") == [], "解除好友后 peers 列表为空")

            # 断截断 UTF-8 请求体（模拟旧固件 pet_name 截断）应稳定返回 400 invalid_json
            bad_utf8 = b'{"device_id":"CP-AAAA00000001","device_token":"' + dev_a["tok"].encode("ascii") + b'","pet_name":"\xe4\xbd\xa0\xe7\x8e\xb0\xe5\x9c\xa8\xe8"}'
            req_bad = urllib.request.Request(
                base_url + "/v1/loc/sync",
                data=bad_utf8,
                headers={"Content-Type": "application/json"},
                method="POST",
            )
            try:
                with urllib.request.urlopen(req_bad, timeout=5) as resp:
                    st_u, r_u = resp.status, json.loads(resp.read().decode("utf-8"))
            except urllib.error.HTTPError as exc:
                st_u, r_u = exc.code, json.loads(exc.read().decode("utf-8"))
            check(st_u == 400 and r_u.get("error") == "invalid_json",
                  "非法 UTF-8 截断体返回 400 invalid_json")

            print("========================================")
            print("  结果: %d 通过 / %d 失败" % (passed, failed))
            print("========================================")
            return 0 if failed == 0 else 1
        finally:
            httpd.shutdown()
            httpd.server_close()


if __name__ == "__main__":
    sys.exit(run_tests())
