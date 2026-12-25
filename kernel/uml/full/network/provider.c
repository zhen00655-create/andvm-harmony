// SPDX-License-Identifier: GPL-2.0-or-later
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "libslirp.h"

#define API __attribute__((visibility("default")))
static pthread_mutex_t net_lock = PTHREAD_MUTEX_INITIALIZER;
static Slirp *nat;
static int ssh_forwarded;
static int channel[2] = {-1, -1};
static struct pollfd *fds;
static size_t used, capacity;

static int64_t clock_ns(void *unused)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (int64_t)now.tv_sec * 1000000000 + now.tv_nsec;
}
static ssize_t deliver(const void *frame, size_t size, void *unused)
{
	if (size > 2048) return -1;
	return send(channel[1], frame, size, MSG_DONTWAIT | MSG_NOSIGNAL);
}
static void watch_socket(int fd, void *unused) { (void)fd; }
static void guest_error(const char *message, void *unused)
{
	/* A malformed client frame is dropped by SLiRP. */
	(void)message;
	(void)unused;
}
static void notify(void *unused) { (void)unused; }

static int add_fd(int fd, int events, void *unused)
{
	if (used == capacity) {
		size_t next = capacity ? 2 * capacity : 16;
		struct pollfd *more = realloc(fds, next * sizeof(*more));
		if (!more) return -1;
		fds = more;
		capacity = next;
	}
	short mask = 0;
	if (events & SLIRP_POLL_IN) mask |= POLLIN;
	if (events & SLIRP_POLL_OUT) mask |= POLLOUT;
	if (events & SLIRP_POLL_PRI) mask |= POLLPRI;
	fds[used] = (struct pollfd){fd, mask, 0};
	return (int)used++;
}
static int revents(int i, void *unused)
{
	if (i < 0 || (size_t)i >= used) return 0;
	short mask = fds[i].revents;
	return ((mask & POLLIN) ? SLIRP_POLL_IN : 0) |
	       ((mask & POLLOUT) ? SLIRP_POLL_OUT : 0) |
	       ((mask & POLLPRI) ? SLIRP_POLL_PRI : 0) |
	       ((mask & (POLLERR | POLLNVAL)) ? SLIRP_POLL_ERR : 0) |
	       ((mask & POLLHUP) ? SLIRP_POLL_HUP : 0);
}

/* CPU0 polls; the transmit path can run on either vCPU. SLiRP's mbuf and
 * socket lists belong to one instance and must have a single caller at a time. */
API void harmosail_net_poll(void)
{
	if (pthread_mutex_trylock(&net_lock) != 0) return;
	if (!nat) {
		pthread_mutex_unlock(&net_lock);
		return;
	}
	uint32_t timeout = 0;
	used = 0;
	slirp_pollfds_fill_socket(nat, &timeout, add_fd, NULL);
	int rc = poll(fds, used, 0);
	slirp_pollfds_poll(nat, rc < 0, revents, NULL);
	pthread_mutex_unlock(&net_lock);
}
static void close_locked(void)
{
	if (nat) slirp_cleanup(nat);
	ssh_forwarded = 0;
	nat = NULL;
	for (int i = 0; i < 2; ++i) {
		if (channel[i] >= 0) close(channel[i]);
		channel[i] = -1;
	}
	free(fds);
	fds = NULL;
	used = capacity = 0;
}

API void harmosail_net_close(void)
{
	pthread_mutex_lock(&net_lock);
	close_locked();
	pthread_mutex_unlock(&net_lock);
}
static int open_locked(unsigned char mac[6], unsigned int *mtu)
{
	static const SlirpCb ops = {.send_packet = deliver, .guest_error = guest_error, .clock_get_ns = clock_ns,
		.register_poll_socket = watch_socket, .unregister_poll_socket = watch_socket, .notify = notify};
	if (!nat) {
		if (socketpair(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, channel) < 0)
			return -errno;
		SlirpConfig cfg = {.version = 6, .in_enabled = true, .disable_host_loopback = true,
			.if_mtu = 1500, .if_mru = 1500};
		inet_pton(AF_INET, "10.0.2.0", &cfg.vnetwork);
		inet_pton(AF_INET, "255.255.255.0", &cfg.vnetmask);
		inet_pton(AF_INET, "10.0.2.2", &cfg.vhost);
		inet_pton(AF_INET, "10.0.2.3", &cfg.vnameserver);
		inet_pton(AF_INET, "10.0.2.15", &cfg.vdhcp_start);
		nat = slirp_new(&cfg, &ops, NULL);
		if (!nat) { close_locked(); return -EIO; }
		/* The phone browser reaches the Debian service without a LAN listener. */
		struct in_addr loopback = { .s_addr = htonl(INADDR_LOOPBACK) };
		if (slirp_add_hostfwd(nat, 0, loopback, 8080, cfg.vdhcp_start, 8080) < 0)
			fprintf(stderr, "HarmoSail: phone browser forwarding unavailable on 127.0.0.1:8080\n");
	}
	memcpy(mac, (unsigned char[]){0x52,0x54,0x00,0x12,0x34,0x56}, 6);
	*mtu = 1500;
	return 0;
}
API int darwin_uml_net_open(unsigned char mac[6], unsigned int *mtu)
{
	pthread_mutex_lock(&net_lock);
	int result = open_locked(mac, mtu);
	pthread_mutex_unlock(&net_lock);
	return result;
}
/* The RX datagram fd stays registered until the carrier shuts down. Reading
 * queued frames doesn't call SLiRP or touch its packet buffers. */
API int darwin_uml_net_irq_fd(void) { return channel[0]; }
API int darwin_uml_net_read(void *buffer, unsigned long len)
{
	ssize_t result = recv(channel[0], buffer, len, MSG_DONTWAIT);
	return result >= 0 ? (int)result : -errno;
}
API int darwin_uml_net_write(const void *buffer, unsigned long len)
{
	if (len < 14 || len > 2048) return -EINVAL;
	pthread_mutex_lock(&net_lock);
	int result = nat ? 0 : -EINVAL;
	if (nat) slirp_input(nat, buffer, len);
	pthread_mutex_unlock(&net_lock);
	return result;
}

/* Opt-in LAN SSH listener; separate from the loopback-only browser port. */
API int harmosail_ssh_forward(int enabled)
{
    pthread_mutex_lock(&net_lock);
    int result = 0;
    struct in_addr host = { .s_addr = htonl(INADDR_ANY) }, guest;
    inet_pton(AF_INET, "10.0.2.15", &guest);
    if (!nat) result = -1;
    else if (!!enabled != ssh_forwarded) {
        result = enabled ? slirp_add_hostfwd(nat, 0, host, 2222, guest, 22)
                         : slirp_remove_hostfwd(nat, 0, host, 2222);
        if (!result) ssh_forwarded = !!enabled;
    }
    pthread_mutex_unlock(&net_lock);
    return result;
}
