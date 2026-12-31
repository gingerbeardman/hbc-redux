
// What the calls return when IOS did not ack or reply in time.
#define IOS_ETIMEOUT -0x100000

struct ioctlv {
	void *data;
	u32 len;
};

int ios_open(const char *filename, u32 mode);
int ios_close(int fd);
int ios_ioctlv(int fd, u32 n, u32 in_count, u32 out_count, struct ioctlv *vec);
int ios_ioctlvreboot(int fd, u32 n, u32 in_count, u32 out_count, struct ioctlv *vec);
int ios_ioctl(int fd, u32 n, void *out, u32 out_len);
// What the last program left in IOS. Flush first, then close.
void ios_flush(void);
int ios_close_all(void);	// how many closes got no reply
void ios_last_resort(void);
