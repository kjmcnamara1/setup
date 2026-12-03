#!/usr/bin/env python3
"""Voice button on the ZhenYe 2.4G remote -> Superwhisper dictation.

The remote's receiver is a plain USB keyboard + microphone. The button sends
KEY_VOICECOMMAND as a tap (press and release together, so no hold-to-talk) and
opens the remote's mic, which is silent otherwise. Tap to start, tap to stop.

The key is read straight from evdev, without grabbing the device. Access comes
from the uaccess udev rule in mise.htpc.toml.
"""

import json
import os
import select
import struct
import subprocess
import sys
import time

DEVICE = "/dev/input/by-id/usb-ZhenYe_Tech_BLE_Remote-if02-event-kbd"
MIC = "alsa_input.usb-ZhenYe_Tech_BLE_Remote-00.mono-fallback"
# Stop by ourselves if no second tap arrives; the remote closes its mic anyway.
MAX_SECONDS = float(os.environ.get("VOICEKEY_MAX_SECONDS", "60"))

EVENT = struct.Struct("llHHi")  # struct input_event
EV_KEY = 1
KEY_VOICECOMMAND = 582


def log(message):
    print(f"voicekey: {message}", file=sys.stderr, flush=True)


def superwhisper(*args):
    result = subprocess.run(
        ["superwhisper", *args], capture_output=True, text=True, timeout=30
    )
    if result.returncode:
        detail = (result.stderr or result.stdout).strip()
        log(f"superwhisper {args[0]} failed ({result.returncode}): {detail}")
    return result


def recording():
    # Ask rather than remember: Escape or F9 can end a dictation behind our back.
    try:
        return json.loads(superwhisper("status").stdout)["phase"] == "recording"
    except (ValueError, KeyError):
        return False


def watch(fd):
    deadline = None
    while True:
        wait = None if deadline is None else max(0, deadline - time.monotonic())
        if not select.select([fd], [], [], wait)[0]:
            deadline = None
            if recording():
                log("time limit -> stop")
                superwhisper("stop")
            continue
        data = os.read(fd, EVENT.size * 64)  # OSError once unplugged
        for *_, kind, code, value in EVENT.iter_unpack(data):
            if (kind, code, value) != (EV_KEY, KEY_VOICECOMMAND, 1):
                continue
            if recording():
                log("voice key -> stop")
                superwhisper("stop")
                deadline = None
            else:
                log("voice key -> start")
                if superwhisper("start", "--device", MIC).returncode == 0:
                    deadline = time.monotonic() + MAX_SECONDS


def main():
    waiting = False
    while True:
        try:
            fd = os.open(DEVICE, os.O_RDONLY)
        except OSError as error:
            if not waiting:
                log(f"waiting for the receiver: {error}")
                waiting = True
            time.sleep(5)
            continue
        waiting = False
        log("listening")
        try:
            watch(fd)
        except OSError as error:
            log(f"receiver lost: {error}")
        finally:
            os.close(fd)
        time.sleep(1)


if __name__ == "__main__":
    main()
