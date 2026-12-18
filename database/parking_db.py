import re
import sqlite3
import time
from datetime import date, datetime, time as day_time, timedelta, timezone
from pathlib import Path


VIETNAM_TZ = timezone(timedelta(hours=7))
HOURLY_FEE = 5000
UID = re.compile(r"(?:[0-9A-F]{8}|[0-9A-F]{14}|[0-9A-F]{20})")


def open_database(path: Path) -> sqlite3.Connection:
    db = sqlite3.connect(path)
    db.row_factory = sqlite3.Row
    db.execute("PRAGMA journal_mode = WAL")
    db.executescript("""
        CREATE TABLE IF NOT EXISTS parking_sessions (
            uid TEXT NOT NULL,
            entered INTEGER NOT NULL CHECK (entered >= 0),
            exited INTEGER NOT NULL DEFAULT 0 CHECK (exited = 0 OR exited >= entered),
            duration_sec INTEGER NOT NULL DEFAULT 0 CHECK (duration_sec >= 0),
            amount INTEGER NOT NULL DEFAULT 0 CHECK (amount >= 0),
            PRIMARY KEY (uid, entered)
        );
        CREATE INDEX IF NOT EXISTS parking_sessions_entered ON parking_sessions(entered);
        CREATE UNIQUE INDEX IF NOT EXISTS parking_sessions_exit ON parking_sessions(uid, exited)
            WHERE exited > 0;
    """)
    return db


def event_time(value, fallback: int) -> int:
    if isinstance(value, str) and len(value) == 19:
        try:
            parsed = datetime.strptime(value, "%Y-%m-%d %H:%M:%S").replace(tzinfo=VIETNAM_TZ)
            timestamp = int(parsed.timestamp())
            if timestamp > 0:
                return timestamp
        except ValueError:
            pass
    return fallback


def record_event(db: sqlite3.Connection, event: dict, received_at: int | None = None) -> None:
    uid = str(event.get("uid", "")).upper()
    direction = event.get("event")
    if not UID.fullmatch(uid) or direction not in ("IN", "OUT"):
        raise ValueError("Invalid parking event")
    now = int(time.time()) if received_at is None else received_at

    with db:
        if direction == "IN":
            db.execute("""
                INSERT INTO parking_sessions (uid, entered) VALUES (?, ?)
                ON CONFLICT (uid, entered) DO NOTHING
            """, (uid, event_time(event.get("time_in"), now)))
            return

        exited = event_time(event.get("time_out"), now)
        duration = event.get("duration_sec")
        duration = min(exited, max(0, duration)) if type(duration) is int else 0
        db.execute("BEGIN IMMEDIATE")
        duplicate = db.execute("SELECT 1 FROM parking_sessions WHERE uid = ? AND exited = ?", (uid, exited)).fetchone()
        if duplicate:
            return
        open_session = db.execute("""
            SELECT entered FROM parking_sessions
            WHERE uid = ? AND exited = 0 AND entered <= ?
            ORDER BY entered DESC LIMIT 1
        """, (uid, exited)).fetchone()
        entered = open_session["entered"] if open_session else min(exited, event_time(event.get("time_in"), exited - duration))
        duration = duration or exited - entered
        amount = max(1, (duration + 3599) // 3600) * HOURLY_FEE
        db.execute("""
            INSERT INTO parking_sessions (uid, entered, exited, duration_sec, amount) VALUES (?, ?, ?, ?, ?)
            ON CONFLICT (uid, entered) DO UPDATE SET
                exited = excluded.exited, duration_sec = excluded.duration_sec, amount = excluded.amount
            WHERE parking_sessions.exited = 0
        """, (uid, entered, exited, duration, amount))


def query_history(db: sqlite3.Connection, day: str, uid_prefix: str = "", offset: int = 0, limit: int = 25) -> dict:
    day_value = date.fromisoformat(day)
    if day != day_value.isoformat() or day_value.year < 1970:
        raise ValueError("Expected a date in YYYY-MM-DD format")
    uid_prefix = uid_prefix.strip().upper()
    if not re.fullmatch(r"[0-9A-F]{0,20}", uid_prefix):
        raise ValueError("Expected a hexadecimal card UID")
    if type(offset) is not int or not 0 <= offset <= 1_000_000 or type(limit) is not int or not 1 <= limit <= 100:
        raise ValueError("Invalid history page")

    start = int(datetime.combine(day_value, day_time.min, VIETNAM_TZ).timestamp())
    end = start + 86400
    uid_pattern = uid_prefix + "%"
    with db:
        db.execute("BEGIN")
        filtered = "FROM parking_sessions WHERE entered < ? AND (exited = 0 OR exited >= ?) AND uid LIKE ?"
        total = db.execute("SELECT COUNT(*) " + filtered, (end, start, uid_pattern)).fetchone()[0]
        offset = min(offset, ((total - 1) // limit) * limit) if total else 0
        rows = db.execute("SELECT uid, entered, exited, duration_sec, amount " + filtered + """
            ORDER BY CASE WHEN exited = 0 THEN entered ELSE exited END DESC, entered DESC, uid
            LIMIT ? OFFSET ?
        """, (end, start, uid_pattern, limit, offset)).fetchall()
        hours = db.execute("""
            SELECT 0 AS departure, (entered - ?) / 3600 AS hour, COUNT(*) AS count
            FROM parking_sessions WHERE entered >= ? AND entered < ? AND uid LIKE ? GROUP BY hour
            UNION ALL
            SELECT 1 AS departure, (exited - ?) / 3600 AS hour, COUNT(*) AS count
            FROM parking_sessions WHERE exited > 0 AND exited >= ? AND exited < ? AND uid LIKE ? GROUP BY hour
        """, (start, start, end, uid_pattern, start, start, end, uid_pattern)).fetchall()

    arrivals, departures = [0] * 24, [0] * 24
    for row in hours:
        counts = departures if row["departure"] else arrivals
        counts[row["hour"]] = row["count"]
    return {
        "day": day,
        "offset": offset,
        "total": total,
        "rows": [dict(row) for row in rows],
        "arrivals": arrivals,
        "departures": departures,
    }
