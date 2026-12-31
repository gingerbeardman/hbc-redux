/*
 *  Copyright (C) 2008 dhewg, #wiidev efnet
 *  Copyright (C) 2008 marcan, #wiidev efnet
 *
 *  this file is part of the Homebrew Channel
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

#include "system.h"
#include "stub_debug.h"
#include "usb.h"
#include "ios.h"
#include "cache.h"
#include "../config.h"

#define IOCTL_ES_LAUNCH					0x08
#define IOCTL_ES_OPENCONTENT			0x09
#define IOCTL_ES_READCONTENT			0x0A
#define IOCTL_ES_CLOSECONTENT			0x0B
#define IOCTL_ES_GETVIEWCNT				0x12
#define IOCTL_ES_GETVIEWS				0x13
#define IOCTL_ES_GETTITLEID				0x20

struct ioctlv vecs[3] __attribute__((aligned(32)));

u64 *conf_magic = STUB_ADDR_MAGIC;
u64 *conf_titleID = STUB_ADDR_TITLE;

int es_fd;

s32 IOS_GetVersion();

static u64 xtitleID __attribute__((aligned(32)));
static u32 cntviews __attribute__((aligned(32)));
static u8 tikviews[0xd8*4] __attribute__((aligned(32)));

// The title's ticket views into tikviews: the count, or an error.
static int GetViews(u64 titleID) {
	int ret;

	xtitleID = titleID;
	debug_string("\n\rGetTicketViewCount: ");
	vecs[0].data = &xtitleID;
	vecs[0].len = 8;
	vecs[1].data = &cntviews;
	vecs[1].len = 4;
	ret = ios_ioctlv(es_fd, IOCTL_ES_GETVIEWCNT, 1, 1, vecs);
	debug_uint(ret);
	debug_string(", views: ");
	debug_uint(cntviews);
	debug_string("\n\r");
	if(ret<0) return ret;
	if(cntviews>4) return -1;

	debug_string("GetTicketViews: ");
	vecs[0].data = &xtitleID;
	vecs[0].len = 8;
	vecs[1].data = &cntviews;
	vecs[1].len = 4;
	vecs[2].data = tikviews;
	vecs[2].len = 0xd8*cntviews;
	ret = ios_ioctlv(es_fd, IOCTL_ES_GETVIEWS, 2, 1, vecs);
	debug_uint(ret);
	debug_string("\n\r");
	if(ret<0) return ret;
	return cntviews;
}

int LaunchTitle(u64 titleID) {
	int ret;

	debug_string("LaunchTitle: ");
	debug_uint(titleID>>32);
	debug_string("-");
	debug_uint(titleID&0xFFFFFFFF);

	ret = GetViews(titleID);
	if(ret<0) return ret;
	debug_string("Attempting to launch...\n\r");
	vecs[0].data = &xtitleID;
	vecs[0].len = 8;
	vecs[1].data = tikviews;
	vecs[1].len = 0xd8;
	ret = ios_ioctlvreboot(es_fd, IOCTL_ES_LAUNCH, 2, 0, vecs);
	if(ret < 0) {
		debug_string("Launch failed: ");
		debug_uint(ret);
		debug_string("\r\n");
	}
	return ret;
}

#if HBC_WARM_RETURN
// ---- Warm return -------------------------------------------------------
//
// HBC's DOL is content 1 of its title. ES reads it from NAND (decrypted)
// into MEM2, then warm_go (warm_asm.S) copies its sections into MEM1, where
// this stub's own stack and buffers are (from 0x80005000), and jumps to it:
// after the last IOS request, with registers only. HBC then starts as an
// app HBC launched would, in the same IOS, with its NAND identity.

#define WARM_SCRATCH 0x91000000	// MEM2, below IOS's area at 0x933E0000
#define WARM_MAX 0x400000
#define WARM_CHUNK 0x10000

// How this return went, for HBC to log (config.h).
#define WAY ((volatile u32 *) (HBC_RETURN_ADDR | 0x40000000))	// uncached

extern void warm_go(const u32 *dol) __attribute__((noreturn));

static u32 es_word __attribute__((aligned(32)));

static int es_word_call(u32 n, u32 word, void *out, u32 out_len) {
	es_word = word;
	vecs[0].data = &es_word;
	vecs[0].len = 4;
	vecs[1].data = out;
	vecs[1].len = out_len;
	return ios_ioctlv(es_fd, n, 1, out ? 1 : 0, vecs);
}

// Most apps leave without libogc's USB_Deinitialize: IOS still holds their wait
// for a device change after their connections are closed, and HBC's own shutdown
// of USB in the same IOS may then never be answered (6 of 8 on a real Wii), so
// that HBC hangs as it starts the next app. Opening USB and shutting it down
// here ends that, where the wait has a limit. Returns how many calls got no
// answer: then HBC must not start in this IOS.
#define USBV5_SHUTDOWN 2

static int EndUSB(void) {
	static const char *const path[2] = { "/dev/usb/hid", "/dev/usb/ven" };
	int i, fd, stuck = 0;

	for(i = 0; i < 2; i++) {
		fd = ios_open(path[i], 0);
		if(fd == IOS_ETIMEOUT) stuck++;
		if(fd < 0) continue;
		if(ios_ioctl(fd, USBV5_SHUTDOWN, 0, 0) == IOS_ETIMEOUT ||
		   ios_close(fd) == IOS_ETIMEOUT) stuck++;
	}
	return stuck;
}

static void WarmReturn(u64 titleID) {
	u32 *dol = (u32 *) WARM_SCRATCH;
	u32 pos;
	int cfd, ret;

	debug_string("Warm return: GetTitleID: ");
	vecs[0].data = &xtitleID;
	vecs[0].len = 8;
	ret = ios_ioctlv(es_fd, IOCTL_ES_GETTITLEID, 0, 1, vecs);
	debug_uint(ret);
	debug_string("\n\r");
	WAY[1] = 2;
	WAY[2] = ret < 0 ? (u32) ret : (u32) xtitleID;
	// Not HBC's title: IOS was reloaded since HBC ran, so an ES launch.
	if(ret < 0 || xtitleID != titleID) return;

	// Content index 1, the DOL, as the running title's own. Not
	// OpenTitleContent: ES refuses HBC that (-1026, access rights).
	cfd = es_word_call(IOCTL_ES_OPENCONTENT, 1, 0, 0);
	debug_string("OpenContent: ");
	debug_uint(cfd);
	debug_string("\n\r");
	WAY[1] = 3;
	WAY[2] = cfd;
	if(cfd < 0) return;

	// To the end of the content: ES reads less than asked there.
	pos = 0;
	do {
		ret = es_word_call(IOCTL_ES_READCONTENT, cfd, (u8 *) dol + pos, WARM_CHUNK);
		if(ret > 0) pos += ret;
	} while(ret == WARM_CHUNK && pos < WARM_MAX);
	es_word_call(IOCTL_ES_CLOSECONTENT, cfd, 0, 0);
	debug_string("Read: ");
	debug_uint(pos);
	debug_string("\n\r");
	// A whole DOL: its entry in MEM1 above the stub's area.
	if(ret < 0 || ret == WARM_CHUNK || pos < 0x100 ||
	   dol[56] < 0x80003000 || dol[56] >= 0x81800000) return;

	WAY[1] = 9;
	WAY[2] = pos;
	ios_close(es_fd);
	debug_string("Starting HBC in this IOS\n\r");
	warm_go((const u32 *) (WARM_SCRATCH | 0x40000000));	// uncached view
}
#endif

s32 IOS_GetVersion()
{
	u32 vercode;
	u16 version;
	DCInvalidateRange((void*)0x80003140,8);
	vercode = *((u32*)0x80003140);
	version = vercode >> 16;
	if(version == 0) return -1;
	if(version > 0xff) return -1;
	return version;
}

void printversion(void) {
	debug_string("IOS version: ");
	debug_uint(IOS_GetVersion());
	debug_string("\n\r");
}

int es_init(void) {
	debug_string("Opening /dev/es: ");
	es_fd = ios_open("/dev/es", 0);
	debug_uint(es_fd);
	debug_string("\n\r");
	return es_fd;
}


void _main (void) {
		int iosver;
		u64 titleID = MY_TITLEID;
#if HBC_WARM_RETURN
		int warm;
#endif
		
        debug_string("\n\rHomebrew Channel stub code\n\r");
		
		if(*conf_magic == STUB_MAGIC) titleID = *conf_titleID;
			
		ios_flush();
#if HBC_WARM_RETURN
		// A return in this IOS needs one that answers. USB's version 5 hosts
		// are IOS58's; HBC uses no USB host in another IOS.
		warm = *STUB_ADDR_WARM == STUB_WARM_MAGIC && titleID == MY_TITLEID;
		if(ios_close_all()) warm = 0;
		WAY[3] = warm && IOS_GetVersion() == 58 ? EndUSB() : 0;
		if(WAY[3]) warm = 0;
#else
		ios_close_all();
#endif

		if(es_init() < 0) goto fail;

#if HBC_WARM_RETURN
		// Back only on failure, before anything is overwritten.
		WAY[0] = STUB_WARM_MAGIC;
		WAY[1] = 1;
		WAY[2] = *STUB_ADDR_WARM;
		if(warm)
			WarmReturn(titleID);
#endif

		iosver = STUB_LOAD_IOS_VERSION;
		if(iosver < 0)
			iosver = 21; //bah
		if(iosver != IOS_GetVersion()) {
			printversion();
			debug_string("\n\rReloading IOS...\n\r");
			LaunchTitle(0x0000000100000000LL | iosver);
			printversion();
			if(es_init() < 0) goto fail;
		}
		debug_string("\n\rLoading requested channel...\n\r");
		LaunchTitle(titleID);
		// if fail, try system menu
		debug_string("\n\rChannel load failed, trying with system menu...\n\r");
		LaunchTitle(0x0000000100000002LL);
		printversion();

fail:
		debug_string("FAILURE\n\r");
		ios_last_resort();
		while(1);
}

