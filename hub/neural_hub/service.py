"""Joins the Cardputer, Claude and the scanner. One job runs at a time."""

from __future__ import annotations

import logging
import queue
import secrets
import threading
import time
from typing import Any, Callable

from .brain import Brain, Declined, Offline
from .config import Config
from .link import LinkDown
from .lookup import LookupUnavailable, fetch, find_all
from .permission import PROFILES, NotPermitted, new_record
from .report import plain_report, write_report
from .scanner import Scanner
from .store import Store
from .text import clean, for_screen
from .tools import Toolbox

log = logging.getLogger("neural_hub")
APPROVAL_S = 120.0
QUESTION_LIMIT = 500
MAX_VISIT_HOURS = 90 * 24


class Service:
    def __init__(self, config: Config, store: Store, link: Any, scanner: Scanner, client: Any,
                 send: Callable[[dict[str, Any]], None], lookup: Callable[[str], bytes] = fetch,
                 approval_s: float = APPROVAL_S) -> None:
        self.config, self.store, self.link, self.scanner, self.client = config, store, link, scanner, client
        self._send, self._lookup, self._approval_s = send, lookup, approval_s
        self.tools = Toolbox(link, store, scanner, self._approve, self._progress, self._explained_in_chat,
                             scanner.network)
        self.brain = Brain(client, config, store, self.tools, self._progress)
        # Names nearby are printed on the same cable, so a crafted one could look like a
        # key press. Real messages carry this key, which is only ever sent down the cable.
        self.key = secrets.token_hex(8)
        self._quick: queue.Queue = queue.Queue()
        self._jobs: queue.Queue = queue.Queue()
        self._busy = threading.Event()
        self._approval_lock = threading.Lock()
        self._approval: tuple[int, queue.Queue] | None = None
        self._approval_number = 0
        self._last_shown = 0
        self.last_step = ""

    @property
    def waiting_for_approval(self) -> bool:
        return self._approval is not None

    def start(self) -> None:
        for name, target in (("quick", self._run_quick), ("jobs", self._run_jobs)):
            threading.Thread(target=target, name=name, daemon=True).start()

    # Messages from the Cardputer. Called on the link's reading thread: must never wait.

    def handle(self, message: dict[str, Any]) -> None:
        op = message.get("op")
        if op != "hello" and not secrets.compare_digest(str(message.get("k", "")).encode(), self.key.encode()):
            log.warning("ignored a message without this session's key")
            return
        if op in ("approve", "deny"):
            with self._approval_lock:
                if self._approval and message.get("id") == self._approval[0]:
                    self._approval[1].put(op == "approve")
                    self._approval = None
        elif op == "cancel":
            self.tools.cancel.set()
            with self._approval_lock:
                if self._approval:
                    self._approval[1].put(False)
                    self._approval = None
        else:
            self._quick.put(message)

    def greet(self) -> None:
        self.handle({"op": "hello"})

    def send(self, kind: str, **values: Any) -> None:
        try:
            self._send({"t": kind, **values})
        except (LinkDown, ValueError) as exc:
            log.info("not shown: %s", exc)

    def _run_quick(self) -> None:
        actions = {"hello": self._state, "allow": self._allow, "forget": self._forget, "erase": self._erase,
                   "item": self._item, "new": self._new}
        while True:
            message = self._quick.get()
            op = message.get("op")
            try:
                if op in ("ask", "check", "finish"):
                    if self._busy.is_set():
                        self.send("error", text="Still working. Press X to stop.")
                    else:
                        self._busy.set()
                        self.tools.cancel.clear()
                        self._jobs.put(message)
                elif op in actions:
                    actions[op](message)
            except NotPermitted as exc:
                self.send("error", text=str(exc))
            except Exception:
                log.exception("%s failed", op)
                self.send("error", text="Something went wrong on the Pi.")

    def _run_jobs(self) -> None:
        actions = {"ask": self._ask, "check": self._check, "finish": self._finish}
        while True:
            message = self._jobs.get()
            try:
                actions[message["op"]](message)
            except (NotPermitted, Offline, Declined) as exc:
                self.send("error", text=str(exc))
            except Exception:
                log.exception("%s failed", message["op"])
                self.send("error", text="Something went wrong on the Pi.")
            finally:
                self._busy.clear()
                self.send("idle")

    # Quick actions

    def _state(self, message: dict[str, Any]) -> None:
        current = self.scanner.network()
        record = self.store.find_network(current.ssid, current.router_mac) if current else None
        self.send(
            "state", k=self.key, ai=self.config.ai, date=time.strftime("%Y-%m-%d %H:%M"), busy=self._busy.is_set(),
            waiting=len(self.store.unfinished_reports()), network=for_screen(clean(current.ssid, 32)) if current else "",
            range=current.subnet if current else "",
            permission="" if record is None else "mine" if record.mine else "visit",
            ends=time.strftime("%Y-%m-%d %H:%M", time.localtime(record.ends)) if record and record.ends else "",
        )

    def _allow(self, message: dict[str, Any]) -> None:
        """The person fills this in on the Cardputer. Claude has no way to reach it."""
        current = self.scanner.network()
        if current is None:
            raise NotPermitted("Join the network first")
        # The network can change between showing the form and pressing Enter
        if message.get("network") != for_screen(clean(current.ssid, 32)):
            raise NotPermitted("The Pi moved to a different network. Look again")
        mine, hours, skip = message.get("mine"), message.get("hours", 24), message.get("skip", [])
        if not isinstance(mine, bool) or not isinstance(skip, list):
            raise NotPermitted("The form was incomplete")
        if isinstance(hours, bool) or not isinstance(hours, int) or not 1 <= hours <= MAX_VISIT_HOURS:
            raise NotPermitted("Choose between 1 hour and 90 days")
        now = int(time.time())
        record = new_record(
            current, mine=mine, now=now, granted_by=str(message.get("by", "")), granted_how=str(message.get("how", "")),
            max_profile=str(message.get("checks", "services")), exclude=tuple(map(str, skip)),
            address_range=str(message.get("range", "")), ends=None if mine else now + hours * 3600,
        )
        self.store.add_network(record)
        self._state(message)

    def _current_record(self) -> Any:
        current = self.scanner.network()
        record = self.store.find_network(current.ssid, current.router_mac) if current else None
        if record is None:
            raise NotPermitted("This network has no permission record")
        return record

    def _forget(self, message: dict[str, Any]) -> None:
        """Permission ends now; the results stay."""
        self.store.close_network(self._current_record().id)
        self._state(message)

    def _erase(self, message: dict[str, Any]) -> None:
        if self._busy.is_set():
            raise NotPermitted("Stop the running check first")
        self.store.delete_network(self._current_record().id)
        self.brain.reset()  # The conversation may quote what was just erased
        self._state(message)

    def _new(self, message: dict[str, Any]) -> None:
        if not self._busy.is_set():
            self.brain.reset()

    def _item(self, message: dict[str, Any]) -> None:
        scan = self.store.scan(self._last_shown)
        report = scan and (scan["report"] or plain_report(scan))
        index = message.get("n")
        if not report or not isinstance(index, int) or not 0 <= index < len(report["findings"]):
            raise NotPermitted("That result isn't available any more")
        self.send("item", n=index, **report["findings"][index])

    # Jobs

    def _progress(self, text: str) -> None:
        self.last_step = text
        self.send("step", text=text)

    def _approve(self, title: str, lines: list[str], why: str) -> bool:
        if self.tools.cancel.is_set():
            return False
        answer: queue.Queue = queue.Queue()
        with self._approval_lock:
            self._approval_number += 1
            number = self._approval_number
            self._approval = (number, answer)
        try:
            self._send({"t": "approve", "id": number, "title": title, "lines": lines, "why": why})
            return answer.get(timeout=self._approval_s)
        except (queue.Empty, LinkDown):
            self.send("expired", id=number)
            return False
        finally:
            with self._approval_lock:
                if self._approval and self._approval[0] == number:
                    self._approval = None

    def _ask(self, message: dict[str, Any]) -> None:
        question = clean(message.get("text"), QUESTION_LIMIT)
        if not question:
            raise Declined("Type a question first.")
        answer = self.brain.ask(question, clean(message.get("screen"), 24))
        self.send("answer", text=answer.text, menu=answer.menu)

    def _check(self, message: dict[str, Any]) -> None:
        """Started from the menu by the person, so their Enter is the approval."""
        profile = message.get("profile")
        if profile not in PROFILES:
            raise NotPermitted("Unknown check")
        scan_id = self.scanner.run(self._current_record().id, profile, self._progress, self.tools.cancel)
        self._look_up(scan_id)
        self._report(scan_id)

    def _look_up(self, scan_id: int) -> None:
        scan = self.store.scan(scan_id)
        if not scan or scan["vulns"] is not None or scan["profile"] != "services" or self.tools.cancel.is_set():
            return
        self._progress("Looking up versions")
        try:
            self.store.save_vulns(scan_id, find_all(scan["hosts"], self._lookup))
        except LookupUnavailable as exc:
            log.info("version lookup failed: %s", exc)

    def _explained_in_chat(self, scan_id: int) -> None:
        """Claude asked for this check and explains it in its answer, so no report has to wait."""
        self._look_up(scan_id)
        scan = self.store.scan(scan_id)
        if scan:
            self.store.save_report(scan_id, plain_report(scan))

    def _report(self, scan_id: int) -> bool:
        """Returns whether the report still waits for a connection to Claude."""
        scan = self.store.scan(scan_id)
        assert scan is not None
        waiting = False
        if scan["hosts"] and scan["report"] is None and not self.tools.cancel.is_set():
            self._progress(f"Asking {self.config.ai.replace('The', 'the')}")
            try:
                scan["report"] = write_report(self.client, self.config, self.store, self.tools, scan)
                self.store.save_report(scan_id, scan["report"])
            except (Offline, Declined) as exc:
                waiting = isinstance(exc, Offline)
                self.send("error", text=str(exc))
        report = scan["report"] or plain_report(scan)
        self._last_shown = scan_id
        self.send("report", scan=scan_id, network=for_screen(scan["ssid"])[:32], devices=len(scan["hosts"]),
                  note=report["note"], by=report["by"], waiting=waiting,
                  items=[{k: f[k] for k in ("level", "title", "ip", "port")} for f in report["findings"]])
        return waiting

    def _finish(self, message: dict[str, Any]) -> None:
        """Explains checks made without internet. Sends nothing to any checked device."""
        waiting = self.store.unfinished_reports()
        if not waiting:
            raise Declined("Every report is finished.")
        for scan_id in waiting:
            if self.tools.cancel.is_set():
                return
            self._look_up(scan_id)
            if self._report(scan_id):
                return  # Still offline: the others would fail too
