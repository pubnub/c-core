/* -*- c-file-style:"stroustrup"; indent-tabs-mode: nil -*- */
#include "pubnub_internal.h"

#include "core/pbpal.h"
#include "core/pubnub_assert.h"
#if PUBNUB_USE_LOGGER
#include "core/pubnub_logger.h"
#endif // PUBNUB_USE_LOGGER
#include "lib/sockets/pbpal_adns_sockets.h"
#include "lib/sockets/pbpal_socket_blocking_io.h"
#ifdef PUBNUB_NTF_RUNTIME_SELECTION
#include "core/pubnub_ntf_enforcement.h"
#endif

#include <stdio.h>
#include <string.h>
#include <sys/types.h>

#if defined(_WIN32)
#include "windows/pubnub_get_native_socket.h"
#include <mstcpip.h>
#include <winsock2.h>
typedef ADDRESS_FAMILY sa_family_t;
#if defined(PUBNUB_CALLBACK_API)
#include "windows/pbpal_dns_query_ex.h"
#endif
#else
#include "posix/pubnub_get_native_socket.h"
#include <netinet/tcp.h>
#include <poll.h>
#endif

#define PUBNUB_DEFAULT_IPV4_DNS_SERVER "8.8.8.8"
#define PUBNUB_DEFAULT_IPV6_DNS_SERVER "2001:4860:4860:0000:0000:0000:0000:8888"
#define HTTP_PORT 80
#define TLS_PORT 443

#ifndef PUBNUB_CALLBACK_API
#define send_dns_query(pb, x, y, z, v) -1
#if PUBNUB_USE_MULTIPLE_ADDRESSES
#define read_dns_response(pb, x, y, z, v, p) -1
#else /* PUBNUB_USE_MULTIPLE_ADDRESSES */
#define read_dns_response(pb, x, y, z) -1
#endif /* !PUBNUB_USE_MULTIPLE_ADDRESSES */

#else /* !PUBNUB_CALLBACK_API */
/** Considering the size of bit field for DNS queries sent */
PUBNUB_STATIC_ASSERT(
    PUBNUB_MAX_DNS_QUERIES < (1 << SENT_QUERIES_SIZE_IN_BITS),
    PUBNUB_MAX_DNS_QUERIES_is_too_big);
#if PUBNUB_CHANGE_DNS_SERVERS
/** Considering the size of bit field for DNS servers rotations count */
PUBNUB_STATIC_ASSERT(
    PUBNUB_MAX_DNS_ROTATION < (1 << ROTATIONS_COUNT_SIZE_IN_BITS),
    PUBNUB_MAX_DNS_ROTATION_is_too_big);
#endif /* PUBNUB_CHANGE_DNS_SERVERS */
#if PUBNUB_USE_IPV6
typedef struct sockaddr_storage sockaddr_inX_t;
#else  /* PUBNUB_USE_IPV6 */
typedef struct sockaddr_in sockaddr_inX_t;
#endif /* !PUBNUB_USE_IPV6 */
#endif /* PUBNUB_CALLBACK_API */

#if PUBNUB_USE_IPV6
/** Check whether the source address is a Global Unicast address (2000::/3)
 *  from a real interface — not a tunnel pseudo-interface.
 *
 *  Only addresses in this range are routable on the public IPv6 internet.
 *  Everything else — loopback (::1), link-local (fe80::/10),
 *  ULA (fc00::/7), site-local (fec0::/10, deprecated), multicast (ff00::/8),
 *  unspecified (::) — cannot reach global destinations.
 *
 *  Teredo (2001:0000::/32) and 6to4 (2002::/16) are excluded even though
 *  they fall within 2000::/3: both are deprecated tunnel mechanisms
 *  (RFC 7526 deprecates 6to4; Teredo is off by default on Windows 10+) that
 *  Windows may assign a globally-scoped source address for even when there is
 *  no real IPv6 upstream, causing false-positive detection of IPv6 support.
 */
static bool is_global_unicast_ipv6(const struct in6_addr* addr)
{
    if ((addr->s6_addr[0] & 0xe0) != 0x20)
        return false;
    /* Teredo: 2001:0000::/32 */
    if (addr->s6_addr[0] == 0x20 && addr->s6_addr[1] == 0x01 &&
        addr->s6_addr[2] == 0x00 && addr->s6_addr[3] == 0x00)
        return false;
    /* 6to4: 2002::/16 */
    if (addr->s6_addr[0] == 0x20 && addr->s6_addr[1] == 0x02)
        return false;
    return true;
}

/** Check whether the host has a usable global IPv6 route.
 *
 *
 *  Creates a UDP socket, connects it to a well-known global IPv6 address and
 *  inspects the source address the kernel selects via getsockname().
 *
 *  On Windows the IPv6 stack is always enabled and connect() on a UDP socket
 *  can succeed even without real connectivity (e.g. routed through loopback
 *  by a VPN). The getsockname() check catches this: the kernel will select a
 *  ULA (fd..) or loopback (::1) source address instead of a global one.
 *
 *  @return @c true if the host can likely reach global IPv6 addresses,
 *          @c false otherwise.
 */
static bool is_ipv6_supported(void)
{
    struct sockaddr_in6 sin6 = { 0 };
    sin6.sin6_family         = AF_INET6;
    sin6.sin6_port           = htons(53);
    inet_pton(AF_INET6, PUBNUB_DEFAULT_IPV6_DNS_SERVER, &sin6.sin6_addr);

    const pb_socket_t udp_socket = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
    if (SOCKET_INVALID == udp_socket) return false;

    if (0 != connect(udp_socket, (struct sockaddr*)&sin6, sizeof(sin6))) {
        socket_close(udp_socket);
        return false;
    }

    /* Ask the kernel which source address it chose for this destination. */
    struct sockaddr_in6 local = { 0 };
    socklen_t           len   = sizeof(local);
    if (0 != getsockname(udp_socket, (struct sockaddr*)&local, &len)) {
        socket_close(udp_socket);
        return false;
    }
    socket_close(udp_socket);

    return is_global_unicast_ipv6(&local.sin6_addr);
}

#ifdef PUBNUB_CALLBACK_API
/** Check whether provided address is a IPv4 mapped IPv6 address or not.
 *
 *  @param addr Address which should be checked to be IPv4 mapped IPv6 address.
 *  @return @c true if IPv4 mapped IPv6 address provided, @c false otherwise
 */
static bool is_ipv4_mapped_ipv6(const struct sockaddr* addr)
{
    if (addr->sa_family != AF_INET6) return false;

    const uint8_t prefix[] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff };
    return (
        memcmp(((struct sockaddr_in6*)addr)->sin6_addr.s6_addr, prefix, 12) ==
        0);
}

/** Remap IPv6 encoded IPv4 address back to IPv4.
 *
 *  @param[in,out] addr IPv4 mapped IPv6 address which should be mapped back to
 *                      IPv4.
 */
