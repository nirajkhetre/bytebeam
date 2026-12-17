"""ByteBeam's local controller. No cloud or model is in the relay control path."""
from __future__ import annotations

import asyncio
import hashlib
import hmac
import json
import os
import re
import secrets
import sqlite3
import time
import uuid
from collections import defaultdict
from contextlib import asynccontextmanager
from datetime import datetime, timedelta, timezone
from pathlib import Path
from zoneinfo import ZoneInfo, ZoneInfoNotFoundError

import aiomqtt
import httpx

import llm
from cryptography.fernet import Fernet
from fastapi import Cookie, Depends, FastAPI, HTTPException, Request, Response
from fastapi.responses import FileResponse
from pydantic import BaseModel, Field

ROOT = Path(__file__).resolve().parent
DB_PATH = Path(os.environ.get("DB_PATH", str(ROOT / "home-agent.db"))).resolve()
MQTT_HOST = os.environ.get("MQTT_HOST", "127.0.0.1")
MQTT_PORT = int(os.environ.get("MQTT_PORT", "1883"))
MQTT_USER = os.environ.get("MQTT_USER") or None
MQTT_PASS = os.environ.get("MQTT_PASS") or None
LEGACY_NODE = "esp32-relay"   # devices 1-4 predate the registry and belong to this node
CONFIRM_SECONDS = 3
VAULT_KEY_FILE = Path(os.environ.get("BYTEBEAM_VAULT_KEY_FILE", str(ROOT / "vault.key")))
SESSION_SECONDS = 7 * 86400
ICON_IDS = {"lamp-desk", "lightbulb", "lamp-floor", "moon-star", "fan", "tv", "plug", "speaker", "coffee", "snowflake", "monitor", "power"}


def connect() -> sqlite3.Connection:
    conn = sqlite3.connect(DB_PATH, timeout=5)
    conn.row_factory = sqlite3.Row
    conn.execute("PRAGMA busy_timeout=5000")
    conn.execute("PRAGMA foreign_keys=ON")
    return conn


def rows(sql: str, params: tuple = ()) -> list[dict]:
    with connect() as conn:
        return [dict(r) for r in conn.execute(sql, params).fetchall()]


def one(sql: str, params: tuple = ()) -> dict | None:
    result = rows(sql, params)
    return result[0] if result else None


def execute(sql: str, params: tuple = ()) -> int:
    with connect() as conn:
        cur = conn.execute(sql, params)
        return cur.lastrowid


def setting(key: str, default=None):
    item = one("SELECT value FROM settings WHERE key=?", (key,))
    return json.loads(item["value"]) if item else default


def set_setting(key: str, value) -> None:
    execute("INSERT INTO settings(key,value) VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value", (key, json.dumps(value)))


def init_db() -> None:
    DB_PATH.parent.mkdir(parents=True, exist_ok=True)
    with connect() as conn:
        conn.executescript("""
        CREATE TABLE IF NOT EXISTS logs(ts REAL, source TEXT, relay INT, action TEXT);
        CREATE TABLE IF NOT EXISTS events(ts REAL, relay INT, state INT);
        CREATE TABLE IF NOT EXISTS schedules(id INTEGER PRIMARY KEY AUTOINCREMENT,
            relay INT, action TEXT, time TEXT, days TEXT, type TEXT DEFAULT 'daily',
            enabled INT DEFAULT 1, run_at REAL, last_run REAL);
        CREATE TABLE IF NOT EXISTS settings(key TEXT PRIMARY KEY, value TEXT NOT NULL);
        CREATE TABLE IF NOT EXISTS sessions(token_hash TEXT PRIMARY KEY, expires REAL NOT NULL);
        CREATE TABLE IF NOT EXISTS devices(id INTEGER PRIMARY KEY, room TEXT NOT NULL DEFAULT 'Home',
            icon TEXT NOT NULL DEFAULT 'power');
        CREATE TABLE IF NOT EXISTS actions(id TEXT PRIMARY KEY, ts REAL NOT NULL, source TEXT NOT NULL,
            relay INTEGER NOT NULL, requested INTEGER NOT NULL, outcome TEXT NOT NULL,
            detail TEXT NOT NULL DEFAULT '', reported_at REAL);
        CREATE INDEX IF NOT EXISTS idx_actions_ts ON actions(ts);
        CREATE TABLE IF NOT EXISTS providers(id TEXT PRIMARY KEY, model TEXT NOT NULL,
            encrypted_key TEXT NOT NULL, enabled INTEGER NOT NULL DEFAULT 0);
        CREATE TABLE IF NOT EXISTS tools(id TEXT PRIMARY KEY, kind TEXT NOT NULL, name TEXT NOT NULL,
            icon TEXT NOT NULL, config TEXT NOT NULL, enabled INTEGER NOT NULL DEFAULT 0,
            created_at REAL NOT NULL);
        CREATE TABLE IF NOT EXISTS tool_records(id INTEGER PRIMARY KEY AUTOINCREMENT,
            tool_id TEXT NOT NULL, ts REAL NOT NULL, data TEXT NOT NULL,
            FOREIGN KEY(tool_id) REFERENCES tools(id) ON DELETE CASCADE);
        CREATE TABLE IF NOT EXISTS chat(id INTEGER PRIMARY KEY AUTOINCREMENT, ts REAL NOT NULL,
            role TEXT NOT NULL, text TEXT NOT NULL);
        CREATE TABLE IF NOT EXISTS model_turns(id INTEGER PRIMARY KEY AUTOINCREMENT, ts REAL NOT NULL,
            user_text TEXT NOT NULL, assistant_message TEXT NOT NULL);
        CREATE TABLE IF NOT EXISTS proposals(id TEXT PRIMARY KEY, expires REAL NOT NULL,
            operation TEXT NOT NULL, arguments TEXT NOT NULL);
        """)
        device_columns = {r[1] for r in conn.execute("PRAGMA table_info(devices)")}
        for column, ddl in (("node", "TEXT"), ("channel", "INTEGER"), ("name", "TEXT"),
                            ("trusted", "INTEGER NOT NULL DEFAULT 0")):
            if column not in device_columns:
                conn.execute(f"ALTER TABLE devices ADD COLUMN {column} {ddl}")
        conn.execute("UPDATE devices SET node=?, channel=id WHERE node IS NULL", (LEGACY_NODE,))
        conn.execute("CREATE UNIQUE INDEX IF NOT EXISTS idx_devices_output ON devices(node, channel)")
        columns = {r[1] for r in conn.execute("PRAGMA table_info(schedules)")}
        if "label" not in columns:
            conn.execute("ALTER TABLE schedules ADD COLUMN label TEXT")
        conn.execute("CREATE INDEX IF NOT EXISTS idx_schedules_enabled ON schedules(enabled)")
        conn.execute("CREATE INDEX IF NOT EXISTS idx_events_ts ON events(ts)")
    os.chmod(DB_PATH, 0o600)
    if not one("SELECT 1 FROM settings WHERE key='password_hash'"):
        password = os.environ.get("DASH_PASSWORD", "")
        if not password or password == "change-me":
            raise RuntimeError("Set a strong DASH_PASSWORD for initial setup")
        set_setting("password_hash", hash_password(password))
    if one("SELECT 1 FROM providers WHERE id='openrouter'") and not one("SELECT 1 FROM providers WHERE id='brain'"):
        execute("UPDATE providers SET id='brain' WHERE id='openrouter'")
        set_setting("brain_provider", {"provider": "openrouter", "base_url": llm.PRESETS["openrouter"]["base_url"]})
    if setting("home_timezone") is None:
        set_setting("home_timezone", system_timezone())


