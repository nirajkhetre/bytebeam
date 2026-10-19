"""Compatibility listener for the existing Google Home Firestore project.

The deployed cloud function still uses `devices/{id}.on` as both desired and
reported state. This process avoids initial stale replay and confirms the local
HTTP result, but the cloud function itself must be upgraded to command IDs and
truthful EXECUTE outcomes before public use.
"""
from __future__ import annotations

import os
import threading
import time
from pathlib import Path

import requests

CREDENTIAL_FILE = os.environ.get("GOOGLE_SERVICE_ACCOUNT_FILE",
    str(Path(__file__).resolve().parent / "data" / "google-service-account.json"))
LOCAL = os.environ.get("BYTEBEAM_LOCAL_URL", "http://127.0.0.1:8000")
POLL_SECONDS = 5
GOOGLE_IDS = {"1", "2", "3", "4"}
started_at = time.time()
lock = threading.RLock()
local_state: dict[str, bool] = {}
published_state: dict[str, bool] = {}
db = None
firestore = None


def get_local() -> dict[str, bool] | None:
    try:
        response = requests.get(LOCAL + "/api/bridge/states", timeout=3)
        response.raise_for_status()
        data = response.json()
        # Google's SYNC only declares devices 1-4; newer registry devices are ignored here.
        if not GOOGLE_IDS <= set(data) or any(type(data[k]) is not bool for k in GOOGLE_IDS):
            return None
        return {k: data[k] for k in GOOGLE_IDS}
    except (requests.RequestException, ValueError):
        return None


def publish_local() -> None:
    while True:
        observed = get_local()
        if observed is not None:
            with lock:
                for rid, on in observed.items():
                    if published_state.get(rid) == on:
                        continue
                    try:
                        db.collection("devices").document(rid).set(
                            {"on": on, "source": "bytebeam-agent",
                             "reportedAt": firestore.SERVER_TIMESTAMP}, merge=True)
                        local_state[rid] = on
                        published_state[rid] = on
                        print(f"Reported relay {rid} output to Google mirror", flush=True)
                    except Exception as exc:
                        print(f"Mirror write failed for relay {rid}: {type(exc).__name__}", flush=True)
        time.sleep(POLL_SECONDS)


def on_snapshot(_collection, changes, _read_time) -> None:
    for change in changes:
        if change.type.name != "MODIFIED":
            # ADDED is the initial cached snapshot, not a fresh user command.
            continue
        rid = change.document.id
        if rid not in GOOGLE_IDS:
            continue
        data = change.document.to_dict() or {}
        if data.get("source") == "bytebeam-agent" or type(data.get("on")) is not bool:
            continue
        stamp = data.get("updatedAt")
        if not stamp or stamp.timestamp() < started_at:
            continue
        desired = data["on"]
        with lock:
            if local_state.get(rid) == desired:
                continue
            try:
                response = requests.get(LOCAL + f"/api/hb/set/{rid}/{int(desired)}", timeout=8)
                response.raise_for_status()
                if response.json() != int(desired):
                    raise ValueError("Unexpected bridge response")
                local_state[rid] = desired
                print(f"Google command confirmed by relay {rid} output", flush=True)
            except (requests.RequestException, ValueError) as exc:
                published_state.pop(rid, None)
                print(f"Google command not confirmed for relay {rid}: {type(exc).__name__}", flush=True)


def main() -> None:
    global db, firestore
    import firebase_admin
    from firebase_admin import credentials, firestore as fs
    firestore = fs
    if not os.path.isfile(CREDENTIAL_FILE):
        raise RuntimeError("Google service account file unavailable")
    firebase_admin.initialize_app(credentials.Certificate(CREDENTIAL_FILE))
    db = firestore.client()
    initial = get_local()
    if initial:
        with lock:
            local_state.update(initial)
    watch = db.collection("devices").on_snapshot(on_snapshot)
    threading.Thread(target=publish_local, daemon=True).start()
    print("Google compatibility listener started", flush=True)
    try:
        while True:
            time.sleep(60)
    finally:
        watch.unsubscribe()


if __name__ == "__main__":
    main()
