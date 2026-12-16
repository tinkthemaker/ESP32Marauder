#!/usr/bin/env python3
"""marauder_mcp - Persistent MCP (Model Context Protocol) stdio server for NEURAL MARAUDER.

Keeps a single USB-CDC serial connection to the Cardputer open across tool calls
for sub-second responsiveness, and exposes RF capture, SD file management,
hardware controls, and SQLite capture querying to AI agents.

Run:
  uv run --with pyserial tools/marauder_mcp.py --port COM3 --db captures/neural_marauder.db
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import time
from pathlib import Path
from typing import Any, Callable

THIS_DIR = Path(__file__).resolve().parent
if str(THIS_DIR) not in sys.path:
    sys.path.insert(0, str(THIS_DIR))

import maractl  # noqa: E402
import marauder_ingest  # noqa: E402

MCP_PROTOCOL_VERSION = "2024-11-05"


def _tool_spec(name: str, description: str, properties: dict[str, Any], required: list[str] | None = None) -> dict[str, Any]:
    return {
        "name": name,
        "description": description,
        "inputSchema": {
            "type": "object",
            "properties": properties,
            "required": required or [],
        },
    }


TOOLS: list[dict[str, Any]] = [
    _tool_spec(
        "marauder_status",
        "Get live Cardputer telemetry (battery %, heap, SD free MB, GPS fix, active profile/scan, counts, mission state).",
        {},
    ),
    _tool_spec(
        "marauder_run_profile",
        "Start a named NEURAL MARAUDER field profile on the Cardputer.",
        {"profile": {"type": "string", "enum": ["probe", "ble", "watchdog", "wardrive", "stealth"]}},
        ["profile"],
    ),
    _tool_spec(
        "marauder_mission",
        "Control or inspect timed autonomous multi-step missions (e.g. 'probe:120,ble:60').",
        {
            "action": {"type": "string", "enum": ["status", "start", "stop"]},
            "spec": {"type": "string", "description": "Comma-separated step:seconds list, e.g. 'probe:60,ble:30'"},
            "loop": {"type": "boolean", "default": False},
        },
        ["action"],
    ),
    _tool_spec(
        "marauder_sniff",
        "Run a Marauder sniffer/recon mode for N seconds (or start it asynchronously when seconds=0).",
        {
            "mode": {"type": "string", "default": "sniffprobe", "description": "e.g. sniffprobe, sniffbeacon, sniffraw, sniffdeauth, sniffbt, recon wifi, wardrive"},
            "seconds": {"type": "number", "default": 10},
        },
    ),
    _tool_spec(
        "marauder_stop",
        "Stop any active WiFi/BLE scan, recon mission, or timed mission.",
        {},
    ),
    _tool_spec(
        "marauder_list_targets",
        "Return discovered targets from device RAM as structured JSON.",
        {"kind": {"type": "string", "enum": ["ap", "sta", "ble", "probe", "airtag", "flipper"]}},
        ["kind"],
    ),
    _tool_spec(
        "marauder_watchlist",
        "Manage persistent MAC/SSID watchlist alerts on the Cardputer.",
        {
            "action": {"type": "string", "enum": ["list", "add", "rm", "clear"]},
            "kind": {"type": "string", "enum": ["mac", "ssid"]},
            "value": {"type": "string", "description": "MAC prefix/address or SSID substring (for add) or index (for rm)"},
        },
        ["action"],
    ),
    _tool_spec(
        "marauder_sd_ls",
        "List files and directories on the Cardputer SD card as structured JSON.",
        {"path": {"type": "string", "default": "/"}},
    ),
    _tool_spec(
        "marauder_sd_download",
        "Download a file from the Cardputer SD card with CRC32 verification.",
        {
            "remote": {"type": "string"},
            "local": {"type": "string"},
        },
        ["remote", "local"],
    ),
    _tool_spec(
        "marauder_sd_upload",
        "Upload a local file to the Cardputer SD card with CRC32 verification.",
        {
            "local": {"type": "string"},
            "remote": {"type": "string"},
        },
        ["local", "remote"],
    ),
    _tool_spec(
        "marauder_sd_rm",
        "Delete a file or empty directory on the Cardputer SD card.",
        {"path": {"type": "string"}},
        ["path"],
    ),
    _tool_spec(
        "marauder_sync_and_ingest",
        "Sync capture files (.pcap, .jsonl, .rcn/.prb/.rel) from Cardputer SD to local disk and ingest into SQLite.",
        {
            "local_dir": {"type": "string", "default": "captures"},
            "prune": {"type": "boolean", "default": False},
        },
    ),
    _tool_spec(
        "marauder_query_db",
        "Query the local SQLite capture & OSINT database (summary or keyword search across APs, probes, BLE, alerts).",
        {
            "action": {"type": "string", "enum": ["summary", "search"]},
            "query": {"type": "string", "description": "Required when action is 'search'"},
        },
        ["action"],
    ),
    _tool_spec(
        "marauder_autorun",
        "Get, set, or clear the boot-time autorun command persisted on the Cardputer.",
        {
            "action": {"type": "string", "enum": ["get", "set", "clear"]},
            "command": {"type": "string"},
        },
        ["action"],
    ),
    _tool_spec(
        "marauder_hardware",
        "Control Cardputer hardware bolt-ons: speaker audio, RGB LED, Agent HUD, or IR transmitter.",
        {
            "subsystem": {"type": "string", "enum": ["audio", "led", "hud", "ir"]},
            "action": {"type": "string", "description": "e.g. beep/alert/siren/mute/unmute, rainbow/auto/#RRGGBB, on/off/toggle, nec <addr> <cmd>"},
        },
        ["subsystem", "action"],
    ),
    _tool_spec(
        "marauder_raw_cmd",
        "Send any raw CLI command to the Cardputer and return its serial output.",
        {
            "command": {"type": "string"},
            "wait_seconds": {"type": "number", "default": 2.0},
        },
        ["command"],
    ),
]


class MarauderMCPServer:
    def __init__(
        self,
        port: str = "COM3",
        db_path: str | Path = "captures/neural_marauder.db",
        device_factory: Callable[[str], Any] | None = None,
    ):
        self.port = port
        self.db_path = Path(db_path)
        self._device_factory = device_factory or (lambda p: maractl.Marauder(p))
        self._dev: Any = None

    def device(self) -> Any:
        if self._dev is None:
            self._dev = self._device_factory(self.port)
        return self._dev

    def reset_device(self) -> None:
        if self._dev is not None:
            try:
                self._dev.close()
            except Exception:
                pass
            self._dev = None

    def call_tool(self, name: str, args: dict[str, Any]) -> Any:
        if name == "marauder_query_db":
            act = args.get("action", "summary")
            if act == "summary":
                return marauder_ingest.db_summary(self.db_path)
            if act == "search":
                q = str(args.get("query", ""))
                return marauder_ingest.db_search(self.db_path, q)
            raise ValueError(f"Unknown query_db action: {act}")

        dev = self.device()
        try:
            return self._dispatch_device_tool(dev, name, args)
        except Exception as exc:
            # Reconnect once if serial handle went stale
            self.reset_device()
            if "Timed out" in str(exc) or "CRC" in str(exc):
                raise
            dev = self.device()
            return self._dispatch_device_tool(dev, name, args)

    def _dispatch_device_tool(self, dev: Any, name: str, args: dict[str, Any]) -> Any:
        if name == "marauder_status":
            return dev.status()
        if name == "marauder_run_profile":
            return dev.run_json_cmd(f"profile run {args['profile']}", expected_command="profile")
        if name == "marauder_mission":
            act = args["action"]
            if act == "start":
                cmd = f"mission start {args.get('spec', '')}" + (" --loop" if args.get("loop") else "")
            else:
                cmd = f"mission {act}"
            return dev.run_json_cmd(cmd, expected_command="mission")
        if name == "marauder_sniff":
            mode = str(args.get("mode", "sniffprobe"))
            secs = float(args.get("seconds", 10))
            out = dev.command(mode, wait=1.0)
            if secs > 0:
                time.sleep(secs)
                stop_out = dev.command("stopscan", wait=1.5)
                return {"mode": mode, "seconds": secs, "start_output": out, "stop_output": stop_out}
            return {"mode": mode, "running": True, "start_output": out}
        if name == "marauder_stop":
            return {"output": dev.command("stopscan", wait=1.5)}
        if name == "marauder_list_targets":
            return dev.list_json(args["kind"])
        if name == "marauder_watchlist":
            act = args["action"]
            if act == "add":
                cmd = f"watchlist add {args.get('kind', 'ssid')} {args.get('value', '')}"
            elif act == "rm":
                cmd = f"watchlist rm {args.get('value', '0')}"
            else:
                cmd = f"watchlist {act}"
            return dev.run_json_cmd(cmd, expected_command="watchlist")
        if name == "marauder_sd_ls":
            return dev.ls_json(args.get("path", "/"))
        if name == "marauder_sd_download":
            return dev.download(args["remote"], args["local"])
        if name == "marauder_sd_upload":
            return dev.upload(args["local"], args["remote"])
        if name == "marauder_sd_rm":
            return dev.run_json_cmd(f"rm {args['path']}", expected_command="rm")
        if name == "marauder_sync_and_ingest":
            local_dir = Path(args.get("local_dir", "captures"))
            prune = bool(args.get("prune", False))
            sync_res = dev.sync(local_dir, prune=prune)
            ingest_res = marauder_ingest.ingest_path(local_dir, self.db_path)
            return {"sync": sync_res, "ingest": ingest_res, "db": str(self.db_path)}
        if name == "marauder_autorun":
            act = args["action"]
            if act == "set":
                cmd = f"autorun -s {args.get('command', '')}"
            elif act == "clear":
                cmd = "autorun -c"
            else:
                cmd = "autorun"
            return dev.run_json_cmd(cmd, expected_command="autorun")
        if name == "marauder_hardware":
            sub = args["subsystem"]
            act = str(args["action"]).strip()
            if sub == "audio":
                return dev.run_json_cmd(f"audio {act}", expected_command="audio")
            if sub == "hud":
                return dev.run_json_cmd(f"hud {act}", expected_command="hud")
            if sub == "ir":
                return dev.run_json_cmd(f"ir {act}", expected_command="ir")
            if sub == "led":
                if act.startswith("#"):
                    out = dev.command(f"led -s {act}", wait=1.0)
                else:
                    out = dev.command(f"led -p {act}", wait=1.0)
                return {"subsystem": "led", "action": act, "output": out}
            raise ValueError(f"Unknown subsystem: {sub}")
        if name == "marauder_raw_cmd":
            wait_s = float(args.get("wait_seconds", 2.0))
            return {"output": dev.command(args["command"], wait=wait_s)}
        raise ValueError(f"Unknown tool: {name}")

    def handle_request(self, req: dict[str, Any]) -> dict[str, Any] | None:
        method = req.get("method")
        req_id = req.get("id")
        params = req.get("params") or {}

        if method == "notifications/initialized":
            return None

        if method == "initialize":
            return {
                "jsonrpc": "2.0",
                "id": req_id,
                "result": {
                    "protocolVersion": MCP_PROTOCOL_VERSION,
                    "capabilities": {"tools": {}},
                    "serverInfo": {"name": "neural-marauder-mcp", "version": "1.0.0"},
                },
            }

        if method == "ping":
            return {"jsonrpc": "2.0", "id": req_id, "result": {}}

        if method == "tools/list":
            return {"jsonrpc": "2.0", "id": req_id, "result": {"tools": TOOLS}}

        if method == "tools/call":
            tname = params.get("name", "")
            targs = params.get("arguments") or {}
            try:
                data = self.call_tool(tname, targs)
                return {
                    "jsonrpc": "2.0",
                    "id": req_id,
                    "result": {
                        "content": [{"type": "text", "text": json.dumps(data, indent=2)}],
                        "isError": False,
                    },
                }
            except Exception as exc:
                return {
                    "jsonrpc": "2.0",
                    "id": req_id,
                    "result": {
                        "content": [{"type": "text", "text": f"Error: {exc}"}],
                        "isError": True,
                    },
                }

        if req_id is None:
            return None
        return {
            "jsonrpc": "2.0",
            "id": req_id,
            "error": {"code": -32601, "message": f"Method not found: {method}"},
        }

    def serve_stdio(self) -> None:
        try:
            for raw in sys.stdin:
                line = raw.strip()
                if not line:
                    continue
                try:
                    req = json.loads(line)
                except json.JSONDecodeError as exc:
                    sys.stdout.write(
                        json.dumps({"jsonrpc": "2.0", "id": None, "error": {"code": -32700, "message": str(exc)}}) + "\n"
                    )
                    sys.stdout.flush()
                    continue
                resp = self.handle_request(req)
                if resp is not None:
                    sys.stdout.write(json.dumps(resp) + "\n")
                    sys.stdout.flush()
        finally:
            self.reset_device()


def main() -> None:
    ap = argparse.ArgumentParser(prog="marauder_mcp", description=__doc__.splitlines()[0])
    ap.add_argument("--port", default=os.environ.get("MARACTL_PORT", "COM3"))
    ap.add_argument("--db", default=os.environ.get("MARAUDER_DB", "captures/neural_marauder.db"))
    args = ap.parse_args()

    srv = MarauderMCPServer(port=args.port, db_path=args.db)
    srv.serve_stdio()


if __name__ == "__main__":
    main()
