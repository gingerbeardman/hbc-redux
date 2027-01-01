#ifndef HBC_SELFCHECK_H
#define HBC_SELFCHECK_H

// What the self-check (loader.c, selfcheck_poll) does with each result: pure
// decisions, no sockets, so tests/host/test_selfcheck.py runs them on the PC.
//
// While HBC is idle a check connects to HBC's own address and port, and the
// accept loop must take it within SELFCHECK_TIMEOUT_MS. A miss acts once the
// listener is proven, by a check that passed or an outside connection taken
// since the start: a fresh listener, then Restart network. Before anything
// has proven it, the first miss is only logged (a check 10 s after the start
// can miss while the PC is being served: 192.168.1.224, 1.16.12) and the
// second and third act the same way. 1.16.7 to 1.16.12 never acted before a
// pass, so a listener dead from the start stayed dark until a power cycle.
//
// An outside connection taken while a check is in flight means the listener
// works, so that check's miss does not count. A Wii whose IOS never answers
// a connect to itself would act again and again, so after SC_BLIND_MAX actions
// in a row with no check passing (counted across Restart network) the misses
// act slowly: Restart network after SC_SLOW_FIRST of them with no outside
// connection in between, then after twice as many, up to SC_SLOW_MAX.
//
// An outside connection after an action no check has passed since means the
// check cannot be trusted here: slow from then on, until one passes. On
// 192.168.1.247 (26.12.6, 2027-01-01) three such false alarms used up the
// actions, HBC then never acted again, and port 4299 stayed dead for 44
// minutes, until Restart network by hand.

#include <stdbool.h>
#include <stdint.h>

#define SC_BLIND_MAX 3
#define SC_SLOW_FIRST 4    // misses, one each 60 to 80 s: about 5 minutes
#define SC_SLOW_MAX 48     // about an hour

enum { SC_NONE, SC_RELISTEN, SC_RESTART };

// Why sc_fail answered as it did, for the log line.
enum {
	SC_WHY_ACT,        // acting (relisten or restart)
	SC_WHY_OUTSIDE,    // an outside connection was taken meanwhile: not counted
	SC_WHY_UNPROVEN,   // first miss with nothing proving the listener: logged only
	SC_WHY_SLOW,       // the first slow miss: logged only
	SC_WHY_QUIET,      // a later one: not logged
	SC_WHY_SLOW_ACT    // enough of them with no outside connection: a restart
};

typedef struct {
	// This start (sc_begin clears them).
	uint32_t passes;   // checks the accept loop took
	uint32_t misses;   // checks in a row with no answer
	bool outside;      // an outside connection taken since the start
	bool outside_now;  // one taken since the check in flight began
	// This boot (kept across Restart network).
	uint32_t blind;    // actions in a row with no check passing since
	bool acted;        // an action not yet followed by a pass
	bool doubt;        // an outside connection came after such an action
	bool slow_noted;
	uint32_t slow;     // slow misses since the last outside connection or restart
	uint32_t slow_at;  // how many of them act (0: SC_SLOW_FIRST)
} sc_state;

// A start (and every Restart network): nothing proven yet.
static inline void sc_begin(sc_state *s) {
	s->passes = 0;
	s->misses = 0;
	s->outside = false;
	s->outside_now = false;
}

// A check begins.
static inline void sc_started(sc_state *s) {
	s->outside_now = false;
}

// The accept loop took a connection from outside: the listener works.
static inline void sc_outside(sc_state *s) {
	s->outside = true;
	s->outside_now = true;
	s->misses = 0;
	s->slow = 0;
	s->slow_at = 0;
	if (s->acted)
		s->doubt = true;
}

// The accept loop took the check. True when it is worth a log line: the
// first pass of a start, or the first after an action.
static inline bool sc_pass(sc_state *s) {
	bool note = !s->passes || s->acted;

	s->passes++;
	s->misses = 0;
	s->blind = 0;
	s->acted = false;
	s->doubt = false;
	s->slow_noted = false;
	s->slow = 0;
	s->slow_at = 0;
	return note;
}

// A check got no answer. *why says why the answer is what it is.
static inline int sc_fail(sc_state *s, int *why) {
	bool proven = s->passes || s->outside;
	uint32_t act_at;

	if (s->outside_now) {
		s->outside_now = false;
		s->misses = 0;
		*why = SC_WHY_OUTSIDE;
		return SC_NONE;
	}
	s->misses++;
	if (s->doubt || s->blind >= SC_BLIND_MAX) {
		if (!s->slow_at)
			s->slow_at = SC_SLOW_FIRST;
		if (++s->slow < s->slow_at) {
			*why = s->slow_noted ? SC_WHY_QUIET : SC_WHY_SLOW;
			s->slow_noted = true;
			return SC_NONE;
		}
		s->slow = 0;
		s->slow_at = s->slow_at * 2 > SC_SLOW_MAX ? SC_SLOW_MAX : s->slow_at * 2;
		s->acted = true;
		*why = SC_WHY_SLOW_ACT;
		return SC_RESTART;
	}
	act_at = proven ? 1 : 2;
	if (s->misses < act_at) {
		*why = SC_WHY_UNPROVEN;
		return SC_NONE;
	}
	s->blind++;
	s->acted = true;
	*why = SC_WHY_ACT;
	return s->misses > act_at ? SC_RESTART : SC_RELISTEN;
}

#endif
