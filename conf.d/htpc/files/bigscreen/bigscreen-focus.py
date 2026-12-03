#!/usr/bin/python3
"""Let the game controller drive only the foreground app.

Bigscreen's own rule blocks its controller input whenever *any* process has the
pad open, even one in the background. This replaces it: input is blocked only
while the focused window's app has the pad open itself. Otherwise Bigscreen
keeps sending keys, which go to whatever is focused.

Stopping this service restores Bigscreen's own rule.

It also quits the foreground emulator on Select+Start, since not every
emulator can bind that itself.

And it mutes ES-DE while it is in the background, so its preview videos aren't
heard over other apps.

And it pauses Plezy when it loses focus. It does not resume it afterwards.
"""

import glob
import json
import os
import signal
import struct
import subprocess

BUS_NAME = "org.local.BigscreenFocus"
HANDLER = "org.kde.plasma.bigscreen.inputhandler"
KWIN_SCRIPT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "report-focus.js")

# Process names (/proc/N/comm) that Select+Start may quit.
EMULATORS = {"cemu", "dolphin-emu", "pcsx2-qt", "rpcs3", "Ryujinx", "azahar",
             "xemu", "PPSSPPSDL", "retroarch"}
# Process names that are muted unless one of their windows is focused.
MUTE_IN_BACKGROUND = {"es-de"}
# Process names whose media players are paused when their window loses focus.
PAUSE_ON_BLUR = {"plezy"}
EVENT = struct.Struct("llHHi")  # struct input_event
EV_KEY, BTN_SELECT, BTN_START = 1, 314, 315


def read(path):
    try:
        with open(path) as f:
            return f.read()
    except OSError:
        return ""


def gamepad_nodes():
    """/dev/input nodes (jsN and eventN) of every joystick."""
    nodes = set()
    for js in glob.glob("/sys/class/input/js*"):
        nodes.add("/dev/input/" + os.path.basename(js))
        for event in glob.glob(js + "/device/event*"):
            nodes.add("/dev/input/" + os.path.basename(event))
    return nodes


def app_processes(pid):
    """The window's process, its descendants, and the rest of its app cgroup."""
    children = {}
    cgroups = {}
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        stat = read(f"/proc/{entry}/stat")
        if not stat:
            continue
        ppid = int(stat.rsplit(")", 1)[1].split()[1])
        children.setdefault(ppid, []).append(int(entry))
        cgroups[int(entry)] = read(f"/proc/{entry}/cgroup").strip()

    found, todo = set(), [pid]
    while todo:
        p = todo.pop()
        if p not in found:
            found.add(p)
            todo += children.get(p, [])

    # Plasma gives each launched app its own cgroup under app.slice. This also
    # catches helpers that were reparented away from the window's process.
    own = cgroups.get(pid, "")
    if "/app.slice/" in own:
        found |= {p for p, c in cgroups.items() if c == own}
    return found


def app_reads_gamepad(pid):
    # pid 0: nothing focused. plasmashell: Bigscreen itself.
    if pid <= 0 or read(f"/proc/{pid}/comm").strip() == "plasmashell":
        return False
    nodes = gamepad_nodes()
    if not nodes:
        return False
    for p in app_processes(pid):
        for fd in glob.glob(f"/proc/{p}/fd/*"):
            try:
                if os.readlink(fd) in nodes:
                    return True
            except OSError:
                pass
    return False


def emulator_pids(pid):
    """Emulators belonging to the focused window's app (never the front-end)."""
    if pid <= 0 or read(f"/proc/{pid}/comm").strip() == "plasmashell":
        return []
    return [p for p in app_processes(pid)
            if read(f"/proc/{p}/comm").strip() in EMULATORS]


def pactl(*args):
    try:
        return subprocess.run(["pactl", *args], capture_output=True, text=True,
                              check=True, timeout=2).stdout
    except (OSError, subprocess.SubprocessError):
        return ""


def pactl_list(kind):
    try:
        return json.loads(pactl("-f", "json", "list", kind) or "[]")
    except ValueError:
        return []


def mute_background(focused):
    """Mute each MUTE_IN_BACKGROUND audio stream unless its process is focused.

    Matches the stream's own process, so games launched from ES-DE stay audible.
    Unmuting matters too: the sound server remembers mute across app restarts.
    Pass None to unmute them all.
    """
    streams = pactl_list("sink-inputs")
    # Native PipeWire streams (ES-DE through SDL) carry the PID only on their client.
    clients = {str(c.get("index")): c.get("properties", {})
               for c in (pactl_list("clients") if streams else [])}
    for stream in streams:
        props = {**clients.get(str(stream.get("client")), {}), **stream.get("properties", {})}
        pid = props.get("application.process.id", "")
        if not pid.isdigit() or read(f"/proc/{pid}/comm").strip() not in MUTE_IN_BACKGROUND:
            continue
        want = focused is not None and int(pid) != focused
        if stream["mute"] != want:
            pactl("set-sink-input-mute", str(stream["index"]), "1" if want else "0")
            print(f"pid {pid}: {'muted' if want else 'unmuted'}", flush=True)


class QuitCombo:
    """Feed it one pad's events; true when Select+Start becomes held."""

    def __init__(self):
        self.held = set()

    def feed(self, kind, code, value):
        if kind != EV_KEY or code not in (BTN_SELECT, BTN_START):
            return False
        if value == 0:
            self.held.discard(code)
            return False
        new = code not in self.held
        self.held.add(code)
        return new and len(self.held) == 2


