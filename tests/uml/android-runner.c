// SPDX-License-Identifier: GPL-2.0-only
/* A stock Android ramdisk and its two disks on the same native UML host ABI. */
#include "host.h"
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

struct test_services {
    int control;
    int (*connect)(uint32_t port, unsigned timeout_ms);
};

/* A test client inherits one end of a socketpair. It can request only the
 * two stock services in this disposable guest. No host listener is needed. */
static void *serve_client(void *data)
{
    const struct test_services *test = data;
    char request;
    while (recv(test->control, &request, 1, 0) == 1) {
        unsigned port = request == 'G' ? 5558 : request == 'A' ? 5555 : 0;
        if (!port) break;
        int fd = test->connect(port, 1000);
        if (fd < 0) {
            if (send(test->control, "X", 1, MSG_NOSIGNAL) < 0) break;
            continue;
        }
        struct iovec byte = {&request, 1};
        union { struct cmsghdr align; char buffer[CMSG_SPACE(sizeof(int))]; } rights = {0};
        struct msghdr msg = {.msg_iov = &byte, .msg_iovlen = 1,
            .msg_control = rights.buffer, .msg_controllen = sizeof(rights.buffer)};
        struct cmsghdr *header = CMSG_FIRSTHDR(&msg);
        header->cmsg_level = SOL_SOCKET;
        header->cmsg_type = SCM_RIGHTS;
        header->cmsg_len = CMSG_LEN(sizeof(fd));
        memcpy(CMSG_DATA(header), &fd, sizeof(fd));
        int sent = sendmsg(test->control, &msg, MSG_NOSIGNAL);
        close(fd);
        if (sent != 1) break;
    }
    return NULL;
}

static void output(const char *s, size_t n) { fwrite(s, 1, n, stderr); }
static int stopping(void) { return 0; }

int main(int argc, char **argv)
{
    if (argc < 5) return 2;
    void *lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!lib) { fprintf(stderr, "%s\n", dlerror()); return 1; }
    int (*start)(const struct harmosail_host *, int, char **, const char *, unsigned, const char *) =
        dlsym(lib, "harmosail_native_run_v4");
    FILE *ram = tmpfile();
    if (!start || !ram) return 1;
    const char *control = getenv("HARMOSAIL_TEST_SERVICE_FD");
    struct test_services test;
    if (control) {
        char *end;
        long fd = strtol(control, &end, 10);
        if (*end || fd < 3 || fd > INT32_MAX) return 2;
        test.control = (int)fd;
        test.connect = dlsym(lib, "harmosail_vsock_connect");
        pthread_t worker;
        if (!test.connect || pthread_create(&worker, NULL, serve_client, &test)) return 1;
        pthread_detach(worker);
    }
    struct harmosail_host host = {fileno(ram), output, stopping};
    return start(&host, argc - 4, argv + 4, argv[2], 0, argv[3]);
}
