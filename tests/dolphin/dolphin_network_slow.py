#!/usr/bin/env python3
"""A network that will not start, then a network worker that never returns: HBC
keeps trying a fresh IOS from the menu, and comes back on the network.

Requires a WAD built with HBC_TEST_NET_LOOP=5: the starts before the three
quick relaunches fail, and after them the worker blocks for good, as on a real
Wii on 2026-12-31. With no button pressed the slow relaunches (netinit.h) must
follow after 60 s and 120 s: six launches of the channel in all, the fifth
relaunch's network up, and none after it.

With HBC_TEST_NCD_SILENT too, NCD stops answering instead and the worker is
free: HBC must not start the network again in that IOS, which froze a real Wii
the same day. Either way each launch starts it once (two opens in the log).
Usage: python3 tests/dolphin/dolphin_network_slow.py TEST-WAD
"""
import pathlib
import shutil
import subprocess
import sys
import time

import dolphin_smoke as smoke

hbc = smoke.hbc
LAUNCH = "BootstrapPPC: /title/00010001/4f484243/"
NET_OPEN = "Opening /dev/net/ip/top"


def count(run, text=LAUNCH):
    log = run.profile / "Logs/dolphin.log"
    return log.read_text(errors="replace").count(text) if log.exists() else 0


def main():
    image = pathlib.Path(sys.argv[-1]).resolve()
    assert image.suffix == ".wad", "requires an installed channel"
    run = smoke.Dolphin(image)
    passed = False
    try:
        seen = []
        end = time.monotonic() + 420
        while len(seen) < 6:
            assert time.monotonic() < end, f"{len(seen)} launches in 420 s"
            if count(run) > len(seen):
                seen.append(time.monotonic())
            time.sleep(0.5)
        gaps = [b - a for a, b in zip(seen, seen[1:])]
        print("Seconds between launches:", ", ".join(f"{gap:.0f}" for gap in gaps), flush=True)
        assert max(gaps[:3]) < 40, gaps
        assert 55 < gaps[3] < 110 and 115 < gaps[4] < 180, gaps
        smoke.wait_version(run, 60)
        assert hbc.status(run.address)["net_relaunches"] == 5
        time.sleep(75)      # past the first slow pause: up, so no more
        status = hbc.status(run.address)
        assert count(run) == 6 and status["net_starts"] == 1, (count(run), status["net_starts"])
        assert count(run, NET_OPEN) == 12, count(run, NET_OPEN)
        assert not run.faults(), run.faults()[:10]
        print("PASS: two slow relaunches past a stuck network, no retry in a stuck IOS, then up",
              flush=True)
        passed = True
    finally:
        if run.dolphin.endswith(".app"):
            subprocess.run(["pkill", "-KILL", "-f", str(run.profile)], check=False)
        run.stop()
        if passed:
            shutil.rmtree(run.profile, ignore_errors=True)
        else:
            print(f"Retained profile: {run.profile}", flush=True)


if __name__ == "__main__":
    main()
