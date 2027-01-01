# Project review

How HBC Redux is reviewed, what is still open, and where each release's evidence is.

- **Open items** are here: work noted for later, with what triggered it.
- **Findings and hardware results** for each release are in [history/](history/), one file
  per minor version, newest first.
- **A short list of changes** per version is in [CHANGELOG.md](../CHANGELOG.md).

Record a finding as trigger, effect, smallest safe fix, and the check that shows the fix
works, in the history file of the version that fixes it.

## Plan

Review each subsystem in this order. For every finding, record the trigger,
effect, smallest safe fix, and a check that can show whether the fix works.
Prefer repair to removal. Rank confirmed defects before cleanup and future
work.

| Subsystem | What to trace | Check |
| --- | --- | --- |
| Build and dependencies | Tool versions, paths, generated files, and clean builds | Build the DOL and retail WAD from a clean tree on current devkitPro |
| Startup and loader | Linker entry, memory layout, IOS handoff, DOL/ELF loading, and failure paths | Inspect the matching ELF; boot the DOL in isolated Dolphin and on a dev Wii when needed |
| Channel services | App discovery, XML, SD/NAND access, themes, network, and Wiiload | Exercise valid and malformed inputs; inspect the latest Dolphin boot log |
| UI, media, and language | Assets, rendering, input, audio, translations, and banner data | Build assets; inspect the menu and launch flow in Dolphin |
| WAD and Python tools | Python 3 paths, archive sizes, content hashes, ticket/TMD data, and secret handling | Build with a private common key; decrypt and compare both content hashes |
| WiiPAX and Wiiload | Host-tool bounds, formats, transfer errors, and platform assumptions | Build and run focused format/transfer checks |
| Documentation and release | Contributor steps, version fields, ignored artifacts, and test limits | Follow README on this Mac; verify Git excludes keys and generated files |

Use the Wii64 project's Dolphin workflow as a reference for an isolated
profile, the latest boot segment, and guest fault addresses. A WAD build check
does not prove that the WAD is safe to install on a real Wii.

## Open items

### A USB keyboard library that works

The USB keyboard (1.14.6, PR 15) works since 1.14.8 only because HBC stopped
using libogc's libwiikeyboard, which failed on the bench Wii:

- It opens only the first boot keyboard interface. The bench's Chicony
  (04f2:0841) lists its silent one first, so it never typed.
- `USBKeyboard_Scan` blocks in IOS until a key report, so a shutdown that waits
  for the reader hangs until a key is pressed.
- The caller must have run `USB_Initialize`, and nothing says so.
- No SET_IDLE, no hot-plug notice, only polling.

`channel/channelapp/source/keyboard.c` works around all four: it reads every
boot keyboard interface with async interrupt requests and cancels them at
shutdown. Either turn that into a full keyboard SDK in `sdk/` (like
`sdk/mboard`: key events with modifiers, repeat and layouts, a host-tested
core), or send libogc a fix PR that makes libwiikeyboard as robust. Then HBC
and other apps can use it.

### The SD card is not found again after both devices were out

`tests/wii/wii_replug.py` on the dev Wii, HBC 1.15.21 (job
20261109-095750-d23029): steps 6 and 8 failed, the other six passed. Both
times the SD card and the USB drive were out together, then the USB drive went
back in first (it takes the app list) and the SD card after it, fully seated.
For 3 minutes `ls sd:/` gave errno 19 (ENODEV) and status listed only `usb`,
with nothing under `unmountable`, so HBC's mount never reached the FAT step.
Steps 1-2 (SD out and back in while USB holds the list) worked; the
difference is that while both were out, the scan retried `_mount` on each
device every second. libogc 3.1's `sdio_Startup`/`sdio_Deinitialize` close
their handle on every failed start, so a leak there is not the cause. Not
known whether builds before 1.15.21 do the same: no earlier build ran these
steps on a Wii. Trigger: before the next USB or SD change, rerun steps 5-6 with
HBC's log on (`hbc.py log`) to see what `app_entry_mount_for` and `sdio_Startup`
answer, and on 1.15.20 to tell a regression from an old bug.

