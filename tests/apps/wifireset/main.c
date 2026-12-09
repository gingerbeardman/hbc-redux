// Wi-Fi chip reset test: can a stuck Wi-Fi module be brought back without a
// power cycle?
//
// After a program switch the Wii's Wi-Fi sometimes stays "wireless down"
// (NCD link 4) until the power is cut, even for the System Menu. The chip
// keeps power through IOS reloads, so this asks IOS for the Wi-Fi's SD slot,
// /dev/sdio/slot1 (libogc's SD card is slot0, same requests), and resets it.
//
// It runs one script with no input, then goes back to HBC by itself:
//
//   1. start   NCD link, open slot1, the slot controller's registers
//   2. try     start the network (net_init, 20 s), then shut it down
//   3. If that failed, each of these then a try, stopping at the first that
//      brings the network up. IOS's Wi-Fi driver sets the chip up only when
//      IOS starts, so each ends in an IOS reload, as a program switch does:
//        off     slot power off, 1 s, reload IOS (the driver powers it)
//        offon   slot power off, 1 s, on, reload IOS
//      If it worked, "off" and a try, to see whether it is safe on a working
//      chip (a fix would do it on every exit).
//
// 0.1 on .247, stuck: slot1 opens; power control 0x00 (no bus power) with
// the card present and the clock on; IOCTL_SDIO_RESETCARD powers it (0x0f)
// but fails 0xC1000003 (it is the SD memory init, which SDIO cards do not
// answer), and the network still gets -24 in the same IOS.
//
// sd:/apps/wifireset/log.txt   everything shown, appended
// sd:/apps/wifireset/results.txt   one line per run, appended
//
// B, HOME, Start or Reset skips the rest and goes back to HBC. No agent: it
// would start the network itself.

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <fat.h>
#include <gccore.h>
#include <network.h>
#include <ogc/lwp_watchdog.h>

#define IOCTL_SDIO_WRITEHCREG 0x01
#define IOCTL_SDIO_READHCREG 0x02
#define IOCTL_SDIO_RESETCARD 0x04
#define IOCTL_SDIO_GETSTATUS 0x0B

#define HCR_PRESENTSTATE 0x24
#define HCR_HOSTCONTROL 0x28
#define HCR_POWERCONTROL 0x29
#define HCR_CLOCKCONTROL 0x2c
#define HCR_CAPABILITIES 0x40

#define TRY_MS 20000
#define LEAVE_MS 10000

static FILE *logf;
// Everything shown, kept in memory too: on 0.6 nothing reached the card
// after slot1 was opened (the app ran on to its countdown), so at the end
// the card is remounted and this is written out whole (log-run.txt).
static char ram_log[48 * 1024];
static u32 ram_len;
static bool sd_failed;
static volatile bool leave;
static char result[512];
static const char *last_step = "start";

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
	char t[256];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(t, sizeof(t), fmt, ap);
	va_end(ap);
	printf("%s", t);
	{
		int n = snprintf(ram_log + ram_len, sizeof(ram_log) - ram_len, "+%u ms %s",
			(unsigned) ticks_to_millisecs(gettime()), t);
		if (n > 0 && ram_len + n < sizeof(ram_log))
			ram_len += n;
	}
	if (logf && !sd_failed) {
		fprintf(logf, "+%u ms %s", (unsigned) ticks_to_millisecs(gettime()), t);
		// Onto the card now: a run that hangs or ends in a power cycle
		// still leaves its log (libfat writes the entry on close or fsync).
		if (fflush(logf) || fsync(fileno(logf)) < 0) {
			sd_failed = true;
			printf("(SD card writes failing from here: the log is kept in memory)\n");
		}
	}
}

