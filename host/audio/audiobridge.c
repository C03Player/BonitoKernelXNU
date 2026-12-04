/* audiobridge: ON THE PHONE'S LINUX (after host/audio/try.sh): listens on 192.168.78.1:6501 (xnu0 only) for the iOS audio plug-in
 * (bonito/userland/sweetaudio) and plays what it sends (48 kHz, 16-bit stereo) with aplay: to the headphone jack when something is plugged
 * in, else to the speakers. The speakers have no protection here: the volume is turned well down before the amplifiers are switched on, and
 * they are off again when nothing is coming. Headphones start quiet too. Logs levels only. */
#include <arpa/inet.h>
#include <fcntl.h>
#include <linux/input.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>

static void sh(const char *c) { if (system(c)) printf("failed: %s\n", c); }

static void set(const char *control, const char *value) {
	char c[200];
	snprintf(c, sizeof c, "amixer -q -c 0 cset name='%s' %s", control, value);
	sh(c);
}

/* the speakers stay well down: amplifiers are switched on only when this has worked */
static int quiet_speakers(void) {
	return !system("for s in Top Bottom; do amixer -q -c 0 cset name=\"$s Digital PCM Volume\" 576 && "	/* of 816: -30 dB */
		"amixer -q -c 0 cset name=\"$s Analog PCM Volume\" 10 || exit 1; done");
}

static void amps(int on) {
	set("Top AMP Enable Switch", on ? "on" : "off");
	set("Bottom AMP Enable Switch", on ? "on" : "off");
}

/* is something in the headphone jack? The sound card's jack is an input device with switches */
static int plugged(void) {
	static int fd = -1;
	for (int i = 0; fd < 0 && i < 32; i++) {
		char path[32], name[80] = "";
		snprintf(path, sizeof path, "/dev/input/event%d", i);
		int f = open(path, O_RDONLY);
		if (f < 0) continue;
		if (ioctl(f, EVIOCGNAME(sizeof name - 1), name) > 0 && strstr(name, "Headset Jack")) fd = f;
		else close(f);
	}
	unsigned long sw[SW_CNT / (8 * sizeof(long)) + 1] = {0};
	return fd >= 0 && ioctl(fd, EVIOCGSW(sizeof sw), sw) >= 0 && (sw[0] & (1UL << SW_HEADPHONE_INSERT));
}

/* the one stream in use goes to the headphone codec or to the speaker amplifiers; to be called with nothing playing */
static void route(int phones) {
	amps(0);
	set("SEC_TDM_RX_0 Audio Mixer MultiMedia1", phones ? "off" : "on");
	set("LPI_MI2S_RX_0 Audio Mixer MultiMedia1", phones ? "on" : "off");
	set("Digital RX1 MIX1 INP1", phones ? "RX1" : "ZERO");
	set("Digital RX2 MIX1 INP1", phones ? "RX2" : "ZERO");
	set("Analog RDAC2 MUX", "RX2");
	set("Analog HPHL", phones ? "Switch" : "ZERO");
	set("Analog HPHR", phones ? "Switch" : "ZERO");
	set("Digital RX1 Digital Volume", "54");	/* 84 is 0 dB */
	set("Digital RX2 Digital Volume", "54");
	if (!phones) { if (quiet_speakers()) amps(1); else printf("the speaker volume could not be set: speakers left off\n"); }
}

int main(void) {
	signal(SIGPIPE, SIG_IGN);
	setvbuf(stdout, NULL, _IOLBF, 0);
	quiet_speakers();
	int l = socket(AF_INET, SOCK_STREAM, 0), on = 1;
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(6501) };
	setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
	inet_pton(AF_INET, "192.168.78.1", &a.sin_addr);
	if (setsockopt(l, SOL_SOCKET, SO_BINDTODEVICE, "xnu0", 5)) { perror("xnu0"); return 1; }
	while (bind(l, (struct sockaddr *)&a, sizeof a)) sleep(1);	/* the address comes with xnu-net */
	if (listen(l, 1)) { perror("listen"); return 1; }
	printf("listening\n");
	for (;;) {
		int c = accept(l, NULL, NULL);
		if (c < 0) continue;
		printf("iOS connected\n");
		FILE *p = NULL;
		int phones = 0;
		static int16_t b[2048];
		unsigned long total = 0;	/* of the sound playing now */
		int peak = 0;
		for (;;) {
			struct pollfd f = { c, POLLIN, 0 };
			if (poll(&f, 1, 1500) == 0) {
				if (p) { pclose(p); p = NULL; amps(0); printf("quiet after %lu KB, peak %d\n", total / 1024, peak); total = peak = 0; }
				continue;
			}
			ssize_t n = read(c, b, sizeof b);
			if (n <= 0) break;
			if (p && plugged() != phones) { pclose(p); p = NULL; }	/* plugged or pulled while playing */
			if (!p) { phones = plugged(); route(phones); p = popen("aplay -q -t raw -D hw:0,0 -f S16_LE -r 48000 -c 2 --buffer-time=400000", "w"); if (!p) break; setvbuf(p, NULL, _IONBF, 0); printf("playing on %s\n", phones ? "headphones" : "speakers"); }
			for (int k = 0; k < n / 2; k++) if (abs(b[k]) > peak) peak = abs(b[k]);
			if (fwrite(b, 1, n, p) != (size_t)n) { printf("aplay gone\n"); break; }
			total += n;
		}
		if (p) { pclose(p); amps(0); }
		close(c);
		printf("iOS gone\n");
	}
}
