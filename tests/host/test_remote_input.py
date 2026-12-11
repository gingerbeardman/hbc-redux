"""The PC's pointer and buttons (HBCI): the Wii's state machine
(sdk/hbc_agent/remote_input.h) built with the host C compiler, and the
header hbc.py's send_input() puts on the wire."""

import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests" / "lib"))
import testenv  # noqa: E402,F401
import hbc  # noqa: E402

CC = os.environ.get("CC") or shutil.which("clang") or shutil.which("gcc") or shutil.which("cc")


class RemoteInputTests(unittest.TestCase):
    @unittest.skipUnless(CC, "no host C compiler")
    def test_state_machine(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = str(pathlib.Path(tmp) / ("input.exe" if os.name == "nt" else "input"))
            subprocess.run([CC, "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-I", str(ROOT / "sdk" / "hbc_agent"),
                            str(ROOT / "tests/host/remote_input_host/test.c"), "-o", exe],
                           check=True)
            subprocess.run([exe], check=True)

    @mock.patch.object(hbc, "request")
    def test_wire(self, request):
        hbc.send_input("wii", 1, 0.5, "ab")
        request.assert_called_once_with("wii", b"HBCI\x01\x01\xff\xff\x80\x00\x00\x03\x00\x00\x00\x00")
        request.reset_mock()
        hbc.send_input("wii", release=True)
        request.assert_called_once_with("wii", b"HBCI\x01\x02" + bytes(10))

    @mock.patch.object(hbc, "request")
    def test_invalid(self, request):
        for kwargs in ({"x": -1}, {"y": 2}, {"x": float("nan")},
                       {"buttons": "z"}, {"buttons": "a", "release": True}):
            with self.assertRaises(hbc.HBCError):
                hbc.send_input("wii", **kwargs)
        request.assert_not_called()


if __name__ == "__main__":
    unittest.main()
