"""Run the hub: `python -m neural_hub`, or `--console` to use a terminal as the screen."""

from __future__ import annotations

import argparse
import json
import logging
import os
import signal
import threading
import time
from pathlib import Path
from typing import Any

from .brain import make_client
from .config import Config
from .link import Link
from .permission import PROFILES
from .scanner import Scanner
from .service import Service
from .status import StatusFile
from .store import Store

HELP = """Type a question, or:
  /state                     which network this is and whether it may be checked
  /mine                      record this network as yours
  /visit WHO | HOW | HOURS   record someone else's permission
  /check devices|ports|services
  /item N   /finish   /forget   /erase   /stop   /new   /quit
  y or n                     answer an approval"""


class Console:
    """A terminal in place of the Cardputer's Ask screen, for use over SSH."""

    def __init__(self) -> None:
        self.service: Service | None = None
        self.approval = 0
        self.network = self.key = ""
        self.ai = "Claude"

    def send(self, message: dict[str, Any]) -> None:
        kind = message.pop("t")
        if kind == "state":
            self.network, self.key, self.ai = message["network"], message.pop("k"), message["ai"]
        if kind == "approve":
            self.approval = message["id"]
            print(f"\nALLOW THIS? {message['title']}\n  " + "\n  ".join(message["lines"]))
            print(f"  Why ({self.ai}): {message['why']}\n  y = allow, n = no", flush=True)
        elif kind == "answer":
            print(f"\n{message['text']}" + (f"\n[Menu: {message['menu']}]" if message["menu"] else ""), flush=True)
        elif kind == "report":
            print(f"\n{message['network']}: {message['devices']} devices. {message['note']}")
            for n, item in enumerate(message["items"]):
                print(f"  {n}  {item['level']:9} {item['title']}  {item['ip']}" + (f":{item['port']}" if item["port"] else ""))
            print(f"  Waiting for {self.ai}: /finish when online" if message["waiting"] else "", flush=True)
        elif kind in ("step", "error"):
            print(("... " if kind == "step" else "! ") + message["text"], flush=True)
        elif kind != "idle":
            print(json.dumps(message, indent=1), flush=True)

    def press(self, line: str) -> bool:
        """False when it's time to quit."""
        assert self.service is not None
        word, _, rest = line.strip().partition(" ")
        rest = rest.strip()
        message: dict[str, Any] | None = None
        if word == "/quit":
            return False
        if word in ("y", "n") and self.approval:
            message = {"op": "approve" if word == "y" else "deny", "id": self.approval}
            self.approval = 0
        elif word == "/state":
            message = {"op": "hello"}
        elif word == "/mine":
            message = {"op": "allow", "network": self.network, "mine": True}
        elif word == "/visit":
            parts = [p.strip() for p in rest.split("|")]
            if len(parts) == 3 and parts[2].isdigit():
                message = {"op": "allow", "network": self.network, "mine": False, "by": parts[0], "how": parts[1],
                           "hours": int(parts[2])}
        elif word == "/check" and rest in PROFILES:
            message = {"op": "check", "profile": rest}
        elif word == "/item" and rest.isdigit():
            message = {"op": "item", "n": int(rest)}
        elif word in ("/finish", "/forget", "/erase", "/new", "/stop"):
            message = {"op": "cancel" if word == "/stop" else word[1:]}
        elif word and not word.startswith("/"):
            message = {"op": "ask", "text": line.strip()}
        if message:
            self.service.handle({**message, "k": self.key})
        elif word:
            print(HELP)
        return True


def main() -> None:
    parser = argparse.ArgumentParser(prog="neural_hub", description=__doc__)
    parser.add_argument("--console", action="store_true", help="use this terminal as the screen")
    parser.add_argument("--simulate", action="store_true", help="use a simulated Cardputer with made-up results")
    options = parser.parse_args()
    os.umask(0o077)
    logging.basicConfig(level=logging.INFO if not options.console else logging.ERROR, format="%(levelname)s %(message)s")
    logging.getLogger("httpx2").setLevel(logging.WARNING)

    config = Config()
    device = config.device
    simulated = None
    if options.simulate:
        from .simulator import SimulatedCardputer
        simulated = SimulatedCardputer()
        device = simulated.device
    link = Link(device)
    store = Store(config.database)
    console = Console() if options.console else None
    service = Service(config, store, link, Scanner(store), make_client(config), console.send if console else link.send)
    if not console:
        # In a terminal session, key presses come only from the terminal
        link.on_message, link.on_connect = service.handle, service.greet
    service.start()
    link.start()
    if config.display != "off" and "RUNTIME_DIRECTORY" in os.environ:  # systemd makes the folder
        StatusFile(Path(os.environ["RUNTIME_DIRECTORY"]) / "status.json", service).start()
    try:
        if console:
            console.service, console.key = service, service.key
            print(HELP, flush=True)
            service.greet()
            while console.press(input()):
                pass
        else:
            stop = threading.Event()
            signal.signal(signal.SIGTERM, lambda *_: stop.set())
            stop.wait()
    except (EOFError, KeyboardInterrupt):
        pass
    finally:
        service.tools.cancel.set()  # Ends a running nmap
        time.sleep(0.5)
        link.close()
        if simulated:
            simulated.close()
        store.close()


if __name__ == "__main__":
    main()
