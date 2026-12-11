#!/usr/bin/env python3
"""HOME > HBC > Save Mii database (`hbc.py mii-db`, HBC 1.16.14) in Dolphin:
a throwaway NAND with a made-up RFL_DB.dat (three Miis, from
tests/host/test_mii.py's writer), then `hbc.py mii-db --get`. The copy on the
emulated SD card and the one fetched to the PC must match the NAND's file
byte for byte, HBC must count three Miis, and the NAND's file must be
unchanged and only ever opened for reading (Dolphin's IOS log).

usage: tests/dolphin/dolphin_mii_db.py [DOL]
"""
import hashlib
import pathlib
import re
import struct
import sys
import tempfile

root = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / "tests" / "lib"))
import testenv  # noqa: E402,F401  tools/ and every test layer on sys.path
import dolphin_smoke  # noqa: E402
import hbc  # noqa: E402
import test_mii  # noqa: E402

NAND = "Wii/shared2/menu/FaceLib/RFL_DB.dat"


def database():
    f = test_mii.empty_db()
    for i, slot in enumerate((0, 1, 7)):
        raw = test_mii.encode(test_mii.mii_with(slot), name=f"Mii {i + 1}")
        f[4 + slot * 74:4 + slot * 74 + 74] = raw
    struct.pack_into(">H", f, test_mii.DB_CRC, test_mii.crc(f[:test_mii.DB_CRC]))
    return bytes(f)


def main():
    image = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else
                         root / "channel/channelapp/channelapp-channel.dol").resolve()
    db = database()
    before = hashlib.sha1(db).hexdigest()
    run = dolphin_smoke.Dolphin(image, sd=True, files={NAND: db})
    try:
        dolphin_smoke.wait_version(run, 90)
        ok, text, crc = hbc.mii_db(run.address)
        print(text)
        assert ok, text
        assert "3 Miis" in text, text
        assert crc == hbc.zlib.crc32(db) & 0xffffffff, (hex(crc), text)
        with tempfile.TemporaryDirectory() as tmp:
            local = pathlib.Path(tmp, "RFL_DB.dat")
            hbc.main(["--wii", run.address, "mii-db", "--get", str(local)])
            assert local.read_bytes() == db, "the fetched copy differs from the NAND's file"
        on_sd = hbc.get_file(run.address, "sd:/mii/RFL_DB.dat")
        assert on_sd == db, "sd:/mii/RFL_DB.dat differs from the NAND's file"
        names = hbc.file_request(run.address, "L", "sd:/mii").decode()
        assert ".part" not in names, names
        after = hashlib.sha1((run.profile / NAND).read_bytes()).hexdigest()
        assert after == before, f"the NAND's RFL_DB.dat changed: {before} -> {after}"
        # Every open of the NAND's file, as Dolphin's IOS logs them: read only (mode 1).
        log = (run.profile / "Logs/dolphin.log").read_text(errors="replace")
        modes = re.findall(r"Opening /shared2/menu/FaceLib/RFL_DB\.dat \(mode (\d+)", log)
        assert modes and set(modes) == {"1"}, f"RFL_DB.dat opened with modes {modes}"
        assert not run.faults(), run.faults()[:5]
        print(f"PASS: Save Mii database, byte for byte ({len(db)} bytes, "
              f"CRC-32 {crc:08x}); the NAND's file unchanged (sha1 {after})")
    finally:
        run.stop()


if __name__ == "__main__":
    main()
