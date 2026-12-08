/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* pvs_find.c - look for PVSs on this computer's local networks.
 *
 * Used by the Windows Settings window ("Find automatically") and by pvsapp when the PVS stops
 * answering at its configured address (its address changed: see pvsapp_refind.inc).
 *
 * How: every address of each local private /24 network (at most 4), plus 172.27.153.1 (the
 * PVS's installer port, for a computer cabled to it), gets a TCP connect to port 443; the ones
 * that answer are asked for their serial number the way pvs_discover does (no login needed).
 * A whole search takes about 1 second for the scan plus up to a few seconds per answering
 * device, all asked at once. */
#ifdef _WIN32
#include <winsock2.h>                 /* before windows.h (pulled in by compat.h) */
#endif
#include "pvs.h"
#include "compat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <ws2tcpip.h>
#include <iphlpapi.h>
typedef SOCKET sock_t;
#define BAD_SOCK INVALID_SOCKET
#define close_sock closesocket
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#define BAD_SOCK (-1)
#define close_sock close
#endif

#define MAX_SUBNETS 4
#define MAX_OPEN 64
#define BATCH 64                      /* sockets per select(): well under FD_SETSIZE everywhere */

static int is_private(unsigned long ip)    /* host byte order */
{
    return (ip >> 24) == 10 || (ip >> 20) == 0xAC1 || (ip >> 16) == 0xC0A8;   /* 10/8 172.16/12 192.168/16 */
}

/* this computer's private IPv4 addresses (host byte order) */
static int local_addresses(unsigned long *out, int max)
{
    int n = 0;
#ifdef _WIN32
    ULONG len = 32768;
    IP_ADAPTER_ADDRESSES *aa = malloc(len);
    if (aa && GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                   NULL, aa, &len) == NO_ERROR) {
        for (IP_ADAPTER_ADDRESSES *a = aa; a && n < max; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u && n < max; u = u->Next) {
                unsigned long ip = ntohl(((struct sockaddr_in *)u->Address.lpSockaddr)->sin_addr.s_addr);
                if (is_private(ip)) out[n++] = ip;
            }
        }
    }
    free(aa);
#else
    struct ifaddrs *ifa = NULL;
    if (getifaddrs(&ifa) == 0) {
        for (struct ifaddrs *i = ifa; i && n < max; i = i->ifa_next) {
            if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
            unsigned long ip = ntohl(((struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr);
            if (is_private(ip)) out[n++] = ip;
        }
        freeifaddrs(ifa);
    }
#endif
    return n;
}

static void set_nonblocking(sock_t s)
{
#ifdef _WIN32
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
#else
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
#endif
}

/* did the non-blocking connect on s succeed? (it is writable or in error) */
static int connected(sock_t s)
{
    int err = 0;
    socklen_t l = sizeof err;
    if (getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&err, &l) != 0) return 0;
    return err == 0;
}

/* addresses among `addrs` (host byte order) answering on TCP 443, BATCH at a time */
static int scan_443(const unsigned long *addrs, int n, unsigned long *open, int max_open)
{
    int found = 0;
    for (int b = 0; b < n; b += BATCH) {
        int m = n - b < BATCH ? n - b : BATCH;
        sock_t s[BATCH];
        for (int i = 0; i < m; i++) {
            s[i] = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (s[i] == BAD_SOCK) continue;
#ifndef _WIN32
            if (s[i] >= FD_SETSIZE) { close_sock(s[i]); s[i] = BAD_SOCK; continue; }
#endif
            set_nonblocking(s[i]);
            struct sockaddr_in sa;
            memset(&sa, 0, sizeof sa);
            sa.sin_family = AF_INET;
            sa.sin_port = htons(443);
            sa.sin_addr.s_addr = htonl(addrs[b + i]);
            connect(s[i], (struct sockaddr *)&sa, sizeof sa);
        }
        double deadline = pvs_monotonic_s() + 0.9;
        for (;;) {
            fd_set wr, ex;
            FD_ZERO(&wr); FD_ZERO(&ex);
            int pending = 0, maxfd = 0;
            for (int i = 0; i < m; i++) {
                if (s[i] == BAD_SOCK) continue;
                FD_SET(s[i], &wr); FD_SET(s[i], &ex);
                pending++;
                if ((int)s[i] > maxfd) maxfd = (int)s[i];
            }
            double left = deadline - pvs_monotonic_s();
            if (!pending || left <= 0) break;
            struct timeval tv = { (long)left, (long)((left - (long)left) * 1e6) };
            if (select(maxfd + 1, NULL, &wr, &ex, &tv) <= 0) break;
            for (int i = 0; i < m; i++) {
                if (s[i] == BAD_SOCK || !(FD_ISSET(s[i], &wr) || FD_ISSET(s[i], &ex))) continue;
                if (FD_ISSET(s[i], &wr) && connected(s[i]) && found < max_open) open[found++] = addrs[b + i];
                close_sock(s[i]);
                s[i] = BAD_SOCK;
            }
        }
        for (int i = 0; i < m; i++) if (s[i] != BAD_SOCK) close_sock(s[i]);
    }
    return found;
}

