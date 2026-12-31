#include <errno.h>
#include <unistd.h>
#include <network.h>
#include <ogc/lwp_watchdog.h>

#include "netinit.h"
#include "netdiag.h"

// As found at boot, for HBCS; and the run of relaunches still going on.
static u32 boot_relaunches, streak;
// Fresh-IOS relaunches in a row that the gateway has not answered since
// (netprobe.h); cleared by an answer, not by the network merely coming up.
static u32 gateway_streak;
// A gateway known to answer, carried across a relaunch for it (record word 3).
static u32 boot_gateway, next_gateway;
// netinit_slow_poll: the network was up and listening since boot, and when it
// was last up, a button was last down and the last call was.
static bool settled;
static u64 slow_up_at, slow_input_at, slow_polled_at;

void netinit_boot(const netinit_record *found) {
	boot_relaunches = 0;
	if (found->magic == HBC_NETINIT_MAGIC &&
			found->check == (HBC_NETINIT_MAGIC ^ ~found->relaunches) &&
			found->relaunches < 1000)
		boot_relaunches = found->relaunches;
	boot_gateway = boot_relaunches ? found->reserved : 0;
	next_gateway = 0;
	streak = boot_relaunches;
	gateway_streak = boot_relaunches;
	settled = false;
	slow_up_at = slow_input_at = slow_polled_at = 0;
}

u32 netinit_relaunches(void) {
	return boot_relaunches;
}

bool netinit_fast(void) {
	return streak < HBC_NET_FAST_RELAUNCHES;
}

void netinit_up(void) {
	streak = 0;
}

void netinit_gateway_ok(void) {
	gateway_streak = 0;
}

bool netinit_gateway_relaunch(u32 gateway) {
	if (gateway_streak >= HBC_NET_FAST_RELAUNCHES)
		return false;
	streak = gateway_streak;
	next_gateway = gateway;
	return true;
}

bool netinit_reset_relaunch(void) {
	if (boot_relaunches >= HBC_NET_JOIN_RELAUNCHES)
		return false;
	streak = boot_relaunches;
	return true;
}

bool netinit_slow_poll(u64 now, bool up, bool input) {
	// A start that came up but never held has cleared streak, not the run.
	u32 run = !settled && boot_relaunches > streak ? boot_relaunches : streak;
	u32 pause = run <= HBC_NET_FAST_RELAUNCHES ? HBC_NET_SLOW_FIRST_MS :
		run == HBC_NET_FAST_RELAUNCHES + 1 ? 2 * HBC_NET_SLOW_FIRST_MS :
		HBC_NET_SLOW_MOST_MS;

	if (!slow_polled_at)
		slow_up_at = now;
	if (!slow_polled_at || input || ticks_to_millisecs(now - slow_polled_at) >= 1000)
		slow_input_at = now;
	slow_polled_at = now;
	if (up) {
		settled = true;
		slow_up_at = now;
		return false;
	}
	if (ticks_to_millisecs(now - slow_up_at) < pause ||
			ticks_to_millisecs(now - slow_input_at) < HBC_NET_SLOW_IDLE_MS)
		return false;
	netdiag_event("Network down %llu ms after %u relaunches in a row: slow fresh-IOS relaunch",
		(unsigned long long) ticks_to_millisecs(now - slow_up_at), (unsigned) run);
	streak = run;
	slow_up_at = now;
	return true;
}

u32 netinit_known_gateway(void) {
	return boot_gateway;
}

void netinit_next(netinit_record *out) {
	out->magic = HBC_NETINIT_MAGIC;
	out->relaunches = streak + 1;
	out->check = HBC_NETINIT_MAGIC ^ ~out->relaunches;
	out->reserved = next_gateway;
}

static void (*wait_poll)(void);
static u32 wait_poll_ms;

void netinit_set_poll(void (*poll)(void), u32 every_ms) {
	wait_poll = poll;
	wait_poll_ms = every_ms;
}

s32 netinit_wait(u64 started, u32 budget_ms, unsigned attempt,
		const volatile bool *stop, const volatile bool *restart) {
	u64 attempt_start = gettime(), busy_note = attempt_start, polled = attempt_start;
	s32 status;

	if (wait_poll)
		wait_poll();
	for (;;) {
		if (wait_poll && ticks_to_millisecs(gettime() - polled) >= wait_poll_ms) {
			polled = gettime();
			wait_poll();
		}
		if (*stop || *restart) {
			netdiag_event("INIT cancelled: stop=%d restart=%d", *stop, *restart);
			return -ECANCELED;
		}
		if (ticks_to_millisecs(gettime() - started) >= budget_ms) {
			netdiag_event("INIT deadline reached: %u ms", (unsigned) budget_ms);
			return -ETIMEDOUT;
		}
		status = net_get_status();
		if (status != -EBUSY)
			return status;
		if (ticks_to_millisecs(gettime() - busy_note) >= 5000) {
			netdiag_event("Still busy: attempt=%u elapsed=%llu ms", attempt,
				(unsigned long long) ticks_to_millisecs(gettime() - attempt_start));
			busy_note = gettime();
		}
		usleep(50 * 1000);
	}
}

bool netinit_join_retry(s32 status, bool joining, u32 elapsed_ms) {
	return status == -EMFILE && joining && elapsed_ms + HBC_NET_JOIN_PAUSE_MS < HBC_NET_JOIN_GRACE_MS;
}

bool netinit_retry(s32 status, bool fast) {
	if (status == -EAGAIN)
		return true;
	return status == -ETIMEDOUT && !fast;
}
