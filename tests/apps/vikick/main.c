// A video kick: does a real change of video mode wake a capture card
// that stopped seeing the Wii? (2026-12-13: a Hagibis on Wii 247's HDMI
// adapter reads nothing after the Wii is switched on; HBC's own start
// wakes it on Wii 224, not on 247.)
//
// usage (argv from Wiiload): vikick.dol [SECONDS]
//   Blank, 480i for SECONDS (default 2), then the preferred mode (480p
//   when set in Wii Settings) with a test screen for 10 s, then back to HBC.
//   Touches no file.

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <gccore.h>

static void *xfb;

static void show(GXRModeObj *m, const char *what) {
	VIDEO_SetBlack(true);
	VIDEO_Flush();
	VIDEO_WaitVSync();
	VIDEO_Configure(m);
	console_init(xfb, 40, 40, m->fbWidth, m->xfbHeight, m->fbWidth * VI_DISPLAY_PIX_SZ);
	VIDEO_ClearFrameBuffer(m, xfb, COLOR_BLACK);
	VIDEO_SetNextFramebuffer(xfb);
	VIDEO_SetBlack(false);
	VIDEO_Flush();
	VIDEO_WaitVSync();
	if (m->viTVMode & 1)
		VIDEO_WaitVSync();
	printf("\x1b[2;0Hvikick: %s (%u lines)\n", what, (unsigned) m->xfbHeight);
}

int main(int argc, char **argv) {
	int seconds = argc > 1 ? atoi(argv[1]) : 2;
	GXRModeObj *preferred;

	VIDEO_Init();
	preferred = VIDEO_GetPreferredMode(NULL);
	/* One framebuffer large enough for either mode. */
	xfb = MEM_K0_TO_K1(SYS_AllocateFramebuffer(&TVNtsc480IntDf));
	if (seconds < 1 || seconds > 30)
		seconds = 2;
	show(&TVNtsc480IntDf, "480i");
	sleep(seconds);
	show(preferred, preferred == &TVNtsc480IntDf ? "preferred (480i)" : "preferred");
	sleep(10);
	VIDEO_SetBlack(true);
	VIDEO_Flush();
	VIDEO_WaitVSync();
	return 0;
}
