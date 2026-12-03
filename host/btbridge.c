/* btbridge [ADDRESS PORT]: ON THE PHONE's Linux: hci0 (HCI user channel) as an H4 byte stream over TCP, for the hosted iOS's bluetoothd
 * (bonito/userland/btpty). Listens on the iOS side of xnu0 only. Logs each command and its answer; no addresses, no data. */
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
	else if (!from_ios && p[0] == 4) { if (events++ < 200 || !(events % 500)) { stamp(); printf("  event %02x %02x (%lu)\n", p[1], n > 3 ? p[3] : 0, events); } }
	else if (acl++ < 50 || !(acl % 500)) { stamp(); printf("%s data type %d len %d (%lu)\n", from_ios ? "ios" : "chip", p[0], n, acl); }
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
				if (write(h, in + o, len) != len) { stamp(); printf("hci write: %s\n", strerror(errno)); }
				o += len;
			}
			memmove(in, in + o, have -= o);
		}
		if (p[1].revents) {
			int n = read(h, pkt, sizeof pkt);
			if (n <= 0) { stamp(); printf("hci read: %s\n", strerror(errno)); break; }
			note(0, pkt, n);
			if (write(c, pkt, n) != n) break;
		}
	}
	close(h);
}

int main(int argc, char **argv) {
	setvbuf(stdout, 0, _IOLBF, 0);
	signal(SIGPIPE, SIG_IGN);
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(argc > 2 ? atoi(argv[2]) : 6500) };
	inet_pton(AF_INET, argc > 1 ? argv[1] : "192.168.77.1", &a.sin_addr);
	int s = socket(AF_INET, SOCK_STREAM, 0), on = 1;
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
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