def system_timezone() -> str:
    """The Pi's own zone (set by Raspberry Pi Imager); editable later in Settings."""
    try:
        name = str(Path("/etc/localtime").resolve()).split("zoneinfo/", 1)[1]
        ZoneInfo(name)
        return name
    except (IndexError, OSError, ValueError, ZoneInfoNotFoundError):
        return "UTC"


def hash_password(password: str) -> str:
    salt = secrets.token_bytes(16)
    value = hashlib.scrypt(password.encode(), salt=salt, n=2**14, r=8, p=1)
    return salt.hex() + ":" + value.hex()


def verify_password(password: str, stored: str) -> bool:
    try:
        salt, digest = stored.split(":", 1)
        actual = hashlib.scrypt(password.encode(), salt=bytes.fromhex(salt), n=2**14, r=8, p=1)
        return hmac.compare_digest(actual, bytes.fromhex(digest))
    except (ValueError, TypeError):
        return False


def vault() -> Fernet:
    if not VAULT_KEY_FILE.exists():
        if one("SELECT 1 FROM providers LIMIT 1"):
            raise RuntimeError("Vault key missing; restore it from backup before starting")
        VAULT_KEY_FILE.parent.mkdir(parents=True, exist_ok=True)
        fd = os.open(VAULT_KEY_FILE, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, "wb") as fh:
            fh.write(Fernet.generate_key())
    return Fernet(VAULT_KEY_FILE.read_bytes())


def require_origin(request: Request) -> None:
    if request.method in {"POST", "PUT", "PATCH", "DELETE"}:
        origin = request.headers.get("origin")
        host = request.headers.get("host", "")
        if origin and origin not in {"http://" + host, "https://" + host}:
            raise HTTPException(403, "Origin not allowed")


def require_session(request: Request, bb_session: str | None = Cookie(None)) -> None:
    require_origin(request)
    if not bb_session:
        raise HTTPException(401, "Sign in required")
    token_hash = hashlib.sha256(bb_session.encode()).hexdigest()
    item = one("SELECT expires FROM sessions WHERE token_hash=?", (token_hash,))
    if not item or item["expires"] <= time.time():
        raise HTTPException(401, "Session expired")


def require_local(request: Request) -> None:
    if not request.client or request.client.host not in {"127.0.0.1", "::1"}:
        raise HTTPException(403, "Local bridge only")


def clean_device_name(value: str) -> str:
    result = value.strip()
    if not 1 <= len(result) <= 48 or any(ord(c) < 32 for c in result):
        raise HTTPException(422, "Name must contain 1–48 printable characters")
    return result


def zone() -> ZoneInfo:
    try:
        return ZoneInfo(setting("home_timezone", "UTC"))
    except ZoneInfoNotFoundError:
        return ZoneInfo("UTC")


class DeviceUpdate(BaseModel):
    name: str = Field(min_length=1, max_length=24)
    room: str = Field(min_length=1, max_length=48)
    icon: str
    trusted: bool = False


class RelaySet(BaseModel):
    on: bool


class ScheduleInput(BaseModel):
    label: str = Field(min_length=1, max_length=64)
    relay: int = Field(ge=1)
    action: str
    type: str
    time: str | None = None
    days: list[int] = Field(default_factory=list)
    in_minutes: int | None = Field(default=None, ge=1, le=1440)
    enabled: bool = True


class ProviderInput(BaseModel):
    model: str = "gemini-3.8-flash"
    api_key: str | None = None
    enabled: bool = False


class BrainInput(BaseModel):
    provider: str
    base_url: str | None = None
    model: str = ""
    api_key: str | None = None
    enabled: bool = True


class ToolInput(BaseModel):
    kind: str
    name: str = Field(min_length=1, max_length=64)
    icon: str = "moon-star"
    relay: int = Field(ge=1)
    hold_minutes: int = Field(default=10, ge=1, le=120)
    enabled: bool = False


class ChatInput(BaseModel):
    text: str = Field(min_length=1, max_length=2000)


