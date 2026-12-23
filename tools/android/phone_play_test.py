#!/usr/bin/env python3
"""Play on a phone's own screen (src/phone_runtime), on an emulator.

  phone_play_test.py --venture venture.apk phonegame-gles.apk [phonegame-vulkan.apk ...]

Venture imports each game of tests/android/phone_game (built by the target
venture_phone_game_apks), adapts it for the phone, installs it and starts it.
The test confirms Android's install prompt, then looks at the screen: each
coloured square must be where its place in the room puts it, the panel the
right way up and its flipped twin upside down. It presses the touch controls
and reads in the game's log what reached it, leaves the game and returns.

Needs a running emulator without Google Play (tools/android/local_emulator.py):
Play Protect asks about apps it has not seen, and that is not this test's to
answer. ADB names the adb to use, ANDROID_SERIAL the device. Installs Venture
over an existing copy signed with the same key and keeps its data.
"""
from __future__ import annotations

import argparse
import math
import os
import re
import struct
import subprocess
import sys
import time
from pathlib import Path

VENTURE = "org.venture_emu.venture"
ARGS = "/data/local/tmp/venture-args"
FOLDER = "/data/local/tmp/venture"
FOV = 75  # the vertical field of view a game starts with (PhoneSettings.java)
EYE = 1.6


def adb(*args: str, binary: bool = False):
    result = subprocess.run([os.environ.get("ADB", "adb"), *args], capture_output=True)
    return result.stdout if binary else result.stdout.decode("utf-8", "replace").replace("\r\n", "\n")


def shell(command: str) -> str:
    return adb("shell", command)


def log() -> str:
    return adb("logcat", "-d", "-v", "brief")


def wait_for(pattern: str, seconds: float) -> bool:
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if re.search(pattern, log()):
            return True
        time.sleep(1)
    return False


def venture(*arguments: str) -> None:
    shell(f"am force-stop {VENTURE}")
    lines = "\\n".join(arguments)
    shell(f"printf '{lines}\\n' > {ARGS} && chmod 644 {ARGS}")
    adb("logcat", "-c")
    shell(f"am start -n {VENTURE}/.VentureActivity")


def confirm_install(seconds: float) -> bool:
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if re.search(r"\[headset\] installed|phone runtime ready", log()):  # or it was current
            return True
        shell("rm -f /sdcard/venture-ui.xml; uiautomator dump /sdcard/venture-ui.xml")
        for node in re.findall(r"<node [^>]*>", shell("cat /sdcard/venture-ui.xml 2>/dev/null")):
            label = re.search(r' text="(Install|Update)"', node, re.IGNORECASE)
            bounds = re.search(r'bounds="\[(\d+),(\d+)\]\[(\d+),(\d+)\]"', node)
            if label and bounds:
                x1, y1, x2, y2 = map(int, bounds.groups())
                shell(f"input tap {(x1 + x2) // 2} {(y1 + y2) // 2}")
        time.sleep(1)
    return False


class Screen:
    def __init__(self) -> None:
        raw = adb("exec-out", "screencap", binary=True)
        self.width, self.height = struct.unpack_from("<II", raw)
        self.pixels = raw[len(raw) - self.width * self.height * 4:]

    def at(self, x: float, y: float) -> tuple[int, int, int]:
        offset = (int(y) * self.width + int(x)) * 4
        return tuple(self.pixels[offset:offset + 3])

    def place(self, x: float, y: float, z: float) -> tuple[float, float]:
        """Where a point of the room is, seen by a player who has not moved."""
        half = self.height / 2 / math.tan(math.radians(FOV / 2))
        return self.width / 2 + x / -z * half, self.height / 2 - (y - EYE) / -z * half


