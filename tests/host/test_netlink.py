"""Run HBC's NCD link question (netlink.c) on the PC: an IOS that never answers cannot hold a network start past its deadline."""
import pathlib
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
SOURCE = ROOT / "channel/channelapp/source"
CC = shutil.which("cc")


@unittest.skipUnless(CC, "no host C compiler")
class NetlinkTest(unittest.TestCase):
    def test_answers_silence_and_the_start_deadline(self):
        with tempfile.TemporaryDirectory() as directory:
            tmp = pathlib.Path(directory)
            (tmp / "ogc").mkdir()
            (tmp / "gctypes.h").write_text(
                "#pragma once\n#include <stdint.h>\ntypedef uint64_t u64; typedef uint32_t u32;\n"
                "typedef int32_t s32; typedef uint8_t u8;\n"
                "#define ATTRIBUTE_ALIGN(v) __attribute__((aligned(v)))\n")
            (tmp / "network.h").write_text("#include <gctypes.h>\ns32 net_get_status(void);\n")
            (tmp / "gccore.h").write_text(
                "#pragma once\n#include <gctypes.h>\n"
                "typedef struct { void *data; u32 len; } ioctlv;\n"
                "typedef s32 (*ipccallback)(s32 result, void *usrdata);\n"
                "s32 IOS_OpenAsync(const char *path, u32 mode, ipccallback cb, void *arg);\n"
                "s32 IOS_CloseAsync(s32 fd, ipccallback cb, void *arg);\n"
                "s32 IOS_IoctlvAsync(s32 fd, s32 ioctl, s32 in, s32 out, ioctlv *v, ipccallback cb, void *arg);\n")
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
#include <gccore.h>
#include "netinit.h"
#include "netlink.h"
u64 now;
// The fake IOS: when each step answers (ms from the request; NEVER keeps it).
#define NEVER 0xffffffffu
static u32 open_ms, status_ms;
static s32 open_res, open_refused, status_refused, status_res;
static u32 word0, word1;
static struct { ipccallback cb; void *arg; s32 res; u64 at; ioctlv *v; } pending;
static int opens, closes, statuses, silent_notes;
static char last_note[192];
void netdiag_event(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_note, sizeof(last_note), fmt, ap);
    va_end(ap);
    if (strstr(last_note, "has not answered")) silent_notes++;
}
static void later(u32 ms, s32 res, ipccallback cb, void *arg, ioctlv *v) {
    assert(!pending.cb);         // one question at a time
    pending.cb = cb; pending.arg = arg; pending.res = res; pending.v = v;
    pending.at = ms == NEVER ? UINT64_MAX : now + ms;
}
s32 IOS_OpenAsync(const char *path, u32 mode, ipccallback cb, void *arg) {
    assert(!strcmp(path, "/dev/net/ncd/manage") && !mode);
    if (open_refused) return open_refused;
    opens++;
    later(open_ms, open_res, cb, arg, NULL);
    return 0;
}
s32 IOS_IoctlvAsync(s32 fd, s32 ioctl, s32 in, s32 out, ioctlv *v, ipccallback cb, void *arg) {
    assert(fd == open_res && ioctl == 7 && in == 0 && out == 1 && v[0].len == 32);
    if (status_refused) return status_refused;
    statuses++;
    later(status_ms, status_res, cb, arg, v);
    return 0;
}
s32 IOS_CloseAsync(s32 fd, ipccallback cb, void *arg) {
    (void) arg;
    assert(fd == open_res && cb);    // no callback: libogc would never free it
    closes++;
    return 0;
}
static void ios(void) {
    while (pending.cb && now >= pending.at) {
        ipccallback cb = pending.cb;
        void *arg = pending.arg;
        if (pending.v) {
            ((u32 *) pending.v[0].data)[0] = word0;
            ((u32 *) pending.v[0].data)[1] = word1;
        }
        pending.cb = NULL;
        cb(pending.res, arg);
    }
}
s32 net_get_status(void) { return -EBUSY; }
int usleep(useconds_t us) { now += us / 1000; ios(); return 0; }

static int polls;
static void poll_like_loader(void) {
    s32 link, ncd;
    polls++;
    netlink_take(&link, &ncd);
    netlink_ask();
}