class State:
    def __init__(self):
        self.nodes: dict[str, dict] = {}                # node -> {"online", "info", "last_seen"}
        self.outputs: dict[tuple[str, int], bool] = {}  # (node, channel) -> reported output
        self.mqtt: aiomqtt.Client | None = None
        self.changed = asyncio.Condition()
        self.client: httpx.AsyncClient | None = None
        self.locks: defaultdict[int, asyncio.Lock] = defaultdict(asyncio.Lock)
        self.stop = asyncio.Event()
        self.weather: dict | None = None
        self.weather_wake = asyncio.Event()

    def node_online(self, node: str) -> bool:
        return self.mqtt is not None and self.nodes.get(node, {}).get("online", False)

    @property
    def online(self) -> bool:
        """True when every known controller node is reachable."""
        return bool(self.nodes) and all(self.node_online(n) for n in self.nodes)

    def devices(self) -> list[dict]:
        result = []
        for d in rows("SELECT * FROM devices ORDER BY id"):
            key = (d["node"], d["channel"])
            online = self.node_online(d["node"]) and key in self.outputs
            result.append({"id": d["id"], "name": d["name"] or f"Relay {d['id']}", "room": d["room"],
                           "icon": d["icon"], "trusted": bool(d["trusted"]), "node": d["node"],
                           "channel": d["channel"], "online": online,
                           "on": bool(self.outputs.get(key)) if online else False})
        return result

    async def on_message(self, topic: str, payload: str) -> None:
        parts = topic.split("/")
        if len(parts) not in (3, 4) or parts[0] != "bytebeam":
            return
        node = parts[1]
        info = self.nodes.setdefault(node, {"online": False, "info": {}, "last_seen": None})
        info["last_seen"] = time.time()
        if parts[2:] == ["status"]:
            info["online"] = payload == "online"
        elif parts[2:] == ["info"]:
            try:
                data = json.loads(payload)
                channels = int(data.get("channels", 0))
            except (ValueError, TypeError, AttributeError):
                return
            info["info"] = data
            names = data.get("names") or []
            for ch in range(1, min(channels, 64) + 1):
                name = str(names[ch - 1])[:24] if ch <= len(names) else None
                execute("INSERT OR IGNORE INTO devices(node,channel,name) VALUES(?,?,?)", (node, ch, name))
                execute("UPDATE devices SET name=? WHERE node=? AND channel=? AND name IS NULL", (name, node, ch))
        elif len(parts) == 4 and parts[3] == "state" and parts[2].isdigit() and payload in ("0", "1"):
            key, on = (node, int(parts[2])), payload == "1"
            old = self.outputs.get(key)
            self.outputs[key] = on
            device = one("SELECT id FROM devices WHERE node=? AND channel=?", key)
            if device and old is None:
                # First report since startup: anchor history, and catch changes made while we were down.
                last = one("SELECT state FROM events WHERE relay=? ORDER BY ts DESC LIMIT 1", (device["id"],))
                if last is None or bool(last["state"]) != on:
                    execute("INSERT INTO events(ts,relay,state) VALUES(?,?,?)", (time.time(), device["id"], int(on)))
            elif device and old != on:
                execute("INSERT INTO events(ts,relay,state) VALUES(?,?,?)", (time.time(), device["id"], int(on)))
        async with self.changed:
            self.changed.notify_all()

    async def set_relay(self, rid: int, on: bool, source: str) -> dict:
        device = one("SELECT * FROM devices WHERE id=?", (rid,))
        if not device:
            raise HTTPException(404, "Device not found")
        key = (device["node"], device["channel"])
        async with self.locks[rid]:
            action_id, now = uuid.uuid4().hex, time.time()
            outcome, detail, reported_at = "failed", "Command not sent; controller unavailable", None
            dispatched = False
            try:
                # An absolute command is never queued for a reconnecting controller.
                if self.node_online(device["node"]) and key in self.outputs:
                    if self.outputs[key] == on:
                        outcome, detail, reported_at = "reported", "Already in requested state", time.time()
                    else:
                        dispatched = True
                        await self.mqtt.publish(f"bytebeam/{key[0]}/{key[1]}/set", "1" if on else "0", qos=1)
                        async with self.changed:
                            await asyncio.wait_for(self.changed.wait_for(lambda: self.outputs.get(key) == on),
                                                   CONFIRM_SECONDS)
                        outcome, detail, reported_at = "reported", "Controller output reported requested state", time.time()
            except (TimeoutError, asyncio.TimeoutError):
                outcome, detail = "uncertain", f"No matching output report within {CONFIRM_SECONDS} s"
            except (aiomqtt.MqttError, AttributeError):
                outcome = "uncertain" if dispatched else "failed"
                detail = "Could not confirm controller output" if dispatched else "Command not sent; broker unavailable"
            execute("INSERT INTO actions VALUES(?,?,?,?,?,?,?,?)",
                (action_id, now, source, rid, int(on), outcome, detail, reported_at))
            execute("INSERT INTO logs(ts,source,relay,action) VALUES(?,?,?,?)",
                (now, source, rid, ("on" if on else "off") + " (" + outcome + ")"))
            return {"action_id": action_id, "relay": rid, "on": on,
                "outcome": outcome, "detail": detail, "reported_at": reported_at}


state = State()


async def mqtt_loop() -> None:
    while not state.stop.is_set():
        try:
            async with aiomqtt.Client(MQTT_HOST, MQTT_PORT, username=MQTT_USER, password=MQTT_PASS,
                                      identifier=f"bytebeam-gateway-{uuid.uuid4().hex[:8]}", keepalive=15) as client:
                await client.subscribe("bytebeam/+/+")          # status, info
                await client.subscribe("bytebeam/+/+/state")    # never /set: no echo of our own commands
                state.mqtt = client
                async for message in client.messages:
                    await state.on_message(str(message.topic), bytes(message.payload).decode(errors="replace"))
        except aiomqtt.MqttError as exc:
            print("MQTT connection lost:", exc, flush=True)
        finally:
            state.mqtt = None
            async with state.changed:
                state.changed.notify_all()
        try:
            await asyncio.wait_for(state.stop.wait(), 3)
        except asyncio.TimeoutError:
            pass


def schedule_due(s: dict, now: datetime) -> datetime | None:
    if s["type"] == "once":
        return datetime.fromtimestamp(s["run_at"], timezone.utc) if s["run_at"] else None
    if s["type"] != "daily" or not s["time"]:
        return None
    hour, minute = map(int, s["time"].split(":"))
    days = json.loads(s["days"] or "[]")
    local = now.astimezone(zone())
    for ago in range(8):
        date = local.date() - timedelta(days=ago)
        if days and date.weekday() not in days:
            continue
        candidate = datetime(date.year, date.month, date.day, hour, minute, tzinfo=zone())
        if candidate <= local:
            return candidate.astimezone(timezone.utc)
    return None


async def schedule_loop() -> None:
    while not state.stop.is_set():
        now = datetime.now(timezone.utc)
        for s in rows("SELECT * FROM schedules WHERE enabled=1"):
            try:
                due = schedule_due(s, now)
                if not due or due.timestamp() > now.timestamp():
                    continue
                if s["last_run"] and s["last_run"] >= due.timestamp() - 1:
                    continue
                age = now.timestamp() - due.timestamp()
                grace = 300 if s["action"] == "on" else 86400
                if age <= grace:
                    await state.set_relay(s["relay"], s["action"] == "on", "schedule")
                else:
                    execute("INSERT INTO logs(ts,source,relay,action) VALUES(?,?,?,?)",
                        (time.time(), "schedule", s["relay"], "missed " + s["action"]))
                execute("UPDATE schedules SET last_run=?, enabled=CASE WHEN type='once' THEN 0 ELSE enabled END WHERE id=?",
                    (due.timestamp(), s["id"]))
            except (ValueError, TypeError, KeyError, json.JSONDecodeError):
                execute("UPDATE schedules SET enabled=0 WHERE id=?", (s["id"],))
        try:
            await asyncio.wait_for(state.stop.wait(), 2)
        except asyncio.TimeoutError:
            pass


