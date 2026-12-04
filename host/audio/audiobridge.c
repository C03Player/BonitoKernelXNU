/* audiobridge: ON THE PHONE'S LINUX (after host/audio/try.sh): listens on 192.168.77.1:6501 for the iOS audio plug-in
 * (bonito/userland/sweetaudio) and plays what it sends (48 kHz, 16-bit stereo) with aplay. The speakers have no protection here: the
 * volume is turned well down before the amplifiers are switched on, and they are off again when nothing is coming. Logs levels only. */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>

static void sh(const char *c) { if (system(c)) printf("failed: %s\n", c); }

static void amps(int on) {
	char c[160];
	for (int i = 0; i < 2; i++) {
		snprintf(c, sizeof c, "amixer -q -c 0 cset name='%s AMP Enable Switch' %s", i ? "Bottom" : "Top", on ? "on" : "off");
		sh(c);
	}
}

int main(void) {
	signal(SIGPIPE, SIG_IGN);
	setvbuf(stdout, NULL, _IOLBF, 0);
	sh("for s in Top Bottom; do amixer -q -c 0 cset name=\"$s Digital PCM Volume\" 576; amixer -q -c 0 cset name=\"$s Analog PCM Volume\" 10; done");
	sh("amixer -q -c 0 cset name='SEC_TDM_RX_0 Audio Mixer MultiMedia1' on");
	int l = socket(AF_INET, SOCK_STREAM, 0), on = 1;
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(6501) };
	setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
	if (bind(l, (struct sockaddr *)&a, sizeof a) || listen(l, 1)) { perror("listen"); return 1; }
	printf("listening\n");
	for (;;) {
		int c = accept(l, NULL, NULL);
		if (c < 0) continue;
		printf("iOS connected\n");
		FILE *p = NULL;
		static int16_t b[2048];
		unsigned long total = 0;
		int peak = 0;
		time_t told = 0;
		for (;;) {
			struct pollfd f = { c, POLLIN, 0 };
			if (poll(&f, 1, 1500) == 0) {
				if (p) { pclose(p); p = NULL; amps(0); printf("quiet\n"); }
				continue;
			}
			ssize_t n = read(c, b, sizeof b);
			if (n <= 0) break;
			if (!p) { amps(1); p = popen("aplay -q -t raw -D hw:0,0 -f S16_LE -r 48000 -c 2", "w"); if (!p) break; setvbuf(p, NULL, _IONBF, 0); printf("playing\n"); }
			for (int k = 0; k < n / 2; k++) if (abs(b[k]) > peak) peak = abs(b[k]);
			if (fwrite(b, 1, n, p) != (size_t)n) { printf("aplay gone\n"); break; }
			total += n;
			if (time(NULL) - told >= 5) { printf("%lu KB, peak %d\n", total / 1024, peak); told = time(NULL); peak = 0; }
		}
		if (p) { pclose(p); amps(0); }
		close(c);
		printf("iOS gone\n");
	}
}
