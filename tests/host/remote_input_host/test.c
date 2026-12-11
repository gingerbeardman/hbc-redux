/* The HBCI state machine (sdk/hbc_agent/remote_input.h) on the PC, for
 * tests/host/test_remote_input.py. */
#include <assert.h>
#include <stdio.h>
#include "remote_input.h"
static uint8_t h[16] = {'H','B','C','I',1,1};
static int push(remote_state *s, unsigned x, unsigned buttons, uint32_t t) {
	h[6] = x >> 8; h[7] = x; h[10] = buttons >> 8; h[11] = buttons;
	return remote_push(s, h, t);
}
int main(void) {
	remote_state s = {0}; hbc_remote_input o;
	/* Coalesce a flood of motion; retain click location and a fast release. */
	for (unsigned i=0;i<1000;i++) assert(push(&s,i,0,100)==0);
	assert(s.count==1);
	assert(push(&s,2000,HBC_INPUT_A,101)==0);
	assert(push(&s,3000,HBC_INPUT_A,102)==0);
	assert(push(&s,4000,0,103)==0);
	remote_poll(&s,104,&o); assert(o.x==999 && !o.down);
	remote_poll(&s,104,&o); assert(o.x==2000 && o.down==HBC_INPUT_A);
	remote_poll(&s,104,&o); assert(o.x==3000 && o.held==HBC_INPUT_A && !o.down);
	remote_poll(&s,104,&o); assert(o.x==4000 && o.up==HBC_INPUT_A);
	assert(push(&s,65535,HBC_INPUT_B,200)==0);
	remote_poll(&s,200,&o); assert(o.down==HBC_INPUT_B);
	remote_poll(&s,700,&o); assert(!o.active && !o.pointing && o.up==HBC_INPUT_B);
	remote_poll(&s,701,&o); assert(!o.up);
	/* Explicit release flushes even a full queue. */
	for (unsigned i=0;i<REMOTE_QUEUE;i++) assert(push(&s,i,i%2,800)==0);
	assert(push(&s,0,0,800)==-2);
	h[5]=2; assert(push(&s,0,0,801)==0);
	remote_poll(&s,801,&o); assert(!o.active && !s.count);
	h[5]=1;
	/* Invalid packets do not acquire/refresh a lease. */
	h[4]=2; assert(push(&s,0,0,900)==-1); h[4]=1;
	h[15]=1; assert(push(&s,0,0,900)==-1); h[15]=0;
	assert(push(&s,0,0x8000,900)==-1); assert(!s.active);
	h[5]=4; assert(push(&s,0,0,900)==-1); h[5]=1;
	/* Wrap-safe expiry, and reconnect after a gap without a poll. */
	assert(push(&s,0,HBC_INPUT_A,UINT32_MAX-100)==0);
	remote_poll(&s,UINT32_MAX-100,&o); assert(o.down==HBC_INPUT_A);
	remote_poll(&s,399,&o); assert(o.up==HBC_INPUT_A && !o.active);
	assert(push(&s,0,HBC_INPUT_A,500)==0); remote_poll(&s,500,&o);
	assert(push(&s,0,HBC_INPUT_A,1100)==0);
	remote_poll(&s,1100,&o); assert(o.up==HBC_INPUT_A);
	remote_poll(&s,1100,&o); assert(o.down==HBC_INPUT_A);
	h[5]=2; assert(push(&s,0,0,1101)==0);
	remote_poll(&s,1101,&o); assert(o.up==HBC_INPUT_A && !o.active);
	remote_poll(&s,1102,&o); assert(!o.up);
	puts("remote input checks passed");
}