static void remap_ipv6_to_ipv4(struct sockaddr* addr)
{
    if (addr->sa_family != AF_INET6) return;

    struct sockaddr_in6* sin6 = (struct sockaddr_in6*)addr;
    struct sockaddr_in   sin4 = { 0 };

    sin4.sin_family = AF_INET;
    sin4.sin_port   = sin6->sin6_port;
    memcpy(&sin4.sin_addr.s_addr, &sin6->sin6_addr.s6_addr[12], 4);

    memset(addr, 0, sizeof(sockaddr_inX_t));
    memcpy(addr, &sin4, sizeof(struct sockaddr_in));
}
#endif /* PUBNUB_USE_IPV6 */
#endif /* PUBNUB_CALLBACK_API */

static void prepare_port_and_hostname(
    const pubnub_t* pb,
    uint16_t*       p_port,
    char const**    p_origin)
{
    PUBNUB_ASSERT(pb_valid_ctx_ptr(pb));
    PUBNUB_ASSERT_OPT(
        (pb->state == PBS_READY) || (pb->state == PBS_WAIT_DNS_SEND));
    *p_port = HTTP_PORT;
#if PUBNUB_USE_SSL
    if (pb->flags.trySSL) {
        PUBNUB_ASSERT(pb->options.useSSL);
        *p_port = TLS_PORT;
    }
#endif
#if PUBNUB_ORIGIN_SETTABLE
    if (pb->port != INITIAL_PORT_VALUE) { *p_port = pb->port; }
    *p_origin = pb->origin ? pb->origin : PUBNUB_ORIGIN;
#else  /* PUBNUB_ORIGIN_SETTABLE */
    *p_origin = PUBNUB_ORIGIN;
#endif /* !PUBNUB_ORIGIN_SETTABLE */
#if PUBNUB_PROXY_API
    switch (pb->proxy_type) {
    case pbproxyHTTP_CONNECT:
        if (!pb->proxy_tunnel_established) { *p_origin = pb->proxy_hostname; }
        *p_port = pb->proxy_port;
        break;
    case pbproxyHTTP_GET:
        *p_origin = pb->proxy_hostname;
        *p_port   = pb->proxy_port;
#if PUBNUB_LOG_ENABLED(TRACE)
        if (pubnub_logger_should_log(pb, PUBNUB_LOG_LEVEL_TRACE)) {
            pubnub_log_value_t data = pubnub_log_value_map_init();
            PUBNUB_LOG_MAP_SET_STRING(&data, *p_origin, origin)
            PUBNUB_LOG_MAP_SET_NUMBER(&data, (double)*p_port, port)
            pubnub_log_object(
                pb,
                PUBNUB_LOG_LEVEL_TRACE,
                PUBNUB_LOG_LOCATION,
                &data,
                "Using proxy:");
        }
#endif
        break;
    default:
        break;
    }
#endif /* PUBNUB_PROXY_API */
}

#ifdef PUBNUB_CALLBACK_API
static void get_default_ipv4_dns_ip(
    pubnub_t*                   pb,
    struct pubnub_ipv4_address* addr)
{
    if (pubnub_dns_read_system_servers_ipv4(pb, addr, 1) != 1)
        inet_pton(AF_INET, PUBNUB_DEFAULT_IPV4_DNS_SERVER, addr);
}

#if PUBNUB_USE_IPV6
static void get_default_ipv6_dns_ip(
    pubnub_t*                   pb,
    struct pubnub_ipv6_address* addr)
{
    if (pubnub_dns_read_system_servers_ipv6(pb, addr, 1) != 1)
        inet_pton(AF_INET6, PUBNUB_DEFAULT_IPV6_DNS_SERVER, addr);
}
#endif /* PUBNUB_USE_IPV6 */

#if PUBNUB_SET_DNS_SERVERS
#if PUBNUB_CHANGE_DNS_SERVERS
/** Retrieve DNS server suitable for preferred routing address family.
 *
 *  @param family System preferred routing address family (prefer IPv6 over IPv4
 *                if able to connect using IPv6).
 *  @param[in,out] dns_check Check structure used to rotate through
 *                           user-provided DNS server addresses.
 *  @param[in,out] addr Decided DNS server for origin DNS query.
 */
static void get_dns_ip(
    pubnub_t*                   pb,
    sa_family_t                 family,
    struct pbdns_servers_check* dns_check,
    struct sockaddr*            addr)
{
    dns_check->dns_mask            = 1;
    dns_check->last_server_reached = 0;
#if PUBNUB_USE_IPV6
    bool user_provided_ipv6_dns = false;
    if (AF_INET6 == family) {
        addr->sa_family      = AF_INET6;
        struct in6_addr* pv6 = &((struct sockaddr_in6*)addr)->sin6_addr;

        // Try to use user-provided IPv6 DNS addresses (if any).
        if ((pubnub_get_dns_primary_server_ipv6(
                 pb, (struct pubnub_ipv6_address*)pv6->s6_addr) == -1) ||
            (dns_check->dns_server_check & dns_check->dns_mask)) {
            dns_check->dns_mask <<= 1;
            memset(pv6, 0, sizeof(*pv6));

            if ((pubnub_get_dns_secondary_server_ipv6(
                     pb, (struct pubnub_ipv6_address*)pv6->s6_addr) == -1) ||
                (dns_check->dns_server_check & dns_check->dns_mask)) {
                dns_check->dns_mask <<= 1;
                memset(pv6, 0, sizeof(*pv6));
            }
        }
        user_provided_ipv6_dns = !IN6_IS_ADDR_UNSPECIFIED(pv6);
    }
    // For IPv4 preferred family or uninitialized IPv6 address.
    if (AF_INET == family || (AF_INET6 == family && !user_provided_ipv6_dns)) {
#endif /* PUBNUB_USE_IPV6 */
        addr->sa_family = AF_INET;
        void* p         = &(((struct sockaddr_in*)addr)->sin_addr.s_addr);

        // Try to use user-provided IPv4 DNS addresses (if any).
        if ((pubnub_get_dns_primary_server_ipv4(
                 pb, (struct pubnub_ipv4_address*)p) == -1) ||
            (dns_check->dns_server_check & dns_check->dns_mask)) {
            dns_check->dns_mask <<= 1;
            if ((pubnub_get_dns_secondary_server_ipv4(
                     pb, (struct pubnub_ipv4_address*)p) == -1) ||
                (dns_check->dns_server_check & dns_check->dns_mask)) {
                dns_check->dns_mask <<= 1;
                /* Both user-provided IPv4 servers are exhausted; whatever is
                   selected below (default, system, or the IPv6 fallback) is
                   the last resort, with nothing left to rotate to. */
                dns_check->last_server_reached = 1;
                if (AF_INET == family) {
                    get_default_ipv4_dns_ip(pb, (struct pubnub_ipv4_address*)p);
                    addr->sa_family = AF_INET;
                }
                else if (pubnub_dns_read_system_servers_ipv4(
                             pb, (struct pubnub_ipv4_address*)p, 1) == 1) {
                    /* AF_INET6 family but system has IPv4 DNS: use it to
                       avoid the dead Google IPv6 path on broken IPv6 networks.
                       Do NOT fall back to 8.8.8.8 here — that would prevent
                       the IPv6 fallback below from running on IPv6-only hosts. */
                    addr->sa_family = AF_INET;
                }
            }
        }
#if PUBNUB_USE_IPV6
    }
    // Fallback to the default (well-known DNS provider) IPv6 DNS address.
    if (AF_INET6 == family &&
        (AF_INET == addr->sa_family &&
         0 == ((struct sockaddr_in*)addr)->sin_addr.s_addr)) {
        void* pv6 = ((struct sockaddr_in6*)addr)->sin6_addr.s6_addr;
        get_default_ipv6_dns_ip(pb, (struct pubnub_ipv6_address*)pv6);
        addr->sa_family = AF_INET6;

        if (is_ipv4_mapped_ipv6(addr)) remap_ipv6_to_ipv4(addr);
    }
#endif /* PUBNUB_USE_IPV6 */
}
#else /* PUBNUB_CHANGE_DNS_SERVERS */
/** Retrieve DNS server suitable for preferred routing address family.
 *
 *  @param pb     Pointer to the PubNub context.
 *  @param family System preferred routing address family (prefer IPv6 over IPv4
 *                if able to connect using IPv6).
 *  @param[in,out] addr Decided DNS server for origin DNS query.
 */
