// hfsgrow BYTES: grow the HFS+ root volume to BYTES with XNU's own resize (HFSIOC_RESIZE_VOLUME, hfs_extendfs in Apple's hfs), as root.
// Never shrinks. Its report goes to /dev/console (the host's kernel log), lines "hfsgrow: ...". Installed as a one-shot launchd job.
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <unistd.h>

#define HFSIOC_RESIZE_VOLUME _IOW('h', 2, uint64_t)	/* hfs/core/hfs_fsctl.h */
extern int fsctl(const char *, unsigned long, void *, unsigned int);

static void say(const char *fmt, ...) {
	char line[256];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(line, sizeof line - 1, fmt, ap);
	va_end(ap);
	line[n++] = '\n';
	int fd = open("/dev/console", O_WRONLY);
	if (fd >= 0) { write(fd, line, n); close(fd); }
	write(1, line, n);
}

static uint64_t size(const char *when) {
	struct statfs s;
	if (statfs("/", &s)) { say("hfsgrow: statfs: %s", strerror(errno)); exit(1); }
	say("hfsgrow: %s: %s, %llu MB, %llu MB free", when, s.f_fstypename, (unsigned long long)(s.f_blocks * s.f_bsize >> 20),
	    (unsigned long long)(s.f_bavail * s.f_bsize >> 20));
	return s.f_blocks * (uint64_t)s.f_bsize;
}

int main(int argc, char **argv) {
	uint64_t want = argc > 1 ? strtoull(argv[1], NULL, 10) : 0;
	if (want < (1ull << 30) || want > (1ull << 36)) { say("hfsgrow: usage: hfsgrow BYTES"); return 2; }
	if (size("before") >= want) { say("hfsgrow: already that large: nothing done"); return 0; }
	sync();
	if (fsctl("/", HFSIOC_RESIZE_VOLUME, &want, 0)) { say("hfsgrow: FAILED: %s (%d)", strerror(errno), errno); return 1; }
	sync();
	say("hfsgrow: %s", size("after") >= want ? "done" : "FAILED: the size did not change");
	return 0;
}
