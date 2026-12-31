/* -*- c-file-style:"stroustrup"; indent-tabs-mode: nil -*- */
/*
 * Regression test for pbpal_resolv_and_connect() socket leak.
 *
 * Built with PUBNUB_USE_IPV6, the blocking getaddrinfo() path tried the
 * resolved addresses twice after a successful connect: the first pass
 * connected pb->pal.socket and the second pass overwrote it with a new
 * socket, so the first (still connected) socket was never closed.
 *
 * The test starts a TCP listener on the loopback interface, points a sync
 * context at it and calls pbpal_resolv_and_connect(). Exactly one connection
 * must reach the listener; a leaked socket shows up as an extra connection.
 *
 * Build (from the repository root):
 *   make -C posix -f posix.mk pbpal_resolv_and_connect_test
 * Run:
 *   ./posix/pbpal_resolv_and_connect_test
 */
#include "pubnub_internal.h"
#include "pubnub_sync.h"
#include "core/pbpal.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>


#define MAX_ACCEPTED 8

static void set_nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) { fcntl(fd, F_SETFL, flags | O_NONBLOCK); }
}

static int make_listener(int family, const void* addr, socklen_t addr_len)
{
    int fd = socket(family, SOCK_STREAM, 0);
    int on = 1;
    if (fd < 0) { return -1; }
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
#if defined(IPV6_V6ONLY) && defined(AF_INET6)
    if (AF_INET6 == family) {
        setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &on, sizeof on);
    }
#endif
    if (0 != bind(fd, (const struct sockaddr*)addr, addr_len)
        || 0 != listen(fd, 8)) {
        close(fd);
        return -1;
    }
    set_nonblocking(fd);
    return fd;
}

static int accept_all(int fd, int* accepted, int max)
{
    int count = 0;
    for (;;) {
        int client = accept(fd, NULL, NULL);
        if (client < 0) { break; }
        if (count < max) { accepted[count] = client; }
        ++count;
    }
    return count;
}

int main(void)
{
    struct sockaddr_in  v4;
    struct sockaddr_in6 v6;
    socklen_t           v4len = sizeof v4;
    int                 listen4 = -1;
    int                 listen6 = -1;
    int                 port    = 0;
    int                 accepted[MAX_ACCEPTED];
    struct pollfd       fds[2];
    nfds_t              nfds = 0;
    int                 total = 0;
    pubnub_t*           pb;
    enum pbpal_resolv_n_connect_result rslt;

    memset(&v4, 0, sizeof v4);
    v4.sin_family      = AF_INET;
    v4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    v4.sin_port        = 0;
    listen4 = make_listener(AF_INET, &v4, sizeof v4);
    if (listen4 < 0) {
        perror("bind/listen IPv4");
        return 2;
    }
    if (0 != getsockname(listen4, (struct sockaddr*)&v4, &v4len)) {
        perror("getsockname");
        close(listen4);
        return 2;
    }
    port = ntohs(v4.sin_port);

    memset(&v6, 0, sizeof v6);
    v6.sin6_family = AF_INET6;
    v6.sin6_addr   = in6addr_loopback;
    v6.sin6_port   = htons((uint16_t)port);
    listen6 = make_listener(AF_INET6, &v6, sizeof v6);

    pb = pubnub_alloc();
    if (NULL == pb) {
        fprintf(stderr, "FAIL: pubnub_alloc() failed\n");
        return 2;
    }
    pubnub_init(pb, "demo", "demo");
    if (0 != pubnub_origin_set(pb, "localhost")
        || 0 != pubnub_port_set(pb, (uint16_t)port)) {
        fprintf(stderr, "FAIL: could not set origin/port\n");
        return 2;
    }
    pb->state = PBS_READY;

    rslt = pbpal_resolv_and_connect(pb);

    fds[0].fd      = listen4;
    fds[0].events  = POLLIN;
    fds[0].revents = 0;
    ++nfds;
    if (listen6 >= 0) {
        fds[1].fd      = listen6;
        fds[1].events  = POLLIN;
        fds[1].revents = 0;
        ++nfds;
    }
    /* The sync connect() is blocking, so pending connections are already in
       the listener backlog. Give the kernel a short moment to settle. */
    poll(fds, nfds, 100);
    total = accept_all(listen4, accepted, MAX_ACCEPTED);
    if (listen6 >= 0) {
        total += accept_all(listen6, accepted, MAX_ACCEPTED);
    }

    if (pbpal_connect_success != rslt) {
        fprintf(stderr,
                "FAIL: pbpal_resolv_and_connect() returned %d, expected %d\n",
                (int)rslt,
                (int)pbpal_connect_success);
        return 1;
    }
    if (1 != total) {
        fprintf(stderr,
                "FAIL: expected 1 connection to the listener, got %d "
                "(leaked connected socket)\n",
                total);
        return 1;
    }
    if (SOCKET_INVALID == pb->pal.socket) {
        fprintf(stderr, "FAIL: context socket is invalid after connect\n");
        return 1;
    }

    printf("PASS: one socket connected, no leaked connection\n");
    return 0;
}