static void get_dns_ip(pubnub_t* pb, sa_family_t family, struct sockaddr* addr)
{
#if PUBNUB_USE_IPV6
    bool user_provided_ipv6_dns = false;
    if (AF_INET6 == family) {
        addr->sa_family      = AF_INET6;
        struct in6_addr* pv6 = &((struct sockaddr_in6*)addr)->sin6_addr;

        // Try to use user-provided IPv6 DNS addresses (if any).
        if (pubnub_get_dns_primary_server_ipv6(
                pb, (struct pubnub_ipv6_address*)pv6->s6_addr) == -1) {
            pubnub_get_dns_secondary_server_ipv6(
                pb, (struct pubnub_ipv6_address*)pv6->s6_addr);
        }
        user_provided_ipv6_dns = !IN6_IS_ADDR_UNSPECIFIED(pv6);
    }
    // For IPv4 preferred family or uninitialized IPv6 address.
    if (AF_INET == family || (AF_INET6 == family && !user_provided_ipv6_dns)) {
#endif /* PUBNUB_USE_IPV6 */
        addr->sa_family = AF_INET;
        void* p         = &(((struct sockaddr_in*)addr)->sin_addr.s_addr);

        // Try to use user-provided IPv4 DNS addresses (if any).
        if ((pubnub_get_dns_primary_server_ipv4(
                 pb, (struct pubnub_ipv4_address*)p) == -1) &&
            (pubnub_get_dns_secondary_server_ipv4(
                 pb, (struct pubnub_ipv4_address*)p) == -1)) {
            if (AF_INET == family) {
                get_default_ipv4_dns_ip(pb, (struct pubnub_ipv4_address*)p);
                addr->sa_family = AF_INET;
            }
            else if (pubnub_dns_read_system_servers_ipv4(
                         pb, (struct pubnub_ipv4_address*)p, 1) == 1) {
                addr->sa_family = AF_INET;
            }
        }
#if PUBNUB_USE_IPV6
    }
    // Fallback to the default (well-known DNS provider) IPv6 DNS address.
    if (AF_INET6 == family &&
        (AF_INET == addr->sa_family &&
         0 == ((struct sockaddr_in*)addr)->sin_addr.s_addr)) {
        struct in6_addr* pv6 = &((struct sockaddr_in6*)addr)->sin6_addr;
        get_default_ipv6_dns_ip(pb, (struct pubnub_ipv6_address*)pv6->s6_addr);
        addr->sa_family = AF_INET6;

        if (is_ipv4_mapped_ipv6(addr)) remap_ipv6_to_ipv4(addr);
    }
#endif /* PUBNUB_USE_IPV6 */
}
#endif /* !PUBNUB_CHANGE_DNS_SERVERS */
#else  /* PUBNUB_SET_DNS_SERVERS */
/** Retrieve default DNS server suitable for preferred routing address family.
 *
 *  @param pb     Pointer to the PubNub context.
 *  @param family System preferred routing address family (prefer IPv6 over IPv4
 *                if able to connect using IPv6).
 *  @param[in,out] addr Decided DNS server for origin DNS query.
 */
static void get_dns_ip(pubnub_t* pb, sa_family_t family, struct sockaddr* addr)
{
    addr->sa_family = family;
    if (AF_INET == family) {
        struct pubnub_ipv4_address* p = (struct pubnub_ipv4_address*)&(
            ((struct sockaddr_in*)addr)->sin_addr.s_addr);
        get_default_ipv4_dns_ip(pb, p);
        addr->sa_family = AF_INET;
    }
#if PUBNUB_USE_IPV6
    else {
        struct in6_addr* pv6 = &((struct sockaddr_in6*)addr)->sin6_addr;
        get_default_ipv6_dns_ip(pb, (struct pubnub_ipv6_address*)pv6->s6_addr);
        addr->sa_family = AF_INET6;

        if (is_ipv4_mapped_ipv6(addr)) remap_ipv6_to_ipv4(addr);
    }
#endif /* PUBNUB_USE_IPV6 */
}
#endif /* !PUBNUB_SET_DNS_SERVERS */


static enum pbpal_resolv_n_connect_result connect_TCP_socket(
    pubnub_t*        pb,
    struct sockaddr* dest,
    const uint16_t   port)
{
    pb_socket_t*           skt     = &pb->pal.socket;
    struct pubnub_options* options = &pb->options;
    size_t                 sockaddr_size;

    PUBNUB_ASSERT_OPT(dest != NULL);

    switch (dest->sa_family) {
    case AF_INET:
        sockaddr_size                         = sizeof(struct sockaddr_in);
        ((struct sockaddr_in*)dest)->sin_port = htons(port);
        PUBNUB_LOG_DEBUG(
            pb,
            "Connect to IPv4: %s",
            inet_ntoa(((struct sockaddr_in*)dest)->sin_addr));
        break;
#if PUBNUB_USE_IPV6
    case AF_INET6: {
        sockaddr_size                           = sizeof(struct sockaddr_in6);
        ((struct sockaddr_in6*)dest)->sin6_port = htons(port);
#if PUBNUB_LOG_ENABLED(DEBUG)
        {
            char str[INET6_ADDRSTRLEN];
            PUBNUB_LOG_DEBUG(
                pb,
                "Connect to IPv6: %s",
                inet_ntop(
                    AF_INET6,
                    &(((struct sockaddr_in6*)dest)->sin6_addr),
                    str,
                    INET6_ADDRSTRLEN));
        }
#endif
    } break;
#endif
    default:
#if PUBNUB_LOG_ENABLED(ERROR)
        if (pubnub_logger_should_log(pb, PUBNUB_LOG_LEVEL_ERROR)) {
            pubnub_log_value_t data = pubnub_log_value_map_init();
            PUBNUB_LOG_MAP_SET_NUMBER(&data, (double)(long)*skt, socket)
            PUBNUB_LOG_MAP_SET_NUMBER(&data, (double)dest->sa_family, sa_family)
            pubnub_log_object(
                pb,
                PUBNUB_LOG_LEVEL_ERROR,
                PUBNUB_LOG_LOCATION,
                &data,
                "Invalid internet protocol:");
        }
#endif
        return pbpal_connect_failed;
    }
    *skt = socket(dest->sa_family, SOCK_STREAM, IPPROTO_TCP);
    if (SOCKET_INVALID == *skt) { return pbpal_connect_resource_failure; }
#if defined(_WIN32)
    const BOOL enabled =
        pbccTrue == options->tcp_keepalive.enabled ? TRUE : FALSE;
    (void)setsockopt(
        *skt, SOL_SOCKET, SO_KEEPALIVE, (const char*)&enabled, sizeof(enabled));
    // The most reliable time to set idle/interval/count
    // (pbpal_set_tcp_keepalive) is after connection completion.
#else  /* defined(_WIN32) */
    const int enabled = pbccTrue == options->tcp_keepalive.enabled ? 1 : 0;
    (void)setsockopt(*skt, SOL_SOCKET, SO_KEEPALIVE, &enabled, sizeof(enabled));
    pbpal_set_tcp_keepalive(pb);
#endif /* !defined(_WIN32) */
    options->use_blocking_io = false;
    pbpal_set_socket_blocking_io(pb, *skt, options->use_blocking_io);
    socket_disable_SIGPIPE(pb, *skt);
    if (SOCKET_ERROR == connect(*skt, dest, sockaddr_size)) {
        return socket_would_block() ? pbpal_connect_wouldblock
                                    : pbpal_connect_failed;
    }

    return pbpal_connect_success;
}


