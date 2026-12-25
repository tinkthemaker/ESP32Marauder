"""Mistral's API, behind the one call the hub makes.

Mistral has its own message format, so this translates in both directions. The rest of
the hub sees the same replies as from the other services, and so applies the same
permission and approval checks. It needs nothing beyond Python itself.

https://docs.mistral.ai/api/endpoint/chat
"""

from __future__ import annotations

import http.client
import json
import time
import urllib.error
import urllib.request
import uuid
from types import SimpleNamespace
from typing import Any

URL = "https://api.mistral.ai"
RETRY = (429, 500, 502, 503, 504)
MAX_WAIT_S = 10
# Anything else, "error" included, must not be read as a finished answer
STOP = {"stop": "end_turn", "tool_calls": "tool_use", "length": "max_tokens", "model_length": "max_tokens"}
UNUSABLE = "schema_enforcement_failed"


class Unreachable(Exception):
    pass


class Refused(Exception):
    def __init__(self, status_code: int) -> None:
        super().__init__(f"HTTP {status_code}")
        self.status_code = status_code


class NoRedirects(urllib.request.HTTPRedirectHandler):
    """Following one would hand the key to wherever it points."""

    def redirect_request(self, *args: Any) -> None:
        return None


def outgoing(messages: list[dict[str, Any]]) -> list[dict[str, Any]]:
    """The hub's conversation, in Mistral's format."""
    sent: list[dict[str, Any]] = []
    names: dict[str, str] = {}
    for message in messages:
        content = message["content"]
        if message["role"] == "assistant":
            # Sent back as it came, because Mistral wants its own reasoning returned whole
            sent.append(content[0].message)
            names |= {b.id: b.name for b in content if b.type == "tool_use"}
        elif isinstance(content, str):
            sent.append({"role": "user", "content": content})
        else:
            sent += [{"role": "tool", "tool_call_id": r["tool_use_id"], "name": names[r["tool_use_id"]],
                      "content": r["content"]} for r in content]
    return sent


def tool_use(call: dict[str, Any]) -> SimpleNamespace:
    function = call["function"]
    values = function["arguments"]
    if isinstance(values, str):
        try:
            values = json.loads(values)
        except ValueError:
            values = None  # The toolbox refuses it, and the model hears why
    return SimpleNamespace(type="tool_use", id=str(call["id"]), name=function["name"], input=values)


def incoming(reply: Any) -> SimpleNamespace:
    """Mistral's reply, in the hub's format. Content is None if it makes no sense."""
    try:
        choice, usage = reply["choices"][0], reply["usage"]
        message = choice["message"]
        content = message.get("content") or ""
        calls = [tool_use(c) for c in message.get("tool_calls") or []]
        text = content if isinstance(content, str) else "".join(c["text"] for c in content if c["type"] == "text")
        stop = STOP.get(choice["finish_reason"], UNUSABLE)
        if stop == "tool_use" and not calls:
            stop = UNUSABLE
        original = {"role": "assistant", "content": content}
        if calls:
            original["tool_calls"] = message["tool_calls"]
        blocks = [SimpleNamespace(type="original", message=original), SimpleNamespace(type="text", text=text), *calls]
        return SimpleNamespace(content=blocks, stop_reason=stop, model=reply.get("model"), usage=SimpleNamespace(
            input_tokens=int(usage["prompt_tokens"]), output_tokens=int(usage["completion_tokens"])))
    except (KeyError, IndexError, TypeError, ValueError, AttributeError):
        return SimpleNamespace(content=None, stop_reason=UNUSABLE, model=None, usage=None)


class Client:
    """Has the one method the hub uses, at the same place as in Anthropic's library."""

    def __init__(self, key: str, url: str = URL, timeout: float = 120.0, max_retries: int = 1) -> None:
        self._key, self._url, self._timeout, self._retries = key, url, timeout, max_retries
        self._opener = urllib.request.build_opener(NoRedirects)
        self._cache = uuid.uuid4().hex  # Random, so it says nothing about the person
        self.beta = SimpleNamespace(messages=SimpleNamespace(create=self.create))

    def create(self, *, model: str, max_tokens: int, system: str, messages: list[dict[str, Any]],
               tools: list[dict[str, Any]] | None = None, output_config: dict[str, Any] | None = None,
               ) -> SimpleNamespace:
        body: dict[str, Any] = {
            "model": model, "max_tokens": max_tokens, "prompt_cache_key": self._cache,
            "messages": [{"role": "system", "content": system}, *outgoing(messages)],
        }
        if tools:
            body["tools"] = [{"type": "function", "function": {
                "name": t["name"], "description": t["description"], "parameters": t["input_schema"]}} for t in tools]
        output = output_config or {}
        if "effort" in output:
            body["reasoning_effort"] = output["effort"]
        if "format" in output:
            body["response_format"] = {"type": "json_schema", "json_schema": {
                "name": "answer", "strict": True, "schema": output["format"]["schema"]}}
        return incoming(self._post(body))

    def _post(self, body: dict[str, Any]) -> Any:
        request = urllib.request.Request(f"{self._url}/v1/chat/completions", json.dumps(body).encode(), {
            "Authorization": f"Bearer {self._key}", "Content-Type": "application/json", "Accept": "application/json",
            "User-Agent": "neural-hub/1"})
        for attempt in range(self._retries + 1):
            try:
                with self._opener.open(request, timeout=self._timeout) as response:
                    data = response.read(4_000_000)
                break
            except urllib.error.HTTPError as exc:
                exc.close()
                if exc.code not in RETRY or attempt == self._retries:
                    raise Refused(exc.code) from exc
                asked = exc.headers.get("Retry-After", "")
                time.sleep(min(int(asked) if asked.isdecimal() else 2, MAX_WAIT_S))
            except (OSError, http.client.HTTPException) as exc:  # Includes timeouts
                raise Unreachable(str(exc)) from exc
        try:
            return json.loads(data)
        except ValueError:
            return None
