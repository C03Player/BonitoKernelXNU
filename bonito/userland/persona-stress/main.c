// persona-stress [N]: ON THE TEST COPY, as mobile: start N (default 600) children "in persona 99" as root, the way package managers do,
// and wait for each. A kernel that miscounts processes per user panics when they exit.
#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern int posix_spawnattr_set_persona_np(const posix_spawnattr_t *, uid_t, uint32_t);
extern int posix_spawnattr_set_persona_uid_np(const posix_spawnattr_t *, uid_t);
extern int posix_spawnattr_set_persona_gid_np(const posix_spawnattr_t *, gid_t);
extern char **environ;

// A word in the kernel log: run a copy of this program under that name (it logs every exec).
static void mark(const char *self, const char *name) {
	char path[128];
	snprintf(path, sizeof path, "/usr/local/bin/%s", name);
	char *child[] = { path, "child", NULL };
	pid_t pid; int status;
	if (!posix_spawn(&pid, path, NULL, NULL, child, environ)) waitpid(pid, &status, 0);
}

int main(int argc, char **argv) {
	if (argc > 1 && !strcmp(argv[1], "child")) return getuid() != 0;
	int n = argc > 1 ? atoi(argv[1]) : 600, good = 0;
	posix_spawnattr_t a;
	posix_spawnattr_init(&a);
	posix_spawnattr_set_persona_np(&a, 99, 1 /* OVERRIDE */);
	posix_spawnattr_set_persona_uid_np(&a, 0);
	posix_spawnattr_set_persona_gid_np(&a, 0);
	mark(argv[0], "stress-started");
	int failed = 0;
	for (int i = 0; i < n; i++) {
		char *child[] = { argv[0], "child", NULL };
		pid_t pid; int status;
		if (i && i % 100 == 0) {
			char name[32];
			snprintf(name, sizeof name, "stress-at%d", i);
			mark(argv[0], name);
		}
		int e = posix_spawn(&pid, argv[0], NULL, &a, child, environ);
		if (e) {
			if (!failed++) mark(argv[0], e == EPERM ? "stress-eperm" : e == EAGAIN ? "stress-eagain" : e == ENOMEM ? "stress-enomem" : "stress-eother");
			continue;
		}
		if (waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status)) good++;
		else if (!failed++) mark(argv[0], WIFSIGNALED(status) ? "stress-signal" : "stress-wait");
	}
	mark(argv[0], good == n ? "stress-passed" : "stress-failed");
	return good != n;
}
