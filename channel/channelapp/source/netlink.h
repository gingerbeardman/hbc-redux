#ifndef HBC_NETLINK_H
#define HBC_NETLINK_H

// NCD's link status (/dev/net/ncd/manage ioctlv 7, the call libogc's
// net_init makes first), asked without ever blocking the caller for good.
//
// Until 1.16.14 this was a plain IOS_Open/IOS_Ioctlv, and since 1.16.11 it
// also ran inside netinit_wait. On six starts (192.168.1.224 and .247,
// 2026-12-10 to 12-27, up to 25066 s) nothing was logged after
// "net_init_async 0": no link, no "Still busy", no deadline. An IOS call that
// never returns there holds the worker before it can see its own deadline, so
// the fresh-IOS relaunch never went and the network symbol pulsed until
// Reload HBC. Now the call is asynchronous: IOS may keep it, HBC goes on.
//
// One question is in flight at a time. One that IOS keeps is never asked
// again in this IOS (its buffers stay IOS's); its answer counts if it comes.
// Callers take turns: the TCP worker, and the menu only while it holds the
// worker's mutex (loader_signal_threads).

#include <stdbool.h>
#include <gctypes.h>

// How long netlink_status waits for an answer, from when it was asked.
#define HBC_NETLINK_TIMEOUT_MS 3000u

// Asks, unless a question is already in flight. Never waits.
void netlink_ask(void);
// Whether an answer has come that was not taken yet; if so *link is the link
// status (netwatch.h) or a negative error, and *ncd NCD's own result.
bool netlink_take(s32 *link, s32 *ncd);
// IOS has left the question in flight unanswered for HBC_NETLINK_TIMEOUT_MS or
// longer: its network is stuck, and starting it again in this IOS froze HBC
// (192.168.1.247, 2026-12-31). True until the answer comes.
bool netlink_silent(void);
// Waits up to ms for the answer to the question in flight, if any.
void netlink_wait(u32 ms);
// Asks and waits: the link status, or a negative error; -ETIMEDOUT when IOS
// has not answered within HBC_NETLINK_TIMEOUT_MS of being asked, at once when
// that has already passed.
s32 netlink_status(s32 *ncd);

#endif