#if PUBNUB_ADNS_RETRY_AFTER_CLOSE
static void if_no_retry_close_socket(
    pb_socket_t*         skt,
    struct pubnub_flags* flags)
{
    if (!flags->retry_after_close && (*skt != SOCKET_INVALID)) {
        socket_close(*skt);
        *skt = SOCKET_INVALID;
    }
}
#endif /* PUBNUB_ADNS_RETRY_AFTER_CLOSE */


#if PUBNUB_CHANGE_DNS_SERVERS
int pbpal_dns_rotate_server(pubnub_t* pb)
{
    struct pbdns_servers_check* dns_check = &pb->dns_check;
    struct pubnub_flags*        flags     = &pb->flags;
    dns_check->dns_server_check |= dns_check->dns_mask;

    if (dns_check->last_server_reached &&
        (flags->rotations_count < PUBNUB_MAX_DNS_ROTATION)) {
        dns_check->dns_server_check = 0;
        /** Update how many times all DNS servers has been tried to process
         * query */
        flags->rotations_count++;
    }

    if (flags->rotations_count >= PUBNUB_MAX_DNS_ROTATION) {
        flags->retry_after_close = false;
        flags->rotations_count   = 0;
        return 1;
    }

    /** Going with new DNS server, after retry, brings new set of queries */
    flags->sent_queries = 0;

    return 0;
}

static void check_dns_server_error(
    struct pbdns_servers_check* dns_check,
    struct pubnub_flags*        flags)
{
    /** We just checked(notified) error with current DNS server */
    dns_check->dns_server_check |= dns_check->dns_mask;
    if (!dns_check->last_server_reached) {
        /** Going with new DNS server, after retry, brings new set of queries */
        flags->sent_queries      = 0;
        flags->retry_after_close = true;
    }
}
#endif /* PUBNUB_CHANGE_DNS_SERVERS */

#if PUBNUB_USE_MULTIPLE_ADDRESSES
void pbpal_multiple_addresses_reset_counters(
    struct pubnub_multi_addresses* spare_addresses)
{
    spare_addresses->n_ipv4     = 0;
    spare_addresses->ipv4_index = 0;
#if PUBNUB_USE_IPV6
    spare_addresses->n_ipv6     = 0;
    spare_addresses->ipv6_index = 0;
#endif
}

