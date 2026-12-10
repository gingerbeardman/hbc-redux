// Compare two Wiis, and save and restore their Wi-Fi settings: a report of
// what differs between consoles (titles, IOS and cIOS, connection settings,
// WiiConnect24) and a backup of NCD's network configuration.
//
// usage (argv from Wiiload, or none for the menu on the TV):
//   wiicompare.dol report         sd:/wiicompare/report-<console id>.txt
//   wiicompare.dol save           sd:/wiicompare/net/<console id>-<time>.bin
//   wiicompare.dol wc24off|wc24on WiiConnect24 and standby off or on
//                                 (SYSCONF, saved first), no network needed
//   wiicompare.dol restore FILE   puts FILE back as the network settings,
//                                 after saving the current ones as
//                                 <console id>-<time>-before-restore.bin
// Each run also writes sd:/wiicompare/result.txt, ending with "done" or
// "failed", for `hbc.py get`. With no arguments a menu runs: A report,
// 1 save, 2 restore (pick a file, A twice), - or + WiiConnect24 and standby
// off or on (A to confirm), HOME or START back to HBC.
//
// The report is plain "key: value" lines in a fixed order, so that
// `diff report-A.txt report-B.txt` shows only what differs. It never holds
// a Wi-Fi key: the connection lines give the key's length only. A saved .bin
// is NCD's whole config.dat image (0x1b5c bytes) and DOES hold the keys in
// plain text: keep those files private.
//
// The network settings go through /dev/net/ncd/manage, as the Wii Menu's
// own settings do: ioctlv 3 GetConfig to save; ioctlv 4 SetConfig and 6
// WriteConfig (to NAND) to restore, then 3 GetConfig and 5 ReadConfig (from
// NAND) to check that both match the file. Layout of a connection as
// Dolphin's WiiNetConfig (Source/Core/Core/IOS/Network/NCD/WiiNetConfig.h).
// Run from HBC with <no_ios_reload/> and <ahb_access/> (meta.xml): in HBC's
// IOS58 with AHBPROT, ISFS reads /shared2 and the Hollywood revision. It
// never patches IOS: IOS58 will not let an app read /title/00000001, so a
// cIOS shows only by its TMD (version 65535 or 65280 with its contents), and
// scanning IOS's MEM2 to lift that check hung a Wii on 2026-12-10.

#include <errno.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dir.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <fat.h>
#include <gccore.h>
#include <ogc/machine/processor.h>
#include <wiiuse/wpad.h>

// In libogc 3.1.0's libogc.a, but not declared in its conf.h.
s32 CONF_Set(const char *name, const void *buffer, u32 length);

#define DIR_TOP "sd:/wiicompare"
#define DIR_NET DIR_TOP "/net"
#define RESULT DIR_TOP "/result.txt"

#define NCD_CONFIG_SIZE 0x1b5c
#define NCD_HEADER 8
#define NCD_CONN_SIZE 0x91c
#define NCD_CONNS 3

// Offsets in one connection (WiiNetConfig.h, ConnectionSettings).
#define C_FLAGS 0
#define C_IP 4
#define C_MASK 8
#define C_GW 12
#define C_DNS1 16
#define C_DNS2 20
#define C_MTU 26
#define C_PROXY 36
#define C_SSID 1988
#define C_SSID_LEN 2021
#define C_ENC 2025
#define C_KEY_LEN 2029

#define MAX_FILES 32

static FILE *result;
static u32 console_id;
static FILE *steps;

// Each report step on the TV and in sd:/wiicompare/steps.txt, flushed to the
// card before the step runs: after a hang, the last line is the step that hung.
static void step(const char *what) {
	printf("  %s\n", what);
	if (steps) {
		fprintf(steps, "%s\n", what);
		fflush(steps);
		fsync(fileno(steps));
	}
}

// ---- Output ------------------------------------------------------------------

// To the TV and to result.txt.
static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
	char t[512];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(t, sizeof(t), fmt, ap);
	va_end(ap);
	printf("%s", t);
	if (result) {
		fputs(t, result);
		fflush(result);
	}
}

