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
import json
import os
import secrets
import sqlite3
import threading
import time

from ai_twin_sim import run_twin_sim_loop
from portal import _valid_device_id, verify_factory_auth

DEFAULT_HOURLY_LIMIT = 5
DEFAULT_QUEUE_MAX = 4
HOURLY_WINDOW_SEC = 3600
MAX_PROMPT_CHARS = 500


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
                    sheet_path        TEXT NOT NULL DEFAULT '',
                    error             TEXT NOT NULL DEFAULT '',
                    created_ts        INTEGER NOT NULL,
                    updated_ts        INTEGER NOT NULL
                )
                """
            )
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
                bundle_json = json.dumps(res["skill_bundle"], ensure_ascii=False, separators=(",", ":"))
                with self._state_lock:
                    if not self._stop and self._conn is not None:
                        self._update_job_locked(
                            job_id,
                            status="done",
                            round=max(0, res["rounds"] - 1),
                            visual_score=int(res["score"]),
                            passed=1 if res["passed"] else 0,
                            critique_json=json.dumps(res["issues"], ensure_ascii=False),
                            skill_bundle_json=bundle_json,
                            bundle_bytes=int(res["bundle_bytes"]),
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
                    job_id, device_id, prompt, status, round, max_rounds, created_ts, updated_ts
                ) VALUES (?, ?, ?, 'queued', 0, ?, ?, ?)
                """,
                (job_id, did, clean_prompt, self._max_rounds, now_ts, now_ts),
            )
            self._conn.commit()

            self._queue.append({
                "job_id": job_id,
                "device_id": did,
                "prompt": clean_prompt,
                "generator_fn": generator_fn,
            })
            queue_pos = len(self._queue) + (1 if self._busy else 0)
            self._cv.notify_all()

            return 202, {
                "ok": True,
                "job_id": job_id,
                "device_id": did,
                "status": "queued",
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

            try:
                issues = json.loads(row["critique_json"] or "[]")
            except Exception:
                issues = []

            return 200, {
                "ok": True,
                "job_id": row["job_id"],
                "device_id": row["device_id"],
                "status": row["status"],
                "round": int(row["round"]),
                "max_rounds": int(row["max_rounds"]),
                "visual_score": int(row["visual_score"]),
                "passed": bool(row["passed"]),
                "critique_notes": issues,
                "bundle_bytes": int(row["bundle_bytes"]),
                "skill_bundle": bundle_obj,
                "sheet_path": row["sheet_path"],
                "error": row["error"],
                "created_ts": int(row["created_ts"]),
                "updated_ts": int(row["updated_ts"]),
            }
