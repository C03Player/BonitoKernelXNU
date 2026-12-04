/* btpty [ADDRESS PORT]: ON THE HOSTED iOS (a launch daemon): first gives xh0, the kernel's link to the Linux host, its address (the
 * sound plug-in uses that link too). Then makes the two named pipes of bluetoothd's "virtual controller" driver and
 * carries their bytes (H4) over TCP to host/btbridge.c on the Linux host, which owns the phone's Bluetooth chip. bluetoothd uses them with
 * BT_HCI_TRANSPORT=H4:VIRT:/private/var/tmp/bt: it writes to bt-in and reads bt-out. */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static void say(const char *fmt, ...) {
	char b[256];
	va_list v;
	va_start(v, fmt);
	int n = snprintf(b, sizeof b, "btpty: ");
	n += vsnprintf(b + n, sizeof b - n - 1, fmt, v);
	va_end(v);
	b[n++] = '\n';
	int c = open("/dev/console", O_WRONLY | O_NOCTTY);
	if (c >= 0) { write(c, b, n); close(c); }
}

/* xh0 is 192.168.78.2, the host 192.168.78.1 (host/initramfs/xnu-net). Nothing else configures it. */
#ifndef SIOCPROTOATTACH
#define SIOCPROTOATTACH _IOWR('i', 80, struct ifreq)
#endif
struct alias { char name[IFNAMSIZ]; struct sockaddr_in address, broadcast, mask; };	/* struct in_aliasreq, not in the iOS SDK */

static void link_up(void) {
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	struct ifreq r = {0};
	strlcpy(r.ifr_name, "xh0", sizeof r.ifr_name);
	if (ioctl(s, SIOCPROTOATTACH, &r) && errno != EEXIST) say("xh0: no IPv4: %s", strerror(errno));
	struct alias a = {0};
	strlcpy(a.name, "xh0", sizeof a.name);
	struct sockaddr_in *f[3] = { &a.address, &a.broadcast, &a.mask };
	const char *v[3] = { "192.168.78.2", "192.168.78.255", "255.255.255.0" };
	for (int i = 0; i < 3; i++) { f[i]->sin_len = sizeof *f[i]; f[i]->sin_family = AF_INET; inet_pton(AF_INET, v[i], &f[i]->sin_addr); }
	if (ioctl(s, _IOW('i', 26, struct alias), &a)) say("xh0: no address: %s", strerror(errno));
	else say("xh0 is %s", v[0]);
	close(s);
}

/* what bluetoothd writes to this file (its launchd job's StandardErrorPath, for tests) goes on to the console */
static void follow(void) {
	static int f = -1;
	static char line[200];
	static int n, lines;
	if (f < 0) { f = open("/private/var/tmp/bluetoothd.err", O_RDONLY); if (f < 0) return; }
	char c;
	while (lines < 1500 && read(f, &c, 1) == 1) {
		if (c != '\n') line[n++] = c;
		if ((c == '\n' && n) || n == sizeof line - 1) { line[n] = 0; say("| %s", line); n = 0; lines++; }
	}
}

static int dial(const char *host, int port) {
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port) };
	inet_pton(AF_INET, host, &a.sin_addr);
	for (int tries = 0;; tries++) {
		int s = socket(AF_INET, SOCK_STREAM, 0), on = 1;
		follow();
		if (!connect(s, (struct sockaddr *)&a, sizeof a)) { setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on); return s; }
		if (tries % 30 == 0) say("no host yet: %s", strerror(errno));
		close(s);
		sleep(2);
	}
}

/* a pipe opened both ways: neither end ever sees end of file or a broken pipe while bluetoothd restarts */
static int pipe_at(const char *name) {
	unlink(name);
	if (mkfifo(name, 0666) || chmod(name, 0666)) return -1;
	return open(name, O_RDWR | O_NOCTTY);
}

int main(int argc, char **argv) {
	signal(SIGPIPE, SIG_IGN);
	link_up();
	int s = dial(argc > 1 ? argv[1] : "192.168.78.1", argc > 2 ? atoi(argv[2]) : 6500);
	/* the pipes appear only now: bluetoothd must not talk before the chip can answer */
	int from = pipe_at("/private/var/tmp/bt-in"), to = pipe_at("/private/var/tmp/bt-out");
	if (from < 0 || to < 0) { say("no named pipes: %s", strerror(errno)); return 1; }
	say("pipes ready, host connected");
	static char b[4096];
	long out = 0, in = 0, shown = 0, idle = 0;
	for (;;) {
		struct pollfd p[2] = { { from, POLLIN, 0 }, { s, POLLIN, 0 } };
		follow();
		int r = poll(p, 2, 1000);
		if (r < 0 && errno != EINTR) break;
		if (r == 0 && ++idle % 10 == 0 && out + in != shown) { shown = out + in; say("bytes: %ld from iOS, %ld from the chip", out, in); }
		if (p[0].revents) { ssize_t n = read(from, b, sizeof b); if (n <= 0) break; if (write(s, b, n) != n) break; out += n; }
		if (p[1].revents) { ssize_t n = read(s, b, sizeof b); if (n <= 0) break; if (write(to, b, n) != n) break; in += n; }
	}
	say("link lost: %s", strerror(errno));
	return 1;	/* launchd starts it again */
}
