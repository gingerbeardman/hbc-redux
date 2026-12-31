#ifndef _EXITGUARD_H_
#define _EXITGUARD_H_

#include <gctypes.h>

// HBC's way out once its log is closed: the card, video, menu and settings
// are let go one after another, and some of those ask IOS and wait for the
// answer. The guard gives them EXITGUARD_MS in all. After that it notes the
// step and starts the installed HBC again with a fresh IOS, instead of
// leaving the TV black for good.
#define EXITGUARD_MS 20000u

// Past the netinit record (netinit.h) and the stub's (stub.c); it outlives the
// restart.
#define HBC_EXITGUARD_ADDR 0x918011c0
#define HBC_EXITGUARD_MAGIC 0x48424358 /* 'HBCX' */

// At boot, before the network log starts: the step the last exit was stuck
// in, or NULL. Reads the record once and clears it.
const char *exitguard_boot(void);

void exitguard_start(void);
// name: a string constant.
void exitguard_step(const char *name);
// Everything is let go: what follows leaves HBC.
void exitguard_stop(void);

#endif
