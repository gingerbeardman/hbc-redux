"""Run the actual network wait and fresh-IOS relaunch policy (netinit.c) on the PC."""
import pathlib
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
CC = shutil.which("cc")


@unittest.skipUnless(CC, "no host C compiler")
class NetinitTest(unittest.TestCase):
    def test_deadline_cancellation_and_relaunches(self):
        with tempfile.TemporaryDirectory() as directory:
            tmp = pathlib.Path(directory)
            (tmp / "ogc").mkdir()
            (tmp / "gctypes.h").write_text(
                "#pragma once\n#include <stdint.h>\ntypedef uint64_t u64; typedef uint32_t u32; typedef int32_t s32;\n")
            (tmp / "network.h").write_text("#include <gctypes.h>\ns32 net_get_status(void);\n")
            (tmp / "ogc/lwp_watchdog.h").write_text(
                "#include <gctypes.h>\nextern u64 now;\n"
                "static inline u64 gettime(void) { return now; }\n"
                "#define ticks_to_millisecs(t) (t)\n")
            harness = tmp / "check.c"
            harness.write_text(r'''
#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "netinit.h"
u64 now;
static volatile bool stop, restart;
static int polls, sleeps, mode, notes;
static char last_note[192];
void netdiag_event(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_note, sizeof(last_note), fmt, ap);
    va_end(ap);
    notes++;
}
s32 net_get_status(void) {
    polls++;
    if (mode == 1 && now >= 12100) return 0;
    if (mode == 2) return -EIO;
    if (mode == 5 && now >= 13300) return 0;   // the slowest start seen
    return -EBUSY;
}
int usleep(useconds_t us) {
    now += us / 1000;
    sleeps++;
    if (mode == 3 && now >= 150) restart = true;
    if (mode == 4 && now >= 150) stop = true;
    return 0;
}
static void reset(int m) {
    now = 0; stop = restart = false;
    polls = sleeps = notes = 0; mode = m;
}
int main(void) {
    // A perpetually busy IOS cannot keep HBC polling forever.
    reset(0);
    assert(netinit_wait(0, HBC_NET_INIT_TIMEOUT_MS, 1, &stop, &restart) == -ETIMEDOUT);
    assert(now == HBC_NET_INIT_TIMEOUT_MS);
    assert(sleeps == 600 && polls == 600);
    assert(notes > 1 && strstr(last_note, "deadline reached"));
    // The observed 12.1-second successful connection remains allowed.
    reset(1);
    assert(netinit_wait(0, HBC_NET_INIT_TIMEOUT_MS, 1, &stop, &restart) == 0);
    assert(now == 12100);
    reset(2);
    assert(netinit_wait(0, HBC_NET_INIT_TIMEOUT_MS, 1, &stop, &restart) == -EIO);
    assert(!sleeps);
    // Restart/exit interrupt an already-busy wait at the next poll.
    reset(3);
    assert(netinit_wait(0, HBC_NET_INIT_TIMEOUT_MS, 1, &stop, &restart) == -ECANCELED);
    assert(now == 150 && restart && !stop);
    assert(strstr(last_note, "stop=0 restart=1"));
    reset(4);
    assert(netinit_wait(0, HBC_NET_INIT_TIMEOUT_MS, 1, &stop, &restart) == -ECANCELED);
    assert(now == 150 && stop && !restart);
    // Pending cancellation wins even before querying IOS.
    reset(0); restart = true;
    assert(netinit_wait(0, HBC_NET_INIT_TIMEOUT_MS, 1, &stop, &restart) == -ECANCELED);
    assert(!polls && !sleeps);
    // Retry attempts share the original deadline, rather than extending it.
    reset(0); now = 29950;
    assert(netinit_wait(0, HBC_NET_INIT_TIMEOUT_MS, 12, &stop, &restart) == -ETIMEDOUT);
    assert(now == 30000 && sleeps == 1);
    // Fast (the installed channel's first relaunches): a start IOS keeps
    // busy ends at the shorter budget. Since 1.16.6 that is 8 s, so the
    // slowest start seen goes to the relaunch there, and still fits the
    // full budget.
    reset(0);
    assert(netinit_wait(0, HBC_NET_INIT_FAST_MS, 1, &stop, &restart) == -ETIMEDOUT);
    assert(now == HBC_NET_INIT_FAST_MS);
    assert(HBC_NET_INIT_FAST_MS == 8000);
    reset(5);
    assert(netinit_wait(0, HBC_NET_INIT_FAST_MS, 1, &stop, &restart) == -ETIMEDOUT);
    assert(now == HBC_NET_INIT_FAST_MS);
    reset(5);
    assert(netinit_wait(0, HBC_NET_INIT_TIMEOUT_MS, 1, &stop, &restart) == 0 && now == 13300);
    // Fast: libogc's timeout goes to the relaunch; EAGAIN still retries.
    assert(netinit_retry(-EAGAIN, true) && netinit_retry(-EAGAIN, false));
    assert(netinit_retry(-ETIMEDOUT, false) && !netinit_retry(-ETIMEDOUT, true));
    assert(!netinit_retry(-EIO, false) && !netinit_retry(0, false));
    // KD's -33 (-EMFILE) while NCD is still joining: again in this IOS,
    // until the grace runs out; not for other errors or a link not joining.
    assert(netinit_join_retry(-EMFILE, true, 3000));
    assert(netinit_join_retry(-EMFILE, true, HBC_NET_JOIN_GRACE_MS - HBC_NET_JOIN_PAUSE_MS - 1));
    assert(!netinit_join_retry(-EMFILE, true, HBC_NET_JOIN_GRACE_MS - HBC_NET_JOIN_PAUSE_MS));
    assert(!netinit_join_retry(-EMFILE, false, 3000));
    assert(!netinit_join_retry(-ETIMEDOUT, true, 3000) && !netinit_join_retry(0, true, 3000));
    // Relaunches in a row: a checked record, the first few fast.
    netinit_record rec = {0, 0, 0, 0};
    netinit_boot(&rec);   // an app's return, Reload HBC or a cold boot
    assert(netinit_relaunches() == 0 && netinit_fast());
    for (unsigned i = 1; i <= HBC_NET_FAST_RELAUNCHES; i++) {
        netinit_next(&rec);
        assert(rec.relaunches == i && rec.magic == HBC_NETINIT_MAGIC);
        netinit_boot(&rec);
        assert(netinit_relaunches() == i);
        assert(netinit_fast() == (i < HBC_NET_FAST_RELAUNCHES));
    }
    netinit_next(&rec);
    netinit_boot(&rec);
    assert(!netinit_fast());     // the backoff retries are the last resort
    // Once the network comes up, a later failure may relaunch again, while
    // HBCS still reports the relaunches that led to this boot.
    netinit_up();
    assert(netinit_fast() && netinit_relaunches() == HBC_NET_FAST_RELAUNCHES + 1);
    netinit_next(&rec);
    assert(rec.relaunches == 1);
    rec.relaunches = 2;          // an app's heap over the record: check fails
    netinit_boot(&rec);
    assert(netinit_relaunches() == 0 && netinit_fast());
    rec = (netinit_record) {HBC_NETINIT_MAGIC, 5000, HBC_NETINIT_MAGIC ^ ~5000u, 0};
    netinit_boot(&rec);          // implausible count
    assert(netinit_relaunches() == 0);
    // A gateway silent after an automatic restart (netprobe.h): at most
    // HBC_NET_FAST_RELAUNCHES relaunches in a row without an answer, though
    // the network comes up each time; the gateway rides along in the record.
    rec = (netinit_record) {0, 0, 0, 0};
    netinit_boot(&rec);
    assert(!netinit_known_gateway());
    for (unsigned i = 1; i <= HBC_NET_FAST_RELAUNCHES; i++) {
        netinit_up();
        assert(netinit_gateway_relaunch(0xc0a80101u));
        netinit_next(&rec);
        assert(rec.relaunches == i && rec.reserved == 0xc0a80101u);
        netinit_boot(&rec);
        assert(netinit_known_gateway() == 0xc0a80101u);
    }
    netinit_up();
    assert(!netinit_gateway_relaunch(0xc0a80101u));
    netinit_gateway_ok();        // it answered: a new run may start
    assert(netinit_gateway_relaunch(0xc0a80101u));
    netinit_next(&rec);
    assert(rec.relaunches == 1);
    // A reset just after the network came up, not recovered by a fresh
    // listener (loader.c): at most HBC_NET_JOIN_RELAUNCHES relaunches in a
    // row, though each start succeeds; an app's return starts from 0.
    rec = (netinit_record) {0, 0, 0, 0};
    netinit_boot(&rec);
    for (unsigned i = 1; i <= HBC_NET_JOIN_RELAUNCHES; i++) {
        netinit_up();
        assert(netinit_reset_relaunch());
        netinit_next(&rec);
        assert(rec.relaunches == i && rec.reserved == 0);
        netinit_boot(&rec);
    }
    netinit_up();
    assert(!netinit_reset_relaunch());
    rec = (netinit_record) {0, 0, 0, 0};
    netinit_boot(&rec);
    netinit_up();
    assert(netinit_reset_relaunch());
    // A failed start's relaunch carries no gateway.
    rec = (netinit_record) {0, 0, 0, 0};
    netinit_boot(&rec);
    netinit_next(&rec);
    assert(rec.reserved == 0);
    // The slow relaunches after the quick ones (2026-12-31): due by the time
    // the network has been down, whatever the network worker does. frames()
    // polls as the menu does, returning the ms until one is due.
#define FRAMES(limit, up, input) ({ u64 from = now; bool due = false; \
        while (!due && now - from < (limit)) { now += 20; due = netinit_slow_poll(now, up, input); } \
        due ? (u32) (now - from) : 0; })
    static const u32 pauses[] = {60000, 120000, 300000, 300000};
    rec = (netinit_record) {HBC_NETINIT_MAGIC, 3, HBC_NETINIT_MAGIC ^ ~3u, 0};
    now = 1000000;
    for (unsigned i = 0; i < 4; i++) {
        netinit_boot(&rec);
        u32 waited = FRAMES(1000000, false, false);
        assert(waited >= pauses[i] && waited <= pauses[i] + 40);
        netinit_next(&rec);
        assert(rec.relaunches == 4 + i);
    }
    // A start that came up but never held clears streak, not the run.
    netinit_boot(&rec);
    netinit_up();
    assert(!FRAMES(299000, false, false) && FRAMES(2000, false, false));
    netinit_next(&rec);
    assert(rec.relaunches == 8);
    // Up and listening: never; lost later: a new run, after a minute.
    netinit_boot(&rec);
    netinit_up();
    assert(!FRAMES(1000000, true, false));
    assert(!FRAMES(59000, false, false) && FRAMES(2000, false, false));
    netinit_next(&rec);
    assert(rec.relaunches == 1);
    // Never while buttons are down, nor within 30 s of one, nor just after
    // the menu was away (HOME, a dialog).
    netinit_boot(&rec);
    assert(!FRAMES(400000, false, true));
    assert(!FRAMES(29000, false, false) && FRAMES(2000, false, false));
    netinit_boot(&rec);
    assert(!FRAMES(1000, false, false));
    now += 400000;
    assert(!netinit_slow_poll(now, false, false));
    assert(!FRAMES(29000, false, false) && FRAMES(2000, false, false));
    return 0;
}
''')
            exe = tmp / "check"
            subprocess.run([CC, "-std=gnu99", "-Wall", "-Wextra", "-Werror",
                            "-I", str(tmp), "-I", str(ROOT / "channel/channelapp/source"),
                            str(harness), str(ROOT / "channel/channelapp/source/netinit.c"),
                            "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    unittest.main()
