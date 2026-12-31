#include <errno.h>
#include <string.h>
#include <unistd.h>

#include <gccore.h>
#include <ogc/lwp_watchdog.h>

#include "netlink.h"
#include "netdiag.h"
#ifdef HBC_TEST_NCD_SILENT
#include "netinit.h"
#endif

typedef enum {
	ASK_IDLE = 0,
	ASK_BUSY,    // IOS has the question, and the buffers
	ASK_DONE     // answered, not taken yet
} ask_state;

static volatile ask_state state;
static volatile s32 answer_link, answer_ncd;
static u64 asked_at;
static bool silence_logged;

static s32 manage_fd;
static char manage_path[] ATTRIBUTE_ALIGN(32) = "/dev/net/ncd/manage";
// The answer and the vector have whole cache lines of their own.
static struct {
	u32 out[8];
	ioctlv v[1];
	u8 pad[32 - sizeof(ioctlv)];
} ATTRIBUTE_ALIGN(32) io;

static void answered(s32 link, s32 ncd) {
	answer_link = link;
	answer_ncd = ncd;
	state = ASK_DONE;
}

// The callbacks run in the IPC interrupt.
static s32 on_close(s32 res, void *arg) {
	(void) res;
	(void) arg;
	return 0;
}

static s32 on_status(s32 res, void *arg) {
	s32 ncd = 0, link = res;

	(void) arg;
	// Word 0 of the answer is NCD's result, word 1 the link status. libogc
	// has invalidated the buffer.
	if (res >= 0) {
		ncd = (s32) io.out[0];
		link = !ncd ? (s32) io.out[1] : ncd < 0 ? ncd : -ncd;
	}
	IOS_CloseAsync(manage_fd, on_close, NULL);
	answered(link, ncd);
	return 0;
}

static s32 on_open(s32 res, void *arg) {
	(void) arg;
	if (res < 0) {
		answered(res, 0);
		return 0;
	}
	manage_fd = res;
	memset(io.out, 0, sizeof(io.out));
	io.v[0].data = io.out;
	io.v[0].len = sizeof(io.out);
	res = IOS_IoctlvAsync(manage_fd, 7, 0, 1, io.v, on_status, NULL);
	if (res < 0) {
		IOS_CloseAsync(manage_fd, on_close, NULL);
		answered(res, 0);
	}
	return 0;
}

void netlink_ask(void) {
	s32 res;

	if (state == ASK_BUSY)
		return;
	asked_at = gettime();
	silence_logged = false;
	state = ASK_BUSY;
#ifdef HBC_TEST_NCD_SILENT
	// Test builds only: NCD never answers after the quick relaunches.
	if (netinit_relaunches() >= HBC_NET_FAST_RELAUNCHES &&
			netinit_relaunches() < HBC_TEST_NET_LOOP)
		return;
#endif
	res = IOS_OpenAsync(manage_path, 0, on_open, NULL);
	if (res < 0)
		answered(res, 0);
}

bool netlink_take(s32 *link, s32 *ncd) {
	if (state == ASK_BUSY && !silence_logged &&
			ticks_to_millisecs(gettime() - asked_at) >= HBC_NETLINK_TIMEOUT_MS) {
		silence_logged = true;
		netdiag_event("NCD link status: IOS has not answered in %u ms, going on without it",
			(unsigned) HBC_NETLINK_TIMEOUT_MS);
	}
	if (state != ASK_DONE)
		return false;
	*link = answer_link;
	*ncd = answer_ncd;
	state = ASK_IDLE;
	return true;
}

bool netlink_silent(void) {
	return state == ASK_BUSY &&
		ticks_to_millisecs(gettime() - asked_at) >= HBC_NETLINK_TIMEOUT_MS;
}

void netlink_wait(u32 ms) {
	u64 start = gettime();

	while (state == ASK_BUSY && ticks_to_millisecs(gettime() - start) < ms)
		usleep(1000);
}

s32 netlink_status(s32 *ncd) {
	s32 link;

	*ncd = 0;
	netlink_ask();
	while (state == ASK_BUSY &&
			ticks_to_millisecs(gettime() - asked_at) < HBC_NETLINK_TIMEOUT_MS)
		usleep(1000);
	return netlink_take(&link, ncd) ? link : -ETIMEDOUT;
}
