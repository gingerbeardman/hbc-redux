#ifndef _MIIDB_H_
#define _MIIDB_H_

#include <stddef.h>
#include <gctypes.h>

// Copies the Mii database, /shared2/menu/FaceLib/RFL_DB.dat, byte for byte
// to sd:/mii/RFL_DB.dat (miidb.c), read only. Returns 0 or a negative errno
// or sdk/mii error; msg says what happened, in a line fit for a toast, with
// the copy's CRC-32. One at a time.
s32 miidb_save(char *msg, size_t len);

#endif