async def tool_loop() -> None:
    while not state.stop.is_set():
        try:
            devices = {d["id"]: d for d in state.devices()}
            for tool in rows("SELECT * FROM tools WHERE enabled=1 AND kind='sleep_estimate'"):
                config = json.loads(tool["config"])
                rid = config["relay"]
                relay = devices.get(rid)
                if relay is None or not relay["online"]:
                    continue
                latest_off = one("SELECT ts FROM events WHERE relay=? AND state=0 AND ts>=? ORDER BY ts DESC LIMIT 1",
                                 (rid, tool["created_at"]))
                if not relay["on"] and latest_off:
                    event_at = latest_off["ts"]
                    local = datetime.fromtimestamp(event_at, zone())
                    recent = time.time() - event_at < 14 * 3600
                    nighttime = local.hour >= 18 or local.hour < 6
                    held = time.time() - event_at >= config["hold_minutes"] * 60
                    existing = one("SELECT id FROM tool_records WHERE tool_id=? AND json_extract(data,'$.source_event_ts')=?",
                                   (tool["id"], event_at))
                    if recent and nighttime and held and not existing:
                        data = {"estimated_bedtime": event_at, "estimated_wake": None,
                                "source_event_ts": event_at, "evidence": "relay_output_off",
                                "confidence": "low"}
                        execute("INSERT INTO tool_records(tool_id,ts,data) VALUES(?,?,?)",
                                (tool["id"], time.time(), json.dumps(data)))
                if relay["on"]:
                    last = one("SELECT * FROM tool_records WHERE tool_id=? ORDER BY ts DESC LIMIT 1", (tool["id"],))
                    if last:
                        data = json.loads(last["data"])
                        if data.get("estimated_wake") is None:
                            on_event = one("SELECT ts FROM events WHERE relay=? AND state=1 AND ts>? ORDER BY ts ASC LIMIT 1",
                                           (rid, data["source_event_ts"]))
                            if on_event:
                                data["estimated_wake"] = on_event["ts"]
                                execute("UPDATE tool_records SET data=? WHERE id=?", (json.dumps(data), last["id"]))
        except (KeyError, ValueError, TypeError, json.JSONDecodeError):
            pass
        try:
            await asyncio.wait_for(state.stop.wait(), 30)
        except asyncio.TimeoutError:
            pass


@asynccontextmanager
async def lifespan(_: FastAPI):
    init_db()
    vault()
    state.stop = asyncio.Event()
    state.client = httpx.AsyncClient(timeout=3)
    workers = [asyncio.create_task(mqtt_loop()), asyncio.create_task(schedule_loop()), asyncio.create_task(tool_loop()),
               asyncio.create_task(weather_loop())]
    yield
    state.stop.set()
    for worker in workers:
        worker.cancel()
    await asyncio.gather(*workers, return_exceptions=True)
    await state.client.aclose()


app = FastAPI(title="ByteBeam Home Agent", version="0.1", lifespan=lifespan)


@app.middleware("http")
async def security_headers(request: Request, call_next):
    response = await call_next(request)
    response.headers["X-Content-Type-Options"] = "nosniff"
    response.headers["Referrer-Policy"] = "same-origin"
    response.headers["X-Frame-Options"] = "DENY"
    response.headers["Content-Security-Policy"] = (
        "default-src 'self'; base-uri 'self'; object-src 'none'; frame-ancestors 'none'; "
        "form-action 'self'; img-src 'self' data:; font-src 'self'; style-src 'self'; "
        "script-src 'self'; connect-src 'self' wss://generativelanguage.googleapis.com")
    if request.url.path.startswith(("/api/", "/auth/")):
        response.headers["Cache-Control"] = "no-store"
    return response


@app.get("/")
def home():
    return FileResponse(ROOT / "web" / "index.html")


@app.get("/assets/{name}")
def asset(name: str):
    if name not in {"app.css", "app.js", "live-voice.js", "audio-worklet.js", "geist.woff2"}:
        raise HTTPException(404)
    return FileResponse(ROOT / "web" / name, media_type="font/woff2" if name.endswith("woff2") else None)


@app.get("/api/health")
def health():
    return {"gateway": True, "mqtt": state.mqtt is not None, "controllers_online": state.online,
            "nodes": {n: state.node_online(n) for n in state.nodes}}


@app.post("/auth/login")
async def login(request: Request, response: Response, body: dict):
    require_origin(request)
    password = str(body.get("password", ""))
    if not verify_password(password, setting("password_hash", "")):
        await asyncio.sleep(0.7)
        raise HTTPException(401, "Incorrect password")
    token = secrets.token_urlsafe(32)
    execute("INSERT INTO sessions VALUES(?,?)", (hashlib.sha256(token.encode()).hexdigest(), time.time() + SESSION_SECONDS))
    response.set_cookie("bb_session", token, max_age=SESSION_SECONDS, httponly=True,
        samesite="strict", secure=request.url.scheme == "https", path="/")
    return {"ok": True}


@app.post("/auth/logout")
def logout(response: Response, bb_session: str | None = Cookie(None), _: None = Depends(require_session)):
    if bb_session:
        execute("DELETE FROM sessions WHERE token_hash=?", (hashlib.sha256(bb_session.encode()).hexdigest(),))
    response.delete_cookie("bb_session", path="/")
    return {"ok": True}


@app.get("/api/state")
def get_state(_: None = Depends(require_session)):
    return {"online": state.online, "broker": state.mqtt is not None,
        "nodes": [{"id": n, "online": state.node_online(n), "last_seen": v["last_seen"], "info": v["info"]}
                  for n, v in sorted(state.nodes.items())],
        "relays": state.devices(), "timezone": setting("home_timezone"), "server_time": time.time()}


@app.put("/api/devices/{rid}")
async def update_device(rid: int, body: DeviceUpdate, _: None = Depends(require_session)):
    if not one("SELECT 1 FROM devices WHERE id=?", (rid,)) or body.icon not in ICON_IDS:
        raise HTTPException(422, "Invalid device or icon")
    name, room = clean_device_name(body.name), clean_device_name(body.room)
    execute("UPDATE devices SET name=?,room=?,icon=?,trusted=? WHERE id=?",
            (name, room, body.icon, int(body.trusted), rid))
    return {"ok": True}


@app.post("/api/relay/{rid}")
async def relay(rid: int, body: RelaySet, _: None = Depends(require_session)):
    return await state.set_relay(rid, body.on, "dashboard")


@app.get("/api/actions")
def actions(limit: int = 50, _: None = Depends(require_session)):
    return rows("SELECT * FROM actions ORDER BY ts DESC LIMIT ?", (max(1, min(limit, 200)),))


