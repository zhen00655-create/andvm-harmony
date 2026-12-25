// SPDX-License-Identifier: GPL-2.0-or-later
#include <sys/socket.h>
#include <linux/vm_sockets.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    if (argc != 2 || strlen(argv[1]) != 12) return 2;
    int listener = socket(AF_VSOCK, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_vm local = {.svm_family=AF_VSOCK, .svm_cid=VMADDR_CID_ANY, .svm_port=4168};
    if (listener < 0 || bind(listener, (void*)&local, sizeof(local)) || listen(listener, 1)) {
        perror("guest vsock listen"); return 1;
    }
    struct sockaddr_vm peer;
    socklen_t length = sizeof(peer);
    int fd = accept(listener, (void*)&peer, &length);
    if (fd < 0 || peer.svm_cid != VMADDR_CID_HOST) return 3;
    char challenge[12];
    if (recv(fd, challenge, sizeof(challenge), MSG_WAITALL) != sizeof(challenge) ||
        memcmp(challenge, argv[1], sizeof(challenge))) return 4;
    char reply[12];
    for (size_t i = 0; i < sizeof(reply); ++i) reply[i] = challenge[sizeof(reply)-1-i];
    if (send(fd, reply, sizeof(reply), MSG_NOSIGNAL) != sizeof(reply)) return 5;
    close(fd);
    close(listener);
    printf("Linux received vsock challenge %s from CID %u\n", argv[1], peer.svm_cid);
    return 0;
}
