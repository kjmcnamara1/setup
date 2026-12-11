#!/usr/bin/python3
"""Hyprland IPC Unix socket bridge backed by Umbriel CLI queries."""

import json
import os
import signal
import socket
import subprocess
import sys


def run_umbriel_json(args):
    """Run an umbriel CLI command and return parsed JSON, or None on error."""
    try:
        raw = subprocess.check_output(["/usr/bin/umbriel", *args], text=True, timeout=2)
        return json.loads(raw)
    except Exception:
        return None


def get_monitors():
    """Return Hyprland-format monitor list from `umbriel outputs --json`."""
    outputs = run_umbriel_json(["outputs", "--json"])
    if not outputs:
        return []

    monitors = []
    for idx, out in enumerate(outputs):
        pos = out.get("position") or {}
        size = out.get("logical_size") or {}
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


def get_activewindow():
    """Return Hyprland-format activewindow dict from `umbriel focused-window --json`."""
    win = run_umbriel_json(["focused-window", "--json"])
    if not win or not isinstance(win, dict) or "x" not in win or "w" not in win:
        return {}

    outputs = run_umbriel_json(["outputs", "--json"]) or []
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


def get_rounding():
    """Return Hyprland-format decoration:rounding option from Umbriel config."""
    rounding = 0
    try:
        raw = subprocess.check_output(
            ["/usr/bin/umbriel", "config", "get", "appearance.corner_radius"],
            text=True,
            timeout=2,
        ).strip()
        rounding = int(float(raw))
    except Exception:
        pass
    return {"option": "decoration:rounding", "int": rounding, "set": True}


def handle_command(cmd):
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


def main():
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

    def handle_sig(_signum, _frame):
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
