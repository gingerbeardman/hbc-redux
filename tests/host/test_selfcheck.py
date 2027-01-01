"""HBC's self-check of its own port (channel/channelapp/source/selfcheck.h) on
the PC: a listener dead from the start gets a fresh listener and Restart
network, an outside connection proves the listener, and an IOS that never
answers a connect to itself is acted on slowly after SC_BLIND_MAX actions, or
once an outside connection has shown a miss to be a false alarm."""

import os
import pathlib
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
CC = os.environ.get("CC") or shutil.which("clang") or shutil.which("gcc") or shutil.which("cc")

CHECK = r'''
#include <assert.h>
#include <stdio.h>
#include "selfcheck.h"

static int fail(sc_state *s, int want_why) {
    int why = -1, a;
    sc_started(s);
    a = sc_fail(s, &why);
    assert(why == want_why);
    return a;
}

int main(void) {
    sc_state s = {0};
    int why;

    // 1.16.12 on 192.168.1.224: dead from the start, nothing ever connects.
    sc_begin(&s);
    assert(fail(&s, SC_WHY_UNPROVEN) == SC_NONE);
    assert(fail(&s, SC_WHY_ACT) == SC_RELISTEN);
    assert(fail(&s, SC_WHY_ACT) == SC_RESTART);
    // After the restart the listener answers: logged, counts cleared.
    sc_begin(&s);
    sc_started(&s);
    assert(sc_pass(&s));            // the first pass of a start, after an action
    assert(s.blind == 0 && !s.acted);
    sc_started(&s);
    assert(!sc_pass(&s));           // later passes are quiet

    // Proven by a pass: the first miss relistens, the second restarts.
    assert(fail(&s, SC_WHY_ACT) == SC_RELISTEN);
    assert(fail(&s, SC_WHY_ACT) == SC_RESTART);
    sc_begin(&s);
    sc_started(&s);
    assert(sc_pass(&s));

    // The first check misses while the PC is served (224, 1.16.12): an outside
    // connection during the check means it does not count.
    sc_begin(&s);
    sc_started(&s);
    sc_outside(&s);
    assert(sc_fail(&s, &why) == SC_NONE && why == SC_WHY_OUTSIDE);
    // Proven by that connection: the next miss with nobody connecting acts at once.
    assert(fail(&s, SC_WHY_ACT) == SC_RELISTEN);
    sc_started(&s);
    assert(sc_pass(&s));

    // 192.168.1.247, 26.12.6: a miss, then the LAN gets through, three times;
    // then the port dies. No more fresh listeners for false alarms, and Restart
    // network once SC_SLOW_FIRST checks miss with nobody getting through.
    assert(fail(&s, SC_WHY_ACT) == SC_RELISTEN);
    sc_outside(&s);
    assert(s.misses == 0 && s.doubt);
    assert(fail(&s, SC_WHY_SLOW) == SC_NONE);
    sc_outside(&s);
    assert(fail(&s, SC_WHY_QUIET) == SC_NONE);
    sc_outside(&s);
    for (int i = 1; i < SC_SLOW_FIRST; i++)
        assert(fail(&s, SC_WHY_QUIET) == SC_NONE);
    assert(fail(&s, SC_WHY_SLOW_ACT) == SC_RESTART);
    // The restart did not help: again after twice as many, never given up.
    sc_begin(&s);
    for (int i = 1; i < 2 * SC_SLOW_FIRST; i++)
        assert(fail(&s, SC_WHY_QUIET) == SC_NONE);
    assert(fail(&s, SC_WHY_SLOW_ACT) == SC_RESTART);
    // Someone gets through: back to the first wait. A pass: trusted again.
    sc_begin(&s);
    sc_outside(&s);
    for (int i = 1; i < SC_SLOW_FIRST; i++)
        assert(fail(&s, SC_WHY_QUIET) == SC_NONE);
    assert(fail(&s, SC_WHY_SLOW_ACT) == SC_RESTART);
    sc_begin(&s);
    sc_started(&s);
    assert(sc_pass(&s));
    assert(!s.doubt);
    assert(fail(&s, SC_WHY_ACT) == SC_RELISTEN);
    sc_started(&s);
    assert(sc_pass(&s));

    // An IOS that never answers a connect to itself, idle for a day (a check
    // each 76 s): SC_BLIND_MAX quick actions, then at most one an hour.
    sc_state n = {0};
    int quick = 0, slow = 0, noted = 0, day = 24 * 3600 / 76, last = 0, gap = 0;
    sc_begin(&n);
    for (int i = 0; i < day; i++) {
        int w, a;
        sc_started(&n);
        a = sc_fail(&n, &w);
        if (w == SC_WHY_ACT) quick++;
        if (w == SC_WHY_SLOW) noted++;
        if (w == SC_WHY_SLOW_ACT) {
            slow++;
            gap = i - last;
            last = i;
        }
        if (a == SC_RESTART) sc_begin(&n);
    }
    assert(quick == SC_BLIND_MAX && noted == 1);
    assert(slow > 20 && slow < 30 && gap == SC_SLOW_MAX);
    // A check that passes makes it quick again.
    sc_started(&n);
    assert(sc_pass(&n));
    assert(fail(&n, SC_WHY_ACT) == SC_RELISTEN);
    puts("selfcheck ok");
    return 0;
}
'''


@unittest.skipUnless(CC, "no host C compiler")
class SelfcheckTest(unittest.TestCase):
    def test_decisions(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = pathlib.Path(tmp, "check.c")
            exe = pathlib.Path(tmp, "check.exe" if os.name == "nt" else "check")
            src.write_text(CHECK)
            subprocess.run([CC, "-std=c99", "-Wall", "-Wextra", "-Werror",
                            "-I", str(ROOT / "channel/channelapp/source"), str(src), "-o", str(exe)],
                           check=True)
            out = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout
            self.assertIn("selfcheck ok", out)


if __name__ == "__main__":
    unittest.main()
