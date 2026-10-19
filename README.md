# ByteBeam

**A self-hosted smart home you build yourself: ESP32 relay controllers, a Raspberry Pi hub,
a fast web dashboard, and an AI assistant that works with the provider you choose.**

Switch lights, fans and pumps from your phone, on a schedule, with your voice, from Siri, or by
asking in plain language. Everything that switches a relay runs on your own network. The AI is
optional, and every command is checked against what the controller actually reports.

![How ByteBeam fits together](docs/images/architecture.svg)

## Features

- **Any number of relays.** Each ESP32 drives 1 to 14 channels; add as many ESP32 controllers as you
  like. New controllers appear on the dashboard by themselves.
- **Honest control.** A switch only counts as done when the controller reports the new state.
  Every command leaves a receipt: who asked, what happened, and when.
- **Dashboard** for phone and desktop: devices, rooms, icons, schedules, timers, a 7-day usage
  view and full history. Installable as an app, light and dark themes.
- **Assistant** that calls real tools (status, switch, timer). Use OpenAI, Anthropic Claude,
  Google Gemini, OpenRouter, Groq, Mistral, DeepSeek, any OpenAI-compatible server, or a local
  model with Ollama. Mark harmless devices as *trusted* to skip the confirm tap.
- **Voice** in the browser with Gemini Live, or your phone's speech-to-text.
- **Keeps working offline:** schedules, the dashboard, exact commands like "turn off hall light",
  and Siri never need the internet.
- **Survives power cuts:** controllers restore their relays, reconnect on their own, and missed
  schedules are handled sensibly.
- **Apple Home / Siri** through Homebridge. Google Home bridge (experimental).
- **Secure defaults:** HTTPS with a local certificate, hashed dashboard password, encrypted API
  keys, a password-protected MQTT broker where each controller can only touch its own topics.

## What you need

| Part | Notes |
|---|---|
| Raspberry Pi 3B or newer + microSD (16 GB+) | Tested on a Pi 3 Model B with Debian 13 (Raspberry Pi OS). |
| ESP32 DevKit V1 (ESP-WROOM-32, 30 pins) | One per relay board. Other ESP32 boards work with different pins. |
| Relay module, 1–8 channels, 5 V coils, opto-isolated | The common blue "SRD-05VDC-SL-C" boards. |
| 5 V 2 A USB power supply for each ESP32 | More than 4 relays: a separate 5 V supply for the coils. |
| Female-female jumper wires | For the low-voltage side. |
| Enclosure, fuse, mains-rated wire and terminals | For the mains side. **Read the safety section.** |

Full parts list and wiring: [docs/hardware.md](docs/hardware.md).

## Setup

![Setup in four steps](docs/images/setup-steps.svg)

1. **Raspberry Pi** – flash Raspberry Pi OS Lite (64-bit), then:
   ```bash
   git clone https://github.com/nirajkhetre/bytebeam.git
   cd bytebeam
   sudo ./scripts/install.sh
   ```
   The installer sets up the gateway, the MQTT broker, HTTPS and the services, then prints your
   dashboard address and first password. [Full guide](docs/setup-pi.md).
2. **Add a controller** – `sudo bytebeam add-controller living-room` prints the three lines
   your ESP32 needs.
3. **Wire and flash the ESP32** – copy `firmware/bytebeam_controller/config.example.h` to
   `config.h`, fill it in, upload with the Arduino IDE. [Full guide](docs/setup-controller.md).
4. **Make it yours** – rename devices, add schedules, connect an AI provider
   ([AI guide](docs/ai-providers.md)), add Siri ([integrations](docs/integrations.md)).

### Or let an AI agent do it

The repository ships instructions for AI coding agents (`AGENTS.md`, `CLAUDE.md`, `GEMINI.md`), so
Claude Code, Cursor, ChatGPT / Codex, Google Antigravity or Gemini CLI can install the Pi, prepare
`config.h`, flash the ESP32 and troubleshoot for you. Clone the repo, open it in your agent and say:

> Set up ByteBeam for me following AGENTS.md.

Step-by-step for each tool and more prompts: [docs/ai-agent-setup.md](docs/ai-agent-setup.md).

## ⚠️ Safety

Relays in this project usually switch **mains voltage, which can kill or start a fire**. Wire and
test the low-voltage side first. Switch the live wire only, fuse every load, use an enclosure, and
stay within the relay's rating. If you are not qualified to work on mains wiring, have an
electrician do that part. Set `RESTORE_ON_BOOT false` for anything that must not switch on by
itself after a power cut (heaters, pumps). ByteBeam reports what the relay output did; it cannot
see whether an appliance is really on. [Mains wiring guide](docs/hardware.md#mains-side).

## Repository layout

```
firmware/bytebeam_controller/   ESP32 firmware (Arduino). Copy config.example.h to config.h.
server/                         Gateway: FastAPI app, assistant, web dashboard, tests
scripts/install.sh              One-command Raspberry Pi installer (safe to re-run)
scripts/bytebeam                Admin helper: add-controller, status, backup, reset-password...
deploy/                         nginx, systemd and mosquitto templates used by the installer
integrations/google-home/       Experimental Google Home bridge (see warnings inside)
docs/                           Guides and diagrams
AGENTS.md, CLAUDE.md, GEMINI.md Instructions for AI coding agents
```

## Project status

Version 0.1, the first public release. It runs a real house every day, but expect rough edges:

- Tested: Pi 3B on Debian 13, ESP32 DevKit V1 with a 4-channel SRD relay board, Homebridge,
  Ollama and mocked cloud providers in the test suite.
- New in this release and not yet run on a freshly flashed Pi: `scripts/install.sh`. Please
  [open an issue](../../issues) if anything goes wrong.
- Not yet: a web flasher for the ESP32, Wi-Fi setup without editing `config.h`, sensors,
  Home Assistant auto-discovery, proper account linking for Google Home.

## Contributing

Issues and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md) and
[docs/development.md](docs/development.md).

## License

[MIT](LICENSE). Bundled third-party code is listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
