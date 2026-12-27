#!/usr/bin/env python3
"""HBC's transfer line and its progress circle in Dolphin: the retail WAD in a
throwaway NAND and an emulated SD card.

  1. Options (1) has no Progress row: up from Back is App badges, Grid
     edges, then the sort row (a picture of the page).
  2. An upload of a hundred megabytes into sd:/apps/ridgerac/ is on screen
     as "Receiving ridgerac/data.bin" beside a progress circle (pictures
     during it), and the line is gone when it ends.

Pictures go to OUTDIR (default: a temporary folder). Needs the retail WAD
(make -C channel).

usage: tests/dolphin/dolphin_transfer_progress.py [OUTDIR]
"""

import os
import pathlib
import shutil
import sys
import tempfile
import threading
import time

root = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / "tests" / "lib"))
import testenv  # noqa: E402,F401  tools/ and every test layer on sys.path
from waits import wait_until  # noqa: E402
import dolphin_smoke  # noqa: E402
import hbc  # noqa: E402
from dolphin_meta import PAD_MAP, PAD_SETTINGS, Pad, shot  # noqa: E402

# Dolphin, drawing every frame to a file, runs slowly: the pad's steps wait
# longer than they would. Dolphin writes every frame it draws to its profile (hbc.py screen waits
# behind the upload, so it cannot picture one in progress).
DUMP = ["Dolphin.Movie.DumpFrames=True", "Graphics.Settings.DumpFramesAsImages=True",
        "Graphics.Settings.PNGCompressionLevel=1"]
UPLOAD = 160 * 1024 * 1024   # a dozen seconds in Dolphin, long enough to picture


def main():
    out = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else tempfile.mkdtemp(prefix="hbc-progress-"))
    out.mkdir(parents=True, exist_ok=True)
    dolphin = dolphin_smoke.Dolphin(root / "channel/title/channel_retail.wad", sd=True,
                                    extra=PAD_SETTINGS + DUMP, files={"Config/WiimoteNew.ini": PAD_MAP})
    wii = dolphin.address
    failed = []
    pad = Pad()

    def check(ok, what):
        print(("PASS " if ok else "FAIL ") + what, flush=True)
        if not ok:
            failed.append(what)

    try:
        print(f"HBC {hbc.hbc_wait(wii, 90)} on {wii}", flush=True)
        time.sleep(3)

        # 1. Options: up from Back, a row at a time, then B.
        pad.send("stick 0 -1; wait 1")   # the pointer off the screen
        pad.done()
        hbc.send_buttons(wii, "1")
        wait_until(lambda: hbc.status(wii)["options"]["open"], 10)
        shot(wii, out, "options")
        rows = []
        for _ in range(3):
            pad.send("press PadN; wait 2")
            pad.done()
            rows.append(hbc.status(wii)["options"]["focus"])
        check(rows == ["badges_on", "page", "sort"], f"up from Back: badges, edges, sort ({rows})")
        pad.send("press Circle; wait 2")   # B
        pad.done()
        check(not hbc.status(wii)["options"]["open"], "B closes Options")
        shot(wii, out, "menu")

        # 2. An upload, on screen while it runs.
        data = os.urandom(UPLOAD)
        result = {}

        def upload():
            try:
                hbc.put_file(wii, "sd:/apps/ridgerac/data.bin", data, level=0)
                result["ok"] = True
            except (OSError, hbc.HBCError) as exc:
                result["error"] = str(exc)

        thread = threading.Thread(target=upload)
        began = time.time()
        thread.start()
        thread.join(300)
        ended = time.time()
        check(result.get("ok"), f"the upload finished ({result}, {ended - began:.1f} s)")
        time.sleep(1.5)
        # Six frames spread over the upload, and one after it.
        frames = sorted((f for f in (dolphin.profile / "Dump/Frames").rglob("*.png")
                         if began < f.stat().st_mtime <= ended + 2), key=lambda f: f.stat().st_mtime)
        check(len(frames) >= 12, f"Dolphin dumped frames during the upload ({len(frames)})")
        for i in range(6 if frames else 0):
            shutil.copy(frames[len(frames) * (i + 1) // 8], out / f"upload-{i}.png")
        shot(wii, out, "after-upload")
    except (OSError, hbc.HBCError, KeyError) as exc:
        check(False, f"error: {exc}")
    finally:
        pad.close()
        faults = dolphin.faults()
        dolphin.stop()
    check(not faults, f"no faults in Dolphin's log ({faults[:3]})")
    print(f"pictures in {out}")
    if failed:
        raise SystemExit(f"failed: {len(failed)}")
    print("PASS")


if __name__ == "__main__":
    main()
