"""Tool-calling conversation planner. Model output only ever selects reviewed tools."""
from __future__ import annotations

import json
import re
import time
import uuid

from fastapi import HTTPException

import gateway as core
import llm

SYSTEM = """You are ByteBeam, a home assistant running on the user's own controller.
Use the tools to read or change devices. Never claim an action happened unless a tool
result says so; report the tool's outcome honestly. Outputs are relay reports, not
measured appliance power. Devices that are not trusted need the user to tap Confirm:
when a tool result says confirmation is pending, say so. You cannot invent sensors,
presence, users or new code. Keep replies short and plain."""

MAX_ROUNDS = 4

TOOLS = [
    {"type": "function", "function": {
        "name": "get_status", "description": "Reported output of every device right now.",
        "parameters": {"type": "object", "properties": {}}}},
    {"type": "function", "function": {
        "name": "set_device", "description": "Switch one device on or off.",
        "parameters": {"type": "object", "properties": {
            "device": {"type": "string", "description": "Exact device name or numeric id"},
            "on": {"type": "boolean"}}, "required": ["device", "on"]}}},
    {"type": "function", "function": {
        "name": "set_timer", "description": "Switch one device on or off after a delay.",
        "parameters": {"type": "object", "properties": {
            "device": {"type": "string", "description": "Exact device name or numeric id"},
            "on": {"type": "boolean"},
            "minutes": {"type": "integer", "minimum": 1, "maximum": 1440}},
            "required": ["device", "on", "minutes"]}}},
    {"type": "function", "function": {
        "name": "draft_sleep_tool",
        "description": "Draft a disabled bedtime estimate that watches one device turning off at night.",
        "parameters": {"type": "object", "properties": {
            "device": {"type": "string", "description": "Exact device name or numeric id"}},
            "required": ["device"]}}},
]


def devices() -> list[dict]:
    return core.state.devices()


def resolve(target: str) -> dict:
    needle = str(target).strip().casefold()
    all_devices = devices()
    if not needle:
        raise HTTPException(422, "Which device do you mean?")
    if needle.isdigit():
        hits = [d for d in all_devices if d["id"] == int(needle)]
    else:
        hits = [d for d in all_devices if d["name"].casefold() == needle]
        if not hits:
            hits = [d for d in all_devices if needle in d["name"].casefold()]
    if len(hits) != 1:
        raise HTTPException(422, "Device name is ambiguous or unknown")
    return hits[0]


def local_intent(text: str) -> dict | None:
    low = text.strip().casefold()
    if re.fullmatch(r"(?:what is|what's|show|check) (?:the )?(?:device |relay )?status[?.!]?", low) or low in {"status", "what is on?", "what's on?"}:
        return {"name": "get_status", "args": {}}
    match = re.fullmatch(r"(?:turn|switch)\s+(on|off)\s+(.+?)[.!]?", low)
    if match:
        return {"name": "set_device", "args": {"on": match[1] == "on", "device": match[2]}}
    match = re.fullmatch(r"(?:turn|switch)\s+(.+?)\s+(on|off)[.!]?", low)
    if match:
        return {"name": "set_device", "args": {"on": match[2] == "on", "device": match[1]}}
    if re.search(r"(?:track|log|estimate) (?:my )?sleep", low):
        return {"name": "draft_sleep_tool", "args": {}}
    return None


def propose(operation: str, args: dict, summary: str, out: dict) -> dict:
    pid = uuid.uuid4().hex
    core.execute("INSERT INTO proposals VALUES(?,?,?,?)", (pid, time.time() + 120, operation, json.dumps(args)))
    out["confirmations"].append({"id": pid, "summary": summary})
    return {"status": "confirmation_pending", "summary": summary}


