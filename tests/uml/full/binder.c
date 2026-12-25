// SPDX-License-Identifier: GPL-2.0-only
/* A private binderfs device, a context manager and an independent client. */
#include <fcntl.h>
#include <linux/android/binderfs.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

static void fail(const char *step)
{
    perror(step);
    exit(1);
}

static int endpoint(const char *name)
{
    int fd = open(name, O_RDWR | O_CLOEXEC);
    if (fd < 0) fail("open binder");
    if (mmap(NULL, 65536, PROT_READ, MAP_PRIVATE, fd, 0) == MAP_FAILED)
        fail("map binder transaction area");
    return fd;
}

static void send_command(int fd, uint32_t cmd, const void *payload)
{
    unsigned char buf[sizeof(cmd) + sizeof(struct binder_transaction_data)];
    size_t size = _IOC_SIZE(cmd);
    if (size > sizeof(buf) - sizeof(cmd)) abort();
    memcpy(buf, &cmd, sizeof(cmd));
    if (size) memcpy(buf + sizeof(cmd), payload, size);
    struct binder_write_read io = {.write_buffer = (uintptr_t)buf, .write_size = sizeof(cmd) + size};
    if (ioctl(fd, BINDER_WRITE_READ, &io) || io.write_consumed != io.write_size)
        fail("write binder command");
}

static void send_text(int fd, uint32_t cmd, const char *text)
{
    struct binder_transaction_data txn = {
        .code = 1, .data_size = strlen(text) + 1, .data.ptr.buffer = (uintptr_t)text
    };
    send_command(fd, cmd, &txn);
}

static void receive_text(int fd, uint32_t wanted, const char *text, pid_t sender)
{
    for (;;) {
        unsigned char buf[512];
        struct binder_write_read io = {.read_buffer = (uintptr_t)buf, .read_size = sizeof(buf)};
        if (ioctl(fd, BINDER_WRITE_READ, &io)) fail("read binder command");
        for (size_t offset = 0; offset < io.read_consumed;) {
            uint32_t cmd;
            if (io.read_consumed - offset < sizeof(cmd)) abort();
            memcpy(&cmd, buf + offset, sizeof(cmd));
            offset += sizeof(cmd);
            if (_IOC_SIZE(cmd) > io.read_consumed - offset) abort();
            if (cmd == wanted) {
                struct binder_transaction_data txn;
                memcpy(&txn, buf + offset, sizeof(txn));
                if (txn.data_size != strlen(text) + 1 ||
                    memcmp((void *)(uintptr_t)txn.data.ptr.buffer, text, txn.data_size) ||
                    (sender && txn.sender_pid != sender)) {
                    fprintf(stderr, "Unexpected binder sender or message\n");
                    exit(1);
                }
                send_command(fd, BC_FREE_BUFFER, &txn.data.ptr.buffer);
                return;
            }
            if (cmd != BR_NOOP && cmd != BR_TRANSACTION_COMPLETE && cmd != BR_SPAWN_LOOPER) {
                fprintf(stderr, "Unexpected binder command %#x\n", cmd);
                exit(1);
            }
            offset += _IOC_SIZE(cmd);
        }
    }
}

int main(int argc, char **argv)
{
    if (argc != 2 || chdir(argv[1])) return 2;
    alarm(20);
    int ctl = open("binder-control", O_RDWR | O_CLOEXEC);
    if (ctl < 0) fail("open binder-control");
    struct binderfs_device dev = {.name = "harmosail-test"};
    if (ioctl(ctl, BINDER_CTL_ADD, &dev)) fail("create binder device");
    close(ctl);
    int server = endpoint(dev.name);
    struct binder_version version;
    if (ioctl(server, BINDER_VERSION, &version)) fail("binder version");
    if (ioctl(server, BINDER_SET_CONTEXT_MGR, 0)) fail("register context manager");
    send_command(server, BC_ENTER_LOOPER, NULL);
    pid_t child = fork();
    if (child < 0) fail("fork client");
    if (!child) {
        alarm(20);
        close(server);
        int client = endpoint(dev.name);
        send_text(client, BC_TRANSACTION, "HarmoSail request");
        receive_text(client, BR_REPLY, "HarmoSail reply", 0);
        close(client);
        _exit(0);
    }
    receive_text(server, BR_TRANSACTION, "HarmoSail request", child);
    send_text(server, BC_REPLY, "HarmoSail reply");
    int status;
    if (waitpid(child, &status, 0) != child || status) return 1;
    close(server);
    printf("Binder protocol %d: client %d, server %d, HarmoSail reply\n",
           version.protocol_version, child, getpid());
    return 0;
}
