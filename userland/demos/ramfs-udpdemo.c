/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include <arpa/inet.h>
#include <errno.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define CLIENT_PORT 4621
#define SERVER_PORT 4620
#define ROUNDS 2

static struct sockaddr_in endpoint(const char *ip, unsigned short port)
{
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(port) };

    if (inet_pton(AF_INET, ip, &addr.sin_addr) != 1)
        addr.sin_addr.s_addr = 0;
    return addr;
}

static int bind_to(const struct sockaddr_in *addr)
{
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);

    if (fd < 0)
        return -1;
    if (bind(fd, (const struct sockaddr *)addr, sizeof(*addr)) < 0) {
        int saved = errno;

        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

static int receive(int fd, const struct sockaddr_in *peer, const char *expected)
{
    struct timespec start, now;
    char payload[44];
    size_t expected_len = strlen(expected);

    if (clock_gettime(CLOCK_MONOTONIC, &start) < 0)
        return -1;
    for (;;) {
        struct sockaddr_in from;
        socklen_t len = sizeof(from);
        ssize_t got = recvfrom(fd, payload, sizeof(payload), MSG_DONTWAIT,
                               (struct sockaddr *)&from, &len);

        if (got >= 0) {
            if (len == sizeof(from) && from.sin_family == AF_INET &&
                from.sin_port == peer->sin_port &&
                from.sin_addr.s_addr == peer->sin_addr.s_addr &&
                (size_t)got == expected_len && !memcmp(payload, expected, expected_len))
                return 0;
            errno = EPROTO;
            return -1;
        }
        if (errno != EAGAIN && errno != EWOULDBLOCK)
            return -1;
        if (clock_gettime(CLOCK_MONOTONIC, &now) < 0)
            return -1;
        if (now.tv_sec > start.tv_sec + 20 ||
            (now.tv_sec == start.tv_sec + 20 && now.tv_nsec >= start.tv_nsec)) {
            errno = ETIMEDOUT;
            return -1;
        }
        sched_yield();
    }
}

static int exchange(int fd, int server, const struct sockaddr_in *peer,
                    const char *token, int round)
{
    char request[40], response[40];
    const char *out;

    snprintf(request, sizeof(request), "request-%s-%d", token, round);
    snprintf(response, sizeof(response), "reply-%s-%d", token, round);
    if (server && receive(fd, peer, request) < 0)
        return -1;
    out = server ? response : request;
    if (sendto(fd, out, strlen(out), 0, (const struct sockaddr *)peer,
               sizeof(*peer)) != (ssize_t)strlen(out))
        return -1;
    if (!server) {
        if (round == 1) {
            printf("udp vm0 sent %s\n", token);
            fflush(stdout);
        }
        if (receive(fd, peer, response) < 0)
            return -1;
    }
    printf("udp %s round %d verified %s\n", server ? "vm2" : "vm0", round, token);
    fflush(stdout);
    return 0;
}

int main(int argc, char **argv)
{
    struct sockaddr_in local, peer;
    int server, fd = -1;

    if (argc != 3 || !*argv[2] || strlen(argv[2]) > 20 ||
        (strcmp(argv[1], "server") && strcmp(argv[1], "client"))) {
        fprintf(stderr, "usage: udpdemo {server|client} token\n");
        return 2;
    }
    server = !strcmp(argv[1], "server");
    local = endpoint(server ? "10.0.0.2" : "10.0.0.1",
                     server ? SERVER_PORT : CLIENT_PORT);
    peer = endpoint(server ? "10.0.0.1" : "10.0.0.2",
                    server ? CLIENT_PORT : SERVER_PORT);
    if (server) {
        fd = bind_to(&local);
        if (fd < 0)
            goto fail;
        printf("udp vm2 ready %s\n", argv[2]);
        fflush(stdout);
    }
    for (int round = 1; round <= ROUNDS; ++round) {
        if (!server)
            fd = bind_to(&local);
        if (fd < 0 || exchange(fd, server, &peer, argv[2], round) < 0)
            goto fail;
        if (!server) {
            if (close(fd) < 0)
                goto fail;
            fd = -1;
        }
    }
    if (server && close(fd) < 0)
        goto fail;
    return 0;

fail:
    perror("udpdemo");
    return 1;
}
