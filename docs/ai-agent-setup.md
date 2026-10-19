# Set up ByteBeam with an AI agent

You can ask an AI coding agent to do most of the setup for you: install the Pi, create controller
logins, fill in `config.h`, flash the ESP32 and troubleshoot. The repository includes instructions
written for agents, so they follow the same steps and safety rules as the guides:

| File | Read by |
|---|---|
| `AGENTS.md` | OpenAI Codex (ChatGPT), Cursor, Google Antigravity, and most other agents |
| `CLAUDE.md` | Claude Code (imports `AGENTS.md`) |
| `GEMINI.md` | Gemini CLI and Antigravity (imports `AGENTS.md`) |

**What an agent can't do:** wire anything. You do the wiring yourself with
[docs/hardware.md](hardware.md); mains wiring needs a qualified person. The agent will also ask
before flashing the ESP32 or switching a relay.

## Where to run the agent

- **On your computer (recommended):** the agent reaches the Pi with `ssh` and flashes the ESP32
  over USB from your computer. Set up the Pi with Raspberry Pi Imager first so SSH works
  ([setup-pi.md step 1](setup-pi.md#1-flash-the-sd-card)).
- **On the Pi itself:** works for the Pi part; plug the ESP32 into the Pi's USB to flash it from there.

Clone the repository first, so the agent sees the instruction files:

```bash
git clone https://github.com/nirajkhetre/bytebeam.git
cd bytebeam
```

## Claude Code

```bash
claude
```

Then paste one of the [prompts below](#prompts). Claude Code reads `CLAUDE.md` (which loads
`AGENTS.md`) automatically. It asks before running commands unless you allow them.

## Cursor

Open the `bytebeam` folder (File > Open Folder), open the Agent panel (Ctrl/Cmd + I), choose
*Agent* mode and paste a prompt. Cursor loads `AGENTS.md` by itself.

## ChatGPT / OpenAI Codex

- **Codex CLI or the Codex IDE extension:** run `codex` inside the `bytebeam` folder and paste
  a prompt. Codex reads `AGENTS.md` automatically.
- **ChatGPT in the browser** can't run commands on your machines, but it can guide you. Start with:
  > Read https://github.com/nirajkhetre/bytebeam/blob/main/AGENTS.md and the docs it links, then
  > walk me through setting up ByteBeam one step at a time. I'll run the commands and paste the output.

## Google Antigravity

Open the `bytebeam` folder as a workspace and ask in the Agent panel. Antigravity reads
`GEMINI.md` and `AGENTS.md` from the workspace.

## Gemini CLI

```bash
gemini
```

It loads `GEMINI.md`, which imports `AGENTS.md`.

## Prompts

**Full setup**
> Set up ByteBeam for me following AGENTS.md. My Pi is reachable as `pi@bytebeam.local` and has
> Raspberry Pi OS installed. I have an ESP32 DevKit V1 plugged into this computer by USB and a
> 4-channel opto-isolated relay board. Ask me anything you need, and let me type passwords myself.

**Add another controller**
> Add a second ByteBeam controller called `garage` with an 8-channel relay board. Create its MQTT
> login on the Pi, prepare config.h with the right pins, and tell me exactly how to wire it.

**Connect an AI provider**
> Help me connect ByteBeam's assistant to Ollama running on my desktop at 192.168.1.20.

**Troubleshoot**
> My ESP32's serial log says `[mqtt] connect … failed, rc=5`. Find out why and fix it.

**Develop**
> Read AGENTS.md and docs/development.md, run the tests, then add <feature>. Keep to the design rules.

## Tips

- Review each command before approving it, especially anything with `sudo`.
- The installer prints the dashboard password once. Write it down; the agent should not store it.
- If a step fails, paste the full error back to the agent; the troubleshooting table in
  `AGENTS.md` maps the common ones.