Seen at the same time: the call log in `hbc.py status` keeps every call made
before the first frame, and the start-up's "sd inserted" polls fill nearly all
96 slots, so almost nothing from later in a run is kept. Its thread names come
from LWP ids, which a later thread can reuse ("sd inserted" was named
`usbguard`).

### A card pulled while an app's dialog is open

`app_entry_scan` takes `AE_ACT_REMOVE` and `AE_ACT_ADD` only while the app list
is the view. If the SD card is pulled with an app's details open, the removal
waits. When the card comes back, `app_entry_load_all` frees the entries on the
scan thread, while the dialog may still hold one. Found while reading the code
for the replug tests (1.15.21); not seen on a Wii. Test: pull the SD card with
an app's details open, plug it back in, then close the details.
`tests/wii/wii_replug.py` starts on the app list, so it does not cover this.

### HBC's own net_init stays busy after an app, then the cleanup hangs 30 s

Seen twice on Matt's Wii (192.168.1.224) with 1.16.3+0.ga132d38.dirty, both
times after an app went back to HBC. HBC's first `net_init` never returns
within its 20 s budget (`Still busy` at 5, 10 and 15 s, then `INIT gave up:
-116`). The cleanup after it never returns either. About 30 s later the main
loop takes the hang (`Network cleanup stuck: relaunch countdown`), and the
countdown relaunches with a fresh IOS. The next boot is clean. It recovers by
itself, but the return takes about 55-80 s instead of about 18 s.

- 2026-11-12, round of `tests/wii/wii_launch_stress.py` (`agent_app` exit):
  79 s from launch to HBC answering. The 1.16.3 settle and join relaunch
  never run, because `net_init` is still busy.
- 2026-11-12, after `slicks-test` quit (log copy:
  `/Users/matt/Projects/slicks/build/hbc-network-final.log`): `INIT gave up:
  -116` at +20012 ms, `Network cleanup stuck` at +50025 ms, `Leaving HBC:
  reload 1, relaunch 1` at +54258 ms. The next boot was up in 3.6 s, link 5,
  with no link changes over 30 s. Slicks' side was clean: link 5 at exit,
  `hbc_agent_stop` 0 in 110 ms, `net_deinit` done in 10 ms, link 5 after it.

So an app's clean `net_deinit` doesn't prevent it. This is a different
failure from the Wi-Fi that doesn't join (link 4), which 1.16.3 handles.

1.16.4 on .224 (20 rounds, both Wiis at once): 5 of 20 returns, 3 with the
cleanup hung (77 s) and 2 with it back after 11 s (58-69 s). Since 1.16.5
the relaunch goes at once when the start gives up, before the cleanup, so
such a return should take about 30 s. Still open: why IOS's start stays
busy after some returns, and whether running both Wiis at once on one
access point makes it more likely. Trigger: HBC's log (`hbc.py log`) during
one, to see which IOS step the start waits on.

### The Wi-Fi does not find the access point: KD -33, shown as -24

Seen on Matt's Wii (192.168.1.224) with HBC 1.16.7. ftpii 0.0.22 stops at
startup with -24 and no Wi-Fi, and HBC's own start fails the same way.

**-24 is not EMFILE.** In libogc 3.1.0 (`libogc/network_wii.c`,
`net_init_chain` states 6-8), the result word of `/dev/net/kd/request`
ioctl 6 (NWC24 startup) goes through `_net_convert_error`. That is the
socket-error table in `libogc/ogc_sockets/soc_common.c`, and its entry 33 is
`EMFILE`. KD said -33, which the SDK's NWC24 headers call
`NWC24_ERR_CONFIG_NETWORK`. libogc drops KD's second word.

