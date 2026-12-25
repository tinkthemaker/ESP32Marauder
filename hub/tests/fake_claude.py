"""A local server that answers like the Messages API, so the real library is exercised."""

import json
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer

import anthropic


def text(value, stop="end_turn"):
    return [{"type": "text", "text": value}], stop


def tool(name, stop="tool_use", **values):
    return [{"type": "tool_use", "id": f"toolu_{name}", "name": name, "input": values}], stop


class FakeClaude:
    def __init__(self, *replies):
        self.replies, self.requests, self.status, self.headers = list(replies), [], 200, {}
        outer = self

        class Handler(BaseHTTPRequestHandler):
            def do_POST(self):
                body = json.loads(self.rfile.read(int(self.headers["content-length"])))
                outer.requests.append({"path": self.path, "beta": self.headers.get("anthropic-beta"),
                                       "auth": self.headers.get("authorization"), "key": self.headers.get("x-api-key"),
                                       **body})
                if outer.status != 200:
                    reply = {"type": "error", "error": {"type": "api_error", "message": "no"}}
                else:
                    item = outer.replies.pop(0)
                    if isinstance(item, dict):  # A whole reply, for services that fail inside a 200
                        reply = item
                    else:
                        content, stop = item() if callable(item) else item
                        reply = outer.reply(body, content, stop)
                data = json.dumps(reply).encode()
                self.send_response(outer.status)
                for name, value in outer.headers.items():
                    self.send_header(name, value)
                self.send_header("content-type", "application/json")
                self.send_header("content-length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def log_message(self, *args):
                pass

        self.server = HTTPServer(("127.0.0.1", 0), Handler)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.url = f"http://127.0.0.1:{self.server.server_port}"
        self.client = anthropic.Anthropic(api_key="test", max_retries=0, base_url=self.url)

    def reply(self, body, content, stop):
        return {"id": "msg_1", "type": "message", "role": "assistant", "model": body["model"],
                "content": content, "stop_reason": stop, "stop_sequence": None,
                "usage": {"input_tokens": 10, "output_tokens": 5}}

    def close(self):
        self.server.shutdown()
        self.server.server_close()
