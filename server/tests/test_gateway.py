"""End-to-end check: gateway + MQTT broker + simulated controllers + mocked OpenRouter.

Needs an MQTT broker without auth on MQTT_HOST:MQTT_PORT (default 127.0.0.1:1883),
e.g. `amqtt` or `mosquitto -p 1883`. Run: python tests/test_gateway.py  (or pytest)
"""
import asyncio
import json
import os
import sqlite3
import sys
import tempfile
import time
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
TMP = Path(tempfile.mkdtemp())
os.environ.update(DB_PATH=str(TMP / "t.db"), DASH_PASSWORD="test-password-123",
                  BYTEBEAM_VAULT_KEY_FILE=str(TMP / "vault.key"))

import aiomqtt  # noqa: E402
import anthropic  # noqa: E402
import httpx  # noqa: E402
import httpx2  # noqa: E402  (the Anthropic SDK's HTTP client)
from cryptography.fernet import Fernet  # noqa: E402

import agent  # noqa: E402
import gateway as g  # noqa: E402
import llm  # noqa: E402

RUN = uuid.uuid4().hex[:6]
LEGACY, EXTRA = f"t-legacy-{RUN}", f"t-extra-{RUN}"
FAN, PUMP, LAMP = f"Fan {RUN}", f"Pump {RUN}", f"Lamp {RUN}"   # unique: parallel runs share a broker
g.LEGACY_NODE = LEGACY


def test_on_seconds_by_day():
    d0, d1, now = 0.0, 86400.0, 86400.0 + 3600
    # on 23:00 -> 01:00 splits across midnight; always-on; switched on at 00:30 until now
    assert g.on_seconds_by_day(False, [(82800, True), (90000, False)], [d0, d1], now) == [3600, 3600]
    assert g.on_seconds_by_day(True, [], [d0, d1], now) == [86400, 3600]
    assert g.on_seconds_by_day(False, [(86400 + 1800, True)], [d0, d1], now) == [0, 1800]


async def fake_node(name: str, channels: int, names: list[str], dead: set[int], ready: asyncio.Event):
    """Behaves like firmware v2: retained state, answers /set, ignores channels in `dead`."""
    out = {ch: False for ch in range(1, channels + 1)}
    async with aiomqtt.Client(g.MQTT_HOST, g.MQTT_PORT, identifier=name) as c:
        await c.subscribe(f"bytebeam/{name}/+/set")
        await c.publish(f"bytebeam/{name}/status", "online", retain=True)
        await c.publish(f"bytebeam/{name}/info", json.dumps({"fw": "2.0.0", "ip": "10.0.0.9", "channels": channels,
                                                              "names": names}), retain=True)
        for ch, on in out.items():
            await c.publish(f"bytebeam/{name}/{ch}/state", "1" if on else "0", retain=True)
        ready.set()
        async for m in c.messages:
            ch = int(str(m.topic).split("/")[2])
            if ch not in dead:
                out[ch] = m.payload == b"1"
            await c.publish(f"bytebeam/{name}/{ch}/state", "1" if out[ch] else "0", retain=True)


async def publish(topic: str, payload: str | bytes, retain=True):
    async with aiomqtt.Client(g.MQTT_HOST, g.MQTT_PORT) as c:
        await c.publish(topic, payload, retain=retain)


async def until(predicate, seconds=5.0):
    for _ in range(int(seconds * 20)):
        if predicate():
            return
        await asyncio.sleep(0.05)
    raise AssertionError("condition not reached")