@app.get("/api/logs")
def logs(limit: int = 50, _: None = Depends(require_session)):
    return rows("SELECT * FROM logs ORDER BY ts DESC LIMIT ?", (max(1, min(limit, 200)),))


def on_seconds_by_day(initial_on: bool, events: list[tuple[float, bool]],
                      day_starts: list[float], now: float) -> list[float]:
    """Split ON intervals across day buckets. day_starts are ascending local midnights."""
    bounds = day_starts + [now]
    totals = [0.0] * len(day_starts)
    cur, t = initial_on, day_starts[0]
    for ts, on in events + [(now, initial_on)]:
        if cur:
            for i in range(len(day_starts)):
                totals[i] += max(0.0, min(ts, bounds[i + 1]) - max(t, bounds[i]))
        cur, t = on, ts
    return totals


@app.get("/api/stats")
def stats(days: int = 7, _: None = Depends(require_session)):
    days = max(1, min(days, 31))
    midnight = datetime.now(zone()).replace(hour=0, minute=0, second=0, microsecond=0)
    starts = [(midnight - timedelta(days=i)).timestamp() for i in range(days - 1, -1, -1)]
    now, result = time.time(), []
    for d in state.devices():
        before = one("SELECT state FROM events WHERE relay=? AND ts<? ORDER BY ts DESC LIMIT 1", (d["id"], starts[0]))
        events = [(e["ts"], bool(e["state"])) for e in
                  rows("SELECT ts,state FROM events WHERE relay=? AND ts>=? ORDER BY ts", (d["id"], starts[0]))]
        initial = bool(before["state"]) if before else False   # unknown before first record: count as off
        seconds = on_seconds_by_day(initial, events, starts, now)
        result.append({"id": d["id"], "name": d["name"], "switches": len(events),
                       "on_minutes": [round(x / 60) for x in seconds]})
    return {"day_starts": starts, "devices": result}


@app.get("/api/hb/status/{rid}")
def hb_status(rid: int, _: None = Depends(require_local)):
    device = next((d for d in state.devices() if d["id"] == rid), None)
    if device is None:
        raise HTTPException(404)
    if not device["online"]:
        raise HTTPException(503, "Device state unavailable")
    return int(device["on"])


@app.get("/api/bridge/states")
def bridge_states(_: None = Depends(require_local)):
    online = {str(d["id"]): d["on"] for d in state.devices() if d["online"]}
    if not online:
        raise HTTPException(503, "Device state unavailable")
    return online


@app.get("/api/hb/set/{rid}/{requested}")
async def hb_set(rid: int, requested: int, _: None = Depends(require_local)):
    if requested not in (0, 1):
        raise HTTPException(422)
    receipt = await state.set_relay(rid, bool(requested), "bridge")
    if receipt["outcome"] != "reported":
        raise HTTPException(503, receipt["detail"])
    return requested


def schedule_next(s: dict, now: datetime) -> float | None:
    """Next time an enabled schedule will fire, as a timestamp."""
    if s["type"] == "once":
        return s["run_at"] if s["run_at"] and s["run_at"] > now.timestamp() else None
    if s["type"] != "daily" or not s["time"]:
        return None
    hour, minute = map(int, s["time"].split(":"))
    days = json.loads(s["days"] or "[]")
    local = now.astimezone(zone())
    for ahead in range(8):
        date = local.date() + timedelta(days=ahead)
        candidate = datetime(date.year, date.month, date.day, hour, minute, tzinfo=zone())
        if candidate > local and (not days or date.weekday() in days):
            return candidate.timestamp()
    return None


# ---------- touchscreen settings and weather ----------

SCREEN_WIDGETS = {"on_now", "next_schedule", "usage_today", "controllers"}
SCREEN_DEFAULTS = {"weather": True, "location": None, "units": "c",
                   "widgets": ["on_now", "next_schedule", "usage_today"],
                   "takeover": True, "takeover_seconds": 5, "sleep_minutes": 1}
WEATHER_EVERY = 15 * 60


def screen_config() -> dict:
    return {**SCREEN_DEFAULTS, **setting("screen", {})}


class ScreenLocation(BaseModel):
    name: str = Field(min_length=1, max_length=80)
    lat: float = Field(ge=-90, le=90)
    lon: float = Field(ge=-180, le=180)


class ScreenInput(BaseModel):
    weather: bool = True
    location: ScreenLocation | None = None
    units: str = "c"
    widgets: list[str] = Field(default_factory=list, max_length=3)
    takeover: bool = True
    takeover_seconds: int = Field(default=5, ge=2, le=15)
    sleep_minutes: int = Field(default=1, ge=0, le=120)


async def refresh_weather() -> None:
    """Fetch current weather from Open-Meteo (free, no key). Keeps the last good reading on failure."""
    cfg = screen_config()
    loc = cfg["location"]
    if not (cfg["weather"] and loc):
        state.weather = None
        return
    try:
        r = await state.client.get("https://api.open-meteo.com/v1/forecast", timeout=15, params={
            "latitude": loc["lat"], "longitude": loc["lon"], "timezone": "auto", "forecast_days": 1,
            "current": "temperature_2m,apparent_temperature,relative_humidity_2m,weather_code,is_day",
            "daily": "temperature_2m_max,temperature_2m_min",
            "temperature_unit": "fahrenheit" if cfg["units"] == "f" else "celsius"})
        r.raise_for_status()
        d = r.json()
        cur, day = d["current"], d["daily"]
        state.weather = {"location": loc["name"], "temp": cur["temperature_2m"], "feels": cur["apparent_temperature"],
                         "humidity": cur["relative_humidity_2m"], "code": cur["weather_code"],
                         "is_day": bool(cur["is_day"]), "high": day["temperature_2m_max"][0],
                         "low": day["temperature_2m_min"][0], "units": cfg["units"], "updated": time.time()}
    except (httpx.HTTPError, KeyError, IndexError, TypeError, ValueError) as exc:
        print("weather update failed:", type(exc).__name__, flush=True)


async def weather_loop() -> None:
    while not state.stop.is_set():
        await refresh_weather()
        state.weather_wake.clear()
        try:   # wake early when the location or units change
            await asyncio.wait_for(asyncio.shield(state.weather_wake.wait()), WEATHER_EVERY)
        except asyncio.TimeoutError:
            pass


@app.get("/api/settings/screen")
def get_screen_settings(_: None = Depends(require_session)):
    return {"config": screen_config(), "weather": state.weather,
            "devices": [{"id": d["id"], "name": d["name"]} for d in state.devices()]}


