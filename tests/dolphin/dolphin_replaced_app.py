#!/usr/bin/env python3
"""An app's boot.dol replaced by a larger one while its page is open, in
Dolphin: Load starts the new file whole.

HBC took the size from the app list, which is read again only after the
upload, so the larger file was cut short: "This is not a valid Wii
application". Puts a small app (netlog_app) in sd:/apps, opens its page with
the pad, puts agent_app over it and presses Load at once; agent_app must run
and exit. A picture of the screen after Load goes to OUTDIR.

Needs a WAD (default: this tree's retail WAD), tests/apps/netlog_app and
tests/apps/agent_app.

usage: tests/dolphin/dolphin_replaced_app.py [WAD [OUTDIR]]
"""

import pathlib
import sys
import tempfile
import time

root = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / "tests" / "lib"))
import testenv  # noqa: E402,F401  tools/ and every test layer on sys.path
import dolphin_smoke  # noqa: E402
import hbc  # noqa: E402
from dolphin_meta import LOAD, PAD_MAP, PAD_SETTINGS, ROW, Pad, back_in_hbc, kept_log, shot  # noqa: E402

FOLDER = "sd:/apps/000-hbctest-replaced"
META = b"""<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<app version="1"><name>000 Replaced</name><arguments><arg>meta</arg></arguments></app>
"""


def main():
    wad = (pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else
           root / "channel/title/channel_retail.wad").resolve()
    out = pathlib.Path(sys.argv[2] if len(sys.argv) > 2 else tempfile.mkdtemp(prefix="hbc-replaced-"))
    out.mkdir(parents=True, exist_ok=True)
    small = (root / "tests/apps/netlog_app/netlog_app.dol").read_bytes()
    large = (root / "tests/apps/agent_app/agent_app.dol").read_bytes()
    assert len(large) > len(small)
    dolphin = dolphin_smoke.Dolphin(wad, sd=True, extra=PAD_SETTINGS,
                                    files={"Config/WiimoteNew.ini": PAD_MAP})
    wii = dolphin.address
    pad = Pad()
    ran = False
    try:
        print(f"HBC {hbc.hbc_wait(wii, 90)} on {wii}", flush=True)
        hbc.put_file(wii, f"{FOLDER}/meta.xml", META)
        hbc.put_file(wii, f"{FOLDER}/boot.dol", small)
        time.sleep(6)   # the list reads the small one
        before = kept_log(wii)
        pad.send(f"stick 0 {ROW[1]}; wait 1.5; press Cross; wait 2.5; stick 0 {LOAD}; wait 1.5")
        pad.done()
        shot(wii, out, "page")
        hbc.put_file(wii, f"{FOLDER}/boot.dol", large)
        print(f"boot.dol: {len(small)} bytes, then {len(large)}", flush=True)
        pad.send("press Cross; wait 2")
        pad.done()
        shot(wii, out, "after-load")
        ran = back_in_hbc(wii, before)
    finally:
        pad.close()
        faults = dolphin.faults()
        dolphin.stop()
    print(("PASS " if ran else "FAIL ") + "the larger file ran whole and HBC came back")
    print(f"pictures in {out}")
    if faults:
        print(f"FAIL faults in Dolphin's log: {faults[:3]}")
    if not ran or faults:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
