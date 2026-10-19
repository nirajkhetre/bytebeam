# AI assistant and voice

The assistant answers exact commands ("turn off hall light", "what is on?") on the Pi without any
AI. Connect a provider under **Settings > AI brain** for everything else ("turn everything off in
the bedroom in 20 minutes", "is anything still on downstairs?").

## Supported providers

| Provider | Base URL (filled in for you) | Key | Notes |
|---|---|---|---|
| OpenAI | `https://api.openai.com/v1` | [platform.openai.com](https://platform.openai.com/api-keys) | |
| Anthropic (Claude) | `https://api.anthropic.com` | [console.anthropic.com](https://console.anthropic.com/) | Uses the official SDK; defaults to `claude-opus-5-5`. |
| Google Gemini | `https://generativelanguage.googleapis.com/v1beta/openai` | [aistudio.google.com](https://aistudio.google.com/apikey) | Free tier available. |
| OpenRouter | `https://openrouter.ai/api/v1` | [openrouter.ai/keys](https://openrouter.ai/keys) | Hundreds of models, some free. |
| Groq | `https://api.groq.com/openai/v1` | [console.groq.com](https://console.groq.com/keys) | Very fast. |
| Mistral | `https://api.mistral.ai/v1` | [console.mistral.ai](https://console.mistral.ai/) | |
| DeepSeek | `https://api.deepseek.com/v1` | [platform.deepseek.com](https://platform.deepseek.com/) | |
| Ollama | `http://localhost:11434/v1` | none | Runs on your own computer; see below. |
| Other | any OpenAI-compatible `/v1` URL | optional | LM Studio, vLLM, LocalAI, Together, xAI… |

## Connect a provider

1. Settings > AI brain > choose the **Provider**.
2. Paste the **API key** (not needed for Ollama).
3. Click **Load models** and pick one. The model must support *tool calling* (also called
   *function calling*); most current chat models do.
4. Tick **Enable AI conversation** and **Save brain**. Saving sends one tiny test request; if the
   key, model or tool support is wrong you get a message and your previous settings stay.

The key is encrypted on the Pi (`server/data/vault.key`) and never sent to the browser.

## What the assistant can do

It can only use these tools, so it cannot run code or invent devices:

- **get_status:** read which devices are on.
- **set_device:** switch one device.
- **set_timer:** switch a device after 1–1440 minutes.
- **draft_sleep_tool:** draft (disabled) a bedtime estimate from a light turning off at night.

Switches and timers the AI suggests need a tap on **Confirm**, unless the device is marked
**trusted** (pencil button > *Assistant may switch this without asking*). Only trust harmless
loads such as lamps.

## Privacy

Requests that the local commands can't handle send your message, device names, rooms and on/off
states to the provider you chose. Free tiers often log prompts or use them for training. For
complete privacy use Ollama.

## Local AI with Ollama

A Raspberry Pi is too slow for useful local models, so run Ollama on a computer in the same
network:

1. Install [Ollama](https://ollama.com/) and pull a model with tool support (pick one from
   [ollama.com/search?c=tools](https://ollama.com/search?c=tools) that fits your computer's
   memory): `ollama pull <model>`.
2. Let other devices reach it: set the environment variable `OLLAMA_HOST=0.0.0.0` and restart
   Ollama.
3. In ByteBeam choose **Ollama** and change the base URL to `http://<computer-ip>:11434/v1`.

The first request after loading a model can take 30 seconds or more.

## Voice

The microphone button in the assistant works two ways:

- **Gemini Live** (Settings > Gemini Live voice, needs a Gemini API key): a real-time spoken
  conversation in the browser. The Pi gives the browser a single-use token; your key never
  leaves the Pi.
- **Without a Gemini key:** your browser's speech recognition types what you say into the chat,
  and the AI brain (or the local commands) handles it.

Both need the dashboard on trusted HTTPS: install the certificate from
[the Pi guide](setup-pi.md#3-trust-the-certificate-once-per-phone-or-computer).
