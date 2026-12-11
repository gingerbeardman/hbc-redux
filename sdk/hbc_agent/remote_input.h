/* The HBCI state machine (agent.c): HBCI snapshots in, one frame out per
 * hbc_agent_input_poll(). Pure; the caller serializes push and poll.
 * tests/host/test_remote_input.py runs it on the PC. */
#ifndef AGENT_REMOTE_INPUT_H
#define AGENT_REMOTE_INPUT_H
#include "hbc_remote_input.h"
#include <string.h>
#define REMOTE_QUEUE 32
#define REMOTE_TIMEOUT_MS 500u

typedef struct { uint16_t x, y, buttons; bool pointing; } remote_frame;
typedef struct {
	remote_frame queue[REMOTE_QUEUE], current;
	unsigned head, count;
	uint32_t updated;
	bool active;
} remote_state;

/* 0 success, -1 invalid, -2 full. Explicit disconnect always succeeds. */
static inline int remote_push(remote_state *s, const uint8_t *h, uint32_t now) {
	remote_frame f;
	unsigned tail;
	if (h[4] != 1 || (h[5] & ~3u) || h[12] || h[13] || h[14] || h[15])
		return -1;
	f.x = (h[6] << 8) | h[7]; f.y = (h[8] << 8) | h[9];
	f.buttons = (h[10] << 8) | h[11]; f.pointing = (h[5] & 1) != 0;
	if (f.buttons & ~HBC_INPUT_BUTTONS) return -1;
	if (h[5] & 2) {
		if (h[5] != 2 || f.buttons) return -1;
		s->active = false; s->count = 0;
		return 0;
	}
	if (!s->active || (uint32_t)(now - s->updated) >= REMOTE_TIMEOUT_MS) {
		s->count = 0;
		/* Deliver a release before a renewed session, even if no frame was
		 * polled during the gap. */
		if (s->current.buttons) {
			remote_frame released = {0};
			s->queue[s->head] = released;
			s->count = 1;
		}
	}
	/* Coalesce motion, but never move the coordinates of a button edge. */
	tail = (s->head + s->count - 1) % REMOTE_QUEUE;
	if (s->count && s->queue[tail].buttons == f.buttons &&
		(s->count == 1 ? s->current.buttons :
		 s->queue[(tail + REMOTE_QUEUE - 1) % REMOTE_QUEUE].buttons) == f.buttons) {
		s->queue[tail] = f;
	} else {
		if (s->count == REMOTE_QUEUE) return -2;
		s->queue[(s->head + s->count++) % REMOTE_QUEUE] = f;
	}
	s->active = true; s->updated = now;
	return 0;
}

static inline void remote_poll(remote_state *s, uint32_t now, hbc_remote_input *out) {
	uint16_t before = s->current.buttons;
	if (!s->active || (uint32_t)(now - s->updated) >= REMOTE_TIMEOUT_MS) {
		s->active = false; s->count = 0;
		memset(&s->current, 0, sizeof(s->current));
	} else if (s->count) {
		s->current = s->queue[s->head];
		s->head = (s->head + 1) % REMOTE_QUEUE; s->count--;
	}
	out->x = s->current.x; out->y = s->current.y;
	out->held = s->current.buttons;
	out->down = out->held & ~before; out->up = before & ~out->held;
	out->active = s->active; out->pointing = s->active && s->current.pointing;
}
#endif
