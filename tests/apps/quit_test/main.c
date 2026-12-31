// Quit test: leaves as an app that keeps HBC's IOS does (<no_ios_reload/>).
//
// Uses the network for about 25 s, notes in sd:/hbc-quit-test.txt whether the
// router answers, and leaves by itself through HBC's reload stub. It never calls
// USB_Deinitialize, as most apps do not: HBC must clear that up itself.
// tests/dolphin/dolphin_warm_return.py runs it in Dolphin.
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fat.h>
#include <gccore.h>
#include <network.h>
#include <ogc/machine/processor.h>
#include <wiiuse/wpad.h>
#include "hbc_agent.h"

extern void __reload(void);
static u8 stub[0x1800] ATTRIBUTE_ALIGN(32);
static int have_stub;

static void to_hbc(void) {
	GX_AbortFrame();
	if (!have_stub) return;
	hbc_agent_stop();
	SYS_ResetSystem(SYS_SHUTDOWN, 0, 0);
	DCFlushRange((void *) 0x90000000, 0x033e0000);
	DCFlushRange((void *) 0x80000000, 0x01800000);
	memcpy((void *) 0x80001800, stub, sizeof stub);
	DCFlushRange((void *) 0x80001800, sizeof stub);
	ICInvalidateRange((void *) 0x80001800, sizeof stub);
	__reload();
}

static u32 gateway;

// Router port 80, non-blocking, 3 s: 0 or refused = reachable.
static s32 router(void) {
	struct sockaddr_in sa;
	s32 s = net_socket(PF_INET, SOCK_STREAM, 0), r = -1, i;
	if (s < 0) return s;
	net_fcntl(s, F_SETFL, net_fcntl(s, F_GETFL, 0) | 4);
	memset(&sa, 0, sizeof sa);
	sa.sin_family = AF_INET; sa.sin_len = sizeof sa; sa.sin_port = htons(80);
	sa.sin_addr.s_addr = gateway;
	for (i = 0; i < 60; ++i) {
		r = net_connect(s, (struct sockaddr *) &sa, sizeof sa);
		if (r != -EINPROGRESS && r != -EALREADY) break;
		usleep(50000);
	}
	net_close(s);
	return r;
}

int main(void) {
	static const hbc_agent_config cfg = { .name = "hbc-quit-test", .app_polls_exit = true };
	GXRModeObj *rm;
	s32 up, r[5];
	int i;
	FILE *f;
	bool fat;

	VIDEO_Init();
	rm = VIDEO_GetPreferredMode(NULL);
	void *fb = MEM_K0_TO_K1(SYS_AllocateFramebuffer(rm));
	console_init(fb, 20, 20, rm->fbWidth, rm->xfbHeight, rm->fbWidth * VI_DISPLAY_PIX_SZ);
	VIDEO_Configure(rm); VIDEO_SetNextFramebuffer(fb); VIDEO_SetBlack(FALSE); VIDEO_Flush(); VIDEO_WaitVSync();
	if (*(vu32 *) 0x80001804 == 0x53545542u && *(vu32 *) 0x80001808 == 0x48415858u) {
		memcpy(stub, (void *) 0x80001800, sizeof stub);
		have_stub = 1;
	}
	atexit(to_hbc);
	fat = fatInitDefault();
	WPAD_Init();
	hbc_agent_init(&cfg);
	printf("\n\nHBC quit test: leaves by itself in about 30 s\n");
	up = hbc_agent_net_wait(12000);
	if (up >= 0)
		gateway = (net_gethostip() & 0xffffff00) | 1;	// where home routers usually are
	for (i = 0; i < 5; ++i) {
		sleep(4);
		r[i] = up < 0 ? up : router();
		printf("router %d\n", (int) r[i]);
	}
	if (fat && (f = fopen("sd:/hbc-quit-test.txt", "a"))) {
		fprintf(f, "net_wait %d router %d %d %d %d %d stub %d\n", (int) up, (int) r[0], (int) r[1],
				(int) r[2], (int) r[3], (int) r[4], have_stub);
		fclose(f);
	}
	fatUnmount("sd:");
	exit(0);
}