static enum pbpal_resolv_n_connect_result try_TCP_connect_spare_address(
    pubnub_t*      pb,
    sa_family_t    family,
    const uint16_t port)
{
    struct pubnub_multi_addresses*     spare_addresses = &pb->spare_addresses;
    struct pubnub_flags*               flags           = &pb->flags;
    pb_socket_t*                       skt             = &pb->pal.socket;
    enum pbpal_resolv_n_connect_result rslt = pbpal_resolv_resource_failure;
    time_t                             tt   = time(NULL);

#if PUBNUB_USE_IPV6
    if (AF_INET6 == family) {
        if (spare_addresses->ipv6_index < spare_addresses->n_ipv6) {
#if PUBNUB_LOG_ENABLED(TRACE)
            if (pubnub_logger_should_log(pb, PUBNUB_LOG_LEVEL_TRACE)) {
                pubnub_log_value_t data = pubnub_log_value_map_init();
                PUBNUB_LOG_MAP_SET_NUMBER(
                    &data, spare_addresses->ipv6_index, current)
                PUBNUB_LOG_MAP_SET_NUMBER(&data, spare_addresses->n_ipv6, total)
                pubnub_log_object(
                    pb,
                    PUBNUB_LOG_LEVEL_TRACE,
                    PUBNUB_LOG_LOCATION,
                    &data,
                    "Spare IPv6 addresses:");
            }
#endif
            /* Need at least a second to live */
            if (spare_addresses->ttl_ipv6[spare_addresses->ipv6_index] - 2 >
                tt - spare_addresses->time_of_the_last_dns_query) {
                struct sockaddr_in6 dest = { 0 };
                dest.sin6_family         = AF_INET6;
#if PUBNUB_LOG_ENABLED(TRACE)
                if (pubnub_logger_should_log(pb, PUBNUB_LOG_LEVEL_TRACE)) {
                    pubnub_log_value_t data = pubnub_log_value_map_init();
                    PUBNUB_LOG_MAP_SET_NUMBER(
                        &data,
                        (double)(long)(spare_addresses->ttl_ipv6
                                           [spare_addresses->ipv6_index]),
                        ttl)
                    PUBNUB_LOG_MAP_SET_NUMBER(
                        &data,
                        (double)(long)(tt - spare_addresses
                                                ->time_of_the_last_dns_query),
                        elapsed)
                    pubnub_log_object(
                        pb,
                        PUBNUB_LOG_LEVEL_TRACE,
                        PUBNUB_LOG_LOCATION,
                        &data,
                        "IPv6 address TTL check:");
                }
#endif
                memcpy(
                    dest.sin6_addr.s6_addr,
                    spare_addresses->ipv6_addresses[spare_addresses->ipv6_index]
                        .ipv6,
                    sizeof dest.sin6_addr.s6_addr);
                rslt = connect_TCP_socket(pb, (struct sockaddr*)&dest, port);
                if (pbpal_connect_failed == rslt) {
                    pbpal_report_error_from_environment(
                        NULL, __FILE__, __LINE__);
                }
#if defined(_WIN32)
                // Complete TCP Keep-Alive configuration if connection
                // established.
                if (pbpal_connect_success == rslt) pbpal_set_tcp_keepalive(pb);
#endif /* defined(_WIN32) */
            }
            else {
#if PUBNUB_LOG_ENABLED(TRACE)
                char     str[INET6_ADDRSTRLEN];
                uint8_t* ipv6 =
                    spare_addresses->ipv6_addresses[spare_addresses->ipv6_index]
                        .ipv6;
                PUBNUB_LOG_TRACE(
                    pb,
                    "Spare IPv6 address expired: %s",
                    inet_ntop(AF_INET6, ipv6, str, INET6_ADDRSTRLEN));
#endif // PUBNUB_LOG_ENABLED(TRACE)
                rslt = pbpal_connect_failed;
            }

            if (pbpal_connect_failed == rslt) {
                flags->retry_after_close =
                    (++spare_addresses->ipv6_index < spare_addresses->n_ipv6);
                if_no_retry_close_socket(skt, flags);
#if PUBNUB_USE_SSL
                flags->trySSL = pb->options.useSSL;
#endif
            }
        }
    }
#endif /* PUBNUB_USE_IPV6 */

    if ((AF_INET == family
         || pbpal_connect_failed == rslt
#if PUBNUB_USE_IPV6
         || (AF_INET6 == family
             && spare_addresses->ipv6_index >= spare_addresses->n_ipv6)
#endif
             )
        && spare_addresses->ipv4_index < spare_addresses->n_ipv4) {
#if PUBNUB_LOG_ENABLED(TRACE)
        if (pubnub_logger_should_log(pb, PUBNUB_LOG_LEVEL_TRACE)) {
            pubnub_log_value_t data = pubnub_log_value_map_init();
            PUBNUB_LOG_MAP_SET_NUMBER(
                &data, spare_addresses->ipv4_index, current)
            PUBNUB_LOG_MAP_SET_NUMBER(&data, spare_addresses->n_ipv4, total)
            pubnub_log_object(
                pb,
                PUBNUB_LOG_LEVEL_TRACE,
                PUBNUB_LOG_LOCATION,
                &data,
                "Spare IPv4 addresses:");
        }
#endif
        /* Need at least a second to live */
        if (spare_addresses->ttl_ipv4[spare_addresses->ipv4_index] - 2 >
            tt - spare_addresses->time_of_the_last_dns_query) {
            struct sockaddr_in dest = { 0 };
#if PUBNUB_LOG_ENABLED(TRACE)
            if (pubnub_logger_should_log(pb, PUBNUB_LOG_LEVEL_TRACE)) {
                pubnub_log_value_t data = pubnub_log_value_map_init();
                PUBNUB_LOG_MAP_SET_NUMBER(
                    &data,
                    (double)(long)(spare_addresses
                                       ->ttl_ipv4[spare_addresses->ipv4_index]),
                    ttl)
                PUBNUB_LOG_MAP_SET_NUMBER(
                    &data,
                    (double)(long)(tt -
                                   spare_addresses->time_of_the_last_dns_query),
                    elapsed)
                pubnub_log_object(
                    pb,
                    PUBNUB_LOG_LEVEL_TRACE,
                    PUBNUB_LOG_LOCATION,
                    &data,
                    "IPv4 TTL check:");
            }
#endif
            memcpy(
                &(dest.sin_addr.s_addr),
                spare_addresses->ipv4_addresses[spare_addresses->ipv4_index]
                    .ipv4,
                sizeof dest.sin_addr.s_addr);
            dest.sin_family = AF_INET;
            rslt = connect_TCP_socket(pb, (struct sockaddr*)&dest, port);
            if (pbpal_connect_failed == rslt) {
                pbpal_report_error_from_environment(NULL, __FILE__, __LINE__);
            }
#if defined(_WIN32)
            // Complete TCP Keep-Alive configuration if connection established.
            if (pbpal_connect_success == rslt) pbpal_set_tcp_keepalive(pb);
#endif /* defined(_WIN32) */
        }
        else {
#if PUBNUB_LOG_ENABLED(TRACE)
            char     str[INET_ADDRSTRLEN];
            uint8_t* ipv4 =
                spare_addresses->ipv4_addresses[spare_addresses->ipv4_index]
                    .ipv4;
            PUBNUB_LOG_TRACE(
                pb,
                "Spare IPv4 address expired: %s",
                inet_ntop(AF_INET, ipv4, str, INET_ADDRSTRLEN));
#endif // PUBNUB_LOG_ENABLED(TRACE)
            rslt = pbpal_connect_failed;
        }

        if (pbpal_connect_failed == rslt) {
            flags->retry_after_close =
                (++spare_addresses->ipv4_index < spare_addresses->n_ipv4);
            if_no_retry_close_socket(skt, flags);
#if PUBNUB_USE_SSL
            flags->trySSL = pb->options.useSSL;
#endif
        }
    }
    else pbpal_multiple_addresses_reset_counters(spare_addresses);

    if ((pbpal_connect_failed == rslt) && !flags->retry_after_close) {
        rslt = pbpal_resolv_resource_failure;
        pbpal_multiple_addresses_reset_counters(spare_addresses);
    }

    return rslt;
}
#endif /* PUBNUB_USE_MULTIPLE_ADDRESSES */
#endif /* PUBNUB_CALLBACK_API */

