// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <sched.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

/* A forked process sends a byte through a pipe on CPU1. The reader is
 * pinned to CPU0. Both query their actual Linux CPU after migration. */
static int pin(int cpu)
{
	cpu_set_t set;
	CPU_ZERO(&set);
	CPU_SET(cpu, &set);
	if (sched_setaffinity(0, sizeof(set), &set)) return -1;
	return sched_getcpu();
}

int main(void)
{
	int fds[2], status;
	if (pin(0) != 0 || pipe(fds)) return 1;
	pid_t pid = fork();
	if (pid < 0) return 1;
	if (!pid) {
		close(fds[0]);
		char cpu = pin(1);
		_exit(cpu != 1 || write(fds[1], &cpu, 1) != 1);
	}
	close(fds[1]);
	char cpu;
	if (read(fds[0], &cpu, 1) != 1 || waitpid(pid, &status, 0) != pid ||
	    !WIFEXITED(status) || WEXITSTATUS(status) || cpu != 1 || sched_getcpu() != 0)
		return 1;
	puts("AFFINITY parent=0 child=1");
	return 0;
}
