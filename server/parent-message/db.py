"""SQLite persistence for the parent-message server (Python 3.7 compatible)."""

import os
import secrets
import sqlite3
import threading
import time


SCHEMA = """
CREATE TABLE IF NOT EXISTS devices (
    device_id TEXT PRIMARY KEY,
    name TEXT NOT NULL,
    token TEXT NOT NULL UNIQUE,
    created_at INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS bind_codes (
    device_id TEXT PRIMARY KEY,
    code TEXT NOT NULL,
    expires_at INTEGER NOT NULL,
    created_at INTEGER NOT NULL
);
CREATE UNIQUE INDEX IF NOT EXISTS idx_bind_codes_code ON bind_codes(code);
CREATE TABLE IF NOT EXISTS parents (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    device_id TEXT NOT NULL,
    token TEXT NOT NULL UNIQUE,
    phone_name TEXT NOT NULL,
    created_at INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_parents_device ON parents(device_id);
CREATE TABLE IF NOT EXISTS messages (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    device_id TEXT NOT NULL,
    sender TEXT NOT NULL CHECK (sender IN ('parent', 'child')),
    text TEXT,
    audio_path TEXT,
    audio_content_type TEXT,
    created_at INTEGER NOT NULL,
    read INTEGER NOT NULL DEFAULT 0,
    tts_status TEXT NOT NULL DEFAULT 'done',
    tts_error TEXT
);
CREATE INDEX IF NOT EXISTS idx_messages_device_id ON messages(device_id, id);
"""


def message_to_dict(row):
    """Convert a message row into the API message object."""
    item = {
        "id": int(row["id"]),
        "from": row["sender"],
        "audio_url": "/api/audio/{}".format(row["id"]),
        "created_at": int(row["created_at"]),
        "read": bool(row["read"]),
    }
    if row["sender"] == "parent":
        item["text"] = row["text"] or ""
    return item