@app.put("/api/settings/screen")
def update_screen_settings(body: ScreenInput, _: None = Depends(require_session)):
    if body.units not in ("c", "f"):
        raise HTTPException(422, "Units must be c or f")
    ids = {d["id"] for d in state.devices()}
    for w in body.widgets:
        if w not in SCREEN_WIDGETS and not (w.startswith("quick:") and w[6:].isdigit() and int(w[6:]) in ids):
            raise HTTPException(422, f"Unknown widget {w}")
    cfg = body.model_dump()
    old = screen_config()
    set_setting("screen", cfg)
    if (old["location"], old["units"], old["weather"]) != (cfg["location"], cfg["units"], cfg["weather"]):
        state.weather_wake.set()
    return {"config": screen_config()}


@app.get("/api/settings/screen/places")
async def search_places(q: str, _: None = Depends(require_session)):
    if not 2 <= len(q.strip()) <= 80:
        raise HTTPException(422, "Type at least two letters")
    try:
        r = await state.client.get("https://geocoding-api.open-meteo.com/v1/search", timeout=10,
                                   params={"name": q.strip(), "count": 6, "language": "en", "format": "json"})
        r.raise_for_status()
        return [{"name": p["name"], "region": ", ".join(x for x in (p.get("admin1"), p.get("country")) if x),
                 "lat": p["latitude"], "lon": p["longitude"]} for p in r.json().get("results", [])]
    except (httpx.HTTPError, KeyError, ValueError):
        raise HTTPException(502, "Place search is unavailable right now")


# The touchscreen on the Pi: everything it shows in one local-only request.
@app.get("/api/screen/state")
def screen_state(_: None = Depends(require_local)):
    now = datetime.now(timezone.utc)
    names = {d["id"]: d["name"] for d in state.devices()}
    upcoming = sorted(((t, s) for s in rows("SELECT * FROM schedules WHERE enabled=1")
                       if (t := schedule_next(s, now))), key=lambda x: x[0])
    nxt = None
    if upcoming:
        t, s = upcoming[0]
        nxt = {"at": t, "label": s["label"] or f"{names.get(s['relay'], 'Device')} {s['action']}",
               "action": s["action"], "device": names.get(s["relay"])}
    changed = {r["relay"]: r["ts"] for r in rows("SELECT relay, MAX(ts) AS ts FROM events GROUP BY relay")}
    return {"time": now.timestamp(), "utc_offset": int(now.astimezone(zone()).utcoffset().total_seconds()),
            "broker": state.mqtt is not None, "online": state.online, "controllers": len(state.nodes),
            "devices": [{"id": d["id"], "name": d["name"], "room": d["room"], "icon": d["icon"],
                         "online": d["online"], "on": d["on"], "changed_at": changed.get(d["id"])}
                        for d in state.devices()],
            "next_schedule": nxt, "config": screen_config(), "weather": state.weather,
            "usage_today": {d["id"]: d["on_minutes"][-1] for d in stats(1, None)["devices"]}}


@app.get("/api/screen/set/{rid}/{requested}")
async def screen_set(rid: int, requested: int, _: None = Depends(require_local)):
    if requested not in (0, 1):
        raise HTTPException(422)
    return await state.set_relay(rid, bool(requested), "screen")


def validated_schedule(body: ScheduleInput) -> tuple[str | None, str, float | None]:
    if body.action not in {"on", "off"} or body.type not in {"daily", "once"}:
        raise HTTPException(422, "Invalid schedule action or type")
    if not one("SELECT 1 FROM devices WHERE id=?", (body.relay,)):
        raise HTTPException(422, "Unknown device")
    if body.type == "once":
        if body.in_minutes is None:
            raise HTTPException(422, "Timer duration is required")
        return None, "[]", time.time() + body.in_minutes * 60
    if not body.time or not re.fullmatch(r"(?:[01]\d|2[0-3]):[0-5]\d", body.time):
        raise HTTPException(422, "Time must be HH:MM")
    if not body.days or any(not isinstance(d, int) or d < 0 or d > 6 for d in body.days):
        raise HTTPException(422, "Select at least one weekday")
    return body.time, json.dumps(sorted(set(body.days))), None


@app.get("/api/schedules")
def get_schedules(_: None = Depends(require_session)):
    return rows("SELECT * FROM schedules ORDER BY enabled DESC,type,time,id")


@app.post("/api/schedules")
def create_schedule(body: ScheduleInput, _: None = Depends(require_session)):
    clock, days, run_at = validated_schedule(body)
    sid = execute("INSERT INTO schedules(relay,action,time,days,type,enabled,run_at,last_run,label) VALUES(?,?,?,?,?,?,?,?,?)",
        (body.relay, body.action, clock, days, body.type, int(body.enabled), run_at, time.time() if body.type == "daily" else None, clean_device_name(body.label)))
    return one("SELECT * FROM schedules WHERE id=?", (sid,))


@app.put("/api/schedules/{sid}")
def update_schedule(sid: int, body: ScheduleInput, _: None = Depends(require_session)):
    old = one("SELECT * FROM schedules WHERE id=?", (sid,))
    if not old:
        raise HTTPException(404)
    clock, days, run_at = validated_schedule(body)
    execute("UPDATE schedules SET relay=?,action=?,time=?,days=?,type=?,enabled=?,run_at=?,last_run=?,label=? WHERE id=?",
        (body.relay, body.action, clock, days, body.type, int(body.enabled), run_at,
         time.time() if body.type == "daily" else None, clean_device_name(body.label), sid))
    return one("SELECT * FROM schedules WHERE id=?", (sid,))


@app.patch("/api/schedules/{sid}")
def pause_schedule(sid: int, body: dict, _: None = Depends(require_session)):
    if not one("SELECT 1 FROM schedules WHERE id=?", (sid,)):
        raise HTTPException(404)
    if type(body.get("enabled")) is not bool:
        raise HTTPException(422, "enabled must be true or false")
    execute("UPDATE schedules SET enabled=?,last_run=CASE WHEN ? THEN ? ELSE last_run END WHERE id=?",
        (int(body["enabled"]), int(body["enabled"]), time.time(), sid))
    return one("SELECT * FROM schedules WHERE id=?", (sid,))


@app.delete("/api/schedules/{sid}")
def delete_schedule(sid: int, _: None = Depends(require_session)):
    if not one("SELECT 1 FROM schedules WHERE id=?", (sid,)):
        raise HTTPException(404)
    execute("DELETE FROM schedules WHERE id=?", (sid,))
    return {"ok": True}


