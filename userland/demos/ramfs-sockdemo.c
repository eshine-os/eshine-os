/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>

static int transfer(int from, int to, const char *data, char *buf, size_t len)
{
    size_t sent = 0, received = 0;

    while (sent < len) {
        ssize_t n = send(from, data + sent, len - sent, 0);
        if (n <= 0)
            return -1;
        sent += n;
    }
    while (received < len) {
        ssize_t n = recv(to, buf + received, len - received, 0);
        if (n <= 0)
            return -1;
        received += n;
    }
    return memcmp(data, buf, len);
}

int main(void)
{
    static const char token[] = "ESHINE57";
    char request[sizeof(token)], reply[sizeof(token)];
    struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = "/tmp/sockdemo" };
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    int c = -1, cs = -1, rc = 1;
    const char *step = "listen";

    if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof(a)) || listen(s, 4))
        goto out;
    step = "connect";
    c = socket(AF_UNIX, SOCK_STREAM, 0);
    if (c < 0 || connect(c, (struct sockaddr *)&a, sizeof(a)))
        goto out;
    step = "accept";
    cs = accept(s, NULL, NULL);
    if (cs < 0)
        goto out;
    step = "echo";
    if (transfer(c, cs, token, request, sizeof(token) - 1) ||
        transfer(cs, c, request, reply, sizeof(token) - 1))
        goto out;
    step = "shutdown";
    if (shutdown(c, SHUT_RDWR))
        goto out;
    step = "close";
    rc = 0;
out:
    if (cs >= 0 && close(cs))
        rc = 1;
    if (c >= 0 && close(c))
        rc = 1;
    if (s >= 0 && close(s))
        rc = 1;
    if (rc)
        printf("sockdemo: %s failed\n", step);
    else
        printf("sockdemo: echo ok <%s>\n", token);
    return rc;
}