**What the start sees.** A build with `kd_startup_report` (`loader.c`) asks
KD again after each such failure and logs both words raw. On 2026-12-08 every
report in an episode of more than 20 minutes was the same:

    KD: startup ioctl 0, words -33 -48 (0xffffffdf 0xffffffd0); NCD link 1 (busy), result 0

After the System Menu's connection test the link was 2 (none), with the
same words. The connection test failed with error 51030, and the router did
not list the Wii at all. So the Wi-Fi never found or joined the access point,
and HBC's network start is not at fault.

**Before the fix.** In `sd:/hbc-network.log` and `.old.log` (2026-11-22 to
12-08, 1232 boots), 880 attempts ended -24. Each of the 46 episodes began on
a boot's first attempt, 29 of them after a link loss HBC had already seen.
After a -24, a fresh-IOS relaunch worked 19 of 318 times and a same-IOS retry
17 of 498. Most episodes cleared within 30 s; 13 lasted over 10 minutes, some
across power-off. All 51 apps launched while HBC was offline came back to a
failed start, including all 3 failing ftpii runs. ftpii tries once, and its
`<no_ios_reload />` makes no difference.

**1.16.8.** On -24, HBC logs KD's words and NCD's link and retries in the
same IOS, 5 s apart and doubling to 30 s, with no fresh-IOS relaunch. On
2026-12-08 that ran for about 6 minutes (two runs, a Restart network and a
Reload HBC between) without clearing the episode. Every attempt after the
first in an IOS failed in 50 ms.

**The router is set up as expected:** a separate 2.4 GHz network (not shared
with 5 GHz), broadcast, fixed on channel 11 at 20 MHz, WPA2. That points at
.224's Wi-Fi module, which has dropped before (a static IP did not help).

Workaround: launch network apps only once HBC shows it is online.

Next: during an episode, run the connection test on the Wii at
192.168.1.247 at the same moment, then unplug .224 at the wall for 60 s, and
check whether .224 can find a phone hotspot. Trigger: .247 connecting while
.224 gets 51030, or a wall power cycle that clears it every time.

### Port 4299 goes dark for about 2.5 minutes (IOS)

On real Wiis (devwii and lrwii, every HBC build including 1.16.0), IOS's TCP
stack sometimes stops answering SYNs and FINs on port 4299 for 108-190 s while
ping works and HBC keeps running and calling `net_accept`. Rapid HBCS/HBCV
requests trigger it with or without a popup; slower polling (`hbc.py` since
1.16.1) makes it rare, not gone. Parked 2026-11-10 (Monty). Evidence and
ideas for a networking cIOS: [research/ios-tcp.md](research/ios-tcp.md);
reproduce with `tests/wii/wii_port_outage.py`. Next step: an elevated
`pktmon` capture during an outage.

Since then, two much longer outages after HBC sat idle, on 2026-11-12:

- 192.168.1.224, HBC 1.16.6: about 11 minutes, until Reload HBC at +707 s.
  It was a relaunch boot: listening at +6.8 s, the gateway's first probe
  answered in 1,232 ms (usually 68 ms), then nothing logged: the link stayed
  5 and every 15 s probe was answered. `hbc.py` timed out on port 4299 while
  ping from the Mac worked. The next session answered at once.
- 192.168.1.247, HBC 1.16.4: about 10 minutes after the end of a 20-round
  stress run, until a reload at +606 s. Same picture.

So idling triggers it too, not only rapid requests, and it can last far
longer than 190 s. HBC sees nothing, because nothing it checks goes through
its own listener. 1.16.7 tries a self-check (`loader.c`, `selfcheck_poll`):
while idle, a connect to HBC's own address and port that the accept loop
must take within 3 s: the first 10 s after the start, then 60 s after the
last check or real connection. A failure (once one has passed since the
start) gets a fresh listener, and a second one in a row Restart network.
Not known yet whether a connect from the Wii to itself goes through the
path that stalls. Test: leave each Wii idle in HBC for 15 minutes, then
connect, and look for "Self-check:" lines in `sd:/hbc-network.log`.