typedef struct { char host[32]; char serial[64]; } probe;

static void *probe_thread(void *a)
{
    probe *p = a;
    pvs_t *x = pvs_new(p->host, NULL, NULL);
    if (x) {
        const char *sn;
        if (!pvs_discover(x) && (sn = pvs_serial_number(x)) && *sn) snprintf(p->serial, sizeof p->serial, "%s", sn);
        pvs_free(x);
    }
    return NULL;
}

int pvs_find_on_network(pvs_found *out, int max, int *devices)
{
    static const unsigned long installer_port = 0xAC1B9901UL;      /* 172.27.153.1 */
    unsigned long mine[MAX_SUBNETS], *addrs, open[MAX_OPEN];
    int nm = local_addresses(mine, MAX_SUBNETS), na = 0;
    if (devices) *devices = 0;
    addrs = malloc((MAX_SUBNETS * 254 + 1) * sizeof *addrs);
    if (!addrs) return 0;
    for (int k = 0; k < nm; k++) {
        unsigned long base = mine[k] & 0xFFFFFF00UL;
        int dup = 0;
        for (int j = 0; j < k; j++) if ((mine[j] & 0xFFFFFF00UL) == base) dup = 1;
        if (dup) continue;
        for (unsigned long h = 1; h < 255; h++) {
            int self = 0;
            for (int j = 0; j < nm; j++) if ((base | h) == mine[j]) self = 1;
            if (!self) addrs[na++] = base | h;
        }
    }
    int own_port = 0;
    for (int j = 0; j < nm; j++) if ((mine[j] & 0xFFFFFF00UL) == (installer_port & 0xFFFFFF00UL)) own_port = 1;
    if (!own_port) addrs[na++] = installer_port;
    int no = scan_443(addrs, na, open, MAX_OPEN);
    free(addrs);
    if (devices) *devices = no;
    if (!no) return 0;

    probe *pr = calloc((size_t)no, sizeof *pr);
    pvs_thread *th = calloc((size_t)no, sizeof *th);
    char *started = calloc((size_t)no, 1);
    if (!pr || !th || !started) { free(pr); free(th); free(started); return 0; }
    for (int i = 0; i < no; i++) {
        struct in_addr ia;
        ia.s_addr = htonl(open[i]);
        snprintf(pr[i].host, sizeof pr[i].host, "%s", inet_ntoa(ia));
        started[i] = pvs_thread_start(&th[i], probe_thread, &pr[i]) == 0;
    }
    int n = 0;
    for (int i = 0; i < no; i++) {
        if (started[i]) pvs_thread_join(&th[i]);           /* each ends within the HTTP timeouts */
        if (pr[i].serial[0] && n < max) {
            snprintf(out[n].host, sizeof out[n].host, "%s", pr[i].host);
            snprintf(out[n].serial, sizeof out[n].serial, "%s", pr[i].serial);
            n++;
        }
    }
    free(pr); free(th); free(started);
    return n;
}
