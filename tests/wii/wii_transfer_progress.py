#!/usr/bin/env python3
"""HBC's transfer line and its progress circle on a Wii, as a queue job: this
tree's HBC (channel DOL, through the installed HBC) takes 24 MB into
sd:/apps/hbctest-progress/, and the line reads "Receiving
hbctest-progress/data.bin" beside the circle.

The capture card pictures the TV through the upload (tv_circle_*). A channel
DOL boot saves no settings; the folder is removed after. Ends in the
installed HBC.

queue: wiibench.py add --wii devwii --name transfer-progress --cwd REPO --timeout 900 -- <python> tests/wii/wii_transfer_progress.py
"""

import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import threading
import time

root = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / "tests" / "lib"))
import testenv  # noqa: E402,F401  tools/ and every test layer on sys.path
import wii_checks  # noqa: E402
import dolphin_smoke  # noqa: E402
import hbc  # noqa: E402
import wii_mboard as wm  # noqa: E402

FOLDER = "sd:/apps/hbctest-progress"
UPLOAD = 24 * 1024 * 1024


def watch(out, label, seconds):
    """The capture card, a picture a second (it takes a few to warm up)."""
    return subprocess.Popen([wm.PY, wm.CAPTURE, "watch", str(seconds), "--every", "1",
                             "--out", str(out), "--label", label],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def main():
    wii = wm.bench_wii()
    out = pathlib.Path(os.environ.get("WII_BENCH_OUT", "."))
    snap = pathlib.Path(tempfile.mkdtemp(prefix="hbc-progress-")) / "hbc-progress.dol"
    shutil.copy(root / "channel/channelapp/channelapp-channel.dol", snap)
    data = os.urandom(UPLOAD)
    failed = []

    def check(ok, what):
        print(("PASS " if ok else "FAIL ") + what, flush=True)
        if not ok:
            failed.append(what)

    def upload(label):
        cam = watch(out, label, 20)
        time.sleep(4)
        t0 = time.monotonic()
        hbc.put_file(wii, f"{FOLDER}/data.bin", data, level=0)
        print(f"{label}: {UPLOAD >> 20} MB in {time.monotonic() - t0:.1f} s", flush=True)
        cam.wait(60)

    try:
        wii_checks.ensure_hbc(wii, str(snap), fresh=True)
        upload("tv_circle")
        hbc.remove_tree(wii, FOLDER, force=True)
        check(True, "the test folder removed")
    except (OSError, hbc.HBCError, KeyError) as exc:
        check(False, f"error: {exc!r}")
        try:
            wm.still(out, "tv_error")
        except Exception as still_exc:   # the capture card is a picture, not the test
            print(f"tv still: {still_exc}", flush=True)
    finally:
        hbc.send(wii, str(root / "tests/apps/agent_app/agent_app.dol"), ["exit"])
        time.sleep(8)
        print(f"back in HBC {hbc.hbc_wait(wii, 90)}", flush=True)
        shutil.rmtree(snap.parent, ignore_errors=True)
    if failed:
        raise SystemExit(f"failed: {len(failed)}")
    print("PASS")


if __name__ == "__main__":
    main()