enum pbpal_resolv_n_connect_result pbpal_resolv_and_connect(pubnub_t* pb)
{
    int         error;
    uint16_t    port = HTTP_PORT;
    char const* origin;
#if PUBNUB_USE_IPV6
    bool        use_ipv6_addresses = is_ipv6_supported();
    sa_family_t family             = use_ipv6_addresses ? AF_INET6 : AF_INET;
#else  /* PUBNUB_USE_IPV6 */
    sa_family_t family = AF_INET;
#endif /* !PUBNUB_USE_IPV6 */
    PUBNUB_LOG_DEBUG(pb, "Address family: %s",
                     AF_INET6 == family ? "IPv6" : "IPv4");

#ifdef PUBNUB_NTF_RUNTIME_SELECTION
    if (PNA_CALLBACK == pb->api_policy) { // if policy
#endif
#ifdef PUBNUB_CALLBACK_API
        sockaddr_inX_t dest = { 0 };
#if PUBNUB_PROXY_API
#if PUBNUB_USE_IPV6
        const bool has_ipv6_proxy = 0 != pb->proxy_ipv6_address.ipv6[0] ||
                                    0 != pb->proxy_ipv6_address.ipv6[1];
#else  /* !PUBNUB_USE_IPV6 */
        const bool has_ipv6_proxy = false;
#endif /* PUBNUB_USE_IPV6 */
#endif /* PUBNUB_PROXY_API */

        prepare_port_and_hostname(pb, &port, &origin);
#if PUBNUB_PROXY_API
#if PUBNUB_USE_IPV6
        if (AF_INET6 == family && has_ipv6_proxy) {
            struct sockaddr_in6 dest = { 0 };
            dest.sin6_family         = AF_INET6;
            PUBNUB_LOG_TRACE(pb, "Connecting via IPv6 proxy address.");
            memcpy(
                dest.sin6_addr.s6_addr,
                pb->proxy_ipv6_address.ipv6,
                sizeof dest.sin6_addr.s6_addr);
            enum pbpal_resolv_n_connect_result rslt =
                connect_TCP_socket(pb, (struct sockaddr*)&dest, port);
#if defined(_WIN32)
            // Complete TCP Keep-Alive configuration if connection established.
            if (pbpal_connect_success == rslt) pbpal_set_tcp_keepalive(pb);
#endif /* defined(_WIN32) */
            return rslt;
        }
#endif /* PUBNUB_USE_IPV6 */
        if (0 != pb->proxy_ipv4_address.ipv4[0] &&
            (AF_INET6 != family || !has_ipv6_proxy)) {
            struct sockaddr_in dest = { 0 };
            dest.sin_family         = AF_INET;
            PUBNUB_LOG_TRACE(pb, "Connecting via IPv4 proxy address.");
            memcpy(
                &(dest.sin_addr.s_addr),
                pb->proxy_ipv4_address.ipv4,
                sizeof dest.sin_addr.s_addr);
            enum pbpal_resolv_n_connect_result rslt =
                connect_TCP_socket(pb, (struct sockaddr*)&dest, port);
#if defined(_WIN32)
            // Complete TCP Keep-Alive configuration if connection established.
            if (pbpal_connect_success == rslt) pbpal_set_tcp_keepalive(pb);
#endif /* defined(_WIN32) */
            return rslt;
        }
#endif /* PUBNUB_PROXY_API */
#if PUBNUB_USE_MULTIPLE_ADDRESSES
        {
            enum pbpal_resolv_n_connect_result rslt;
            rslt = try_TCP_connect_spare_address(pb, family, port);
#if defined(_WIN32)
            // Complete TCP Keep-Alive configuration if connection established.
            if (pbpal_connect_success == rslt) pbpal_set_tcp_keepalive(pb);
#endif /* defined(_WIN32) */
            if (rslt != pbpal_resolv_resource_failure) return rslt;
        }
#endif /* !defined(_WIN32) */
#if defined(_WIN32) && defined(PUBNUB_CALLBACK_API)
        if (SOCKET_INVALID == pb->pal.socket && pbpal_os_dns_should_use(pb)) {
            memset(&pb->dns_queries, 0, sizeof(pb->dns_queries));
            if (0 == pbpal_os_dns_start(pb, origin)) {
                return pbpal_resolv_sent;
            }
            PUBNUB_LOG_WARNING(pb,
                               "DnsQueryEx failed, falling back to UDP DNS");
        }
#endif /* defined(_WIN32) && defined(PUBNUB_CALLBACK_API) */
        if (SOCKET_INVALID == pb->pal.socket) {
            /* Reset DNS server address at the start of new resolution */
            memset(&pb->dns_queries, 0, sizeof(pb->dns_queries));
            memset(&pb->dns_addr, 0, sizeof(pb->dns_addr));

#if PUBNUB_CHANGE_DNS_SERVERS
            get_dns_ip(pb, family, &pb->dns_check, (struct sockaddr*)&dest);
#else  /* PUBNUB_CHANGE_DNS_SERVERS */
            get_dns_ip(pb, family, (struct sockaddr*)&dest);
#endif /* !PUBNUB_CHANGE_DNS_SERVERS */
            /* Store DNS server address for later use in
             * pbpal_check_resolv_and_connect */
            memcpy(&pb->dns_addr, &dest, sizeof(dest));

#if PUBNUB_LOG_ENABLED(DEBUG)
            if (AF_INET6 == ((struct sockaddr*)&dest)->sa_family) {
                char dns_str[INET6_ADDRSTRLEN];
                PUBNUB_LOG_DEBUG(
                    pb,
                    "Selected DNS server: %s",
                    inet_ntop(
                        AF_INET6,
                        &((struct sockaddr_in6*)&dest)->sin6_addr,
                        dns_str,
                        sizeof dns_str));
            }
            else {
                PUBNUB_LOG_DEBUG(
                    pb,
                    "Selected DNS server: %s",
                    inet_ntoa(((struct sockaddr_in*)&dest)->sin_addr));
            }
#endif

            pb->pal.socket = socket(
                ((struct sockaddr*)&dest)->sa_family, SOCK_DGRAM, IPPROTO_UDP);
        }
        if (SOCKET_INVALID == pb->pal.socket) {
            return pbpal_resolv_resource_failure;
        }
        pb->options.use_blocking_io = false;
        pbpal_set_blocking_io(pb);
        error = send_dns_query(
            pb,
            pb->pal.socket,
            (struct sockaddr*)&pb->dns_addr,
            origin,
            &pb->dns_queries);
        if (error < 0) {
#if PUBNUB_CHANGE_DNS_SERVERS
            check_dns_server_error(&pb->dns_check, &pb->flags);
            if_no_retry_close_socket(&pb->pal.socket, &pb->flags);
#endif
            return pbpal_resolv_failed_send;
        }
        if (error > 0) { return pbpal_resolv_send_wouldblock; }
        pb->flags.sent_queries++;

        return pbpal_resolv_sent;

#endif /* PUBNUB_CALLBACK_API */
#ifdef PUBNUB_NTF_RUNTIME_SELECTION
    }
    else { // if policy
#endif
#if !defined PUBNUB_CALLBACK_API || defined PUBNUB_NTF_RUNTIME_SELECTION
        char             port_string[20];
        struct addrinfo* result;
        struct addrinfo* it;
        struct addrinfo  hint;

        hint.ai_socktype = SOCK_STREAM;
        hint.ai_family   = AF_UNSPEC;
        hint.ai_protocol = hint.ai_flags = hint.ai_addrlen = 0;
        hint.ai_addr                                       = NULL;
        hint.ai_canonname                                  = NULL;
        hint.ai_next                                       = NULL;

        prepare_port_and_hostname(pb, &port, &origin);
        snprintf(port_string, sizeof port_string, "%hu", port);
        PUBNUB_LOG_DEBUG(pb, "Resolving '%s:%s' via getaddrinfo", origin, port_string);
        error = getaddrinfo(origin, port_string, &hint, &result);
        if (error != 0) {
            PUBNUB_LOG_ERROR(pb, "getaddrinfo('%s') failed with error: %d", origin, error);
            return pbpal_resolv_failed_processing;
        }
#if PUBNUB_USE_IPV6
        for (int pass = 0; pass < 2; ++pass) {
            bool prioritize_ipv6 = pass == 0 && AF_INET6 == family;
#endif /* PUBNUB_USE_IPV6 */

            for (it = result; it != NULL; it = it->ai_next) {
#if PUBNUB_USE_IPV6
                if (prioritize_ipv6 && it->ai_family != AF_INET6) continue;
                if (!prioritize_ipv6 && it->ai_family != AF_INET) continue;
#endif /* PUBNUB_USE_IPV6 */

                pb->pal.socket =
                    socket(it->ai_family, it->ai_socktype, it->ai_protocol);
                if (pb->pal.socket == SOCKET_INVALID) { continue; }
#if defined(_WIN32)
                const BOOL enabled =
                    pbccTrue == pb->options.tcp_keepalive.enabled ? TRUE
                                                                  : FALSE;
                (void)setsockopt(
                    pb->pal.socket,
                    SOL_SOCKET,
                    SO_KEEPALIVE,
                    (const char*)&enabled,
                    sizeof(enabled));
                // The most reliable time to set idle/interval/count
                // (pbpal_set_tcp_keepalive) is after connection completion.
#else  /* defined(_WIN32) */
            const int enabled =
                pbccTrue == pb->options.tcp_keepalive.enabled ? 1 : 0;
            (void)setsockopt(
                pb->pal.socket,
                SOL_SOCKET,
                SO_KEEPALIVE,
                &enabled,
                sizeof(enabled));
            pbpal_set_tcp_keepalive(pb);
#endif /* !defined(_WIN32) */

                pbpal_set_blocking_io(pb);
#if PUBNUB_LOG_ENABLED(DEBUG)
                if (AF_INET6 == it->ai_family) {
                    char str[INET6_ADDRSTRLEN];
                    PUBNUB_LOG_DEBUG(
                        pb,
                        "Connecting to resolved IPv6 address: %s",
                        inet_ntop(
                            AF_INET6,
                            &((struct sockaddr_in6*)it->ai_addr)->sin6_addr,
                            str,
                            sizeof str));
                }
                else {
                    PUBNUB_LOG_DEBUG(
                        pb,
                        "Connecting to resolved IPv4 address: %s",
                        inet_ntoa(
                            ((struct sockaddr_in*)it->ai_addr)->sin_addr));
                }
#endif
                if (connect(pb->pal.socket, it->ai_addr, it->ai_addrlen) ==
                    SOCKET_ERROR) {
                    if (socket_would_block()) {
                        error = 1;
                        break;
                    }
                    else {
                        PUBNUB_LOG_WARNING(
                            pb,
                            "Socket connect() failed, will try "
                            "another IP address (if available)");
                        socket_close(pb->pal.socket);
                        pb->pal.socket = SOCKET_INVALID;
                        continue;
                    }
                }
                break;
            }
#if PUBNUB_USE_IPV6
            /* Leave the outer pass loop once an address from this pass was
               connected (or the connect is in progress). Stopping only on
               would-block let the next pass replace the already connected
               socket and leak it. */
            if (it != NULL) break;
        }
#endif /* PUBNUB_USE_IPV6 */
        freeaddrinfo(result);

        if (NULL == it) { return pbpal_connect_failed; }

        socket_set_rcv_timeout(pb->pal.socket, pb->transaction_timeout_ms);
        socket_disable_SIGPIPE(pb, pb->pal.socket);

#if defined(_WIN32)
        if (!error) pbpal_set_tcp_keepalive(pb);
#endif

        return error ? pbpal_connect_wouldblock : pbpal_connect_success;
#endif /* !defined PUBNUB_CALLBACK_API || defined PUBNUB_NTF_RUNTIME_SELECTION \
        */
#ifdef PUBNUB_NTF_RUNTIME_SELECTION
    } // if policy
#endif
}

