#!/usr/bin/python3
"""Hyprland IPC Unix socket bridge backed by Umbriel CLI queries."""

import json
import os
import signal
import socket
import subprocess
import sys
from types import FrameType
from typing import TypedDict, TypeGuard, cast


class Point(TypedDict, total=False):
    x: int
    y: int


class Extent(TypedDict, total=False):
    width: int
    height: int


class UmbrielOutput(TypedDict, total=False):
    name: str
    position: Point
    logical_size: Extent
    scale: float
    focused: bool


class UmbrielWindow(TypedDict, total=False):
    output: str
    visible: bool
    minimized: bool
    x: int
    y: int
    w: int
    h: int
    title: str
    app_id: str


class HyprMonitor(TypedDict):
    id: int
    name: str
    x: int
    y: int
    width: int
    height: int
    scale: float
    focused: bool


# "class" is a keyword, so this one needs the functional syntax.
HyprActiveWindow = TypedDict(
    "HyprActiveWindow",
    {
        "mapped": bool,
        "hidden": bool,
        "at": list[int],
        "size": list[int],
        "monitor": int,
        "title": str,
        "class": str,
    },
)


class HyprOption(TypedDict):
    option: str
    int: int
    set: bool


type Response = list[HyprMonitor] | HyprActiveWindow | HyprOption | dict[str, object]


def run_umbriel_json(args: list[str]) -> object:
    """Run an umbriel CLI command and return parsed JSON, or None on error."""
    try:
        raw = subprocess.check_output(["/usr/bin/umbriel", *args], text=True, timeout=2)
        return json.loads(raw)
    except (subprocess.SubprocessError, OSError, ValueError):
        return None


def query_outputs() -> list[UmbrielOutput]:
    outputs = run_umbriel_json(["outputs", "--json"])
    return cast(list[UmbrielOutput], outputs) if isinstance(outputs, list) else []


def get_monitors() -> list[HyprMonitor]:
    """Return Hyprland-format monitor list from `umbriel outputs --json`."""
    monitors: list[HyprMonitor] = []
    for idx, out in enumerate(query_outputs()):
        pos: Point = out.get("position") or {}
        size: Extent = out.get("logical_size") or {}
        monitors.append(
            {
                "id": idx,
                "name": out.get("name", ""),
                "x": int(pos.get("x", 0)),
                "y": int(pos.get("y", 0)),
                "width": int(size.get("width", 0)),
                "height": int(size.get("height", 0)),
                "scale": float(out.get("scale", 1.0)),
                "focused": bool(out.get("focused", False)),
            }
        )
    return monitors


def is_window(v: object) -> TypeGuard[UmbrielWindow]:
    return isinstance(v, dict) and len(cast(dict[str, object], v)) > 0


def get_activewindow() -> HyprActiveWindow | dict[str, object]:
    """Return Hyprland-format activewindow dict from `umbriel focused-window --json`."""
    win = run_umbriel_json(["focused-window", "--json"])
    if (
        not is_window(win)
        or "x" not in win
        or "y" not in win
        or "w" not in win
        or "h" not in win
    ):
        return {}

    outputs = query_outputs()
    win_output = win.get("output")
    mon_id = 0
    for idx, out in enumerate(outputs):
        if out.get("name") == win_output:
            mon_id = idx
            break

    visible = bool(win.get("visible", True))
    minimized = bool(win.get("minimized", False))
    return {
        "mapped": visible,
        "hidden": minimized or not visible,
        "at": [int(win["x"]), int(win["y"])],
        "size": [int(win["w"]), int(win["h"])],
        "monitor": mon_id,
        "title": win.get("title") or "",
        "class": win.get("app_id") or "",
    }


def get_rounding() -> HyprOption:
    """Return Hyprland-format decoration:rounding option from Umbriel config."""
    rounding = 0
    try:
        raw = subprocess.check_output(
            ["/usr/bin/umbriel", "config", "get", "appearance.corner_radius"],
            text=True,
            timeout=2,
        ).strip()
        rounding = int(float(raw))
    except (subprocess.SubprocessError, OSError, ValueError):
        pass
    return {"option": "decoration:rounding", "int": rounding, "set": True}


def handle_command(cmd: str) -> Response:
    """Dispatch a single Hyprland IPC command and return a JSON-serializable object."""
    if cmd.startswith("j/"):
        cmd = cmd[2:]
    cmd = cmd.strip()

    if cmd == "monitors":
        return get_monitors()
    if cmd == "activewindow":
        return get_activewindow()
    if cmd == "getoption decoration:rounding":
        return get_rounding()
    return {}


def main() -> None:
    if len(sys.argv) < 2:
        sys.exit("usage: umbriel-hypr-bridge.py <socket_path> [parent_pid]")

    sock_path = sys.argv[1]
    parent_pid = int(sys.argv[2]) if len(sys.argv) >= 3 else None

    os.makedirs(os.path.dirname(sock_path), exist_ok=True)
    try:
        os.unlink(sock_path)
    except FileNotFoundError:
        pass

    srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    srv.bind(sock_path)
    os.chmod(sock_path, 0o600)
    srv.listen(8)
    srv.settimeout(1.0)

    running = True

    def handle_sig(_signum: int, _frame: FrameType | None) -> None:
        nonlocal running
        running = False

    signal.signal(signal.SIGTERM, handle_sig)
    signal.signal(signal.SIGINT, handle_sig)

    try:
        while running:
            try:
                conn, _ = srv.accept()
            except socket.timeout:
                if parent_pid is not None:
                    try:
                        os.kill(parent_pid, 0)
                    except ProcessLookupError:
                        break
                continue
            except OSError:
                break

            with conn:
                conn.settimeout(1.0)
                try:
                    raw = conn.recv(4096)
                except OSError:
                    continue
                if not raw:
                    continue

                cmd = raw.decode("utf-8", errors="replace").rstrip("\x00\r\n ")
                resp = handle_command(cmd)
                try:
                    conn.sendall(json.dumps(resp).encode("utf-8"))
                except OSError:
                    pass
    finally:
        srv.close()
        try:
            os.unlink(sock_path)
        except FileNotFoundError:
            pass


if __name__ == "__main__":
    main()