@app.get("/api/settings")
def get_settings(_: None = Depends(require_session)):
    provider = one("SELECT model,enabled FROM providers WHERE id='gemini'")
    brain, meta = brain_row()
    return {"timezone": setting("home_timezone"),
        "brain": {"configured": bool(brain), **meta, "model": brain["model"] if brain else "",
                  "enabled": bool(brain["enabled"]) if brain else False, "presets": llm.PRESETS},
        "provider": {"configured": bool(provider), "model": provider["model"] if provider else None,
                     "enabled": bool(provider["enabled"]) if provider else False},
        "voice": {"supported": bool(provider and provider["enabled"]), "requires_https": True}}


def brain_row() -> tuple[dict | None, dict]:
    item = one("SELECT model,encrypted_key,enabled FROM providers WHERE id='brain'")
    meta = setting("brain_provider", {"provider": "openrouter", "base_url": llm.PRESETS["openrouter"]["base_url"]})
    return item, meta


def brain_config() -> dict:
    item, meta = brain_row()
    if not item or not item["enabled"]:
        raise HTTPException(409, "Connect and enable an AI provider in Settings")
    return {**meta, "model": item["model"], "key": vault().decrypt(item["encrypted_key"].encode()).decode()}


def brain_candidate(body: BrainInput) -> dict:
    """Merge a settings form with what is saved; a blank key keeps the saved one for the same provider."""
    if body.provider not in llm.PRESETS:
        raise HTTPException(422, "Unknown provider")
    base_url = (body.base_url or llm.PRESETS[body.provider]["base_url"]).strip()
    if not re.fullmatch(r"https?://[^\s]+", base_url):
        raise HTTPException(422, "Base URL must start with http:// or https://")
    item, meta = brain_row()
    key = (body.api_key or "").strip()
    if not key and item and meta.get("provider") == body.provider:
        key = vault().decrypt(item["encrypted_key"].encode()).decode()
    if not key and llm.PRESETS[body.provider]["key"]:
        raise HTTPException(422, "This provider needs an API key")
    if len(key) > 512:
        raise HTTPException(422, "API key is too long")
    return {"provider": body.provider, "base_url": base_url, "model": body.model.strip(), "key": key}


@app.post("/api/settings/brain/models")
async def brain_models(body: BrainInput, _: None = Depends(require_session)):
    try:
        return {"models": await llm.list_models(state.client, brain_candidate(body))}
    except llm.ProviderError as exc:
        raise HTTPException(422, str(exc))


@app.put("/api/settings/brain")
async def update_brain(body: BrainInput, _: None = Depends(require_session)):
    cfg = brain_candidate(body)
    if not re.fullmatch(r"[\w.:/@+-]{1,128}", cfg["model"]):
        raise HTTPException(422, "Choose a model")

    async def no_tool(name: str, args: dict) -> dict:
        return {"error": "This is a connection test; no device was touched."}

    if body.enabled:   # one tiny real request proves key, model and tool-calling support together
        try:
            await llm.chat(state.client, cfg, "Reply with the single word OK.", [], "Connection test.",
                           [{"type": "function", "function": {"name": "ping", "description": "Unused test tool.",
                                                              "parameters": {"type": "object", "properties": {}}}}],
                           no_tool, max_rounds=2)
        except llm.ProviderError as exc:
            raise HTTPException(422, f"{exc}. The saved settings were kept.")
    execute("INSERT INTO providers(id,model,encrypted_key,enabled) VALUES('brain',?,?,?) "
            "ON CONFLICT(id) DO UPDATE SET model=excluded.model,encrypted_key=excluded.encrypted_key,enabled=excluded.enabled",
            (cfg["model"], vault().encrypt(cfg["key"].encode()).decode(), int(body.enabled)))
    set_setting("brain_provider", {"provider": cfg["provider"], "base_url": cfg["base_url"]})
    execute("DELETE FROM model_turns")
    return {"configured": True, "provider": cfg["provider"], "model": cfg["model"], "enabled": body.enabled}


@app.delete("/api/settings/brain")
def delete_brain(_: None = Depends(require_session)):
    execute("DELETE FROM providers WHERE id='brain'")
    execute("DELETE FROM model_turns")
    return {"configured": False}


@app.put("/api/settings/timezone")
def update_timezone(body: dict, _: None = Depends(require_session)):
    value = str(body.get("timezone", ""))
    try:
        ZoneInfo(value)
    except (ZoneInfoNotFoundError, ValueError):
        raise HTTPException(422, "Unknown timezone")
    set_setting("home_timezone", value)
    return {"timezone": value}


@app.put("/api/settings/password")
def update_password(body: dict, response: Response, bb_session: str | None = Cookie(None), _: None = Depends(require_session)):
    if not verify_password(str(body.get("current", "")), setting("password_hash", "")):
        raise HTTPException(403, "Current password incorrect")
    new_password = str(body.get("new", ""))
    if len(new_password) < 12:
        raise HTTPException(422, "Use at least 12 characters")
    set_setting("password_hash", hash_password(new_password))
    execute("DELETE FROM sessions")
    response.delete_cookie("bb_session", path="/")
    return {"ok": True, "signed_out": True}


@app.put("/api/settings/provider")
async def update_provider(body: ProviderInput, _: None = Depends(require_session)):
    if not re.fullmatch(r"gemini-[a-zA-Z0-9.\-]{2,60}", body.model):
        raise HTTPException(422, "Invalid Gemini model ID")
    old = one("SELECT encrypted_key FROM providers WHERE id='gemini'")
    if not old and not body.api_key:
        raise HTTPException(422, "API key required")
    if body.api_key and (len(body.api_key) < 20 or len(body.api_key) > 512):
        raise HTTPException(422, "Invalid key length")
    key = body.api_key or vault().decrypt(old["encrypted_key"].encode()).decode()
    try:
        check = await state.client.get(f"https://generativelanguage.googleapis.com/v1beta/models/{body.model}",
            headers={"x-goog-api-key": key}, timeout=8)
        check.raise_for_status()
    except httpx.HTTPError:
        raise HTTPException(422, "The key or model could not be validated; the existing voice connection was kept")
    value = vault().encrypt(key.encode()).decode()
    execute("INSERT INTO providers(id,model,encrypted_key,enabled) VALUES('gemini',?,?,?) "
            "ON CONFLICT(id) DO UPDATE SET model=excluded.model,encrypted_key=excluded.encrypted_key,enabled=excluded.enabled",
            (body.model, value, int(body.enabled)))
    return {"configured": True, "model": body.model, "enabled": body.enabled}


@app.delete("/api/settings/provider")
def delete_provider(_: None = Depends(require_session)):
    execute("DELETE FROM providers WHERE id='gemini'")
    return {"configured": False}


def gemini_config() -> tuple[str, str]:
    item = one("SELECT model,encrypted_key,enabled FROM providers WHERE id='gemini'")
    if not item or not item["enabled"]:
        raise HTTPException(409, "Configure and enable Gemini in Settings")
    return item["model"], vault().decrypt(item["encrypted_key"].encode()).decode()