#if PUBNUB_USE_MULTIPLE_ADDRESSES
#define PBDNS_OPTIONAL_PARAMS_PB , &pb->spare_addresses, &pb->options
#else
#define PBDNS_OPTIONAL_PARAMS_PB
#endif

enum pbpal_resolv_n_connect_result pbpal_check_resolv_and_connect(pubnub_t* pb)
{
#ifdef PUBNUB_NTF_RUNTIME_SELECTION
    if (PNA_CALLBACK == pb->api_policy) { // if policy
#endif
#ifdef PUBNUB_CALLBACK_API
        sockaddr_inX_t                     dest = { 0 };
        uint16_t                           port = HTTP_PORT;
        enum pbpal_resolv_n_connect_result rslt;

        PUBNUB_ASSERT(pb_valid_ctx_ptr(pb));
        PUBNUB_ASSERT_OPT(pb->state == PBS_WAIT_DNS_RCV);
#if PUBNUB_USE_SSL
        if (pb->flags.trySSL) {
            PUBNUB_ASSERT(pb->options.useSSL);
            port = TLS_PORT;
        }
#endif
#if PUBNUB_PROXY_API
        if (pbproxyNONE != pb->proxy_type) { port = pb->proxy_port; }
#endif

#if defined(_WIN32) && defined(PUBNUB_CALLBACK_API)
        if (pb->os_dns.active) {
            switch (pbpal_os_dns_check(pb)) {
            case -1: return pbpal_resolv_failed_rcv;
            case +1: return pbpal_resolv_rcv_wouldblock;
            case 0:  break;
            }
            /* DnsQueryEx path: no UDP socket to close. Jump to address
               selection which is shared with the legacy UDP path. */
            goto pbpal_pick_address_and_connect;
        }
#endif /* defined(_WIN32) && defined(PUBNUB_CALLBACK_API) */

        /* Reuse the DNS server address that was stored when sending the query
         */
        switch (read_dns_response(
            pb,
            pb->pal.socket,
            (struct sockaddr*)&pb->dns_addr,
            &pb->dns_queries PBDNS_OPTIONAL_PARAMS_PB)) {
        case -1:
#if PUBNUB_CHANGE_DNS_SERVERS
            check_dns_server_error(&pb->dns_check, &pb->flags);
#endif
            return pbpal_resolv_failed_rcv;
        case +1:
            return pbpal_resolv_rcv_wouldblock;
        case 0:
#if PUBNUB_CHANGE_DNS_SERVERS
            pb->flags.rotations_count = 0;
#endif /* PUBNUB_CHANGE_DNS_SERVERS */
            break;
        }
        socket_close(pb->pal.socket);

#if defined(_WIN32) && defined(PUBNUB_CALLBACK_API)
pbpal_pick_address_and_connect:
#endif
#if PUBNUB_USE_IPV6
        if (is_ipv6_supported() &&
            !IN6_IS_ADDR_UNSPECIFIED(
                &((struct sockaddr_in6*)&pb->dns_queries.dns_aaaa_addr)
                     ->sin6_addr)) {
            ((struct sockaddr_in6*)&dest)->sin6_family = AF_INET6;
            memcpy(
                ((struct sockaddr_in6*)&dest)->sin6_addr.s6_addr,
                ((struct sockaddr_in6*)&pb->dns_queries.dns_aaaa_addr)
                    ->sin6_addr.s6_addr,
                16);
        }
        else {
            ((struct sockaddr_in*)&dest)->sin_family = AF_INET;
            memcpy(
                &((struct sockaddr_in*)&dest)->sin_addr.s_addr,
                &pb->dns_queries.dns_a_addr.sin_addr.s_addr,
                4);
        }
#else  /* PUBNUB_USE_IPV6 */
        dest.sin_family = AF_INET;
        memcpy(
            &dest.sin_addr.s_addr,
            &pb->dns_queries.dns_a_addr.sin_addr.s_addr,
            4);
#endif /* !PUBNUB_USE_IPV6 */

        rslt = connect_TCP_socket(pb, (struct sockaddr*)&dest, port);
#if PUBNUB_USE_MULTIPLE_ADDRESSES
        if (pbpal_connect_failed == rslt) {
            if (AF_INET == ((struct sockaddr*)&dest)->sa_family) {
                pb->flags.retry_after_close =
                    (++pb->spare_addresses.ipv4_index <
                     pb->spare_addresses.n_ipv4);
            }
#if PUBNUB_USE_IPV6
            else if (AF_INET6 == ((struct sockaddr*)&dest)->sa_family) {
                pb->flags.retry_after_close =
                    (++pb->spare_addresses.ipv6_index <
                     pb->spare_addresses.n_ipv6)
                    || (pb->spare_addresses.n_ipv4 > 0);
            }
#endif
#if PUBNUB_USE_SSL
            pb->flags.trySSL = pb->options.useSSL;
#endif
        }
#endif /* PUBNUB_USE_MULTIPLE_ADDRESSES */
#if defined(_WIN32)
        // Complete TCP Keep-Alive configuration if connection established.
        if (pbpal_connect_success == rslt) pbpal_set_tcp_keepalive(pb);
#endif /* defined(_WIN32) */
        return rslt;
#endif /* PUBNUB_CALLBACK_API */
#ifdef PUBNUB_NTF_RUNTIME_SELECTION
    }
    else { // if policy
#endif
#if !defined PUBNUB_CALLBACK_API || defined PUBNUB_NTF_RUNTIME_SELECTION

        PUBNUB_UNUSED(pb);

        /* Under regular BSD-ish sockets, this function should not be
           called unless using async DNS, so this is an error */
        return pbpal_connect_failed;

#endif /* !defined PUBNUB_CALLBACK_API || defined PUBNUB_NTF_RUNTIME_SELECTION \
        */
#ifdef PUBNUB_NTF_RUNTIME_SELECTION
    } // if policy
#endif
}