async def main():
    # Pre-registry database: four relays identified only by id, with a custom room.
    with sqlite3.connect(TMP / "t.db") as conn:
        conn.execute("CREATE TABLE devices(id INTEGER PRIMARY KEY, room TEXT NOT NULL DEFAULT 'Home', "
                     "icon TEXT NOT NULL DEFAULT 'power')")
        conn.executemany("INSERT INTO devices(id, room) VALUES(?, ?)", [(1, "Bedroom"), (2, "Home"), (3, "Home"), (4, "Home")])
        # ...and a pre-multi-provider OpenRouter brain, encrypted with the existing vault key.
        vault_key = Fernet.generate_key()
        (TMP / "vault.key").write_bytes(vault_key)
        conn.execute("CREATE TABLE providers(id TEXT PRIMARY KEY, model TEXT NOT NULL, encrypted_key TEXT NOT NULL, "
                     "enabled INTEGER NOT NULL DEFAULT 0)")
        conn.execute("INSERT INTO providers VALUES('openrouter','m/x',?,1)", (Fernet(vault_key).encrypt(b"sk-or-test").decode(),))

    ready = [asyncio.Event(), asyncio.Event()]
    nodes = [asyncio.create_task(fake_node(LEGACY, 4, [FAN, "Outside Light", "Hall Light", "Desk"], {3}, ready[0])),
             asyncio.create_task(fake_node(EXTRA, 2, [PUMP, LAMP], set(), ready[1]))]
    await asyncio.gather(*(r.wait() for r in ready))
    try:
        async with g.lifespan(g.app):
            transport = httpx.ASGITransport(app=g.app, client=("127.0.0.1", 5000))
            async with httpx.AsyncClient(transport=transport, base_url="http://t") as http:
                assert (await http.post("/auth/login", json={"password": "test-password-123"})).status_code == 200
                await until(lambda: len([d for d in g.state.devices() if d["online"] and d["node"] in (LEGACY, EXTRA)]) == 6)
                brain = (await http.get("/api/settings")).json()["brain"]
                assert (brain["provider"], brain["model"], brain["enabled"]) == ("openrouter", "m/x", True), brain
                assert {"openai", "anthropic", "gemini", "ollama", "custom"} <= set(brain["presets"])

                # migration kept ids 1-4 and the room; names came from the node; new node got ids 5-6
                relays = (await http.get("/api/state")).json()["relays"]
                devs = {d["id"]: d for d in relays}
                assert (devs[1]["name"], devs[1]["room"], devs[1]["node"], devs[1]["channel"]) == (FAN, "Bedroom", LEGACY, 1)
                pump, lamp = (next(d for d in relays if (d["node"], d["channel"]) == (EXTRA, c)) for c in (1, 2))
                assert (pump["name"], lamp["name"]) == (PUMP, LAMP) and min(pump["id"], lamp["id"]) > 4

                # confirmed command, already-in-state, dead channel, unknown device
                r = (await http.post("/api/relay/1", json={"on": True})).json()
                assert r["outcome"] == "reported", r
                assert (await http.post("/api/relay/1", json={"on": True})).json()["detail"] == "Already in requested state"
                r = (await http.post("/api/relay/3", json={"on": True})).json()
                assert r["outcome"] == "uncertain", r
                assert (await http.post("/api/relay/99", json={"on": True})).status_code == 404
                await until(lambda: g.one("SELECT 1 FROM events WHERE relay=1 AND state=1") is not None)
                assert g.one("SELECT state FROM events WHERE relay=2") == {"state": 0}   # first-sight anchor

                # bridges: loopback only, all online devices listed
                assert (await http.get("/api/bridge/states")).json()["1"] is True
                assert (await http.get("/api/hb/status/1")).json() == 1

                # touchscreen: one state request, switching with receipts, loopback only
                g.execute("INSERT INTO schedules(relay,action,time,days,type,enabled,label) VALUES(2,'off','23:59','[0,1,2,3,4,5,6]','daily',1,'Night')")
                screen = (await http.get("/api/screen/state")).json()
                assert screen["controllers"] >= 2 and screen["online"] is True
                names = {d["id"]: d for d in screen["devices"]}
                assert names[1]["name"] == FAN and names[1]["on"] is True and names[1]["changed_at"]
                assert screen["next_schedule"]["label"] == "Night" and screen["next_schedule"]["at"] > time.time()
                r = (await http.get("/api/screen/set/2/1")).json()
                assert r["outcome"] == "reported" and g.state.outputs[(LEGACY, 2)] is True
                assert g.one("SELECT source FROM actions ORDER BY ts DESC LIMIT 1")["source"] == "screen"
                outside = httpx.AsyncClient(transport=httpx.ASGITransport(app=g.app, client=("192.168.1.9", 5000)), base_url="http://t")
                assert (await outside.get("/api/screen/state")).status_code == 403
                assert (await outside.get("/api/screen/set/2/0")).status_code == 403
                g.execute("DELETE FROM schedules WHERE label='Night'")

                # touchscreen settings from the dashboard, with Open-Meteo simulated
                def openmeteo(request: httpx.Request):
                    if request.url.host == "geocoding-api.open-meteo.com":
                        return httpx.Response(200, json={"results": [{"name": "Pune", "admin1": "Maharashtra", "country": "India",
                                                                      "latitude": 18.52, "longitude": 73.86}]})
                    assert request.url.params["latitude"] == "18.52"
                    return httpx.Response(200, json={"current": {"temperature_2m": 24.4, "apparent_temperature": 25.7,
                                                                 "relative_humidity_2m": 64, "weather_code": 3, "is_day": 0},
                                                     "daily": {"temperature_2m_max": [33.1], "temperature_2m_min": [17.6]}})

                g.state.client = httpx.AsyncClient(transport=httpx.MockTransport(openmeteo))
                assert (await http.get("/api/settings/screen")).json()["config"]["widgets"] == ["on_now", "next_schedule", "usage_today"]
                place = (await http.get("/api/settings/screen/places?q=pune")).json()[0]
                assert place["region"] == "Maharashtra, India"
                layout = {"weather": True, "location": {"name": place["name"], "lat": place["lat"], "lon": place["lon"]},
                          "units": "c", "widgets": ["on_now", f"quick:{pump['id']}"], "takeover": True,
                          "takeover_seconds": 4, "sleep_minutes": 5}
                assert (await http.put("/api/settings/screen", json=layout)).status_code == 200
                assert (await http.put("/api/settings/screen", json={**layout, "widgets": ["rocket"]})).status_code == 422
                await until(lambda: g.state.weather is not None)
                screen = (await http.get("/api/screen/state")).json()
                assert screen["weather"]["temp"] == 24.4 and screen["weather"]["location"] == "Pune"
                assert screen["config"]["widgets"] == ["on_now", f"quick:{pump['id']}"] and screen["config"]["takeover_seconds"] == 4
                assert str(1) in screen["usage_today"]

                # stats and history
                stats = (await http.get("/api/stats?days=7")).json()
                assert len(stats["day_starts"]) == 7 and {1, 2, 3, 4, pump["id"], lamp["id"]} <= {d["id"] for d in stats["devices"]}
                assert any(l["source"] == "dashboard" for l in (await http.get("/api/logs")).json())

                # device edit persists name + trusted flag in the registry
                assert (await http.put(f"/api/devices/{lamp['id']}", json={"name": f"Desk Lamp {RUN}", "room": "Study", "icon": "lamp-desk",
                                                               "trusted": True})).status_code == 200
                assert g.one("SELECT name, trusted FROM devices WHERE id=?", (lamp["id"],)) == {"name": f"Desk Lamp {RUN}", "trusted": 1}

                # local exact command executes
                chat = (await http.post("/api/chat", json={"text": f"turn off fan {RUN}"})).json()
                assert chat["receipt"]["outcome"] == "reported", chat

                # model path: tool calls; untrusted Pump needs confirmation, trusted Desk Lamp runs
                replies = iter([
                    {"role": "assistant", "content": None, "tool_calls": [
                        {"id": "a", "type": "function", "function": {"name": "set_device", "arguments": '{"device":"%s","on":true}' % PUMP}},
                        {"id": "b", "type": "function", "function": {"name": "set_device", "arguments": '{"device":"desk lamp %s","on":true}' % RUN}}]},
                    {"role": "assistant", "content": "Desk Lamp is on; confirm the pump."},
                ])
                seen = []

                def openrouter(request: httpx.Request):
                    assert str(request.url) == "https://openrouter.ai/api/v1/chat/completions"
                    assert request.headers["authorization"] == "Bearer sk-or-test"
                    seen.append(json.loads(request.content))
                    return httpx.Response(200, json={"choices": [{"message": next(replies)}]})

                g.state.client = httpx.AsyncClient(transport=httpx.MockTransport(openrouter))
                chat = (await http.post("/api/chat", json={"text": "pump and desk lamp on please"})).json()
                assert chat["text"] == "Desk Lamp is on; confirm the pump.", chat
                assert [c["summary"] for c in chat["confirmations"]] == [f"Turn {PUMP} on"]
                assert chat["receipt"]["relay"] == lamp["id"] and chat["receipt"]["outcome"] == "reported"
                assert seen[0]["tools"] == agent.TOOLS and seen[1]["messages"][-1]["role"] == "tool"
                assert g.state.outputs[(EXTRA, 1)] is False          # pump untouched until confirmed
                confirmed = (await http.post(f"/api/proposals/{chat['confirmations'][0]['id']}/confirm")).json()
                assert confirmed["receipt"]["outcome"] == "reported" and g.state.outputs[(EXTRA, 1)] is True

                # switch provider to Ollama: model list + a saving test call, no key needed
                def ollama(request: httpx.Request):
                    assert "authorization" not in request.headers and str(request.url).startswith("http://pc:11434/v1/")
                    if request.url.path.endswith("/models"):
                        return httpx.Response(200, json={"data": [{"id": "qwen3:8b"}, {"id": "llama3.2"}]})
                    return httpx.Response(200, json={"choices": [{"message": {"role": "assistant", "content": "OK"}}]})

                g.state.client = httpx.AsyncClient(transport=httpx.MockTransport(ollama))
                form = {"provider": "ollama", "base_url": "http://pc:11434/v1", "model": "qwen3:8b", "enabled": True}
                assert (await http.post("/api/settings/brain/models", json=form)).json()["models"] == ["llama3.2", "qwen3:8b"]
                assert (await http.put("/api/settings/brain", json=form)).status_code == 200
                assert g.brain_config() == {"provider": "ollama", "base_url": "http://pc:11434/v1", "model": "qwen3:8b", "key": ""}
                assert (await http.put("/api/settings/brain", json={**form, "provider": "openai"})).status_code == 422  # key required

                # Anthropic via its SDK: tool_use -> tool_result loop, refusal fallbacks on current models
                claude_calls = []

                def claude(request: httpx2.Request):
                    body = json.loads(request.content)
                    claude_calls.append((request.headers.get("anthropic-beta", ""), body))
                    msg = {"id": "msg_1", "type": "message", "role": "assistant", "model": body["model"],
                           "stop_sequence": None, "usage": {"input_tokens": 1, "output_tokens": 1}}
                    if body["messages"][-1]["content"] == "Connection test.":
                        return httpx2.Response(200, json={**msg, "content": [{"type": "text", "text": "OK"}], "stop_reason": "end_turn"})
                    if isinstance(body["messages"][-1]["content"], str):   # plain question: ask for status first
                        return httpx2.Response(200, json={**msg, "stop_reason": "tool_use", "content": [
                            {"type": "tool_use", "id": "tu_1", "name": "get_status", "input": {}}]})
                    return httpx2.Response(200, json={**msg, "stop_reason": "end_turn",
                                                     "content": [{"type": "text", "text": "Fan is off."}]})

                llm._claude = lambda cfg: anthropic.AsyncAnthropic(
                    api_key=cfg["key"], max_retries=0, http_client=httpx2.AsyncClient(transport=httpx2.MockTransport(claude)))
                form = {"provider": "anthropic", "model": "claude-opus-5-5", "api_key": "sk-ant-test", "enabled": True}
                saved = await http.put("/api/settings/brain", json=form)
                assert saved.status_code == 200, (saved.json(), claude_calls)
                chat = (await http.post("/api/chat", json={"text": "is the fan running?"})).json()
                assert chat["text"] == "Fan is off.", chat
                beta, last = claude_calls[-1]
                assert "server-side-fallback-2026-07-01" in beta and last["fallbacks"] == "default"
                assert last["tools"][0]["name"] == "get_status" and "input_schema" in last["tools"][0]
                assert last["messages"][-1]["content"][0]["type"] == "tool_result"
                assert "temperature" not in last

                # controller goes offline: commands fail without being sent
                await publish(f"bytebeam/{EXTRA}/status", "offline")
                await until(lambda: not g.state.node_online(EXTRA))
                r = (await http.post(f"/api/relay/{pump['id']}", json={"on": False})).json()
                assert r["outcome"] == "failed", r
                assert not g.state.online and str(pump["id"]) not in (await http.get("/api/bridge/states")).json()
    finally:
        for n in nodes:
            n.cancel()
        await asyncio.gather(*nodes, return_exceptions=True)
        async with aiomqtt.Client(g.MQTT_HOST, g.MQTT_PORT) as c:   # clear retained test topics
            for node, chans in ((LEGACY, 4), (EXTRA, 2)):
                for leaf in ["status", "info"] + [f"{ch}/state" for ch in range(1, chans + 1)]:
                    await c.publish(f"bytebeam/{node}/{leaf}", b"", qos=1, retain=True)


def test_end_to_end():
    if sys.platform == "win32":
        asyncio.set_event_loop_policy(asyncio.WindowsSelectorEventLoopPolicy())  # aiomqtt needs add_reader
    asyncio.run(asyncio.wait_for(main(), 60))


if __name__ == "__main__":
    test_on_seconds_by_day()
    test_end_to_end()
    print("all checks passed")
