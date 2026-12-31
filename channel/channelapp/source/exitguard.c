#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <ogcsys.h>

#include "../config.h"
#include "exitguard.h"
#include "panic.h"

#define STACK 4096
#define POLL_MS 50

typedef struct {
	u32 magic;
	u32 check;       // magic ^ ~the name's first word
	char step[24];
} record;

static u8 stack[STACK] ATTRIBUTE_ALIGN(32);
static const char *volatile step = "start";
static volatile bool done;

static u32 check_of(const record *r) {
	u32 first;

	memcpy(&first, r->step, sizeof(first));
	return r->magic ^ ~first;
}

const char *exitguard_boot(void) {
	static record r;
	record *rec = (record *) HBC_EXITGUARD_ADDR;

	DCInvalidateRange(rec, sizeof(*rec));
	memcpy(&r, rec, sizeof(r));
	memset(rec, 0, sizeof(*rec));
	DCFlushRange(rec, sizeof(*rec));
	r.step[sizeof(r.step) - 1] = 0;
	return r.magic == HBC_EXITGUARD_MAGIC && r.check == check_of(&r) ? r.step : NULL;
}

static void *guard(void *arg) {
	u32 ms;

	(void) arg;
	for (ms = 0; ms < EXITGUARD_MS; ms += POLL_MS) {
		usleep(POLL_MS * 1000);
		if (done)
			return NULL;
	}
	{
		record *rec = (record *) HBC_EXITGUARD_ADDR;

		memset(rec, 0, sizeof(*rec));
		snprintf(rec->step, sizeof(rec->step), "%s", step);
		rec->magic = HBC_EXITGUARD_MAGIC;
		rec->check = check_of(rec);
		DCFlushRange(rec, sizeof(*rec));
	}
	panic_restart_hbc();
	return NULL;
}

void exitguard_start(void) {
	lwp_t t;

	LWP_CreateThread(&t, guard, NULL, stack, sizeof(stack), LWP_PRIO_HIGHEST);
}

void exitguard_step(const char *name) {
	step = name;
}

void exitguard_stop(void) {
	done = true;
}
