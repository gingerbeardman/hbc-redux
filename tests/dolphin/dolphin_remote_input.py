#!/usr/bin/env python3
"""The PC's pointer and buttons (HBCI, hbc.py send_input) in Dolphin: HOME
opens the overlay with no remote, the PC's pointer moves on it and goes away
500 ms after the last snapshot, A on the HBC slot opens its menu, B and HOME
close it again, and a snapshot in an unknown format gets EINVAL.

usage: tests/dolphin/dolphin_remote_input.py [DOL or retail WAD]
"""
import pathlib
import sys
import time

root = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / "tests" / "lib"))
import testenv  # noqa: E402,F401  tools/ and every test layer on sys.path
import dolphin_smoke as smoke  # noqa: E402
import hbc  # noqa: E402

image = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else
                     smoke.root / "channel/channelapp/channelapp-channel.dol").resolve()
# Without this the TV picture HBCP reads stays blank in a DOL boot.
run = smoke.Dolphin(image, extra=("Graphics.Hacks.XFBToTextureEnable=False",))
try:
    smoke.wait_version(run, 60)
    time.sleep(3)
    if image.suffix.lower() == ".wad":
        content = run.profile.joinpath("Wii/title", *smoke.wad_title(image), "content")
        assert list(content.glob("*.app")), "WAD content was not installed"
    hbc.send_input(run.address, .2, .3)
    time.sleep(.08)
    w, h, main = hbc.screen(run.address)
    (run.profile / "main-pointer.png").write_bytes(hbc.yuyv_png(w, h, main))
    hbc.send_input(run.address, release=True)
    time.sleep(.1)
    before = smoke.bottom_luma(run.address)
    # HOME by HBCI, not by the queued keys of hbc.py key.
    hbc.send_input(run.address, buttons="h", pointing=False)
    time.sleep(1.5)
    shown = smoke.bottom_luma(run.address)
    assert abs(shown - before) > 4, (before, shown)
    hbc.send_input(run.address, .2, .3)
    time.sleep(.08)
    width, height, first = hbc.screen(run.address)
    hbc.send_input(run.address, .8, .3)
    time.sleep(.08)
    _, _, second = hbc.screen(run.address)
    # Only the middle band, away from the overlay's clock and strip.
    band = slice(width * 2 * (height // 5), width * 2 * (height // 2))
    assert first[band] != second[band], "the PC's pointer did not move"
    (run.profile / "remote-pointer.png").write_bytes(hbc.yuyv_png(width, height, second))
    time.sleep(.6)
    _, _, expired = hbc.screen(run.address)
    assert second[band] != expired[band], "the pointer stayed after its snapshots stopped"
    # A down and up on the HBC slot opens its menu; B closes the menu.
    hbc.send_input(run.address, .32, .9, "a")
    hbc.send_input(run.address, .32, .9)
    time.sleep(.4)
    _, _, menu = hbc.screen(run.address)
    menu_band = slice(width * 2 * (height // 2), width * 2 * (height * 4 // 5))
    (run.profile / "remote-click.png").write_bytes(hbc.yuyv_png(width, height, menu))
    assert menu[menu_band] != expired[menu_band], "A at the pointer did not open the HBC menu"
    hbc.send_input(run.address, buttons="b", pointing=False)
    hbc.send_input(run.address, pointing=False)
    time.sleep(.4)
    hbc.send_input(run.address, buttons="h", pointing=False)
    time.sleep(1.5)
    after = smoke.bottom_luma(run.address)
    assert abs(after - before) < 4, (before, after)
    # A snapshot in an unknown format fails, and changes nothing.
    try:
        hbc.request(run.address, b"HBCI\x02" + bytes(11))
        raise AssertionError("an unknown HBCI format was taken")
    except hbc.HBCError as exc:
        assert exc.code == 22, exc
    hbc.send_input(run.address, release=True)
    assert hbc.version(run.address) == smoke.expected
    assert not run.faults(), run.faults()[:5]
    print("PASS: HOME, pointer movement and expiry, click, close, bad format")
finally:
    run.stop()