enum pbpal_resolv_n_connect_result pbpal_check_connect(pubnub_t* pb)
{
    int            rslt;
    int            error_code      = 0;
    size_t         error_code_size = sizeof(error_code);

    PUBNUB_ASSERT(pb_valid_ctx_ptr(pb));
    PUBNUB_ASSERT_OPT(pb->state == PBS_WAIT_CONNECT);

#if defined(_WIN32)
    rslt = getsockopt(
        pb->pal.socket,
        SOL_SOCKET,
        SO_ERROR,
        (char*)&error_code,
        (int*)&error_code_size);
    if (rslt == SOCKET_ERROR) {
        PUBNUB_LOG_ERROR(
            pb,
            "Socket connection failed. Socket status check result: %d",
            WSAGetLastError());
        return pbpal_connect_failed;
    }
#else
    rslt = getsockopt(
        pb->pal.socket,
        SOL_SOCKET,
        SO_ERROR,
        &error_code,
        (socklen_t*)&error_code_size);
    if (rslt < 0) {
        PUBNUB_LOG_ERROR(
            pb,
            "Socket connection failed. Socket status check result: %d",
            rslt);
        return pbpal_connect_failed;
    }
#endif /* defined(_WIN32) */
    if (error_code != 0) {
        PUBNUB_LOG_ERROR(pb, "Socket connection error code: %d", error_code);
#if PUBNUB_USE_MULTIPLE_ADDRESSES
        PUBNUB_LOG_ERROR(
            pb,
            "Time since last DNS query: %ld seconds",
            (long)(time(NULL) -
                   pb->spare_addresses.time_of_the_last_dns_query));
#if PUBNUB_USE_IPV6
        {
            /* Determine the failed connect's address family from the socket
               so we increment the right spare-address index and allow
               fallback to IPv4 when all IPv6 addresses are exhausted. */
            struct sockaddr_storage local = { 0 };
            socklen_t               len   = sizeof(local);
            const int               family =
                (0 == getsockname(pb->pal.socket,
                                  (struct sockaddr*)&local,
                                  &len))
                    ? local.ss_family
                    : AF_INET;
            if (AF_INET6 == family) {
                pb->flags.retry_after_close =
                    (++pb->spare_addresses.ipv6_index <
                     pb->spare_addresses.n_ipv6)
                    || (pb->spare_addresses.n_ipv4 > 0);
            }
            else {
                pb->flags.retry_after_close =
                    (++pb->spare_addresses.ipv4_index <
                     pb->spare_addresses.n_ipv4);
            }
        }
#else  /* PUBNUB_USE_IPV6 */
        pb->flags.retry_after_close =
            (++pb->spare_addresses.ipv4_index < pb->spare_addresses.n_ipv4);
#endif /* PUBNUB_USE_IPV6 */
#if PUBNUB_USE_SSL
        pb->flags.trySSL = pb->options.useSSL;
#endif
#endif /* PUBNUB_USE_MULTIPLE_ADDRESSES */
        return pbpal_connect_failed;
    }

#if defined(_WIN32)
    {
        fd_set         write_set;
        struct timeval timev = { 0, 300000 };
        FD_ZERO(&write_set);
        FD_SET(pb->pal.socket, &write_set);
        rslt = select(pb->pal.socket + 1, NULL, &write_set, NULL, &timev);
    }
#else
    {
        struct pollfd pfd;
        pfd.fd      = pb->pal.socket;
        pfd.events  = POLLOUT;
        pfd.revents = 0;
        rslt = poll(&pfd, 1, 300);
    }
#endif
    if (SOCKET_ERROR == rslt) {
        PUBNUB_LOG_ERROR(pb, "Socket poll/select error.");
        return pbpal_connect_resource_failure;
    }
    else if (rslt > 0) {
        PUBNUB_LOG_TRACE(pb, "Socket connected.");
#if defined(_WIN32)
        pbpal_set_tcp_keepalive(pb);
#endif
        return pbpal_connect_success;
    }
    return pbpal_connect_wouldblock;
}

void pbpal_set_tcp_keepalive(const pubnub_t* pb)
{
    if (pb->pal.socket == SOCKET_INVALID) return;
    const pubnub_tcp_keepalive keepalive = pb->options.tcp_keepalive;
    const pb_socket_t          skt       = pb->pal.socket;

    if (pbccTrue != keepalive.enabled ||
        (0 == keepalive.time && 0 == keepalive.interval))
        return;

#if defined(_WIN32)
    struct tcp_keepalive alive;
    DWORD                bytes = 0;
    alive.onoff                = 1;
    alive.keepaliveinterval =
        (keepalive.interval > 0) ? (ULONG)keepalive.interval * 1000UL : 0;
    alive.keepalivetime =
        (keepalive.time > 0) ? (ULONG)keepalive.time * 1000UL : 0;
    (void)WSAIoctl(
        skt,
        SIO_KEEPALIVE_VALS,
        &alive,
        sizeof(alive),
        NULL,
        0,
        &bytes,
        NULL,
        NULL);
#else
    const int interval = keepalive.interval;
    const int probes   = keepalive.probes;
    const int time     = keepalive.time;

    if (time > 0) {
#if defined(__APPLE__)
        (void)setsockopt(skt, IPPROTO_TCP, TCP_KEEPALIVE, &time, sizeof(time));
#else
        (void)setsockopt(skt, IPPROTO_TCP, TCP_KEEPIDLE, &time, sizeof(time));
#endif
    }

    if (interval > 0)
        (void)setsockopt(
            skt, IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof(interval));

    if (probes > 0)
        (void)setsockopt(
            skt, IPPROTO_TCP, TCP_KEEPCNT, &probes, sizeof(probes));
#endif
}