def look(problems: list[str]) -> Screen:
    screen = Screen()
    red, white, orange = (255, 0, 0), (255, 255, 255), (255, 149, 0)
    if screen.width <= screen.height:
        problems.append("the game is not on its side")
        return screen
    for name, color, point in (
            ("the red square ahead", red, (0, 1.65, -3)), ("the white square above", white, (0, 3, -3)),
            ("the panel's upper half", white, (0.9, 2.08, -3)), ("the panel's lower half", orange, (0.9, 1.92, -3)),
            ("the flipped panel's upper half", orange, (-0.9, 2.08, -3)),
            ("the flipped panel's lower half", white, (-0.9, 1.92, -3))):
        x, y = screen.place(*point)
        seen = screen.at(x, y)
        if any(abs(a - b) > 12 for a, b in zip(seen, color)):
            problems.append(f"{name} should be {color} at {x:.0f},{y:.0f}; it is {seen}")
    return screen


def play(apk: Path, imported: bool) -> list[str]:
    problems: list[str] = []
    package = "org.venture_emu.phonegame." + apk.stem.rsplit("-", 1)[-1]
    if not imported:
        remote = f"{FOLDER}/{apk.name}"
        adb("push", str(apk), remote)
        shell(f"chmod 644 {remote}")
        venture("--smoke-import", remote, "--smoke-import-start")
        if not wait_for(r"Smoke import (completed|failed)", 120) or "Smoke import completed" not in log():
            return [f"{package}: the import failed"]
    shell(f"am force-stop {package}")
    venture("--smoke-play", "--smoke-select", package)
    if not confirm_install(180):
        return [f"{package}: not installed"]
    if not wait_for(r"VenturePhoneGame.*(frame 120|game failed)", 120) or "game failed" in log():
        lines = [line for line in log().splitlines() if "VenturePhone" in line]
        return [f"{package}: it did not run:\n" + "\n".join(lines[-20:])]
    if "phone true" not in log():
        problems.append("Venture did not take the device for a phone")
    shell("input tap 1 1")  # Android's first note on full screen apps, where it shows
    screen = look(problems)

    def expect(what: str, command: str, pattern: str) -> None:
        adb("logcat", "-c")
        shell(command)
        if not wait_for("VenturePhoneGame.*" + pattern, 10):
            problems.append(f"{what} did not reach the game")

    # The controls' places are PhoneControls.java's, in dp from the nearer edges.
    density = int(re.search(r"(\d+)\s*$", shell("wm density")).group(1)) / 160
    right = lambda dx, dy: f"{screen.width - dx * density:.0f} {screen.height - dy * density:.0f}"  # noqa: E731
    expect("the trigger", f"input swipe {right(60, 222)} {right(60, 222)} 300", r"right: trigger 1\.00")
    expect("a short press of A", f"input tap {right(106, 62)}", r"right: .* buttons 1,")
    expect("a tap on the screen", f"input tap {screen.width // 2} {screen.height * 2 // 3}", r"right: trigger 1\.00")
    expect("a gamepad's button", "input gamepad keyevent KEYCODE_BUTTON_X", r"left: .* buttons 1,")
    adb("logcat", "-c")
    shell("input keyevent KEYCODE_HOME")
    if not wait_for(r"VenturePhoneGame.*state 6", 20):
        problems.append("leaving the game did not stop its session")
    shell(f"am start -a android.intent.action.MAIN -c com.oculus.intent.category.VR -f 0x10200000 "
          f"-n {package}/android.app.NativeActivity")
    if not wait_for(r"VenturePhone\b.*Showing the game", 30):
        problems.append("the picture did not come back")
    time.sleep(2)
    look(problems)
    shell(f"am force-stop {package}")
    return [f"{package}: {problem}" for problem in problems]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--venture", type=Path, help="install this Venture first")
    parser.add_argument("--imported", action="store_true", help="play the games already in Venture's library")
    parser.add_argument("games", type=Path, nargs="+")
    args = parser.parse_args()
    if args.venture:
        adb("install", "-r", str(args.venture))
    shell(f"appops set {VENTURE} REQUEST_INSTALL_PACKAGES allow; mkdir -p {FOLDER}; chmod 755 {FOLDER}")
    problems: list[str] = []
    try:
        for apk in args.games:
            problems += play(apk, args.imported)
    finally:
        shell(f"rm -rf {ARGS} {FOLDER}")
    for problem in problems:
        print(f"phone_play_test: FAIL {problem}")
    if not problems:
        print("phone_play_test: passed")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
