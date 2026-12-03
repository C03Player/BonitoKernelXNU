/* btpty [ADDRESS PORT]: ON THE HOSTED iOS (a launch daemon): makes /dev/cu.bluetooth a pseudo-terminal and carries its bytes over TCP to
 * host/btbridge.c on the Linux host, which owns the phone's Bluetooth chip. bluetoothd uses it with
 * BT_HCI_TRANSPORT=H4:POSIX:/dev/cu.bluetooth. */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <termios.h>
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

int main(int argc, char **argv) {
	signal(SIGPIPE, SIG_IGN);
	int m = posix_openpt(O_RDWR | O_NOCTTY);
	if (m < 0 || grantpt(m) || unlockpt(m)) { say("no pseudo-terminal: %s", strerror(errno)); return 1; }
	const char *name = ptsname(m);
	int slave = open(name, O_RDWR | O_NOCTTY);	/* kept open, so the master never sees end of file between bluetoothd's opens */
	struct termios t;
	tcgetattr(slave, &t);
	cfmakeraw(&t);
	tcsetattr(slave, TCSANOW, &t);
	chmod(name, 0666);
	int s = dial(argc > 1 ? argv[1] : "192.168.77.1", argc > 2 ? atoi(argv[2]) : 6500);
	/* the name appears only now: bluetoothd must not talk before the chip can answer */
	unlink("/dev/cu.bluetooth");
	if (symlink(name, "/dev/cu.bluetooth")) { say("symlink: %s", strerror(errno)); return 1; }
	say("/dev/cu.bluetooth is %s, host connected", name);
	static char b[4096];
	long out = 0, in = 0, shown = 0, idle = 0;
	for (;;) {
		struct pollfd p[2] = { { m, POLLIN, 0 }, { s, POLLIN, 0 } };
		follow();
		int r = poll(p, 2, 1000);
		if (r < 0 && errno != EINTR) break;
		if (r == 0 && ++idle % 10 == 0 && out + in != shown) { shown = out + in; say("bytes: %ld from iOS, %ld from the chip", out, in); }
		if (p[0].revents) { ssize_t n = read(m, b, sizeof b); if (n <= 0) break; if (write(s, b, n) != n) break; out += n; }
		if (p[1].revents) { ssize_t n = read(s, b, sizeof b); if (n <= 0) break; if (write(m, b, n) != n) break; in += n; }
	}
	say("link lost: %s", strerror(errno));
	unlink("/dev/cu.bluetooth");
	return 1;	/* launchd starts it again */
}
