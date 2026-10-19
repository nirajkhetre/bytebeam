"""Language-model providers for the assistant.

Most providers speak the OpenAI chat-completions dialect, so one adapter covers
them with a different base URL. Anthropic uses its official SDK.
"""
from __future__ import annotations

import asyncio
import json
from typing import Awaitable, Callable

import anthropic
import httpx

# label, default base URL, whether a key is required, optional default model.
# Model IDs change often, so most presets leave the model empty: "Load models" fills it in.
PRESETS = {
    "openai":     {"label": "OpenAI", "base_url": "https://api.openai.com/v1", "key": True},
    "anthropic":  {"label": "Anthropic (Claude)", "base_url": "https://api.anthropic.com", "key": True,
                   "model": "claude-opus-5-5"},
    "gemini":     {"label": "Google Gemini", "base_url": "https://generativelanguage.googleapis.com/v1beta/openai", "key": True},
    "openrouter": {"label": "OpenRouter (many models, some free)", "base_url": "https://openrouter.ai/api/v1", "key": True,
                   "model": "nvidia/nemotron-3.5-lightning:free"},
    "groq":       {"label": "Groq", "base_url": "https://api.groq.com/openai/v1", "key": True},
    "mistral":    {"label": "Mistral", "base_url": "https://api.mistral.ai/v1", "key": True},
    "deepseek":   {"label": "DeepSeek", "base_url": "https://api.deepseek.com/v1", "key": True},
    "ollama":     {"label": "Ollama (runs on your own computer)", "base_url": "http://localhost:11434/v1", "key": False},
    "custom":     {"label": "Other OpenAI-compatible server", "base_url": "", "key": False},
}

# Claude models that accept server-side refusal fallbacks ("default" routing).
FALLBACK_MODELS = {"claude-fable-5-1", "claude-opus-5-5", "claude-opus-5", "claude-sonnet-5-5"}

ToolRunner = Callable[[str, dict], Awaitable[dict]]


class ProviderError(Exception):
    """A message that is safe to show the user."""


def _headers(key: str) -> dict:
    return {"Authorization": "Bearer " + key} if key else {}


def _claude(cfg: dict) -> anthropic.AsyncAnthropic:
    return anthropic.AsyncAnthropic(api_key=cfg["key"], base_url=cfg["base_url"] or None, timeout=45, max_retries=1)


async def list_models(http: httpx.AsyncClient, cfg: dict) -> list[str]:
    try:
        if cfg["provider"] == "anthropic":
            return sorted([m.id async for m in _claude(cfg).models.list()])
        r = await http.get(cfg["base_url"].rstrip("/") + "/models", headers=_headers(cfg["key"]), timeout=12)
        r.raise_for_status()
        return sorted(str(m["id"]).removeprefix("models/") for m in r.json().get("data", []))
    except anthropic.AuthenticationError:
        raise ProviderError("The API key was rejected")
    except (anthropic.APIError, httpx.HTTPError, ValueError, KeyError, TypeError) as exc:
        raise ProviderError(f"Could not list models: {type(exc).__name__}")


async def chat(http: httpx.AsyncClient, cfg: dict, system: str, history: list[dict], user_text: str,
               tools: list[dict], run_tool: ToolRunner, max_rounds: int = 4) -> str:
    """Run the tool-calling loop and return the final reply text.

    tools use the OpenAI schema; history is [{"role": "user"|"assistant", "content": str}, ...].
    """
    loop = _chat_claude if cfg["provider"] == "anthropic" else _chat_openai
    try:
        async with asyncio.timeout(60):
            return await loop(http, cfg, system, history, user_text, tools, run_tool, max_rounds)
    except (TimeoutError, httpx.TimeoutException, anthropic.APITimeoutError):
        raise ProviderError("The AI provider took too long to reply")
    except anthropic.AuthenticationError:
        raise ProviderError("The API key was rejected")
    except anthropic.RateLimitError:
        raise ProviderError("The AI provider is rate limiting requests; try again shortly")
    except anthropic.APIStatusError as exc:
        raise ProviderError(f"The AI provider returned an error ({exc.status_code})")
    except anthropic.APIConnectionError:
        raise ProviderError("Could not reach the AI provider")
    except httpx.HTTPStatusError as exc:
        code = exc.response.status_code
        raise ProviderError("The API key was rejected" if code in (401, 403) else
                            "The AI provider is rate limiting requests; try again shortly" if code == 429 else
                            f"The AI provider returned an error ({code})")
    except httpx.HTTPError:
        raise ProviderError("Could not reach the AI provider")
    except (KeyError, IndexError, ValueError, TypeError):
        raise ProviderError("The AI provider sent a reply ByteBeam could not read")


async def _chat_openai(http, cfg, system, history, user_text, tools, run_tool, max_rounds) -> str:
    messages = [{"role": "system", "content": system}, *history, {"role": "user", "content": user_text}]
    for _ in range(max_rounds):
        # No temperature/max_tokens: several providers reject them for their newest models.
        r = await http.post(cfg["base_url"].rstrip("/") + "/chat/completions", headers=_headers(cfg["key"]),
                            json={"model": cfg["model"], "messages": messages, "tools": tools}, timeout=45)
        r.raise_for_status()
        message = r.json()["choices"][0]["message"]
        calls = message.get("tool_calls") or []
        if not calls:
            return (message.get("content") or "").strip() or "Done."
        messages.append({"role": "assistant", "content": message.get("content"), "tool_calls": calls})
        for call in calls:
            result = await _run(run_tool, call["function"]["name"], call["function"].get("arguments"))
            messages.append({"role": "tool", "tool_call_id": call["id"], "content": json.dumps(result)})
    return "I stopped after several steps without finishing. Check the receipts and try a simpler request."


async def _chat_claude(http, cfg, system, history, user_text, tools, run_tool, max_rounds) -> str:
    client = _claude(cfg)
    claude_tools = [{"name": t["function"]["name"], "description": t["function"]["description"],
                     "input_schema": t["function"]["parameters"]} for t in tools]
    messages = [*history, {"role": "user", "content": user_text}]
    for _ in range(max_rounds):
        params = {"model": cfg["model"], "max_tokens": 16000, "system": system,
                  "tools": claude_tools, "messages": messages}
        if cfg["model"] in FALLBACK_MODELS:
            response = await client.beta.messages.create(**params, betas=["server-side-fallback-2026-07-01"],
                                                         fallbacks="default")
        else:
            response = await client.messages.create(**params)
        if response.stop_reason == "refusal":
            return "The model declined this request."
        uses = [b for b in response.content if b.type == "tool_use"]
        if response.stop_reason != "tool_use" or not uses:
            return " ".join(b.text for b in response.content if b.type == "text").strip() or "Done."
        messages.append({"role": "assistant", "content": response.content})
        results = [{"type": "tool_result", "tool_use_id": b.id,
                    "content": json.dumps(await _run(run_tool, b.name, b.input))} for b in uses]
        messages.append({"role": "user", "content": results})
    return "I stopped after several steps without finishing. Check the receipts and try a simpler request."


async def _run(run_tool: ToolRunner, name: str, arguments) -> dict:
    """Arguments arrive as a JSON string (OpenAI dialect) or a dict (Claude); never trust either."""
    try:
        args = json.loads(arguments or "{}") if isinstance(arguments, str) else arguments
        if not isinstance(args, dict):
            raise ValueError
    except (ValueError, TypeError):
        return {"error": "Arguments were not a JSON object"}
    return await run_tool(name, args)