int main(void) {
    static volatile bool stop, restart;
    s32 ncd = 7, link;

    open_res = 5; open_ms = 1; status_ms = 2; word1 = 5;
    assert(netlink_status(&ncd) == 5 && ncd == 0);
    assert(opens == 1 && statuses == 1 && closes == 1);
    assert(!netlink_take(&link, &ncd));       // taken once only

    // NCD's own errors, either sign, are negative; IOS's errors pass through.
    word0 = 9;
    assert(netlink_status(&ncd) == -9 && ncd == 9);
    word0 = (u32) -9;
    assert(netlink_status(&ncd) == -9 && ncd == -9);
    word0 = 0; status_res = -4;
    assert(netlink_status(&ncd) == -4 && ncd == 0);
    status_res = 0; status_refused = -22;
    assert(netlink_status(&ncd) == -22);
    status_refused = 0; open_refused = -22;
    assert(netlink_status(&ncd) == -22);
    open_refused = 0; open_res = -6;
    assert(netlink_status(&ncd) == -6);
    open_res = 5;
    assert(opens == closes + 1);              // every open that worked was closed

    // The poll never waits: asked now, taken later.
    u64 before = now;
    netlink_ask();
    netlink_ask();
    assert(now == before && !netlink_take(&link, &ncd));
    netlink_wait(500);
    assert(now - before == 3 && netlink_take(&link, &ncd) && link == 5);
    netlink_wait(500);                        // nothing asked: no wait
    assert(now - before == 3);

    // A slow answer, as while IOS joins (1.3 s is usual), is waited for.
    status_ms = 1300;
    assert(netlink_status(&ncd) == 5);
    assert(!silent_notes);

    assert(!netlink_silent());                // nothing in flight

    // Silent once a question has waited the time limit, until it is answered.
    open_ms = HBC_NETLINK_TIMEOUT_MS + 500;
    netlink_ask();
    assert(!netlink_silent());
    netlink_wait(HBC_NETLINK_TIMEOUT_MS - 1);
    assert(!netlink_silent());
    netlink_wait(1);
    assert(netlink_silent());
    netlink_ask();                            // asks nothing new
    assert(netlink_silent());
    netlink_wait(2000);
    assert(!netlink_silent() && netlink_take(&link, &ncd));
    open_ms = 1;

    // The hang of 2026-12-27: IOS keeps the question. The start still ends at
    // its deadline, to the millisecond, and so gets its relaunch.
    status_ms = NEVER;
    before = now;
    netinit_set_poll(poll_like_loader, 250);
    assert(netinit_wait(now, HBC_NET_INIT_FAST_MS, 1, &stop, &restart) == -ETIMEDOUT);
    assert(now - before == HBC_NET_INIT_FAST_MS && polls > 1);
    assert(strstr(last_note, "deadline reached"));
    assert(silent_notes == 1);                // said once
    // Every later caller goes on at once, and does not ask again.
    int asked = opens;
    before = now;
    assert(netlink_status(&ncd) == -ETIMEDOUT && ncd == 0);
    assert(now == before && opens == asked);
    // Its answer still counts if it comes, and questions work again.
    pending.at = now;
    word1 = 4;
    ios();
    assert(netlink_take(&link, &ncd) && link == 4);
    status_ms = 2;
    assert(netlink_status(&ncd) == 4 && opens == asked + 1);

    // The open itself kept: the same.
    open_ms = NEVER;
    before = now;
    assert(netlink_status(&ncd) == -ETIMEDOUT);
    assert(now - before == HBC_NETLINK_TIMEOUT_MS);
    return 0;
}
''')
            exe = tmp / "check"
            subprocess.run([CC, "-std=gnu99", "-Wall", "-Wextra", "-Werror",
                            "-I", str(tmp), "-I", str(SOURCE), str(harness),
                            str(SOURCE / "netlink.c"), str(SOURCE / "netinit.c"),
                            "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True, timeout=30)

    def test_no_blocking_link_question_is_left(self):
        text = (SOURCE / "loader.c").read_text()
        self.assertNotIn("/dev/net/ncd/manage\"", text.split("static u32 find_gateway")[0])
        poll = text.split("static void start_link_poll (void) {")[1].split("\n}")[0]
        self.assertNotIn("netlink_status", poll)
        self.assertNotIn("IOS_", poll)


if __name__ == "__main__":
    unittest.main()
