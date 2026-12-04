/* btbridge [ADDRESS PORT]: ON THE PHONE's Linux: hci0 (HCI user channel) as an H4 byte stream over TCP, for the hosted iOS's bluetoothd
 * (bonito/userland/btpty). Listens on iOS's link to this host (xnu0) only: nothing
 * from another network device reaches it. Logs each command and its answer; no addresses, no data. */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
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

static void stamp(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); printf("%ld.%03ld ", (long)t.tv_sec, t.tv_nsec / 1000000); }

static int hci_open(void) {
	int raw = socket(31 /* AF_BLUETOOTH */, SOCK_RAW, 1 /* HCI */);
	if (raw < 0) return -1;
	ioctl(raw, HCIDEVDOWN, 0);
	close(raw);
	int fd = socket(31, SOCK_RAW, 1);
	struct sockaddr_hci a = { 31, 0, 1 /* user channel */ };
	if (bind(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return -1; }
	return fd;
}

/* length of the H4 packet at p, 0 = not all there yet, -1 = not a packet */
static int h4_length(const uint8_t *p, int n) {
	int head = p[0] == 1 ? 4 : p[0] == 2 ? 5 : p[0] == 3 ? 4 : p[0] == 5 ? 5 : -1;
	if (head < 0) return -1;
	if (n < head) return 0;
	int len = p[0] == 2 ? p[3] | p[4] << 8 : p[0] == 5 ? (p[3] | p[4] << 8) & 0x3fff : p[3];
	return n < head + len ? 0 : head + len;
}

static void note(int from_ios, const uint8_t *p, int n) {
	static unsigned long acl, events;
	if (from_ios && p[0] == 1) { stamp(); printf("cmd %04x len %d\n", p[1] | p[2] << 8, p[3]); }
	else if (!from_ios && p[0] == 4 && p[1] == 0x0e && n >= 7) { stamp(); printf("  complete %04x status %02x\n", p[4] | p[5] << 8, p[6]); }
	else if (!from_ios && p[0] == 4 && p[1] == 0x0f && n >= 7) { stamp(); printf("  status %04x status %02x\n", p[5] | p[6] << 8, p[3]); }
	else if (!from_ios && p[0] == 4) {	/* events by code; a status or reason only where it cannot be part of an address or a name */
		int code = p[1], sub = code == 0x3e && n > 3 ? p[3] : -1;
		if ((code == 0x02 || code == 0x22 || code == 0x2f || sub == 0x02 || sub == 0x0d || code == 0x13) && events++ % 500) return;
		stamp(); printf("  event %02x", code);
		if (sub >= 0) printf(" sub %02x", sub);
		if ((code == 0x03 || code == 0x06 || code == 0x08 || code == 0x36) && n > 3) printf(" status %02x", p[3]);
		if (code == 0x05 && n > 6) printf(" reason %02x", p[6]);
		printf("\n");
	} else if (p[0] == 2 && n >= 10) {	/* data: the L2CAP channel and its first byte (for signalling and security, the message's code) */
		int cid = p[7] | p[8] << 8, first = (p[2] & 0x30) != 0x10;
		if (first && (cid <= 7 || acl < 60)) {
			stamp(); printf("%s data cid %04x code %02x len %d", from_ios ? "ios" : "chip", cid, p[9], n);
			if ((cid == 6 || cid == 7) && p[9] == 0x05 && n > 10) printf(" pairing failed, reason %02x", p[10]);
			printf("\n");
		}
		acl++;
	}
}

/* What iOS's stack insists on and this chip does not offer is made up here:
 *  - "default erroneous data reporting": claimed in the chip's lists of commands and features, its two commands answered here;
 *  - "read periodic advertiser list size" (204a): it counts as a command of the newer ("extended") advertising set, after which this chip
 *    refuses the older scanning and advertising commands iOS goes on to use ("command disallowed"): answered here (8);
 *  - Broadcom's vendor commands (opcodes fc00 up; this chip is Qualcomm's and answers "unknown command", which restarts the stack): "done".
 *    Nothing reaches the chip, so whatever they would have set up (antenna, coexistence, audio routing) is not set up. */
static void claim(uint8_t *p, int n) {
	if (n < 8 || p[0] != 4 || p[1] != 0x0e || p[6]) return;
	int op = p[4] | p[5] << 8;
	if (op == 0x1002 && n >= 7 + 64) p[7 + 18] |= 0x0c;
	if (op == 0x1003 && n >= 7 + 8) p[7 + 5] |= 0x20;
}

static int answered(int c, const uint8_t *p) {
	int op = p[0] == 1 ? p[1] | p[2] << 8 : 0;
	if (op != 0x0c5a && op != 0x0c5b && op != 0x204a && op < 0xfc00) return 0;
	uint8_t e[24] = { 4, 0x0e, 4, 1, p[1], p[2], 0, 0 };
	int n = op == 0x0c5a ? 8 : 7;
	if (op >= 0xfc00) { e[7] = p[3] ? p[4] : 0; n = 24; }	/* its first byte (a sub-command) back, and room for whatever is read after it */
	if (op == 0x204a) { e[7] = 8; n = 8; }
	e[2] = n - 3;
	stamp(); printf("cmd %04x len %d sub %02x answered here\n", op, p[3], p[3] ? p[4] : 0);
	return write(c, e, n) == n;
}

static void serve(int c) {
	int h = hci_open();
	if (h < 0) { printf("hci0 user channel: %s\n", strerror(errno)); return; }
	static uint8_t in[70000], pkt[70000];
	int have = 0;
	for (;;) {
		struct pollfd p[2] = { { c, POLLIN, 0 }, { h, POLLIN, 0 } };
		if (poll(p, 2, -1) < 0) { if (errno == EINTR) continue; break; }
		if (p[0].revents) {
			int n = read(c, in + have, sizeof in - have);
			if (n <= 0) break;
			have += n;
			int o = 0, len;
			while (o < have && (len = h4_length(in + o, have - o)) != 0) {
				if (len < 0) { stamp(); printf("not H4 from iOS: byte %02x dropped\n", in[o]); o++; continue; }
				note(1, in + o, len);
				if (!answered(c, in + o) && write(h, in + o, len) != len) { stamp(); printf("hci write: %s\n", strerror(errno)); }
				o += len;
			}
			memmove(in, in + o, have -= o);
		}
		if (p[1].revents) {
			int n = read(h, pkt, sizeof pkt);
			if (n <= 0) { stamp(); printf("hci read: %s\n", strerror(errno)); break; }
			note(0, pkt, n);
			claim(pkt, n);
			if (write(c, pkt, n) != n) break;
		}
	}
	close(h);
}

int main(int argc, char **argv) {
	setvbuf(stdout, 0, _IOLBF, 0);
	signal(SIGPIPE, SIG_IGN);
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(argc > 2 ? atoi(argv[2]) : 6500) };
	inet_pton(AF_INET, argc > 1 ? argv[1] : "192.168.78.1", &a.sin_addr);
	int s = socket(AF_INET, SOCK_STREAM, 0), on = 1;
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
	if (setsockopt(s, SOL_SOCKET, SO_BINDTODEVICE, "xnu0", 5)) { perror("xnu0"); return 1; }
	while (bind(s, (struct sockaddr *)&a, sizeof a)) sleep(1);	/* the address comes with xnu-net */
	listen(s, 1);
	printf("listening\n");
	for (;;) {
		int c = accept(s, 0, 0);
		if (c < 0) continue;
		stamp(); printf("iOS connected\n");
		serve(c);
		close(c);
		stamp(); printf("iOS gone\n");
	}
}
