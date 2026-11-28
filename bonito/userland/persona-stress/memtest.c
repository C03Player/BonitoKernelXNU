// memtest [PROCS MB ROUNDS]: ON THE TEST COPY, as root: PROCS children each fill MB of memory with a pattern that depends on address,
// child and round, and read it back, ROUNDS times. The kernel log shows how far it got (every exec is logged): mem-started, mem-c<ID>r<N>
// (each child, per round), mem-corrupt (a word read back wrong), mem-killed (a child died), mem-passed / mem-failed at the end.
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

extern int memorystatus_control(uint32_t, int32_t, uint32_t, void *, size_t);
extern char **environ;

static pid_t start(const char *path, char **argv) {
	pid_t pid;
	return posix_spawn(&pid, path, NULL, NULL, argv, environ) ? -1 : pid;
}
static void mark(const char *name) {
	char path[128];
	snprintf(path, sizeof path, "/usr/local/bin/%s", name);
	char *argv[] = { path, "mark", NULL };
	pid_t pid = start(path, argv);
	if (pid > 0) waitpid(pid, NULL, 0);
}
static uint64_t pattern(uint64_t i, uint64_t seed) {
	uint64_t x = (i + 1) * 0x9e3779b97f4a7c15ULL ^ seed * 0xbf58476d1ce4e5b9ULL;
	return x ^ (x >> 29);
}

int main(int argc, char **argv) {
	if (argc > 1 && !strcmp(argv[1], "mark")) return 0;
	if (argc > 4 && !strcmp(argv[1], "child")) {
		int id = atoi(argv[2]), rounds = atoi(argv[4]);
		size_t len = (size_t)atoi(argv[3]) << 20, n = len / 8;
		memorystatus_control(6 /* SET_JETSAM_TASK_LIMIT */, getpid(), 2048, NULL, 0);
		uint64_t *p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
		if (p == MAP_FAILED) return 3;
		for (int r = 0; r < rounds; r++) {
			uint64_t seed = (uint64_t)id << 32 | r;
			for (size_t i = 0; i < n; i++) p[i] = pattern(i, seed);
			sleep(2);
			for (size_t i = 0; i < n; i++)
				if (p[i] != pattern(i, seed)) { mark("mem-corrupt"); return 2; }
			char name[32];
			snprintf(name, sizeof name, "mem-c%dr%d", id, r + 1);
			mark(name);
		}
		return 0;
	}
	int procs = argc > 1 ? atoi(argv[1]) : 8, good = 0;
	char *mb = argc > 2 ? argv[2] : "180", *rounds = argc > 3 ? argv[3] : "20";
	mark("mem-started");
	for (int i = 0; i < procs; i++) {
		char id[8];
		snprintf(id, sizeof id, "%d", i);
		char *child[] = { argv[0], "child", id, mb, rounds, NULL };
		if (start(argv[0], child) < 0) mark("mem-nospawn");
	}
	for (int status; wait(&status) > 0;) {
		if (WIFEXITED(status) && !WEXITSTATUS(status)) good++;
		else if (WIFSIGNALED(status)) mark("mem-killed");
	}
	mark(good == procs ? "mem-passed" : "mem-failed");
	return good != procs;
}