async def run_tool(name: str, args: dict, explicit: bool, out: dict) -> dict:
    """explicit: the user typed an exact command, so it counts as their confirmation."""
    try:
        if name == "get_status":
            return {"devices": [{"id": d["id"], "name": d["name"], "room": d["room"], "online": d["online"],
                                 "output_on": d["on"] if d["online"] else None, "trusted": d["trusted"]}
                                for d in devices()]}
        if name in ("set_device", "set_timer"):
            target = resolve(args.get("device", ""))
            if type(args.get("on")) is not bool:
                raise HTTPException(422, "Say on or off")
            on = args["on"]
            if name == "set_device":
                summary = f"Turn {target['name']} {'on' if on else 'off'}"
                if not (explicit or target["trusted"]):
                    return propose("set", {"relay": target["id"], "on": on}, summary, out)
                receipt = await core.state.set_relay(target["id"], on, "agent")
                out["receipts"].append(receipt)
                return {"device": target["name"], "outcome": receipt["outcome"], "detail": receipt["detail"]}
            minutes = args.get("minutes")
            if type(minutes) is not int or not 1 <= minutes <= 1440:
                raise HTTPException(422, "Timer must be 1 to 1440 minutes")
            summary = f"Turn {target['name']} {'on' if on else 'off'} in {minutes} minutes"
            timer = {"relay": target["id"], "on": on, "minutes": minutes, "label": summary[:64]}
            if not target["trusted"]:
                return propose("timer", timer, summary, out)
            sid = save_timer(timer)
            return {"status": "timer_saved", "timer_id": sid, "summary": summary}
        if name == "draft_sleep_tool":
            if not args.get("device"):
                return {"error": "Which device marks bedtime, for example the computer room light?"}
            target = resolve(args["device"])
            if core.one("SELECT id FROM tools WHERE kind='sleep_estimate' AND json_extract(config,'$.relay')=?", (target["id"],)):
                return {"status": "exists", "detail": f"A sleep estimate for {target['name']} already exists in Tools."}
            core.execute("INSERT INTO tools VALUES(?,?,?,?,?,?,?)", (uuid.uuid4().hex, "sleep_estimate",
                f"{target['name']} bedtime estimate", "moon-star",
                json.dumps({"relay": target["id"], "hold_minutes": 10}), 0, time.time()))
            return {"status": "drafted", "detail": f"Disabled draft using {target['name']} off for 10 minutes; "
                                                   "the user reviews and enables it in Tools. It is an estimate, not measured sleep."}
        return {"error": f"Unknown tool {name}"}
    except HTTPException as exc:
        return {"error": str(exc.detail)}


def save_timer(args: dict) -> int:
    return core.execute("INSERT INTO schedules(relay,action,time,days,type,enabled,run_at,last_run,label) VALUES(?,?,?,?,?,?,?,?,?)",
        (args["relay"], "on" if args["on"] else "off", None, "[]", "once", 1,
         time.time() + args["minutes"] * 60, None, args["label"]))


def local_reply(name: str, result: dict) -> str:
    if "error" in result:
        return result["error"]
    if name == "get_status":
        online = [d for d in result["devices"] if d["online"]]
        if not online:
            return "No controller is reachable, so I cannot confirm any device state."
        active = [d["name"] for d in online if d["output_on"]]
        missing = len(result["devices"]) - len(online)
        text = "Reported on: " + ", ".join(active) + "." if active else "Every reachable device reports off."
        return text + (f" {missing} device(s) are unreachable." if missing else "")
    if name == "set_device":
        return f"{result['device']}: {result['detail']}."
    return result.get("detail") or result.get("summary") or "Done."


async def model_reply(text: str, out: dict) -> str:
    cfg = core.brain_config()
    context = {"devices": [{"id": d["id"], "name": d["name"], "room": d["room"], "online": d["online"],
                            "output_on": d["on"] if d["online"] else None, "trusted": d["trusted"]} for d in devices()],
               "tools_in_dashboard": [t["name"] for t in core.rows("SELECT name FROM tools")]}
    history = []
    for turn in reversed(core.rows("SELECT user_text,assistant_message FROM model_turns ORDER BY id DESC LIMIT 4")):
        history += [{"role": "user", "content": turn["user_text"]},
                    {"role": "assistant", "content": json.loads(turn["assistant_message"]).get("content") or ""}]
    user_message = json.dumps(context, separators=(",", ":")) + "\nRequest: " + text

    async def tool(name: str, args: dict) -> dict:
        return await run_tool(name, args, False, out)

    try:
        reply = (await llm.chat(core.state.client, cfg, SYSTEM, history, user_message, TOOLS, tool, MAX_ROUNDS))[:1200]
    except llm.ProviderError as exc:
        return f"{exc}. Local controls and schedules still work."
    core.execute("INSERT INTO model_turns(ts,user_text,assistant_message) VALUES(?,?,?)",
                 (time.time(), user_message, json.dumps({"role": "assistant", "content": reply})))
    core.execute("DELETE FROM model_turns WHERE id NOT IN (SELECT id FROM model_turns ORDER BY id DESC LIMIT 4)")
    return reply


async def respond(text: str) -> dict:
    out = {"receipts": [], "confirmations": []}
    intent = local_intent(text)
    if intent is not None:
        result = await run_tool(intent["name"], intent["args"], True, out)
        answer = local_reply(intent["name"], result)
    else:
        try:
            answer = await model_reply(text, out)
        except HTTPException:
            answer = "I can control named devices and show their status. Connect an AI provider in Settings for broader conversation."
    return {"text": answer, "receipt": out["receipts"][-1] if out["receipts"] else None, **out}