def main():
    from gi.repository import Gio, GLib

    bus = Gio.bus_get_sync(Gio.BusType.SESSION)
    loop = GLib.MainLoop()
    focused = 0

    def call(dest, path, iface, method, args=None):
        return bus.call_sync(dest, path, iface, method, args, None,
                             Gio.DBusCallFlags.NO_AUTO_START, 2000, None)

    def get(prop):
        return call(HANDLER, "/InputHandler", "org.freedesktop.DBus.Properties", "Get",
                    GLib.Variant("(ss)", (HANDLER, prop))).unpack()[0]

    def put(prop, value):
        call(HANDLER, "/InputHandler", "org.freedesktop.DBus.Properties", "Set",
             GLib.Variant("(ssv)", (HANDLER, prop, GLib.Variant("b", value))))

    # Re-checked on a timer too: an app may open the pad after it gets focus.
    def apply():
        mute_background(focused)
        try:
            if get("autoSuppressInput"):
                put("autoSuppressInput", False)
            want = app_reads_gamepad(focused)
            if get("inputSuppressed") != want:
                put("inputSuppressed", want)
                print(f"focused pid {focused}: Bigscreen input {'blocked' if want else 'active'}", flush=True)
        except GLib.Error:
            pass  # input handler not up (yet); try again on the next tick
        return True

    def quit_emulator():
        pids = emulator_pids(focused)
        starts = {p: read(f"/proc/{p}/stat").rsplit(")", 1)[-1].split()[19:20] for p in pids}

        def send(p, sig):
            try:
                os.kill(p, sig)
            except ProcessLookupError:
                pass

        def force():
            for p in pids:
                # same start time: still that process, not a reused pid
                if read(f"/proc/{p}/stat").rsplit(")", 1)[-1].split()[19:20] == starts[p]:
                    send(p, signal.SIGKILL)
            return False

        for p in pids:
            print(f"Select+Start: quitting pid {p}", flush=True)
            send(p, signal.SIGTERM)
        if pids:
            GLib.timeout_add_seconds(5, force)

    pads = set()  # event nodes being watched

    def on_pad(fd, condition, node, combo):
        try:
            data = os.read(fd, EVENT.size * 64) if condition & GLib.IO_IN else b""
        except BlockingIOError:
            return True
        except OSError:
            data = b""
        if not data:  # unplugged, or the pad changed USB mode
            os.close(fd)
            pads.discard(node)
            return False
        for *_, kind, code, value in EVENT.iter_unpack(data):
            if combo.feed(kind, code, value):
                quit_emulator()
        return True

    def watch_pads():
        for node in gamepad_nodes() - pads:
            if not os.path.basename(node).startswith("event"):
                continue
            try:
                fd = os.open(node, os.O_RDONLY | os.O_NONBLOCK)
            except OSError:
                continue  # permissions not applied yet; retried next tick
            pads.add(node)
            GLib.io_add_watch(fd, GLib.PRIORITY_DEFAULT,
                              GLib.IO_IN | GLib.IO_HUP | GLib.IO_ERR, on_pad, node, QuitCombo())
        return True

    def pause_player(pid):
        """Pause the MPRIS player(s) of pid, if it's a PAUSE_ON_BLUR app."""
        if pid <= 0 or read(f"/proc/{pid}/comm").strip() not in PAUSE_ON_BLUR:
            return
        dbus = ("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus")
        try:
            for name in call(*dbus, "ListNames").unpack()[0]:
                if not name.startswith("org.mpris.MediaPlayer2."):
                    continue
                owner = call(*dbus, "GetConnectionUnixProcessID",
                             GLib.Variant("(s)", (name,))).unpack()[0]
                if owner == pid:
                    # Pause, not PlayPause: a no-op if nothing is playing.
                    call(name, "/org/mpris/MediaPlayer2", "org.mpris.MediaPlayer2.Player", "Pause")
                    print(f"pid {pid}: sent pause", flush=True)
        except GLib.Error as e:
            print(f"pid {pid}: pause failed: {e.message}", flush=True)

    def on_method(_bus, _sender, _path, _iface, _method, params, invocation):
        nonlocal focused
        previous, focused = focused, int(params.unpack()[0])
        invocation.return_value(None)
        if previous != focused:
            pause_player(previous)
        apply()

    node = Gio.DBusNodeInfo.new_for_xml(
        f'<node><interface name="{BUS_NAME}"><method name="Activated">'
        '<arg type="s" direction="in"/></method></interface></node>')
    bus.register_object("/Focus", node.interfaces[0], on_method, None, None)

    def kwin(method, args=None):
        return call("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting", method, args)

    def load_script(*_):
        kwin("unloadScript", GLib.Variant("(s)", (BUS_NAME,)))
        kwin("loadScript", GLib.Variant("(ss)", (KWIN_SCRIPT, BUS_NAME)))
        kwin("start")

    # Load the KWin script once our name is owned, and again if KWin restarts.
    def on_name(*_):
        Gio.bus_watch_name_on_connection(bus, "org.kde.KWin", Gio.BusNameWatcherFlags.NONE,
                                         load_script, None)

    Gio.bus_own_name_on_connection(bus, BUS_NAME, Gio.BusNameOwnerFlags.NONE,
                                   on_name, lambda *_: loop.quit())

    for sig in (signal.SIGINT, signal.SIGTERM):
        GLib.unix_signal_add(GLib.PRIORITY_HIGH, sig, loop.quit)
    GLib.timeout_add(500, apply)
    GLib.timeout_add(500, watch_pads)
    try:
        loop.run()
    finally:
        mute_background(None)
        for cleanup in (lambda: kwin("unloadScript", GLib.Variant("(s)", (BUS_NAME,))),
                        lambda: put("inputSuppressed", False),
                        lambda: put("autoSuppressInput", True)):
            try:
                cleanup()
            except GLib.Error:
                pass


if __name__ == "__main__":
    main()
