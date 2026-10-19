# Development

## Layout

| Path | What |
|---|---|
| `server/gateway.py` | FastAPI app: auth, device registry, MQTT client, schedules, stats, settings |
| `server/agent.py` | Assistant: local exact commands, tool definitions, confirmations |
| `server/llm.py` | AI providers: OpenAI-compatible adapter (httpx) and Anthropic (official SDK) |
| `server/web/` | Dashboard (plain HTML/CSS/JS, no build step). `live-voice.js` is a prebuilt bundle. |
| `server/tests/test_gateway.py` | End-to-end test: real gateway, MQTT broker, simulated controllers, mocked AI |
| `firmware/bytebeam_controller/` | ESP32 firmware (Arduino) |
| `scripts/`, `deploy/` | Installer, admin helper and the templates they render |

## Run the gateway on your computer

Needs Python 3.11+ and an MQTT broker without a password on `127.0.0.1:1883`
(for example `mosquitto -p 1883`, or `docker run -p 1883:1883 eclipse-mosquitto:2 mosquitto -c /mosquitto-no-auth.conf`).

```bash
cd server
python -m venv .venv && . .venv/bin/activate        # Windows: .venv\Scripts\activate
pip install -r requirements.txt pytest
export DB_PATH=./data/dev.db BYTEBEAM_VAULT_KEY_FILE=./data/vault.key DASH_PASSWORD=dev-password-123
uvicorn gateway:app --reload --port 8000
```

Open http://127.0.0.1:8000 and sign in with `dev-password-123`. To see devices without hardware,
publish like a controller would:

```bash
mosquitto_pub -r -t bytebeam/desk/status -m online
mosquitto_pub -r -t bytebeam/desk/info -m '{"channels": 2, "fw": "dev"}'
mosquitto_pub -r -t bytebeam/desk/1/state -m 0
mosquitto_pub -r -t bytebeam/desk/2/state -m 1
```

(Switching from the dashboard will report *uncertain* until something answers on
`bytebeam/desk/<ch>/set`. The test suite has a complete simulated controller in `fake_node`.)

On Windows, aiomqtt needs the selector event loop; run the server with
`python -c "import asyncio,uvicorn; asyncio.set_event_loop_policy(asyncio.WindowsSelectorEventLoopPolicy()); asyncio.run(uvicorn.Server(uvicorn.Config('gateway:app', port=8000)).serve())"`.

## Tests

```bash
cd server
python tests/test_gateway.py        # or: python -m pytest tests -q
```

The test migrates an old-format database, registers two simulated controllers, checks confirmed,
uncertain and offline commands, the bridge routes, stats, device editing, local chat, the tool
loop with OpenAI-style and Anthropic providers (mocked), and provider switching. Use Mosquitto
for it; the pure-Python `amqtt` broker crashes when many clients subscribe at once.

## Firmware builds

```bash
arduino-cli compile --fqbn esp32:esp32:esp32doit-devkit-v1 firmware/bytebeam_controller
```

The build needs a `config.h`; copy `config.example.h` for a compile check.

## Design rules

- Nothing in the relay path depends on the internet or an AI model.
- A command is "reported" only when the controller's own state message matches it.
- Model output only selects reviewed tools; it never becomes code or raw MQTT.
- Secrets live in `server/data/` (git-ignored) or encrypted in SQLite, never in the repo.

## The voice bundle

`server/web/live-voice.js` is a prebuilt ES module containing ByteBeam's Gemini Live client and
Google's `@google/genai` SDK (Apache-2.0). Its source project is not in this repository yet;
restoring it is a welcome contribution.
