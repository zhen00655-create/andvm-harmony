// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>
#include "host.h"

int main(void)
{
	char tmp[] = "/tmp/harmosail-background-marker-XXXXXX";
	assert(mkdtemp(tmp));
	int dir = open(tmp, O_RDONLY | O_DIRECTORY);
	assert(dir >= 0);
	const char *disk = "harmosail-vm-test.img";
	const char *record = ".harmosail-background-harmosail-vm-test.img";
	pid_t child = fork();
	assert(child >= 0);
	if (!child) {
		harmosail_marker_open(dir, disk);
		assert(!harmosail_take_restart_notice());
		harmosail_session_visible(0);
		assert(faccessat(dir, record, F_OK, 0) == 0);
		harmosail_session_visible(1);
		assert(faccessat(dir, record, F_OK, 0) == -1);
		harmosail_session_visible(0);
		harmosail_marker_transition(1);
		harmosail_session_visible(1);
		assert(faccessat(dir, record, F_OK, 0) == 0);
		_exit(0); /* The first process ends before Linux finishes resuming. */
	}
	int status;
	assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
	harmosail_marker_open(dir, "");
	assert(!harmosail_take_restart_notice());
	harmosail_marker_close();
	harmosail_marker_open(dir, disk);
	assert(harmosail_take_restart_notice() && !harmosail_take_restart_notice());
	assert(faccessat(dir, record, F_OK, 0) == -1);
	harmosail_session_visible(0);
	harmosail_marker_transition(1);
	harmosail_session_visible(1);
	harmosail_session_visible(0);
	harmosail_marker_transition(0);
	assert(faccessat(dir, record, F_OK, 0) == 0);
	harmosail_session_visible(1);
	assert(faccessat(dir, record, F_OK, 0) == -1);
	harmosail_session_visible(0);
	harmosail_marker_close();
	assert(faccessat(dir, record, F_OK, 0) == -1);
	close(dir);
	assert(rmdir(tmp) == 0);
	return 0;
}