@app.post("/api/voice/token")
async def voice_token(_: None = Depends(require_session)):
    _, key = gemini_config()
    # The client is issued a single-use, short-lived token for Gemini Live.
    # It never receives the long-lived provider key.
    try:
        response = await state.client.post(
            "https://generativelanguage.googleapis.com/v1beta/auth_tokens",
            headers={"x-goog-api-key": key}, json={"uses": 1,
            "fieldMask": "model,generationConfig.responseModalities",
            "bidiGenerateContentSetup": {"model": "models/gemini-3.8-live",
                "generationConfig": {"responseModalities": ["AUDIO"]}}}, timeout=8)
        response.raise_for_status()
        data = response.json()
        return {"token": data["name"], "model": "gemini-3.8-live"}
    except (httpx.HTTPError, KeyError, ValueError):
        raise HTTPException(502, "Could not start voice session")


@app.get("/api/tools")
def get_tools(_: None = Depends(require_session)):
    return [{**t, "config": json.loads(t["config"]), "enabled": bool(t["enabled"])}
            for t in rows("SELECT * FROM tools ORDER BY created_at DESC")]


@app.post("/api/tools")
def create_tool(body: ToolInput, _: None = Depends(require_session)):
    if body.kind != "sleep_estimate" or body.icon not in ICON_IDS:
        raise HTTPException(422, "Only the reviewed sleep-estimate template is available")
    if not one("SELECT 1 FROM devices WHERE id=?", (body.relay,)):
        raise HTTPException(422, "Unknown device")
    identifier = uuid.uuid4().hex
    execute("INSERT INTO tools VALUES(?,?,?,?,?,?,?)", (identifier, body.kind,
        clean_device_name(body.name), body.icon,
        json.dumps({"relay": body.relay, "hold_minutes": body.hold_minutes}),
        int(body.enabled), time.time()))
    return one("SELECT * FROM tools WHERE id=?", (identifier,))


@app.patch("/api/tools/{tool_id}")
def update_tool(tool_id: str, body: dict, _: None = Depends(require_session)):
    old = one("SELECT * FROM tools WHERE id=?", (tool_id,))
    if not old:
        raise HTTPException(404)
    if "enabled" in body and type(body["enabled"]) is not bool:
        raise HTTPException(422)
    config = json.loads(old["config"])
    if "hold_minutes" in body:
        value = body["hold_minutes"]
        if type(value) is not int or not 1 <= value <= 120:
            raise HTTPException(422)
        config["hold_minutes"] = value
    name = clean_device_name(body.get("name", old["name"]))
    icon = body.get("icon", old["icon"])
    if icon not in ICON_IDS:
        raise HTTPException(422)
    execute("UPDATE tools SET name=?,icon=?,config=?,enabled=? WHERE id=?",
        (name, icon, json.dumps(config), int(body.get("enabled", bool(old["enabled"]))), tool_id))
    return one("SELECT * FROM tools WHERE id=?", (tool_id,))


@app.delete("/api/tools/{tool_id}")
def delete_tool(tool_id: str, _: None = Depends(require_session)):
    if not one("SELECT 1 FROM tools WHERE id=?", (tool_id,)):
        raise HTTPException(404)
    execute("DELETE FROM tools WHERE id=?", (tool_id,))
    return {"ok": True}


@app.get("/api/tools/{tool_id}/records")
def tool_records(tool_id: str, _: None = Depends(require_session)):
    if not one("SELECT 1 FROM tools WHERE id=?", (tool_id,)):
        raise HTTPException(404)
    return [{**record, "data": json.loads(record["data"])} for record in
            rows("SELECT * FROM tool_records WHERE tool_id=? ORDER BY ts DESC LIMIT 100", (tool_id,))]


@app.patch("/api/tools/{tool_id}/records/{record_id}")
def correct_tool_record(tool_id: str, record_id: int, body: dict, _: None = Depends(require_session)):
    record = one("SELECT * FROM tool_records WHERE tool_id=? AND id=?", (tool_id, record_id))
    if not record:
        raise HTTPException(404)
    data = json.loads(record["data"])
    for field in ("estimated_bedtime", "estimated_wake"):
        if field in body:
            value = body[field]
            if value is not None and (type(value) not in (int, float) or not 0 < value <= time.time() + 86400):
                raise HTTPException(422)
            data[field] = value
    data["corrected_by_owner"] = True
    execute("UPDATE tool_records SET data=? WHERE id=?", (json.dumps(data), record_id))
    return data


@app.get("/api/chat")
def chat_history(_: None = Depends(require_session)):
    return list(reversed(rows("SELECT * FROM chat ORDER BY id DESC LIMIT 60")))


@app.post("/api/chat")
async def chat(body: ChatInput, _: None = Depends(require_session)):
    from agent import respond
    text = body.text.strip()
    if not text:
        raise HTTPException(422, "Message is empty")
    execute("INSERT INTO chat(ts,role,text) VALUES(?,?,?)", (time.time(), "user", text))
    result = await respond(text)
    execute("INSERT INTO chat(ts,role,text) VALUES(?,?,?)", (time.time(), "assistant", result["text"]))
    return result


@app.post("/api/proposals/{proposal_id}/confirm")
async def confirm_proposal(proposal_id: str, _: None = Depends(require_session)):
    if not re.fullmatch(r"[0-9a-f]{32}", proposal_id):
        raise HTTPException(404)
    with connect() as conn:
        conn.execute("BEGIN IMMEDIATE")
        item = conn.execute("SELECT * FROM proposals WHERE id=?", (proposal_id,)).fetchone()
        if not item or item["expires"] < time.time():
            raise HTTPException(404, "Proposal expired or already used")
        conn.execute("DELETE FROM proposals WHERE id=?", (proposal_id,))
        proposal = dict(item)
    args = json.loads(proposal["arguments"])
    if proposal["operation"] == "set":
        receipt = await state.set_relay(args["relay"], args["on"], "agent-confirmed")
        return {"text": receipt["detail"], "receipt": receipt}
    if proposal["operation"] == "timer":
        sid = execute("INSERT INTO schedules(relay,action,time,days,type,enabled,run_at,last_run,label) VALUES(?,?,?,?,?,?,?,?,?)",
            (args["relay"], "on" if args["on"] else "off", None, "[]", "once", 1,
             time.time() + args["minutes"] * 60, None, args["label"]))
        return {"text": f"Timer {sid} saved.", "receipt": None}
    raise HTTPException(422, "Unsupported proposal")