// The one-line result, built up as the script goes.
static void note(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void note(const char *fmt, ...) {
	size_t n = strlen(result);
	va_list ap;

	if (n >= sizeof(result) - 2)
		return;
	va_start(ap, fmt);
	vsnprintf(result + n, sizeof(result) - n, fmt, ap);
	va_end(ap);
}

static u32 ms_since(u64 t0) {
	return (u32) ticks_to_millisecs(diff_ticks(t0, gettime()));
}

// Buttons that skip the rest of the script.
// No Wii Remotes: Bluetooth is one more IOS user, and the script needs no
// input. GameCube B or Start, or the Reset button.
static volatile bool reset_pressed, power_pressed;

static bool skip_pressed(void) {
	u32 p;

	PAD_ScanPads();
	p = PAD_ButtonsDown(0);
	if (p & (PAD_BUTTON_B | PAD_BUTTON_START)) {
		if (!leave)
			say("GameCube B/Start: skipping the rest\n");
		leave = true;
	}
	if (reset_pressed && !leave) {
		say("Reset button: skipping the rest\n");
		leave = true;
	}
	if (power_pressed && !leave) {
		say("Power button: skipping the rest\n");
		leave = true;
	}
	return leave;
}

// ---- IOS requests with a time limit -----------------------------------------

// Each request is sent async and waited for, up to IOS_WAIT_MS, with a line
// before and after in the log, so a request that blocks or crashes shows.
// A late answer to a request already given up on is told apart by its token.
#define IOS_WAIT_MS 5000
static volatile u32 async_token, async_done_token;
static volatile s32 async_res;
static bool ios_stuck;

static s32 async_cb(s32 r, void *usr) {
	if ((u32) usr == async_token) {
		async_res = r;
		async_done_token = (u32) usr;
	}
	return 0;
}

static void *async_begin(void) {
	return (void *) ++async_token;
}

static s32 async_wait(s32 sent, const char *what) {
	u64 t0 = gettime();

	last_step = what;
	if (sent < 0) {
		say("  %s: not sent (%d)\n", what, (int) sent);
		return sent;
	}
	while (async_done_token != async_token) {
		if (ms_since(t0) >= IOS_WAIT_MS) {
			say("  %s: NO ANSWER after %u ms\n", what, (unsigned) ms_since(t0));
			note(" TIMEOUT %s", what);
			ios_stuck = true;
			return -10000;
		}
		usleep(1000);
	}
	return async_res;
}

static s32 ios_open(const char *path, const char *what) {
	say("  > %s\n", what);
	return async_wait(IOS_OpenAsync(path, 0, async_cb, async_begin()), what);
}

static s32 ios_ioctl(s32 fd, s32 n, void *in, s32 in_len, void *out, s32 out_len, const char *what) {
	say("  > %s\n", what);
	return async_wait(IOS_IoctlAsync(fd, n, in, in_len, out, out_len, async_cb, async_begin()), what);
}

static s32 ios_ioctlv(s32 fd, s32 n, s32 cin, s32 cio, ioctlv *v, const char *what) {
	say("  > %s\n", what);
	return async_wait(IOS_IoctlvAsync(fd, n, cin, cio, v, async_cb, async_begin()), what);
}

static void ios_close(s32 fd, const char *what) {
	say("  > %s\n", what);
	async_wait(IOS_CloseAsync(fd, async_cb, async_begin()), what);
}

static const char *link_name(s32 link) {
	switch (link) {
	case 1: return "busy";
	case 2: return "none";
	case 3: return "wired";
	case 4: return "wireless down";
	case 5: return "wireless up";
	}
	return link < 0 ? "error" : "unknown";
}

// NCD's link status: /dev/net/ncd/manage ioctlv 7, as libogc's net_init
// asks first. Word 0 is NCD's result, word 1 the link.
static s32 ncd_link(void) {
	static char path[] ATTRIBUTE_ALIGN(32) = "/dev/net/ncd/manage";
	static struct {
		u32 out[8];
		ioctlv v[1];
	} ATTRIBUTE_ALIGN(32) io;
	s32 fd, res;

	fd = ios_open(path, "open NCD");
	if (fd < 0)
		return fd;
	memset(io.out, 0, sizeof(io.out));
	io.v[0].data = io.out;
	io.v[0].len = sizeof(io.out);
	DCFlushRange(&io, sizeof(io));
	res = ios_ioctlv(fd, 7, 0, 1, io.v, "NCD link status");
	DCInvalidateRange(io.out, sizeof(io.out));
	ios_close(fd, "close NCD");
	if (res < 0)
		return res;
	if (io.out[0])
		return -(s32) (io.out[0] & 0x7fffffff);
	return (s32) io.out[1];
}

static s32 show_link(const char *when) {
	s32 l = ncd_link();
	say("%s: NCD link %d (%s)\n", when, (int) l, link_name(l));
	return l;
}

// KD's NWC24 startup words, raw (HBC 1.16.8 logs the same after a -24):
// the call libogc's net_init makes, asked again to see both words.
static void kd_report(void) {
	static char path[] ATTRIBUTE_ALIGN(32) = "/dev/net/kd/request";
	static u32 out[8] ATTRIBUTE_ALIGN(32);
	s32 fd, r;

	fd = ios_open(path, "open KD");
	if (fd < 0) {
		say("KD: open %d\n", (int) fd);
		return;
	}
	memset(out, 0, sizeof(out));
	DCFlushRange(out, sizeof(out));
	r = ios_ioctl(fd, 6, NULL, 0, out, sizeof(out), "KD startup");
	DCInvalidateRange(out, sizeof(out));
	ios_close(fd, "close KD");
	say("KD: startup %d, words %d %d\n", (int) r, (int) (s32) out[0], (int) (s32) out[1]);
	note(" kd %d/%d", (int) (s32) out[0], (int) (s32) out[1]);
}

// ---- The Wi-Fi's SD slot ---------------------------------------------------

static s32 slot = -1;

static s32 hcr_get(u8 reg, u8 size, u32 *val) {
	static u32 q[6] ATTRIBUTE_ALIGN(32);
	static u32 v[8] ATTRIBUTE_ALIGN(32);
	s32 r;

	memset(q, 0, sizeof(q));
	q[0] = reg;
	q[3] = size;
	v[0] = 0;
	r = ios_ioctl(slot, IOCTL_SDIO_READHCREG, q, 24, v, sizeof(u32), "slot read register");
	*val = v[0];
	return r;
}

static s32 hcr_set(u8 reg, u8 size, u32 val) {
	static u32 q[6] ATTRIBUTE_ALIGN(32);

	memset(q, 0, sizeof(q));
	q[0] = reg;
	q[3] = size;
	q[4] = val;
	return ios_ioctl(slot, IOCTL_SDIO_WRITEHCREG, q, 24, NULL, 0, "slot write register");
}

static void show_slot(void) {
	static u32 st[8] ATTRIBUTE_ALIGN(32);
	u32 v;
	s32 r;

	if (slot < 0 || ios_stuck)
		return;
	r = ios_ioctl(slot, IOCTL_SDIO_GETSTATUS, NULL, 0, st, sizeof(u32), "slot status");
	say("  slot status %d: 0x%08x\n", (int) r, (unsigned) st[0]);
	r = hcr_get(HCR_PRESENTSTATE, 4, &v);
	say("  present state %d: 0x%08x\n", (int) r, (unsigned) v);
	r = hcr_get(HCR_HOSTCONTROL, 1, &v);
	say("  host control %d: 0x%02x\n", (int) r, (unsigned) v);
	r = hcr_get(HCR_POWERCONTROL, 1, &v);
	say("  power control %d: 0x%02x\n", (int) r, (unsigned) v);
	r = hcr_get(HCR_CLOCKCONTROL, 2, &v);
	say("  clock control %d: 0x%04x\n", (int) r, (unsigned) v);
	r = hcr_get(HCR_CAPABILITIES, 4, &v);
	say("  capabilities %d: 0x%08x\n", (int) r, (unsigned) v);
}

static void close_sd(void) {
	if (logf) {
		fclose(logf);
		logf = NULL;
	}
	fatUnmount("sd");
}

static void open_sd(void) {
	sd_failed = false;
	if (fatInitDefault())
		logf = fopen("sd:/apps/wifireset/log.txt", "a");
}

// Slot power off for 1 s (and back on if asked), then reload IOS so its
// Wi-Fi driver sets the chip up again. The SD card, the remotes and the
// slot handle all belong to the old IOS, so they are closed first.
static void off_and_reload(bool power_on) {
	static char slot1[] ATTRIBUTE_ALIGN(32) = "/dev/sdio/slot1";
	u32 pc = 0;
	s32 r, off, on = 0, ios = IOS_GetVersion();
	u64 t0;

	r = hcr_get(HCR_POWERCONTROL, 1, &pc);
	say("Power control was 0x%02x (%d)\n", (unsigned) pc, (int) r);
	off = hcr_set(HCR_POWERCONTROL, 1, 0);
	say("Power off: %d\n", (int) off);
	usleep(1000 * 1000);
	if (power_on) {
		on = hcr_set(HCR_POWERCONTROL, 1, 0x0f);
		say("Power on: %d\n", (int) on);
		usleep(200 * 1000);
	}
	note(" pc 0x%x off %d on %d", (unsigned) pc, (int) off, (int) on);
	say("Reloading IOS%d\n", (int) ios);
	ios_close(slot, "close slot1");
	slot = -1;
	close_sd();
	t0 = gettime();
	say("  > IOS_ReloadIOS(%d)\n", (int) ios);
	r = IOS_ReloadIOS(ios);
	open_sd();
	say("IOS reload: %d in %u ms, now IOS%d\n", (int) r, (unsigned) ms_since(t0), IOS_GetVersion());
	note(" reload %d", (int) r);
	slot = ios_open(slot1, "open slot1");
	say("Open %s: %d\n", slot1, (int) slot);
	show_slot();
}

// ---- The network -------------------------------------------------------------

// Start the network, then shut it down: true if it came up.
static bool try_network(void) {
	u64 t0 = gettime();
	s32 r, before = show_link("Before");
	bool up;

	last_step = "net_init";
	say("  > net_init_async\n");
	r = net_init_async(NULL, NULL);
	if (r >= 0 || r == -EBUSY)
		while ((r = net_get_status()) == -EBUSY && !skip_pressed() && ms_since(t0) < TRY_MS)
			usleep(50 * 1000);
	up = r == 0;
	if (up) {
		struct in_addr ip = { net_gethostip() };
		say("NETWORK UP in %u ms at %s\n", (unsigned) ms_since(t0), inet_ntoa(ip));
	} else {
		say("Network failed: %d after %u ms\n", (int) r, (unsigned) ms_since(t0));
	}
	note(" link %d net %s %u ms", (int) before, up ? "UP" : "FAIL", (unsigned) ms_since(t0));
	if (!up) {
		note("(%d)", (int) r);
		kd_report();
	}
	show_link("After");
	last_step = "net_deinit";
	say("  > net_deinit\n");
	net_deinit();
	say("Network shut down\n\n");
	return up;
}

// ---- Leaving: the shutdown libogc's net_deinit leaves out ----------------------
//
// 0.9 on .247: launched without an IOS reload, the network worked in the app
// at once (up in 69 ms: IOS still had HBC's connection), but HBC got -24
// after the app's exit (the stub's title launch reloads IOS). Launched with
// HBC's reload, it failed in the app. So any IOS reload while IOS still has
// the Wi-Fi connected leaves it stuck. net_deinit only closes /dev/net/ip/top;
// libogc's net_wc24cleanup (KD ioctl 7, the counterpart of the start-up's
// ioctl 6) is never called by HBC or wiip. This sends it before the exit
// and watches whether IOS takes the link down.
static void exit_cleanup(void) {
	static char path[] ATTRIBUTE_ALIGN(32) = "/dev/net/kd/request";
	static u32 out[8] ATTRIBUTE_ALIGN(32);
	s32 fd, r = -1, first, l, last;
	u64 t0;

	say("\n== Exit cleanup: KD ioctl 7 (net_wc24cleanup) ==\n");
	first = last = ncd_link();
	say("Link before: %d (%s)\n", (int) first, link_name(first));
	fd = ios_open(path, "open KD");
	if (fd >= 0) {
		memset(out, 0, sizeof(out));
		DCFlushRange(out, sizeof(out));
		r = ios_ioctl(fd, 7, NULL, 0, out, sizeof(out), "KD cleanup");
		DCInvalidateRange(out, sizeof(out));
		say("KD cleanup: %d, words %d %d\n", (int) r, (int) (s32) out[0], (int) (s32) out[1]);
		ios_close(fd, "close KD");
	}
	t0 = gettime();
	while (ms_since(t0) < 5000 && !ios_stuck) {
		usleep(250 * 1000);
		l = ncd_link();
		if (l != last) {
			say("Link at %u ms: %d (%s)\n", (unsigned) ms_since(t0), (int) l, link_name(l));
			last = l;
		}
	}
	say("Link after 5 s: %d (%s)\n", (int) last, link_name(last));
	note(" | exit kd7 %d/%d link %d->%d", (int) r, (int) (s32) out[0], (int) first, (int) last);
}

// ---- Main --------------------------------------------------------------------

static void on_reset(u32 irq, void *ctx) {
	(void) irq;
	(void) ctx;
	reset_pressed = true;
}

static void on_power(void) {
	power_pressed = true;
}

// ---- How the app ends ----------------------------------------------------------
//
// Every way out leaves a line: exit() and abort() are wrapped (-Wl,--wrap)
// to log who called them (look the address up in wifireset-0.10.elf), the
// atexit handler and libogc's reset functions log as they run. A crash shows
// libogc's crash screen and waits for Reset or GameCube Z; the log then ends
// on the request it was in. No "exit" line and no crash screen: the whole
// Wii restarted (an IOS crash), and HBC's log says so with a fresh boot.

void __real_exit(int code) __attribute__((noreturn));
void __wrap_exit(int code) {
	say("exit(%d) called from %p, last step: %s\n", code, __builtin_return_address(0), last_step);
	__real_exit(code);
}

void __real_abort(void) __attribute__((noreturn));
void __wrap_abort(void) {
	say("abort() called from %p, last step: %s\n", __builtin_return_address(0), last_step);
	__real_abort();
}

static void at_exit(void) {
	say("atexit: handlers running, last step: %s\n", last_step);
	if (logf) {
		fclose(logf);
		logf = NULL;
	}
}

static s32 on_system_reset(s32 final) {
	// Called from exit() and SYS_ResetSystem(); the card may be gone by
	// final, so only the first call writes.
	if (!final)
		say("reset function: leaving for the reload stub\n");
	return 1;
}

static sys_resetinfo reset_info = { {}, on_system_reset, 1 };

// What the app was started with and where it can return to.
static void show_context(int argc, char **argv) {
	int i;

	say("Built %s %s\n", __DATE__, __TIME__);
	say("argc %d", argc);
	for (i = 0; i < argc && i < 4; ++i)
		say(" [%s]", argv[i] ? argv[i] : "(null)");
	say("\n");
	say("AHBPROT 0x%08x, reload stub %s\n", (unsigned) *(volatile u32 *) 0xcd800064,
		!memcmp((void *) 0x80001804, "STUBHAXX", 8) ? "present (STUBHAXX)" : "missing");
	say("MEM1 free %u KiB, MEM2 free %u KiB\n",
		(unsigned) (((u32) SYS_GetArena1Hi() - (u32) SYS_GetArena1Lo()) >> 10),
		(unsigned) (((u32) SYS_GetArena2Hi() - (u32) SYS_GetArena2Lo()) >> 10));
}

static int next_run(void) {
	FILE *f = fopen("sd:/apps/wifireset/results.txt", "r");
	char line[600];
	int n = 0;

	if (f) {
		while (fgets(line, sizeof(line), f))
			if (!strncmp(line, "run ", 4))
				n++;
		fclose(f);
	}
	return n + 1;
}

// Wait for IOS's network side to come up after the launch's IOS reload (NCD
// answers -6 until it has), so the first try measures the Wi-Fi, not the
// start-up.
static s32 wait_ncd(void) {
	u64 t0 = gettime();
	s32 l;

	while ((l = ncd_link()) == -6 && !skip_pressed() && ms_since(t0) < 15000)
		usleep(250 * 1000);
	say("NCD ready after %u ms: link %d (%s)\n", (unsigned) ms_since(t0), (int) l, link_name(l));
	note(" ncd %u ms link %d", (unsigned) ms_since(t0), (int) l);
	return l;
}

static void open_slot(void) {
	static char slot1[] ATTRIBUTE_ALIGN(32) = "/dev/sdio/slot1";
	u32 pc = 0;

	slot = ios_open(slot1, "open slot1");
	say("Open %s: %d\n", slot1, (int) slot);
	note(" slot1 %d", (int) slot);
	if (slot < 0 || ios_stuck)
		return;
	show_slot();
	hcr_get(HCR_POWERCONTROL, 1, &pc);
	note(" power 0x%02x", (unsigned) pc);
}

// 0.6 on .247: opening slot1 while the Wi-Fi driver had the chip (network
// working) restarted the whole Wii at once (no timeout, no exit; HBC back
// 31 s later, stuck). So the slot is only opened once the network has
// failed twice, when the driver has given up on it.
static void script(void) {
	bool up;

	show_link("At start");
	wait_ncd();
	if (leave)
		return;
	say("\n== 1. Try the network ==\n");
	note(" | try");
	up = try_network();
	if (leave)
		return;
	say("== 2. Try again ==\n");
	note(" | again");
	try_network();
	// 0.8: opening slot1 stops SD card writes for the rest of the run, so
	// the slot is no longer touched at all.
}

int main(int argc, char **argv) {
	GXRModeObj *rmode;
	void *xfb;
	FILE *res;
	u64 t0;
	int run = 0;

	VIDEO_Init();
	rmode = VIDEO_GetPreferredMode(NULL);
	xfb = MEM_K0_TO_K1(SYS_AllocateFramebuffer(rmode));
	console_init(xfb, 20, 20, rmode->fbWidth, rmode->xfbHeight, rmode->fbWidth * VI_DISPLAY_PIX_SZ);
	VIDEO_Configure(rmode);
	VIDEO_SetNextFramebuffer(xfb);
	VIDEO_SetBlack(false);
	VIDEO_Flush();
	VIDEO_WaitVSync();
	if (rmode->viTVMode & VI_NON_INTERLACE)
		VIDEO_WaitVSync();

	PAD_Init();
	SYS_SetResetCallback(on_reset);
	SYS_SetPowerCallback(on_power);
	SYS_RegisterResetFunc(&reset_info);
	atexit(at_exit);

	if (fatInitDefault()) {
		mkdir("sd:/apps/wifireset", 0777);
		run = next_run();
		logf = fopen("sd:/apps/wifireset/log.txt", "a");
	}
	say("\n\nWi-Fi chip reset test 0.10, run %d, IOS%d v%d, time %lld\n", run, IOS_GetVersion(),
		IOS_GetRevision(), (long long) time(NULL));
	snprintf(result, sizeof(result), "run %d time %lld IOS%d AHBPROT %s %s", run, (long long) time(NULL),
		IOS_GetVersion(), *(volatile u32 *) 0xcd800064 ? "open" : "closed",
		argc > 0 && argv[0] ? argv[0] : "?");
	show_context(argc, argv);

	// The line so far, before anything that might hang.
	if (run && (res = fopen("sd:/apps/wifireset/results.txt", "a"))) {
		fprintf(res, "started %s\n", result);
		fclose(res);
	}
	script();
	if (leave)
		note(" | skipped");

	if (!leave)
		exit_cleanup();
	if (sd_failed)
		note(" | sd writes failed");
	say("RESULT: %s\n", result);
	// Close the slot and remount the card before writing the results.
	if (slot >= 0 && !ios_stuck)
		ios_close(slot, "close slot1");
	slot = -1;
	close_sd();
	open_sd();
	if ((res = fopen("sd:/apps/wifireset/results.txt", "a"))) {
		fprintf(res, "%s\n", result);
		fclose(res);
		printf("Results written\n");
	} else {
		printf("Could not write results.txt\n");
	}
	if ((res = fopen("sd:/apps/wifireset/log-run.txt", "a"))) {
		fwrite(ram_log, 1, ram_len, res);
		fclose(res);
		printf("Full log written to log-run.txt\n");
	} else {
		printf("Could not write log-run.txt\n");
	}

	last_step = "countdown";
	say("\nBack to HBC in %d s (GameCube B or Reset now)\n", LEAVE_MS / 1000);
	t0 = gettime();
	while (!skip_pressed() && ms_since(t0) < LEAVE_MS)
		VIDEO_WaitVSync();

	last_step = "leaving";
	say("Leaving for HBC\n");
	if (slot >= 0 && !ios_stuck)
		ios_close(slot, "close slot1");
	// at_exit closes the log; libfat flushes the card at exit.
	return 0;
}
