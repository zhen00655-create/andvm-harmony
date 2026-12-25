// SPDX-License-Identifier: GPL-2.0-only
/* The disk directory is locked for the session. An empty file is a complete
 * record: its name identifies the validated disk and creation is atomic. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>
#include "host.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int directory = -1;
static char marker[192];
static int hidden, transitioning, armed, restart_notice;

static void update_locked(void)
{
	if (directory < 0) return;
	if (hidden && !armed) {
		int fd = openat(directory, marker, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC | O_NOFOLLOW, 0600);
		if (fd >= 0) {
			close(fd);
			armed = 1;
		} else if (errno == EEXIST) {
			armed = 1;
		} else {
			perror("HarmoSail: record background session");
		}
	} else if (!hidden && !transitioning && armed) {
		if (!unlinkat(directory, marker, 0) || errno == ENOENT) armed = 0;
		else perror("HarmoSail: clear background session");
	}
}

void harmosail_marker_open(int dir, const char *image)
{
	pthread_mutex_lock(&lock);
	directory = dir;
	snprintf(marker, sizeof(marker), ".harmosail-background-%s", image && *image ? image : "builtin");
	if (!unlinkat(directory, marker, 0)) {
		__atomic_store_n(&restart_notice, 1, __ATOMIC_RELEASE);
	} else if (errno != ENOENT) {
		perror("HarmoSail: consume previous background session");
	}
	update_locked();
	pthread_mutex_unlock(&lock);
}

void harmosail_session_visible(int visible)
{
	pthread_mutex_lock(&lock);
	hidden = !visible;
	update_locked();
	pthread_mutex_unlock(&lock);
}

void harmosail_marker_transition(int pending)
{
	pthread_mutex_lock(&lock);
	transitioning = pending;
	update_locked();
	pthread_mutex_unlock(&lock);
}

int harmosail_take_restart_notice(void)
{
	return __atomic_exchange_n(&restart_notice, 0, __ATOMIC_ACQ_REL);
}

void harmosail_marker_close(void)
{
	pthread_mutex_lock(&lock);
	hidden = transitioning = 0;
	update_locked();
	directory = -1;
	armed = 0;
	pthread_mutex_unlock(&lock);
}
