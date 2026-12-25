"""A local server that answers like Mistral's chat completions, reasoning included."""

import json

from .fake_claude import FakeClaude

FINISH = {"end_turn": "stop", "tool_use": "tool_calls", "max_tokens": "length"}


class FakeMistral(FakeClaude):
    """Takes the same scripted replies as FakeClaude and sends them in Mistral's format."""

    def reply(self, body, content, stop):
        said = "".join(b["text"] for b in content if b["type"] == "text")
        thought = {"type": "thinking", "thinking": [{"type": "text", "text": "Hmm."}], "closed": True}
        message = {"role": "assistant", "content": [thought, {"type": "text", "text": said}], "tool_calls": [
            {"id": f"call{len(self.requests):05}", "type": "function", "index": i,
             "function": {"name": b["name"], "arguments": json.dumps(b["input"])}}
            for i, b in enumerate(b for b in content if b["type"] == "tool_use")] or None}
        return {"id": "1", "object": "chat.completion", "model": body["model"], "created": 1,
                "choices": [{"index": 0, "message": message, "finish_reason": FINISH.get(stop, "error")}],
                "usage": {"prompt_tokens": 10, "completion_tokens": 5, "total_tokens": 15}}
