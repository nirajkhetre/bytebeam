# AGENTS.md — instructions for AI coding agents

You are helping someone set up, customise or develop **ByteBeam**: ESP32 relay controllers that
talk MQTT to a Raspberry Pi running a FastAPI gateway, a web dashboard and an optional AI
assistant. The human-facing guides in `docs/` are the source of truth; this file tells you how to
use them and what never to do.

## Safety rules (always)

- **Mains electricity.** Relays here usually switch 110–240 V AC. Never give mains wiring
  instructions beyond `docs/hardware.md#mains-side`, always repeat its warning, and tell the user
  to use an electrician if they are not qualified. Have them test the low-voltage side with nothing
  connected to mains first.
- **Ask before** you: run `scripts/install.sh` on a machine that already serves anything on ports
  80, 443 or 1883; flash or OTA-update an ESP32; switch a relay; reset the dashboard password;
  delete devices, schedules or `server/data/`.
- **Secrets.** Never commit, print into logs, or paste into issues: `firmware/bytebeam_controller/config.h`,
  anything in `server/data/`, MQTT/OTA/Wi-Fi/dashboard passwords or API keys. Prefer that the user
  types Wi-Fi and API keys themselves (into `config.h` or the dashboard) rather than into chat.
- **Never invent** pins, model IDs or hardware facts. Pins come from the table in
  `docs/hardware.md#choosing-pins`; AI models come from the dashboard's *Load models* button.
- Never expose the Pi's ports to the internet. Remote access: suggest a VPN (WireGuard, Tailscale).

## Before you start, ask

1. Where are you running? On the Pi itself, or on a computer that can `ssh` to the Pi?
2. Raspberry Pi model, and is Raspberry Pi OS (64-bit) already installed? Its hostname?
3. Does the Pi already run other web services (ports 80/443) or an MQTT broker (1883)?
4. ESP32 board (default: DOIT ESP32 DevKit V1, 30 pins) and how many relay channels.
5. Relay board type: opto-isolated with a JD-VCC jumper? Does it switch ON when the input is LOW?
6. Is the ESP32 plugged into the machine you run on (needed for the first USB flash)?
7. Which AI provider, if any (OpenAI, Anthropic, Gemini, OpenRouter, Groq, Mistral, DeepSeek,
   Ollama, other OpenAI-compatible)?

## Setup playbook

Work step by step, confirm each checkpoint before moving on, and show the user every command
that changes their system.

**1. Raspberry Pi** (`docs/setup-pi.md`)
```bash
ssh <user>@<hostname>.local                        # skip if you are on the Pi
cat /etc/os-release | head -3                      # Debian/Raspberry Pi OS 12+ or Ubuntu 22.04+
sudo ss -tlnp | grep -E ':(80|443|1883) ' || echo "ports free"
sudo apt-get update && sudo apt-get install -y git
git clone https://github.com/nirajkhetre/bytebeam.git && cd bytebeam
sudo ./scripts/install.sh
```
Checkpoint: the installer ends with "Done", the dashboard URL and a **one-time password**. Tell
the user to save that password now. `bytebeam status` shows `bytebeam`, `mosquitto`, `nginx`
active and `"gateway": true`.

**2. Controller login** — pick a name (lowercase, digits, dashes):
```bash
sudo bytebeam add-controller <name>
```
It prints `NODE_NAME`, `MQTT_HOST`, `MQTT_PASSWORD` for `config.h`. If `<hostname>.local` doesn't
resolve on the user's network, use the Pi's IP address as `MQTT_HOST`.

**3. Wiring** (`docs/hardware.md`) — low-voltage side only, USB unplugged. Use the
`RELAY_PINS` row for the user's channel count, wire pin *n* to `IN n`, GND to GND, and the
JD-VCC arrangement from the wiring diagram. More than 4 relays: separate 5 V supply for the coils.

**4. Firmware** (`docs/setup-controller.md`), on the machine with the ESP32 on USB:
```bash
cp firmware/bytebeam_controller/config.example.h firmware/bytebeam_controller/config.h
# fill in config.h: Wi-Fi, the three lines from step 2, OTA_PASSWORD, RELAY_PINS,
# RELAY_ACTIVE_LOW, RESTORE_ON_BOOT (false for heaters/pumps)
arduino-cli core install esp32:esp32 --additional-urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
arduino-cli lib install ArduinoJson PubSubClient
arduino-cli board list                             # find the port
arduino-cli compile --fqbn esp32:esp32:esp32doit-devkit-v1 firmware/bytebeam_controller
arduino-cli upload  --fqbn esp32:esp32:esp32doit-devkit-v1 -p <port> firmware/bytebeam_controller
arduino-cli monitor -p <port> -c baudrate=115200
```
Checkpoint: the serial log shows `[wifi] connected` then `[mqtt] connected … as <name>`, and on
the Pi `curl -s http://127.0.0.1:8000/api/health` lists the node as `true`. The relays appear on
the dashboard. Ask before switching any relay for a test; start with one that has no load.

**5. Optional:** AI provider (`docs/ai-providers.md`, done in the dashboard Settings), trusted
devices, Homebridge/Siri (`docs/integrations.md`). Do not set up the Google Home integration
unless the user accepts the security warning in that document.

## Troubleshooting map

| Symptom | Look at |
|---|---|
| `[mqtt] connect … rc=4/5` | Wrong `NODE_NAME`/`MQTT_PASSWORD`: re-run `add-controller`, update `config.h`. |
| `[mqtt] cannot resolve …` | Use the Pi's IP in `MQTT_HOST`. |
| `rc=-2` | Pi unreachable on 1883: same network? `bytebeam status`, `journalctl -u mosquitto`. |
| `reset: BROWNOUT` | Power supply too weak: `docs/hardware.md#power-budget`. |
| Relays inverted | `RELAY_ACTIVE_LOW false`. |
| Dashboard won't load / certificate warning | `docs/setup-pi.md` sections 3 and 4. |
| Gateway errors | `journalctl -u bytebeam -n 50`. |

## Working on the code

- Layout and dev setup: `docs/development.md`. Gateway `server/gateway.py`, assistant
  `server/agent.py`, AI providers `server/llm.py`, dashboard `server/web/` (no build step),
  firmware `firmware/bytebeam_controller/`, installer `scripts/`, templates `deploy/`.
- Run tests: `cd server && python -m pytest tests -q` (needs a password-less Mosquitto on
  127.0.0.1:1883). Compile firmware with a `config.h` copied from `config.example.h`.
  `shellcheck -S warning scripts/install.sh scripts/bytebeam` for shell changes.
- Design rules: nothing in the relay path may depend on the internet or an AI model; a command
  is "reported" only when the controller's state message matches; model output may only select
  the reviewed tools in `server/agent.py`; secrets stay in `server/data/` or encrypted in SQLite.
- Match the surrounding style, keep changes small, don't add dependencies without a clear need,
  and update the matching page in `docs/` when behaviour changes.
