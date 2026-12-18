#!/usr/bin/env python3
"""Small dependency-free MCP stdio bridge for RONA configuration diagnostics.

This bridge deliberately edits only preferences/project JSON. Audio devices and the realtime
engine remain owned by RONA; changes become active after the normal RONA restart/reload flow.
"""
from __future__ import annotations

import json
import os
import pathlib
import subprocess
import sys
import tempfile
import socket
from typing import Any


def preferences_path() -> pathlib.Path:
    value = os.environ.get("RONA_PREFERENCES")
    if value:
        return pathlib.Path(value)
    # RONA uses QStandardPaths::GenericConfigLocation, which is %APPDATA% on Windows.
    return pathlib.Path(os.environ.get("APPDATA", pathlib.Path.home())) / "Rona" / "preferences.json"


def read_json(path: pathlib.Path) -> dict[str, Any]:
    if not path.exists():
        return {}
    try:
        value = json.loads(path.read_text(encoding="utf-8"))
        return value if isinstance(value, dict) else {}
    except (OSError, json.JSONDecodeError) as exc:
        raise RuntimeError(f"cannot read {path}: {exc}") from exc


def write_json(path: pathlib.Path, value: dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, temporary = tempfile.mkstemp(prefix=path.name + ".", suffix=".tmp", dir=path.parent)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as stream:
            json.dump(value, stream, indent=2)
            stream.write("\n")
        os.replace(temporary, path)
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)


def audio_preferences(_: dict[str, Any]) -> dict[str, Any]:
    root = read_json(preferences_path())
    audio = root.get("audio", {})
    return {"path": str(preferences_path()), "audio": audio if isinstance(audio, dict) else {}}


def set_audio_preferences(args: dict[str, Any]) -> dict[str, Any]:
    path = preferences_path()
    root = read_json(path)
    audio = root.setdefault("audio", {})
    allowed = {
        "backend", "asioDeviceName", "asioSampleRate", "asioBufferFrames",
        "asioInputChannels", "asioOutputChannels",
    }
    for key in allowed:
        if key in args:
            audio[key] = args[key]
    write_json(path, root)
    return {"path": str(path), "audio": audio, "restartRequired": True}


def project_routing(args: dict[str, Any]) -> dict[str, Any]:
    path = pathlib.Path(str(args.get("path", "")))
    root = read_json(path)
    return {
        "path": str(path),
        "masterOutputPair": root.get("master_output_pair", 0),
        "layers": [
            {"index": i, "name": layer.get("name", ""), "audioOutput": layer.get("audio_output", 0)}
            for i, layer in enumerate(root.get("layers", [])) if isinstance(layer, dict)
        ],
    }


def set_project_master(args: dict[str, Any]) -> dict[str, Any]:
    path = pathlib.Path(str(args.get("path", "")))
    pair = max(0, min(31, int(args.get("pair", 0))))
    root = read_json(path)
    root["master_output_pair"] = pair
    write_json(path, root)
    return {"path": str(path), "masterOutputPair": pair, "reloadRequired": True}


def diagnose(_: dict[str, Any]) -> dict[str, Any]:
    command = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", "Get-PnpDevice -PresentOnly -Class Media | Select-Object Status,FriendlyName,InstanceId | ConvertTo-Json -Compress"]
    try:
        result = subprocess.run(command, capture_output=True, text=True, timeout=10, check=False)
        devices = json.loads(result.stdout) if result.stdout.strip() else []
    except (OSError, subprocess.SubprocessError, json.JSONDecodeError):
        devices = []
    return {"preferences": audio_preferences({}), "presentMediaDevices": devices}


def live_request(method: str, args: dict[str, Any]) -> dict[str, Any]:
    payload = (json.dumps({"method": method, **args}) + "\n").encode("utf-8")
    try:
        with socket.create_connection(("127.0.0.1", 17890), timeout=2) as connection:
            connection.sendall(payload)
            response = connection.recv(1024 * 1024)
            return json.loads(response.decode("utf-8"))
    except Exception as exc:
        return {"error": f"RONA live MCP endpoint unavailable: {exc}"}


def live_status(_: dict[str, Any]) -> dict[str, Any]:
    return live_request("audio.status", {})


def set_live_master(args: dict[str, Any]) -> dict[str, Any]:
    return live_request("audio.set_master_output", {"pair": int(args.get("pair", 0))})


def open_live_project(args: dict[str, Any]) -> dict[str, Any]:
    return live_request("project.open", {"path": str(args.get("path", ""))})


def launch_live_column(args: dict[str, Any]) -> dict[str, Any]:
    return live_request("composition.launch_column", {"column": int(args.get("column", 0))})


def trigger_live_clip(args: dict[str, Any]) -> dict[str, Any]:
    return live_request("composition.trigger", {"layer": int(args.get("layer", 0)), "column": int(args.get("column", 0))})


TOOLS = {
    "rona_get_audio_preferences": (audio_preferences, "Read RONA audio backend and ASIO preferences."),
    "rona_set_audio_preferences": (set_audio_preferences, "Update RONA ASIO preferences; restart is required."),
    "rona_get_project_routing": (project_routing, "Read Composition Master and Layer audio routing from a project."),
    "rona_set_project_master_output": (set_project_master, "Set Composition Master ASIO stereo pair in a project."),
    "rona_diagnose_audio": (diagnose, "Inspect RONA preferences and present Windows media devices."),
    "rona_live_audio_status": (live_status, "Read live ASIO/RONA audio status from the running app."),
    "rona_set_live_master_output": (set_live_master, "Change the running Composition Master ASIO pair."),
    "rona_open_live_project": (open_live_project, "Open a .rona project in the visible RONA window."),
    "rona_launch_live_column": (launch_live_column, "Launch a column in the visible RONA composition."),
    "rona_trigger_live_clip": (trigger_live_clip, "Trigger one layer/column clip in the visible RONA composition."),
}


def reply(request_id: Any, result: Any = None, error: Any = None) -> None:
    response = {"jsonrpc": "2.0", "id": request_id}
    response["error" if error else "result"] = error if error else result
    sys.stdout.write(json.dumps(response, separators=(",", ":")) + "\n")
    sys.stdout.flush()


def main() -> None:
    for line in sys.stdin:
        try:
            request = json.loads(line)
            method = request.get("method")
            request_id = request.get("id")
            if method == "initialize":
                reply(request_id, {"protocolVersion": "2024-11-05", "capabilities": {"tools": {}}, "serverInfo": {"name": "rona-mcp", "version": "0.1.0"}})
            elif method == "tools/list":
                reply(request_id, {"tools": [{"name": name, "description": desc, "inputSchema": {"type": "object"}} for name, (_, desc) in TOOLS.items()]})
            elif method == "tools/call":
                params = request.get("params", {})
                name = params.get("name")
                if name not in TOOLS:
                    raise RuntimeError(f"unknown tool: {name}")
                value = TOOLS[name][0](params.get("arguments", {}))
                reply(request_id, {"content": [{"type": "text", "text": json.dumps(value, indent=2)}], "structuredContent": value})
            elif request_id is not None:
                reply(request_id, {})
        except Exception as exc:  # MCP errors must not terminate the stdio session.
            if request.get("id") is not None:
                reply(request.get("id"), error={"code": -32000, "message": str(exc)})


if __name__ == "__main__":
    main()
