// "Save Mii database": copies the Wii's Mii database, the Mii Channel's 100
// Miis and the hidden ones this Wii has met (/shared2/menu/FaceLib/
// RFL_DB.dat), to sd:/mii/RFL_DB.dat, byte for byte, as a backup and for
// PC tools (sdk/mii's mii_db_attach reads it). The file stays on the user's
// own SD card.
//
// Read only: the NAND file is opened for reading by sdk/mii's mii_db_load,
// as the avatar and the Mii picker read it (no NAND permission change is
// needed: /shared2 is readable). Nothing on the NAND is opened for writing.
// The copy goes to a .part file, is read back and checked (size, CRC-32,
// and sdk/mii's own checks of the format), then renamed, as miires.c does.

#include <errno.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include <ogcsys.h>
#include <ogc/machine/processor.h>

#include "../config.h"
#include "appentry.h"
#include "mii.h"
#include "miidb.h"

#define DEST_DIR "sd:/mii"
#define DEST DEST_DIR "/RFL_DB.dat"
#define DEST_PART DEST ".part"

static mutex_t lock = LWP_MUTEX_NULL;
static mii_db db, check;

static u32 crc_of(const u8 *d, u32 size) {
	return (u32) crc32(crc32(0, Z_NULL, 0), d, size);
}

// Write the copy to DEST_PART, read it back and check it, then rename it.
static s32 write_checked(const u8 *data, u32 size, u32 crc) {
	u8 *back;
	FILE *f;
	size_t n;
	s32 res = 0;

	app_entry_mount_for(DEST);
	mkdir(DEST_DIR, 0777);
	f = fopen(DEST_PART, "wb");
	if (!f)
		return errno ? -errno : -EIO;
	n = fwrite(data, 1, size, f);
	if (fclose(f) || n != size) {
		unlink(DEST_PART);
		return -EIO;
	}

	back = memalign(32, size + 32);
	if (!back) {
		unlink(DEST_PART);
		return -ENOMEM;
	}
	f = fopen(DEST_PART, "rb");
	if (!f) {
		res = -EIO;
	} else {
		// One byte past the end: a longer file is caught as well.
		n = fread(back, 1, size + 1, f);
		fclose(f);
		if (n != size || crc_of(back, size) != crc || memcmp(back, data, size))
			res = -EIO;
		else if (mii_db_attach(&check, back, size) != MII_OK)
			res = -EINVAL;
		mii_db_free(&check);
	}
	free(back);
	if (res) {
		unlink(DEST_PART);
		return res;
	}
	unlink(DEST);
	if (rename(DEST_PART, DEST)) {
		unlink(DEST_PART);
		return -EIO;
	}
	return 0;
}

s32 miidb_save(char *msg, size_t len) {
	u32 level, crc = 0;
	int r, i, miis = 0;
	s32 res;
	mii m;

	_CPU_ISR_Disable(level);
	if (lock == LWP_MUTEX_NULL)
		LWP_MutexInit(&lock, false);
	_CPU_ISR_Restore(level);
	if (LWP_MutexTryLock(lock)) {
		snprintf(msg, len, "Already saving the Mii database");
		return -EBUSY;
	}

	r = mii_db_load(&db);
	if (r == MII_E_NO_FILE) {
		snprintf(msg, len, "No Mii database: open the Mii Channel once");
		res = r;
	} else if (r < 0) {
		snprintf(msg, len, "Mii database: could not read it (%s)", mii_strerror(r));
		res = r;
	} else {
		for (i = 0; i < MII_DB_SLOTS; ++i)
			if (mii_db_get(&db, i, &m) == MII_OK)
				miis++;
		crc = crc_of(db.file, MII_DB_FILE_SIZE);
		res = write_checked(db.file, MII_DB_FILE_SIZE, crc);
		if (res)
			snprintf(msg, len, "Mii database: could not write " DEST " (%d)", (int) res);
		else
			snprintf(msg, len, "Saved " DEST ": %d Miis, CRC-32 %08x",
				miis, (unsigned) crc);
	}
	mii_db_free(&db);
	hlog("Mii database: %s\n", msg);
	LWP_MutexUnlock(lock);
	return res;
}
