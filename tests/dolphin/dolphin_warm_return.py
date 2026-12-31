#!/usr/bin/env python3
"""HBC back in the same IOS after an app, several times over, in Dolphin.

Needs the release WAD and tests/apps/quit_test. Sends the app with IOS kept (k:
HBCA's flag 2, as hbc.py does for <no_ios_reload/>) or reloaded (r), waits for
HBC each time, then reads HBC's network log: every k must have come back in the
same IOS, no exit may have got stuck, and every app must have run. Dolphin
answers HBC's shutdown of USB whatever an app left open, so this cannot show the
hang a real Wii had (docs/history/26.12.md).

usage: tests/dolphin/dolphin_warm_return.py WAD [k|r ...]
"""

import pathlib
import re
import sys
import time

root = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / "tests" / "lib"))
import testenv  # noqa: E402,F401  tools/ and every test layer on sys.path
import dolphin_smoke  # noqa: E402
import hbc  # noqa: E402


def in_hbc(wii, seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        try:
            if "agent" not in hbc.version(wii):
                return True
        except Exception:   # not up yet
            pass
        time.sleep(0.5)
    return False


def main():
    wad = pathlib.Path(sys.argv[1]).resolve()
    kinds = sys.argv[2:] or list("kkrkk")
    app = root / "tests/apps/quit_test/quit_test.dol"
    dolphin = dolphin_smoke.Dolphin(wad, sd=True)
    wii = dolphin.address
    back = 0
    log = runs = ""
    try:
        if not in_hbc(wii, 90):
            raise SystemExit("FAIL HBC did not start")
        for kind in kinds:
            hbc.send(wii, str(app), [], name="quit test", keep_ios=kind == "k")
            time.sleep(8)
            if not in_hbc(wii, 100):
                break
            back += 1
            print(f"{kind}: HBC is back", flush=True)
        if back == len(kinds):
            log = hbc.file_request(wii, "G", "sd:/hbc-network.log").decode(errors="replace")
            runs = hbc.file_request(wii, "G", "sd:/hbc-quit-test.txt").decode(errors="replace")
    finally:
        faults = dolphin.faults()
        dolphin.stop()
    same = len(re.findall(r"Return: same IOS", log))
    kept = len(re.findall(r"Sent app .*: same IOS, asked for", log))
    stuck = re.findall(r"The last exit was stuck in: .*", log)
    checks = [
        (back == len(kinds), f"HBC came back {back} of {len(kinds)} times"),
        (same >= kinds.count("k"), f"{same} returns in the same IOS, {kinds.count('k')} asked for"),
        (kept == kinds.count("k"), f"{kept} launches kept IOS, {kinds.count('k')} asked for"),
        (not stuck, f"no exit got stuck {stuck or ''}"),
        (runs.count("net_wait") == len(kinds), f"the app ran {runs.count('net_wait')} times"),
        (not faults, f"no faults in Dolphin's log {faults[:3] if faults else ''}"),
    ]
    for ok, text in checks:
        print(("PASS " if ok else "FAIL ") + text)
    if not all(ok for ok, _ in checks):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
