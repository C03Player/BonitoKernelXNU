/* btscan [SECONDS]: ON THE PHONE's Linux, with nothing else using Bluetooth: take hci0 as a raw H4 stream (HCI user channel, the way a
 * Bluetooth stand-in for the hosted iOS would), reset it, and count the LE devices heard. Addresses are not printed. */
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

struct sockaddr_hci { unsigned short family, dev, channel; };
#define HCIDEVDOWN _IOW('H', 202, int)

static int fd;
static uint8_t seen[512][7];
static int nseen, reports;

static void adverts(const uint8_t *p, int n) {	/* LE meta event, advertising report */
	if (n < 5 || p[0] != 4 || p[1] != 0x3e || p[3] != 0x02) return;
	const uint8_t *r = p + 5;
	for (int i = 0; i < p[4] && r + 9 <= p + n; i++) {
		reports++;
		int k;
		for (k = 0; k < nseen && memcmp(seen[k], r + 1, 7); k++) ;
		if (k == nseen && nseen < 512) memcpy(seen[nseen++], r + 1, 7);
		r += 9 + r[8] + 1;
	}
}

static int cmd(uint16_t op, const void *par, int len, uint8_t *rsp) {
	uint8_t b[300] = { 1, op & 255, op >> 8, len };
	memcpy(b + 4, par, len);
	if (write(fd, b, 4 + len) != 4 + len) { printf("write %04x: %s\n", op, strerror(errno)); return -1; }
	for (int i = 0; i < 200; i++) {
		struct pollfd p = { fd, POLLIN, 0 };
		if (poll(&p, 1, 1000) <= 0) break;
		uint8_t e[1100];
		int n = read(fd, e, sizeof e);
		if (n >= 7 && e[0] == 4 && e[1] == 0x0e && (e[4] | e[5] << 8) == op) { if (rsp) memcpy(rsp, e + 6, n - 6); return e[6]; }
		if (n >= 7 && e[0] == 4 && e[1] == 0x0f && (e[5] | e[6] << 8) == op) return e[3];
		adverts(e, n);
	}
	printf("command %04x: no answer\n", op);
	return -1;
}

int main(int argc, char **argv) {
	int secs = argc > 1 ? atoi(argv[1]) : 8;
	int raw = socket(31 /* AF_BLUETOOTH */, SOCK_RAW, 1 /* HCI */);
	if (raw < 0) { printf("no Bluetooth sockets: %s\n", strerror(errno)); return 1; }
	if (ioctl(raw, HCIDEVDOWN, 0) && errno != EALREADY) printf("hci0 down: %s\n", strerror(errno));
	close(raw);
	fd = socket(31, SOCK_RAW, 1);
	struct sockaddr_hci a = { 31, 0, 1 /* user channel */ };
	if (bind(fd, (struct sockaddr *)&a, sizeof a)) { printf("hci0 user channel: %s\n", strerror(errno)); return 1; }
	uint8_t r[260];
	printf("reset: status %d\n", cmd(0x0c03, "", 0, 0));
	if (cmd(0x1001, "", 0, r) == 0) printf("version: HCI %d, manufacturer %d (29 = Qualcomm), LMP subversion 0x%04x\n", r[1], r[5] | r[6] << 8, r[7] | r[8] << 8);
	static const uint8_t mask[8] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x3f }, lemask[8] = { 0x1f };
	cmd(0x0c01, mask, 8, 0); cmd(0x2001, lemask, 8, 0);
	static const uint8_t par[7] = { 1, 0x10, 0, 0x10, 0, 0, 0 }, on[2] = { 1, 0 }, off[2] = { 0, 0 };
	printf("scan parameters: status %d\n", cmd(0x200b, par, 7, 0));
	printf("scan on: status %d\n", cmd(0x200c, on, 2, 0));
	for (time_t end = time(0) + secs; time(0) < end;) {
		struct pollfd p = { fd, POLLIN, 0 };
		uint8_t e[1100];
		if (poll(&p, 1, 500) > 0) { int n = read(fd, e, sizeof e); if (n > 0) adverts(e, n); }
	}
	cmd(0x200c, off, 2, 0);
	printf("heard %d advertisements from %d devices in %d s\n", reports, nseen, secs);
	return 0;
}