class Database:
    """Small synchronous SQLite wrapper guarded by a re-entrant lock."""

    def __init__(self, data_dir):
        self.data_dir = os.path.abspath(data_dir)
        self.audio_dir = os.path.join(self.data_dir, "audio")
        os.makedirs(self.audio_dir, exist_ok=True)
        self.db_path = os.path.join(self.data_dir, "parent-message.db")
        self._lock = threading.RLock()
        self._conn = sqlite3.connect(self.db_path, check_same_thread=False)
        self._conn.row_factory = sqlite3.Row
        with self._lock:
            self._conn.execute("PRAGMA journal_mode=WAL")
            self._conn.execute("PRAGMA synchronous=NORMAL")
            self._conn.executescript(SCHEMA)
            self._conn.commit()

    def close(self):
        with self._lock:
            try:
                self._conn.commit()
            finally:
                self._conn.close()

    # Devices and bind codes

    def register_device(self, device_id, name):
        now = int(time.time())
        with self._lock:
            row = self._conn.execute(
                "SELECT * FROM devices WHERE device_id = ?", (device_id,)
            ).fetchone()
            if row is not None:
                if name is not None and name != row["name"]:
                    self._conn.execute(
                        "UPDATE devices SET name = ? WHERE device_id = ?", (name, device_id)
                    )
                    self._conn.commit()
                    row = self._conn.execute(
                        "SELECT * FROM devices WHERE device_id = ?", (device_id,)
                    ).fetchone()
                return dict(row), False
            token = secrets.token_urlsafe(32)
            final_name = name if name is not None else "橙小伴"
            self._conn.execute(
                "INSERT INTO devices (device_id, name, token, created_at) VALUES (?, ?, ?, ?)",
                (device_id, final_name, token, now),
            )
            self._conn.commit()
            row = self._conn.execute(
                "SELECT * FROM devices WHERE device_id = ?", (device_id,)
            ).fetchone()
            return dict(row), True

    def get_device_by_token(self, token):
        with self._lock:
            row = self._conn.execute(
                "SELECT * FROM devices WHERE token = ?", (token,)
            ).fetchone()
            return dict(row) if row is not None else None

    def issue_bind_code(self, device_id, ttl):
        now = int(time.time())
        with self._lock:
            self._conn.execute("DELETE FROM bind_codes WHERE expires_at <= ?", (now,))
            current = self._conn.execute(
                "SELECT code FROM bind_codes WHERE device_id = ?", (device_id,)
            ).fetchone()
            current_code = current["code"] if current is not None else None
            code = None
            for _ in range(100):
                candidate = "{:06d}".format(secrets.randbelow(1000000))
                if candidate == current_code:
                    continue
                taken = self._conn.execute(
                    "SELECT 1 FROM bind_codes WHERE code = ?", (candidate,)
                ).fetchone()
                if taken is None:
                    code = candidate
                    break
            if code is None:
                raise RuntimeError("unable to allocate a unique bind code")
            if current is not None:
                self._conn.execute(
                    "UPDATE bind_codes SET code = ?, expires_at = ?, created_at = ? WHERE device_id = ?",
                    (code, now + ttl, now, device_id),
                )
            else:
                self._conn.execute(
                    "INSERT INTO bind_codes (device_id, code, expires_at, created_at) VALUES (?, ?, ?, ?)",
                    (device_id, code, now + ttl, now),
                )
            self._conn.commit()
            return code, ttl

    # Parents

    def bind_parent(self, code, phone_name):
        now = int(time.time())
        with self._lock:
            row = self._conn.execute(
                "SELECT device_id FROM bind_codes WHERE code = ? AND expires_at > ?",
                (code, now),
            ).fetchone()
            if row is None:
                return None
            device = self._conn.execute(
                "SELECT device_id, name FROM devices WHERE device_id = ?", (row["device_id"],)
            ).fetchone()
            if device is None:
                return None
            token = secrets.token_urlsafe(32)
            self._conn.execute(
                "INSERT INTO parents (device_id, token, phone_name, created_at) VALUES (?, ?, ?, ?)",
                (device["device_id"], token, phone_name, now),
            )
            self._conn.commit()
            count = self._conn.execute(
                "SELECT COUNT(*) FROM parents WHERE device_id = ?", (device["device_id"],)
            ).fetchone()[0]
            return {
                "parent_token": token,
                "device_id": device["device_id"],
                "device_name": device["name"],
                "parent_count": int(count),
            }

    def get_parent_by_token(self, token):
        with self._lock:
            row = self._conn.execute(
                "SELECT * FROM parents WHERE token = ?", (token,)
            ).fetchone()
            return dict(row) if row is not None else None

    def get_parent_count(self, device_id):
        with self._lock:
            count = self._conn.execute(
                "SELECT COUNT(*) FROM parents WHERE device_id = ?", (device_id,)
            ).fetchone()[0]
            return int(count)

    # Messages

    def add_parent_message(self, device_id, text):
        now = int(time.time())
        with self._lock:
            cur = self._conn.execute(
                "INSERT INTO messages (device_id, sender, text, created_at, read, tts_status) "
                "VALUES (?, 'parent', ?, ?, 0, 'pending')",
                (device_id, text, now),
            )
            self._conn.commit()
            message_id = cur.lastrowid
            return self._conn.execute(
                "SELECT * FROM messages WHERE id = ?", (message_id,)
            ).fetchone()

    def add_child_message(self, device_id, temp_path, content_type):
        now = int(time.time())
        with self._lock:
            cur = self._conn.execute(
                "INSERT INTO messages (device_id, sender, created_at, read, tts_status, audio_content_type) "
                "VALUES (?, 'child', ?, 1, 'done', ?)",
                (device_id, now, content_type),
            )
            message_id = cur.lastrowid
            rel_path = "audio/{}.bin".format(message_id)
            dest_path = os.path.join(self.data_dir, rel_path)
            try:
                os.replace(temp_path, dest_path)
                self._conn.execute(
                    "UPDATE messages SET audio_path = ? WHERE id = ?", (rel_path, message_id)
                )
                self._conn.execute(
                    "UPDATE messages SET read = 1 WHERE device_id = ? AND read = 0", (device_id,)
                )
                self._conn.commit()
            except Exception:
                self._conn.rollback()
                raise
            return self._conn.execute(
                "SELECT * FROM messages WHERE id = ?", (message_id,)
            ).fetchone()

    def get_message_row(self, message_id):
        with self._lock:
            return self._conn.execute(
                "SELECT * FROM messages WHERE id = ?", (message_id,)
            ).fetchone()

    def get_message_dict(self, message_id):
        row = self.get_message_row(message_id)
        return message_to_dict(row) if row is not None else None

    def get_device_messages(self, device_id, unread_only):
        with self._lock:
            unread_count = self._conn.execute(
                "SELECT COUNT(*) FROM messages WHERE device_id = ? AND read = 0", (device_id,)
            ).fetchone()[0]
            if unread_only:
                rows = self._conn.execute(
                    "SELECT * FROM messages WHERE device_id = ? AND read = 0 ORDER BY id ASC",
                    (device_id,),
                ).fetchall()
            else:
                rows = self._conn.execute(
                    "SELECT * FROM messages WHERE device_id = ? ORDER BY id ASC", (device_id,)
                ).fetchall()
            return int(unread_count), [message_to_dict(row) for row in rows]

    def get_parent_messages(self, device_id, after_id, limit):
        with self._lock:
            rows = self._conn.execute(
                "SELECT * FROM messages WHERE device_id = ? AND id > ? ORDER BY id ASC LIMIT ?",
                (device_id, after_id, limit),
            ).fetchall()
            return [message_to_dict(row) for row in rows]

    def mark_read(self, device_id, message_id):
        with self._lock:
            row = self._conn.execute(
                "SELECT device_id FROM messages WHERE id = ?", (message_id,)
            ).fetchone()
            if row is None or row["device_id"] != device_id:
                return False
            self._conn.execute("UPDATE messages SET read = 1 WHERE id = ?", (message_id,))
            self._conn.commit()
            return True

    # TTS bookkeeping

    def update_tts_success(self, message_id, rel_path, content_type):
        with self._lock:
            self._conn.execute(
                "UPDATE messages SET audio_path = ?, audio_content_type = ?, tts_status = 'done', "
                "tts_error = NULL WHERE id = ?",
                (rel_path, content_type, message_id),
            )
            self._conn.commit()

    def update_tts_failure(self, message_id, error):
        with self._lock:
            self._conn.execute(
                "UPDATE messages SET tts_status = 'failed', tts_error = ? WHERE id = ?",
                (error, message_id),
            )
            self._conn.commit()

    def pending_tts_messages(self):
        with self._lock:
            return self._conn.execute(
                "SELECT * FROM messages WHERE sender = 'parent' AND tts_status = 'pending' ORDER BY id ASC"
            ).fetchall()