On 2027-01-01 192.168.1.247 (26.12.6) was dark for 44 minutes while ping and
`hbc.py find` answered, until Restart network by hand, which cured it at once.
The self-check had stopped acting after three false alarms; 27.1.0 never stops
([history/27.1.md](history/27.1.md)). Still open: why the port dies in IOS, and
whether 27.1.0 brings back a port that is really dead. Look for "no connection
from the LAN for a while: Restart network" in the log after the next outage.

### HBC goes black when it restarts itself for the network

Seen four times: 192.168.1.247 on 2026-12-31 (a test build), and 192.168.1.224
on 2027-01-01 at 00:17 (26.12.6, after the Wi-Fi went quiet), 01:38 and 03:38
(restart-loop test builds). Only a power cycle or Reset helps. Marks drawn by
the test builds show HBC's stub at `0x80001800` running in the fresh IOS58 and
getting no answer to any IPC request, 12 tries in a row, then spinning.

Not the cause: how HBC clears `AHBPROT` before the reload. Unproven: IOS
clearing the Broadway's IPC interrupt enables (`PPCCTRL`) after libogc set
them. The same test build that hung after 41 restarts at night ran 477 clean
by day, and two later ones ran 203 and about 1,045 clean, so a clean run
proves nothing yet. Next step: a night run of a build that records `PPCCTRL`,
sets it again, retries, and resets the Wii if that fails.

### More keyboard keys

The keyboard works but needs a lot more bindings to feel right (Monty,
2026-11-02). The HOME menu inside apps does not read it yet.

### From the first review (1.1.x)

Carried over from the 1.1.x review and not re-checked since; some may be done.

1. Add malformed ELF/DOL and XML runtime regression inputs, plus a durable
   forced-short-write Gecko check. They should fail cleanly and keep a normal
   DOL launch working.
2. Port the auxiliary PyWii inspection and disc tools to Python 3 when they
   are needed. The documented retail WAD path already runs under Python 3.
3. Add an isolated Dolphin smoke-test helper for the channel DOL and installed
   WAD. Record or inject two GameCube A presses one second apart to select and
   launch the exit-test app; macOS keyboard injection did not work in the
   current window. Verify app return to the installed WAD before a real Wii
   test.
4. Record supported devkitPro package versions in a repeatable build check.
   Current validation is on Intel macOS and Windows 11 with devkitPPC r50-1 and libogc 3.1.0.

## Findings by release

| Version | Sections | Range |
| --- | --- | --- |
| [1.15](history/1.15.md) | 13 | 1.15.0 to 1.15.12 |
| [1.14](history/1.14.md) | 17 | 1.14.0 to 1.14.31 |
| [1.13](history/1.13.md) | 2 | 1.13.0 |
| [1.12](history/1.12.md) | 3 | 1.12.0 to 1.12.2 |
| [1.11](history/1.11.md) | 10 | 1.11.0 to 1.11.10 |
| [1.10](history/1.10.md) | 23 | 1.10.0 to 1.10.26 |
| [1.9](history/1.9.md) | 10 | 1.9.0 to 1.9.9 |
| [1.8](history/1.8.md) | 10 | 1.8.0 to 1.8.9 |
| [1.7](history/1.7.md) | 7 | 1.7.0 to 1.7.6 |
| [1.6](history/1.6.md) | 2 | 1.6.0 to 1.6.2 |
| [1.5](history/1.5.md) | 1 | 1.5.0 |
| [1.4](history/1.4.md) | 2 | 1.4.0 to 1.4.1 |
| [1.3](history/1.3.md) | 2 | 1.3.0 to 1.3.1 |
| [1.2](history/1.2.md) | 2 | 1.2.0 to 1.2.2 |
| [1.1](history/1.1.md) | 3 | 1.1.7 to 1.1.9 |