// One report line, to the report only.
static void line(FILE *f, const char *key, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void line(FILE *f, const char *key, const char *fmt, ...) {
	va_list ap;

	fprintf(f, "%s: ", key);
	va_start(ap, fmt);
	vfprintf(f, fmt, ap);
	va_end(ap);
	fputc('\n', f);
}

static u32 rd32(const u8 *p) {
	return ((u32) p[0] << 24) | ((u32) p[1] << 16) | ((u32) p[2] << 8) | p[3];
}

static u16 rd16(const u8 *p) {
	return (u16) (p[0] << 8 | p[1]);
}

static void ip_text(char *out, size_t size, u32 a) {
	snprintf(out, size, "%u.%u.%u.%u", (unsigned) (a >> 24), (unsigned) (a >> 16) & 0xff,
		(unsigned) (a >> 8) & 0xff, (unsigned) a & 0xff);
}

// CRC-32 (IEEE), for "is this file the same on both Wiis" without its bytes.
static u32 crc32(const u8 *p, u32 n) {
	u32 c = 0xffffffff, i;
	int k;

	for (i = 0; i < n; ++i) {
		c ^= p[i];
		for (k = 0; k < 8; ++k)
			c = (c >> 1) ^ (0xedb88320 & -(c & 1));
	}
	return ~c;
}

static bool ahbprot(void) {
	return read32(0x0d800064) == 0xffffffff;
}

// A whole NAND file into a new 32-byte aligned buffer; its length, or < 0.
static s32 nand_read(const char *path, u8 **out) {
	s32 fd, n;
	fstats *st = memalign(32, sizeof(fstats));
	u8 *buf;

	*out = NULL;
	if (!st)
		return -ENOMEM;
	fd = ISFS_Open(path, ISFS_OPEN_READ);
	if (fd < 0) {
		free(st);
		return fd;
	}
	n = ISFS_GetFileStats(fd, st);
	if (n >= 0) {
		n = st->file_length;
		buf = memalign(32, (n + 31) & ~31);
		if (!buf) {
			n = -ENOMEM;
		} else {
			n = ISFS_Read(fd, buf, n);
			if (n < 0)
				free(buf);
			else
				*out = buf;
		}
	}
	ISFS_Close(fd);
	free(st);
	return n;
}

// ---- NCD ---------------------------------------------------------------------

static char ncd_path[] ATTRIBUTE_ALIGN(32) = "/dev/net/ncd/manage";

// ioctlv 3 (GetConfig, from IOS's memory) or 5 (ReadConfig, from NAND):
// the config into cfg (NCD_CONFIG_SIZE, 32-byte aligned). 0, or < 0.
static s32 ncd_get(int which, u8 *cfg) {
	static struct {
		u32 result[8];
		ioctlv v[2];
	} ATTRIBUTE_ALIGN(32) io;
	s32 fd = IOS_Open(ncd_path, 0), res;

	if (fd < 0)
		return fd;
	memset(cfg, 0, NCD_CONFIG_SIZE);
	memset(io.result, 0, sizeof(io.result));
	io.v[0].data = cfg;
	io.v[0].len = NCD_CONFIG_SIZE;
	io.v[1].data = io.result;
	io.v[1].len = sizeof(io.result);
	DCFlushRange(cfg, NCD_CONFIG_SIZE);
	DCFlushRange(&io, sizeof(io));
	res = IOS_Ioctlv(fd, which, 0, 2, io.v);
	DCInvalidateRange(cfg, NCD_CONFIG_SIZE);
	DCInvalidateRange(io.result, sizeof(io.result));
	IOS_Close(fd);
	if (res >= 0 && io.result[0])
		res = -(s32) (io.result[0] & 0x7fffffff);
	return res;
}

// ioctlv 4 (SetConfig, into IOS's memory) or 6 (WriteConfig, to NAND):
// cfg in, NCD's result out. 0, or < 0.
static s32 ncd_put(int which, u8 *cfg) {
	static struct {
		u32 result[8];
		ioctlv v[2];
	} ATTRIBUTE_ALIGN(32) io;
	s32 fd = IOS_Open(ncd_path, 0), res;

	if (fd < 0)
		return fd;
	memset(io.result, 0, sizeof(io.result));
	io.v[0].data = cfg;
	io.v[0].len = NCD_CONFIG_SIZE;
	io.v[1].data = io.result;
	io.v[1].len = sizeof(io.result);
	DCFlushRange(cfg, NCD_CONFIG_SIZE);
	DCFlushRange(&io, sizeof(io));
	res = IOS_Ioctlv(fd, which, 1, 1, io.v);
	DCInvalidateRange(io.result, sizeof(io.result));
	IOS_Close(fd);
	if (res >= 0 && io.result[0])
		res = -(s32) (io.result[0] & 0x7fffffff);
	return res;
}

static const char *enc_name(u8 e) {
	switch (e) {
	case 0: return "open";
	case 1: return "WEP64";
	case 2: return "WEP128";
	case 4: return "WPA-PSK (TKIP)";
	case 5: return "WPA2-PSK (AES)";
	case 6: return "WPA-PSK (AES)";
	default: return "unknown";
	}
}

// The SSID of connection i, printable, for lists and the report.
static void conn_ssid(const u8 *cfg, int i, char *out, size_t size) {
	const u8 *c = cfg + NCD_HEADER + i * NCD_CONN_SIZE;
	unsigned n = c[C_SSID_LEN], k;

	if (n > 32)
		n = 32;
	if (n + 1 > size)
		n = size - 1;
	for (k = 0; k < n; ++k)
		out[k] = c[C_SSID + k] >= 0x20 && c[C_SSID + k] < 0x7f ? c[C_SSID + k] : '?';
	out[n] = 0;
}

// The connection lines of a config: everything but the key.
static void conn_lines(FILE *f, const u8 *cfg) {
	char key[48], a[4][20], ssid[40];
	int i;

	line(f, "net.header", "%08x %08x", (unsigned) rd32(cfg), (unsigned) rd32(cfg + 4));
	for (i = 0; i < NCD_CONNS; ++i) {
		const u8 *c = cfg + NCD_HEADER + i * NCD_CONN_SIZE;

		ip_text(a[0], sizeof(a[0]), rd32(c + C_IP));
		ip_text(a[1], sizeof(a[1]), rd32(c + C_MASK));
		ip_text(a[2], sizeof(a[2]), rd32(c + C_GW));
		conn_ssid(cfg, i, ssid, sizeof(ssid));
		snprintf(key, sizeof(key), "net.conn%d.flags", i + 1);
		line(f, key, "%02x%s%s", c[C_FLAGS], c[C_FLAGS] & 0x80 ? " selected" : "",
			c[C_FLAGS] & 0x04 ? " ip-auto" : " ip-manual");
		snprintf(key, sizeof(key), "net.conn%d.ssid", i + 1);
		line(f, key, "\"%s\"", ssid);
		snprintf(key, sizeof(key), "net.conn%d.security", i + 1);
		line(f, key, "%s (%u), key length %u", enc_name(c[C_ENC]), c[C_ENC], c[C_KEY_LEN]);
		snprintf(key, sizeof(key), "net.conn%d.address", i + 1);
		line(f, key, "%s / %s, gateway %s", a[0], a[1], a[2]);
		ip_text(a[0], sizeof(a[0]), rd32(c + C_DNS1));
		ip_text(a[1], sizeof(a[1]), rd32(c + C_DNS2));
		snprintf(key, sizeof(key), "net.conn%d.dns", i + 1);
		line(f, key, "%s, %s", a[0], a[1]);
		snprintf(key, sizeof(key), "net.conn%d.mtu", i + 1);
		line(f, key, "%u", rd16(c + C_MTU));
		snprintf(key, sizeof(key), "net.conn%d.proxy", i + 1);
		line(f, key, "%s", c[C_PROXY] ? "on" : "off");
	}
}

// ---- Report ------------------------------------------------------------------

static int tid_cmp(const void *a, const void *b) {
	u64 x = *(const u64 *) a, y = *(const u64 *) b;

	return x < y ? -1 : x > y;
}

// One line per installed title (sorted), and the cIOS info of each IOS.
static void title_lines(FILE *f) {
	u32 n = 0, i, size;
	u64 *tids;
	char key[48];

	if (ES_GetNumTitles(&n) < 0 || !n || n > 1024) {
		line(f, "titles", "ES_GetNumTitles failed");
		return;
	}
	tids = memalign(32, sizeof(u64) * n);
	if (!tids || ES_GetTitles(tids, n) < 0) {
		line(f, "titles", "ES_GetTitles failed");
		free(tids);
		return;
	}
	qsort(tids, n, sizeof(u64), tid_cmp);
	line(f, "titles.count", "%u", (unsigned) n);

	for (i = 0; i < n; ++i) {
		u64 tid = tids[i];
		u32 hi = tid >> 32, lo = tid & 0xffffffff;
		u8 *blob;

		snprintf(key, sizeof(key), "title.%08x-%08x", (unsigned) hi, (unsigned) lo);
		step(key);
		size = 0;
		if (ES_GetStoredTMDSize(tid, &size) < 0 || size < sizeof(tmd) || size > 0x10000) {
			line(f, key, "no TMD");
			continue;
		}
		blob = memalign(32, (size + 31) & ~31);
		if (blob && ES_GetStoredTMD(tid, (signed_blob *) blob, size) >= 0) {
			const tmd *t = SIGNATURE_PAYLOAD((signed_blob *) blob);
			u64 bytes = 0;
			u16 k;

			for (k = 0; k < t->num_contents; ++k)
				bytes += t->contents[k].size;
			if (hi == 1 && lo > 2 && lo < 0x100)
				line(f, key, "IOS%u v%u, %u contents, %llu bytes%s", (unsigned) lo,
					t->title_version, t->num_contents, (unsigned long long) bytes,
					t->num_contents <= 3 && bytes < 0x10000 ? " (stub)" :
					t->title_version >= 0xff00 && t->num_contents > 3 ? " (cIOS or patched)" : "");
			else
				line(f, key, "v%u, IOS%u, %u contents, %llu bytes", t->title_version,
					(unsigned) (t->sys_version & 0xffffffff), t->num_contents,
					(unsigned long long) bytes);
		} else {
			line(f, key, "TMD read failed");
		}
		free(blob);
	}
	free(tids);
}

// The http(s) URLs in a file (WiiConnect24's servers), never other strings:
// nwc24msg.cfg also holds the mail password and check ID.
static void url_lines(FILE *f, const char *prefix, const u8 *p, s32 n) {
	char key[48];
	int count = 0;
	s32 i = 0;

	while (i < n) {
		if (!memcmp(p + i, "http", 4) && i + 7 < n) {
			s32 j = i;

			while (j < n && p[j] >= 0x21 && p[j] < 0x7f)
				++j;
			snprintf(key, sizeof(key), "%s.url%d", prefix, ++count);
			line(f, key, "%.*s", (int) (j - i), p + i);
			i = j;
		} else {
			++i;
		}
	}
}

static void nand_file_lines(FILE *f, const char *key, const char *path, bool urls) {
	u8 *buf;
	s32 n = nand_read(path, &buf);

	if (n < 0) {
		line(f, key, "%s: error %d", path, (int) n);
		return;
	}
	line(f, key, "%s: %d bytes, crc32 %08x", path, (int) n, (unsigned) crc32(buf, n));
	if (urls)
		url_lines(f, key, buf, n);
	free(buf);
}

// SYSCONF items to compare, raw.
static void conf_lines(FILE *f) {
	static const char *names[] = { "IPL.IDL", "IPL.CB", "NET.CTPC", "NET.WCFG", "NET.PROF",
								   "IPL.LNG", "IPL.E60", "IPL.PGS", "IPL.SSV" };
	static u8 buf[256] ATTRIBUTE_ALIGN(32);
	char key[48], hex[2 * 64 + 1];
	unsigned i;

	for (i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
		s32 n = CONF_GetLength(names[i]), k;

		snprintf(key, sizeof(key), "sysconf.%s", names[i]);
		if (n <= 0) {
			line(f, key, "absent (%d)", (int) n);
			continue;
		}
		if (n > (s32) sizeof(buf))
			n = sizeof(buf);
		n = CONF_Get(names[i], buf, n);
		if (n < 0) {
			line(f, key, "error %d", (int) n);
			continue;
		}
		for (k = 0; k < n && k < 64; ++k)
			snprintf(hex + 2 * k, 3, "%02x", buf[k]);
		hex[2 * k] = 0;
		line(f, key, "%d bytes %s%s", (int) n, hex, n > 64 ? "..." : "");
	}
}

static int do_report(void) {
	char path[64], model[24] = "", serno[24] = "";
	u32 boot2 = 0, size = 0;
	u8 *cfg, *st;
	FILE *f;
	s32 n;

	snprintf(path, sizeof(path), DIR_TOP "/report-%08x.txt", (unsigned) console_id);
	f = fopen(path, "w");
	if (!f) {
		say("Cannot write %s\n", path);
		return -1;
	}
	say("Writing %s ...\n", path);
	fprintf(f, "# wiicompare report. Compare two with: diff report-A.txt report-B.txt\n");

	steps = fopen(DIR_TOP "/steps.txt", "w");
	step("setting.txt");
	line(f, "system.console_id", "%08x", (unsigned) console_id);
	n = nand_read("/title/00000001/00000002/data/setting.txt", &st);
	if (n >= 256) {
		u32 key = 0x73b5dbfa, i;

		for (i = 0; i < 256; ++i) {
			st[i] ^= key & 0xff;
			key = (key << 1) | (key >> 31);
		}
		st[255] = 0;
		{
			char *m = strstr((char *) st, "MODEL="), *s = strstr((char *) st, "SERNO=");

			if (m)
				sscanf(m + 6, "%23[^\r\n]", model);
			if (s)
				sscanf(s + 6, "%23[^\r\n]", serno);
		}
	}
	free(st);
	line(f, "system.model", "%s", model);
	line(f, "system.serial_number", "%s", serno);
	step("region");
	line(f, "system.region", "%d", (int) CONF_GetRegion());
	step("System Menu TMD");
	if (ES_GetStoredTMDSize(0x0000000100000002ULL, &size) >= 0 && size >= 0x1e0 && size < 0x4000) {
		u8 *t = memalign(32, (size + 31) & ~31);

		if (t && ES_GetStoredTMD(0x0000000100000002ULL, (signed_blob *) t, size) >= 0)
			line(f, "system.wii_menu", "v%u", rd16(t + 0x1dc));
		free(t);
	}
	step("boot2, CPU, Hollywood");
	line(f, "system.running_ios", "IOS%d v%d", IOS_GetVersion(), IOS_GetRevision());
	line(f, "system.ahbprot", "%s", ahbprot() ? "open" : "closed");
	if (ES_GetBoot2Version(&boot2) >= 0)
		line(f, "system.boot2", "v%u", (unsigned) boot2);
	line(f, "system.cpu_pvr", "%08x", (unsigned) mfpvr());
	line(f, "system.hollywood", "%08x", (unsigned) *(vu32 *) 0x80003138);
	if (ahbprot())
		line(f, "system.hw_version", "%08x", (unsigned) read32(0x0d800214));

	cfg = memalign(32, (NCD_CONFIG_SIZE + 31) & ~31);
	if (cfg) {
		step("NCD GetConfig");
		n = ncd_get(3, cfg);
		if (n >= 0)
			conn_lines(f, cfg);
		else
			line(f, "net", "GetConfig error %d", (int) n);
		free(cfg);
	}
	step("NAND files");
	nand_file_lines(f, "wc24.msg", "/shared2/wc24/nwc24msg.cfg", true);
	nand_file_lines(f, "wc24.dl", "/shared2/wc24/nwc24dl.bin", false);
	nand_file_lines(f, "wc24.fl", "/shared2/wc24/nwc24fl.bin", false);
	nand_file_lines(f, "net.config_dat", "/shared2/sys/net/02/config.dat", false);
	nand_file_lines(f, "sysconf.file", "/shared2/sys/SYSCONF", false);
	step("SYSCONF");
	conf_lines(f);
	step("titles");
	title_lines(f);
	step("closing the report");
	fclose(f);
	step("done");
	if (steps)
		fclose(steps);
	steps = NULL;
	say("Report written: %s\n", path);
	return 0;
}

// ---- Save and restore ------------------------------------------------------

static void stamp(char *out, size_t size) {
	time_t t = time(NULL);
	struct tm *tm = gmtime(&t);

	strftime(out, size, "%Y%m%d-%H%M%S", tm);
}

static s32 write_file(const char *path, const u8 *p, u32 n) {
	FILE *f = fopen(path, "wb");
	size_t w;

	if (!f)
		return -1;
	w = fwrite(p, 1, n, f);
	if (fclose(f) != 0 || w != n)
		return -1;
	return 0;
}

// The current settings to DIR_NET/<id>-<time><suffix>.bin; the path in out.
static int save_current(const char *suffix, char *out, size_t size) {
	u8 *cfg = memalign(32, (NCD_CONFIG_SIZE + 31) & ~31);
	char ts[24];
	s32 n;
	int i;

	if (!cfg)
		return -1;
	n = ncd_get(3, cfg);
	if (n < 0) {
		say("Reading the network settings failed: %d\n", (int) n);
		free(cfg);
		return -1;
	}
	stamp(ts, sizeof(ts));
	snprintf(out, size, DIR_NET "/%08x-%s%s.bin", (unsigned) console_id, ts, suffix);
	if (write_file(out, cfg, NCD_CONFIG_SIZE) < 0) {
		say("Cannot write %s\n", out);
		free(cfg);
		return -1;
	}
	say("Saved %s\n", out);
	for (i = 0; i < NCD_CONNS; ++i) {
		char ssid[40];

		conn_ssid(cfg, i, ssid, sizeof(ssid));
		say("  connection %d: \"%s\"%s\n", i + 1, ssid,
			cfg[NCD_HEADER + i * NCD_CONN_SIZE] & 0x80 ? " (selected)" : "");
	}
	say("This file holds your Wi-Fi keys: keep it private.\n");
	free(cfg);
	return 0;
}

static int do_save(void) {
	char path[96];

	return save_current("", path, sizeof(path));
}

// Reads a backup into a new aligned buffer, checking its size.
static u8 *read_backup(const char *path) {
	FILE *f = fopen(path, "rb");
	u8 *cfg;
	long n;

	if (!f) {
		say("Cannot open %s\n", path);
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (n != NCD_CONFIG_SIZE) {
		say("%s is %ld bytes, not %d: not a network settings backup\n", path, n, NCD_CONFIG_SIZE);
		fclose(f);
		return NULL;
	}
	cfg = memalign(32, (NCD_CONFIG_SIZE + 31) & ~31);
	if (cfg && fread(cfg, 1, NCD_CONFIG_SIZE, f) != NCD_CONFIG_SIZE) {
		free(cfg);
		cfg = NULL;
	}
	fclose(f);
	return cfg;
}

static int do_restore(const char *path) {
	char before[96];
	u8 *cfg = read_backup(path), *check;
	s32 res;
	int bad = 0;

	if (!cfg)
		return -1;
	if (save_current("-before-restore", before, sizeof(before)) < 0) {
		say("Not restoring: the current settings could not be saved first.\n");
		free(cfg);
		return -1;
	}
	say("Restoring %s ...\n", path);
	res = ncd_put(4, cfg);
	say("  SetConfig: %d\n", (int) res);
	if (res >= 0) {
		res = ncd_put(6, cfg);
		say("  WriteConfig (NAND): %d\n", (int) res);
	}
	check = memalign(32, (NCD_CONFIG_SIZE + 31) & ~31);
	if (res >= 0 && check) {
		if (ncd_get(3, check) < 0 || memcmp(check, cfg, NCD_CONFIG_SIZE)) {
			say("  GetConfig does not match the file\n");
			bad = 1;
		}
		if (ncd_get(5, check) < 0 || memcmp(check, cfg, NCD_CONFIG_SIZE)) {
			say("  ReadConfig (NAND) does not match the file\n");
			bad = 1;
		}
		if (!bad)
			say("  Checked: IOS and NAND both hold the restored settings.\n");
	}
	free(check);
	free(cfg);
	if (res < 0 || bad) {
		say("Restore failed. The settings from before are in %s\n", before);
		return -1;
	}
	say("Restored. The settings from before are in %s\n", before);
	return 0;
}

// ---- WiiConnect24 -------------------------------------------------------------

// WiiConnect24 (SYSCONF NET.WCFG, 4 bytes, 1 on) and the Standby Connection
// (IPL.IDL byte 0, 1 standby; byte 1 the standby light, kept), which the
// Wii Menu will not switch without a working connection. SYSCONF is saved
// to sd:/wiicompare/SYSCONF-<id>-<time>.bin first.
static int do_wc24(bool on) {
	u8 wcfg[4] ATTRIBUTE_ALIGN(32), idl[2] ATTRIBUTE_ALIGN(32), *raw;
	char path[96], ts[24];
	s32 n, r1, r2, r3;

	if (CONF_Get("NET.WCFG", wcfg, 4) != 4 || CONF_Get("IPL.IDL", idl, 2) != 2) {
		say("Cannot read NET.WCFG or IPL.IDL from SYSCONF\n");
		return -1;
	}
	say("Now: WiiConnect24 %s (NET.WCFG %02x%02x%02x%02x), standby %s (IPL.IDL %02x%02x)\n",
		wcfg[3] & 1 ? "on" : "off", wcfg[0], wcfg[1], wcfg[2], wcfg[3], idl[0] ? "on" : "off",
		idl[0], idl[1]);
	n = nand_read("/shared2/sys/SYSCONF", &raw);
	if (n != 0x4000) {
		say("Not changing anything: SYSCONF could not be read for the backup (%d)\n", (int) n);
		if (n > 0)
			free(raw);
		return -1;
	}
	stamp(ts, sizeof(ts));
	snprintf(path, sizeof(path), DIR_TOP "/SYSCONF-%08x-%s.bin", (unsigned) console_id, ts);
	if (write_file(path, raw, n) < 0) {
		say("Not changing anything: cannot write %s\n", path);
		free(raw);
		return -1;
	}
	free(raw);
	say("Saved %s\n", path);
	wcfg[0] = wcfg[1] = wcfg[2] = 0;
	wcfg[3] = on;
	idl[0] = on;
	r1 = CONF_Set("NET.WCFG", wcfg, 4);
	r2 = CONF_Set("IPL.IDL", idl, 2);
	r3 = r1 >= 0 && r2 >= 0 ? CONF_SaveChanges() : -1;
	if (r1 < 0 || r2 < 0 || r3 < 0) {
		say("Writing SYSCONF failed: %d %d %d\n", (int) r1, (int) r2, (int) r3);
		return -1;
	}
	say("WiiConnect24 and standby are now %s. Power the Wii off (unplug for 30 s) to apply.\n",
		on ? "ON" : "OFF");
	return 0;
}

// ---- Menu --------------------------------------------------------------------

static u32 buttons(void) {
	u32 w, g;

	WPAD_ScanPads();
	PAD_ScanPads();
	w = WPAD_ButtonsDown(0);
	g = PAD_ButtonsDown(0);
	if (g & PAD_BUTTON_A) w |= WPAD_BUTTON_A;
	if (g & PAD_BUTTON_B) w |= WPAD_BUTTON_B;
	if (g & PAD_BUTTON_UP) w |= WPAD_BUTTON_UP;
	if (g & PAD_BUTTON_DOWN) w |= WPAD_BUTTON_DOWN;
	if (g & PAD_BUTTON_START) w |= WPAD_BUTTON_HOME;
	if (g & PAD_BUTTON_X) w |= WPAD_BUTTON_1;
	if (g & PAD_BUTTON_Y) w |= WPAD_BUTTON_2;
	return w;
}

static u32 wait_buttons(void) {
	u32 b;

	while (!(b = buttons()))
		VIDEO_WaitVSync();
	return b;
}

static int name_cmp(const void *a, const void *b) {
	return -strcmp((const char *) a, (const char *) b); // newest first
}

static void menu_restore(void) {
	static char names[MAX_FILES][64];
	DIR *d = opendir(DIR_NET);
	struct dirent *e;
	int n = 0, sel = 0, i;
	char path[96];

	if (d) {
		while ((e = readdir(d)) && n < MAX_FILES) {
			size_t l = strlen(e->d_name);

			if (l > 4 && l < sizeof(names[0]) && !strcmp(e->d_name + l - 4, ".bin"))
				strcpy(names[n++], e->d_name);
		}
		closedir(d);
	}
	if (!n) {
		printf("No backups in %s. Press 1 to save one first.\n", DIR_NET);
		return;
	}
	qsort(names, n, sizeof(names[0]), name_cmp);
	for (;;) {
		printf("\x1b[2J\x1b[2;0HRestore Wi-Fi settings: UP/DOWN pick, A choose, B cancel\n\n");
		for (i = 0; i < n; ++i)
			printf("%s %s\n", i == sel ? ">" : " ", names[i]);
		u32 b = wait_buttons();

		if (b & WPAD_BUTTON_B)
			return;
		if (b & WPAD_BUTTON_UP)
			sel = sel ? sel - 1 : n - 1;
		if (b & WPAD_BUTTON_DOWN)
			sel = (sel + 1) % n;
		if (b & WPAD_BUTTON_A)
			break;
	}
	snprintf(path, sizeof(path), DIR_NET "/%s", names[sel]);
	{
		u8 *cfg = read_backup(path);

		if (!cfg)
			return;
		printf("\n%s holds:\n", names[sel]);
		for (i = 0; i < NCD_CONNS; ++i) {
			char ssid[40];

			conn_ssid(cfg, i, ssid, sizeof(ssid));
			printf("  connection %d: \"%s\"%s\n", i + 1, ssid,
				cfg[NCD_HEADER + i * NCD_CONN_SIZE] & 0x80 ? " (selected)" : "");
		}
		free(cfg);
	}
	printf("\nPress A again to write it as this Wii's network settings, B to cancel.\n");
	if (wait_buttons() & WPAD_BUTTON_A)
		do_restore(path);
	else
		printf("Cancelled.\n");
}

static void menu(void) {
	for (;;) {
		printf("\nwiicompare (console %08x)\n"
			"  A     write the report to " DIR_TOP "\n"
			"  1     save the Wi-Fi settings\n"
			"  2     restore Wi-Fi settings\n"
			"  -     WiiConnect24 and standby OFF\n"
			"  +     WiiConnect24 and standby ON\n"
			"  HOME  back to HBC\n", (unsigned) console_id);
		u32 b = wait_buttons();

		if (b & WPAD_BUTTON_HOME)
			return;
		printf("\x1b[2J\x1b[2;0H");
		if (b & WPAD_BUTTON_A)
			do_report();
		else if (b & WPAD_BUTTON_1)
			do_save();
		else if (b & WPAD_BUTTON_2)
			menu_restore();
		else if (b & (WPAD_BUTTON_MINUS | WPAD_BUTTON_PLUS)) {
			bool on = !!(b & WPAD_BUTTON_PLUS);

			printf("Switch WiiConnect24 and standby %s? A yes, B no\n", on ? "ON" : "OFF");
			if (wait_buttons() & WPAD_BUTTON_A)
				do_wc24(on);
			else
				printf("Cancelled.\n");
		}
	}
}

// ---- Start -------------------------------------------------------------------

int main(int argc, char **argv) {
	GXRModeObj *rmode;
	void *xfb;
	int rc = 0;

	VIDEO_Init();
	rmode = VIDEO_GetPreferredMode(NULL);
	xfb = MEM_K0_TO_K1(SYS_AllocateFramebuffer(rmode));
	console_init(xfb, 20, 20, rmode->fbWidth, rmode->xfbHeight, rmode->fbWidth * VI_DISPLAY_PIX_SZ);
	VIDEO_Configure(rmode);
	VIDEO_SetNextFramebuffer(xfb);
	VIDEO_SetBlack(false);
	VIDEO_Flush();
	VIDEO_WaitVSync();
	if (rmode->viTVMode & VI_NON_INTERLACE)
		VIDEO_WaitVSync();
	printf("\x1b[2;0H");

	WPAD_Init();
	PAD_Init();
	ISFS_Initialize();
	ES_GetDeviceID(&console_id);

	if (!fatInitDefault()) {
		printf("No SD card. Press HOME to go back.\n");
		while (!(wait_buttons() & WPAD_BUTTON_HOME))
			;
		return 0;
	}
	mkdir(DIR_TOP, 0777);
	mkdir(DIR_NET, 0777);

	if (argc > 1 && argv[1]) {
		result = fopen(RESULT, "w");
		if (!strcmp(argv[1], "report"))
			rc = do_report();
		else if (!strcmp(argv[1], "save"))
			rc = do_save();
		else if (!strcmp(argv[1], "wc24off"))
			rc = do_wc24(false);
		else if (!strcmp(argv[1], "wc24on"))
			rc = do_wc24(true);
		else if (!strcmp(argv[1], "restore") && argc > 2 && argv[2])
			rc = do_restore(argv[2]);
		else {
			say("usage: wiicompare.dol report | save | restore FILE | wc24off | wc24on\n");
			rc = -1;
		}
		say("%s\n", rc ? "failed" : "done");
		if (result)
			fclose(result);
		sleep(2);
	} else {
		menu();
	}
	fatUnmount("sd");
	ISFS_Deinitialize();
	WPAD_Shutdown();
	return 0;
}
