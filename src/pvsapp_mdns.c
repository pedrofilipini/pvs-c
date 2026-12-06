/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* pvsapp_mdns.c - announces pvsapp on the home network (see pvsapp_mdns.h).
 *
 * What it answers, all under .local on UDP 5353 (224.0.0.251):
 *   _pvsapp._tcp.local                 PTR  -> "pvsapp on <host>._pvsapp._tcp.local"
 *   "pvsapp on <host>._pvsapp._tcp..." SRV  -> <host>-pvsapp.local, http_port
 *                                      TXT  "api=1" "path=/"
 *   <host>-pvsapp.local                A    -> the address on the asker's network
 *   _services._dns-sd._udp.local       PTR  -> _pvsapp._tcp.local (service browsers)
 * Its own host name (<host>-pvsapp) keeps it apart from the name the system responder
 * already announces for this computer. It announces itself at start (three times, as RFC
 * 6762 suggests) and then only answers questions. */
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif
#include "pvsapp_mdns.h"
#include "compat.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
typedef SOCKET msock;
#define M_BAD INVALID_SOCKET
#define m_close closesocket
#else
typedef int msock;
#define M_BAD (-1)
#define m_close close
#endif

#define MDNS_PORT 5353
#define MDNS_GROUP 0xE00000FBu                /* 224.0.0.251 */
#define T_A 1
#define T_PTR 12
#define T_TXT 16
#define T_SRV 33
#define T_ANY 255
#define TTL_HOST 120                          /* RFC 6762: host records 120 s, others 75 min */
#define TTL_OTHER 4500

enum { K_PTR = 1, K_META = 2, K_SRV = 4, K_TXT = 8, K_A = 16 };

static const char TYPE[] = "_pvsapp._tcp.local";
static const char META[] = "_services._dns-sd._udp.local";
static char g_inst[80];                       /* "pvsapp on raspberrypi" */
static char g_inst_fq[128];                   /* g_inst + "." + TYPE */
static char g_hostl[72];                      /* "raspberrypi-pvsapp" */
static char g_host_fq[80];                    /* g_hostl + ".local" */
static int g_port;
static uint32_t g_bind;                       /* host order; 0 = every interface */
static void (*g_log)(int, const char *);

static void mlog(int err, const char *fmt, const char *a)
{
    char m[300];
    snprintf(m, sizeof m, fmt, a ? a : "");
    if (g_log) g_log(err, m);
}

/* ---- this computer's addresses ---- */

typedef struct { uint32_t addr, mask; } m_if;   /* host byte order */

static int usable(uint32_t a)
{
    if ((a >> 24) == 127 || (a >> 24) == 0) return 0;            /* loopback, "this network" */
    if ((a >> 16) == 0xA9FE) return 0;                           /* 169.254/16 link-local */
    if ((a & 0xFFC00000u) == 0x64400000u) return 0;              /* 100.64/10: Tailscale and other VPNs */
    return 1;
}

/* home networks first: 192.168/16, then 10/8, then 172.16/12, then the rest */
static int rank(uint32_t a)
{
    if ((a >> 16) == 0xC0A8) return 0;
    if ((a >> 24) == 10) return 1;
    if ((a & 0xFFF00000u) == 0xAC100000u) return 2;
    return 3;
}

static int list_ifs(m_if *o, int max)
{
    int n = 0;
#ifdef _WIN32
    ULONG len = 16384;
    IP_ADAPTER_ADDRESSES *buf = NULL;
    for (int tries = 0; tries < 3; tries++) {
        buf = (IP_ADAPTER_ADDRESSES *)malloc(len);
        if (!buf) return 0;
        ULONG r = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                       NULL, buf, &len);
        if (r == NO_ERROR) break;
        free(buf);
        buf = NULL;
        if (r != ERROR_BUFFER_OVERFLOW) return 0;
    }
    if (!buf) return 0;
    for (IP_ADAPTER_ADDRESSES *a = buf; a && n < max; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u && n < max; u = u->Next) {
            if (u->Address.lpSockaddr->sa_family != AF_INET) continue;
            uint32_t ad = ntohl(((struct sockaddr_in *)u->Address.lpSockaddr)->sin_addr.s_addr);
            int pl = u->OnLinkPrefixLength;
            if (!usable(ad)) continue;
            o[n].addr = ad;
            o[n].mask = pl <= 0 ? 0 : pl >= 32 ? 0xFFFFFFFFu : 0xFFFFFFFFu << (32 - pl);
            n++;
        }
    }
    free(buf);
#else
    struct ifaddrs *ifs = NULL;
    if (getifaddrs(&ifs)) return 0;
    for (struct ifaddrs *i = ifs; i && n < max; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
        if (!(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK)) continue;
        uint32_t ad = ntohl(((struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr);
        if (!usable(ad)) continue;
        o[n].addr = ad;
        o[n].mask = i->ifa_netmask ? ntohl(((struct sockaddr_in *)i->ifa_netmask)->sin_addr.s_addr) : 0xFFFFFF00u;
        n++;
    }
    freeifaddrs(ifs);
#endif
    /* stable order: by rank, then address */
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0; j--) {
            int ra = rank(o[j - 1].addr), rb = rank(o[j].addr);
            if (ra < rb || (ra == rb && o[j - 1].addr <= o[j].addr)) break;
            m_if t = o[j]; o[j] = o[j - 1]; o[j - 1] = t;
        }
    return n;
}

static void dotted(uint32_t a, char out[16])
{
    snprintf(out, 16, "%u.%u.%u.%u", (unsigned)(a >> 24), (unsigned)(a >> 16) & 255, (unsigned)(a >> 8) & 255, (unsigned)a & 255);
}

int mdns_local_addresses(char out[][16], int max)
{
    m_if f[16];
    int n = list_ifs(f, 16), k = 0;
    if (g_bind) { if (max > 0) { dotted(g_bind, out[0]); return 1; } return 0; }
    for (int i = 0; i < n && k < max; i++) dotted(f[i].addr, out[k++]);
    return k;
}

const char *mdns_instance_name(void) { return g_inst; }

/* ---- DNS messages ---- */

typedef struct { unsigned char b[1400]; int n; } pkt;

static void p8(pkt *p, unsigned v) { if (p->n < (int)sizeof p->b) p->b[p->n++] = (unsigned char)v; }
static void p16(pkt *p, unsigned v) { p8(p, (v >> 8) & 255); p8(p, v & 255); }
static void p32(pkt *p, uint32_t v) { p16(p, v >> 16); p16(p, v & 0xFFFF); }

static void plabel(pkt *p, const char *s, size_t len)
{
    if (len > 63) len = 63;
    p8(p, (unsigned)len);
    for (size_t i = 0; i < len; i++) p8(p, (unsigned char)s[i]);
}

/* [first label, may contain spaces] + dotted name, ended by the root label */
static void pname(pkt *p, const char *first, const char *rest)
{
    if (first) plabel(p, first, strlen(first));
    while (rest && *rest) {
        const char *d = strchr(rest, '.');
        size_t len = d ? (size_t)(d - rest) : strlen(rest);
        plabel(p, rest, len);
        rest = d ? d + 1 : "";
    }
    p8(p, 0);
}

static int rr_begin(pkt *p, const char *first, const char *rest, unsigned type, int unique, uint32_t ttl)
{
    pname(p, first, rest);
    p16(p, type);
    p16(p, unique ? 0x8001 : 0x0001);     /* class IN, with "cache flush" for records only we own */
    p32(p, ttl);
    int at = p->n;
    p16(p, 0);
    return at;
}

static void rr_end(pkt *p, int at)
{
    if (at + 2 > p->n) return;
    unsigned len = (unsigned)(p->n - at - 2);
    p->b[at] = (unsigned char)(len >> 8);
    p->b[at + 1] = (unsigned char)(len & 255);
}

/* one record of kind k; legacy = answer to a one-shot (non-5353) asker: short TTL, no cache flush */
static void put_rr(pkt *p, int k, uint32_t addr, int legacy)
{
    int u = !legacy, at;
    uint32_t th = legacy ? 10 : TTL_HOST, to = legacy ? 10 : TTL_OTHER;
    switch (k) {
    case K_PTR:  at = rr_begin(p, NULL, TYPE, T_PTR, 0, to); pname(p, g_inst, TYPE); rr_end(p, at); break;
    case K_META: at = rr_begin(p, NULL, META, T_PTR, 0, to); pname(p, NULL, TYPE); rr_end(p, at); break;
    case K_SRV:
        at = rr_begin(p, g_inst, TYPE, T_SRV, u, th);
        p16(p, 0); p16(p, 0); p16(p, (unsigned)g_port);
        pname(p, g_hostl, "local");
        rr_end(p, at);
        break;
    case K_TXT:
        at = rr_begin(p, g_inst, TYPE, T_TXT, u, to);
        plabel(p, "api=1", 5);
        plabel(p, "path=/", 6);
        rr_end(p, at);
        break;
    case K_A:    at = rr_begin(p, g_hostl, "local", T_A, u, th); p32(p, addr); rr_end(p, at); break;
    }
}

static int count_bits(int m) { int c = 0; for (; m; m &= m - 1) c++; return c; }

/* answers (ans) plus additional records (add), as one message */
static int build(pkt *p, uint16_t id, int ans, int add, uint32_t addr, int legacy, int questions, unsigned qtype)
{
    static const int order[] = { K_META, K_PTR, K_SRV, K_TXT, K_A };
    add &= ~ans;
    p->n = 0;
    p16(p, legacy ? id : 0);
    p16(p, 0x8400);                       /* response, authoritative */
    int nq = legacy ? count_bits(questions) : 0;
    p16(p, (unsigned)nq);
    p16(p, (unsigned)count_bits(ans));
    p16(p, 0);
    p16(p, (unsigned)count_bits(add));
    if (legacy)                           /* a one-shot asker expects its questions back */
        for (int i = 0; i < 5; i++) {
            int k = order[i];
            if (!(questions & k)) continue;
            if (k == K_META) pname(p, NULL, META);
            else if (k == K_PTR) pname(p, NULL, TYPE);
            else if (k == K_A) pname(p, g_hostl, "local");
            else pname(p, g_inst, TYPE);
            p16(p, qtype);
            p16(p, 1);
        }
    for (int i = 0; i < 5; i++) if (ans & order[i]) put_rr(p, order[i], addr, legacy);
    for (int i = 0; i < 5; i++) if (add & order[i]) put_rr(p, order[i], addr, legacy);
    return p->n < (int)sizeof p->b;       /* fits */
}

/* a name in a received message, following compression pointers; returns the offset just
 * after the name where it appears, or -1 */
static int read_name(const unsigned char *b, int n, int off, char *out, int outn)
{
    int o = 0, ret = -1, hops = 0;
    for (;;) {
        if (off >= n) return -1;
        unsigned c = b[off];
        if (c == 0) { off++; break; }
        if ((c & 0xC0) == 0xC0) {
            if (off + 1 >= n || ++hops > 16) return -1;
            if (ret < 0) ret = off + 2;
            off = (int)(((c & 0x3F) << 8) | b[off + 1]);
            continue;
        }
        if (c & 0xC0 || off + 1 + (int)c > n) return -1;
        if (o && o < outn - 1) out[o++] = '.';
        for (unsigned i = 0; i < c; i++) if (o < outn - 1) out[o++] = (char)b[off + 1 + i];
        off += 1 + (int)c;
    }
    out[o] = 0;
    return ret >= 0 ? ret : off;
}

/* ---- the responder ---- */

static msock g_sock = M_BAD;
static m_if g_ifs[16];
static int g_nifs;

static void refresh_ifs(void)
{
    g_nifs = list_ifs(g_ifs, 16);
    for (int i = 0; i < g_nifs; i++) {       /* join the group on every interface; "already joined" is fine */
        struct ip_mreq mr;
        mr.imr_multiaddr.s_addr = htonl(MDNS_GROUP);
        mr.imr_interface.s_addr = htonl(g_ifs[i].addr);
        setsockopt(g_sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char *)&mr, sizeof mr);
    }
}

/* the address to give an asker at src: ours on its network */
static uint32_t addr_for(uint32_t src)
{
    if (g_bind) return g_bind;
    for (int i = 0; i < g_nifs; i++)
        if ((g_ifs[i].addr & g_ifs[i].mask) == (src & g_ifs[i].mask)) return g_ifs[i].addr;
    return g_nifs ? g_ifs[0].addr : 0;
}

static void send_to(pkt *p, uint32_t to, unsigned port, uint32_t via)
{
    struct sockaddr_in d;
    memset(&d, 0, sizeof d);
    d.sin_family = AF_INET;
    d.sin_addr.s_addr = htonl(to);
    d.sin_port = htons((unsigned short)port);
    if (via) {
        struct in_addr v;
        v.s_addr = htonl(via);
        setsockopt(g_sock, IPPROTO_IP, IP_MULTICAST_IF, (const char *)&v, sizeof v);
    }
    sendto(g_sock, (const char *)p->b, p->n, 0, (struct sockaddr *)&d, sizeof d);
}

static void announce(void)
{
    pkt p;
    for (int i = 0; i < g_nifs; i++) {
        if (g_bind && g_ifs[i].addr != g_bind) continue;
        if (build(&p, 0, K_PTR | K_SRV | K_TXT | K_A, 0, g_ifs[i].addr, 0, 0, 0))
            send_to(&p, MDNS_GROUP, MDNS_PORT, g_ifs[i].addr);
    }
}

static void handle(const unsigned char *b, int n, uint32_t src, unsigned sport)
{
    if (n < 12) return;
    uint16_t id = (uint16_t)(b[0] << 8 | b[1]), flags = (uint16_t)(b[2] << 8 | b[3]);
    if (flags & 0x8000 || (flags & 0x7800)) return;      /* a response, or not a standard query */
    int qd = b[4] << 8 | b[5], off = 12, ans = 0, add = 0, unicast = 0, questions = 0;
    unsigned qtype_seen = T_ANY;
    char name[256];
    for (int q = 0; q < qd; q++) {
        off = read_name(b, n, off, name, sizeof name);
        if (off < 0 || off + 4 > n) return;
        unsigned qt = (unsigned)(b[off] << 8 | b[off + 1]), qc = (unsigned)(b[off + 2] << 8 | b[off + 3]);
        off += 4;
        if ((qc & 0x7FFF) != 1 && (qc & 0x7FFF) != 255) continue;
        int any = qt == T_ANY, k = 0;
        if (!pvs_stricmp(name, TYPE) && (qt == T_PTR || any)) { k = K_PTR; add |= K_SRV | K_TXT | K_A; }
        else if (!pvs_stricmp(name, META) && (qt == T_PTR || any)) k = K_META;
        else if (!pvs_stricmp(name, g_inst_fq)) {
            if (qt == T_SRV || any) { k |= K_SRV; add |= K_A; }
            if (qt == T_TXT || any) k |= K_TXT;
        } else if (!pvs_stricmp(name, g_host_fq) && (qt == T_A || any)) k = K_A;
        if (!k) continue;
        ans |= k;
        questions |= k;
        qtype_seen = qt;
        if (qc & 0x8000) unicast = 1;                     /* "QU": the asker wants a direct answer */
    }
    if (!ans) return;
    uint32_t a = addr_for(src);
    if (!a) return;
    pkt p;
    if (sport != MDNS_PORT) {                             /* one-shot asker (RFC 6762 6.7): answer it directly */
        if (build(&p, id, ans, add, a, 1, questions, qtype_seen)) send_to(&p, src, sport, 0);
        return;
    }
    if (!build(&p, 0, ans, add, a, 0, 0, 0)) return;
    if (unicast) send_to(&p, src, MDNS_PORT, 0);
    else send_to(&p, MDNS_GROUP, MDNS_PORT, a);
}

static void *mdns_thread(void *u)
{
    (void)u;
    refresh_ifs();
    announce();
    time_t start = time(NULL), last_ifs = start;
    int announced = 1;
    unsigned char buf[9000];
    for (;;) {
        fd_set rd;
        FD_ZERO(&rd);
        FD_SET(g_sock, &rd);
        struct timeval tv = { 1, 0 };
        int r = select((int)g_sock + 1, &rd, NULL, NULL, &tv);
        time_t now = time(NULL);
        if (r > 0 && FD_ISSET(g_sock, &rd)) {
            struct sockaddr_in from;
#ifdef _WIN32
            int fl = sizeof from;
#else
            socklen_t fl = sizeof from;
#endif
            int n = (int)recvfrom(g_sock, (char *)buf, sizeof buf, 0, (struct sockaddr *)&from, &fl);
            if (n > 0 && from.sin_family == AF_INET) handle(buf, n, ntohl(from.sin_addr.s_addr), ntohs(from.sin_port));
        } else if (r < 0) pvs_sleep_ms(1000);
        if (announced < 3 && now - start >= (announced == 1 ? 1 : 3)) { announce(); announced++; }
        if (now - last_ifs >= 60) {                       /* Wi-Fi reconnected, new DHCP address, ... */
            uint32_t before = g_nifs ? g_ifs[0].addr : 0;
            refresh_ifs();
            last_ifs = now;
            if ((g_nifs ? g_ifs[0].addr : 0) != before) announce();
        }
    }
    return NULL;
}

/* "Raspberry Pi.local" -> "Raspberry-Pi": letters, digits and '-' only */
static void clean_host(const char *in, char *out, size_t n)
{
    size_t o = 0;
    for (size_t i = 0; in[i] && in[i] != '.' && o + 1 < n && o < 40; i++) {
        unsigned char c = (unsigned char)in[i];
        out[o++] = (char)(isalnum(c) ? c : '-');
    }
    out[o] = 0;
    if (!o) snprintf(out, n, "computer");
}

int mdns_start(const char *http_bind, int port, void (*log)(int error, const char *msg))
{
    g_log = log;
    g_port = port;
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    if (!http_bind || !*http_bind || !strcmp(http_bind, "localhost") || !strncmp(http_bind, "127.", 4) || !strcmp(http_bind, "::1")) {
        mlog(0, "Not announced on the network: the dashboard is for this computer only (http_bind = %s)", http_bind);
        return -1;
    }
    unsigned a1, a2, a3, a4;
    g_bind = 0;
    if (strcmp(http_bind, "0.0.0.0") && sscanf(http_bind, "%u.%u.%u.%u", &a1, &a2, &a3, &a4) == 4)
        g_bind = (uint32_t)(a1 << 24 | a2 << 16 | a3 << 8 | a4);

    char hn[256] = "", host[48];
    gethostname(hn, sizeof hn - 1);
    clean_host(hn, host, sizeof host);
    snprintf(g_inst, sizeof g_inst, "pvsapp on %s", host);
    snprintf(g_inst_fq, sizeof g_inst_fq, "%s.%s", g_inst, TYPE);
    snprintf(g_hostl, sizeof g_hostl, "%s-pvsapp", host);
    snprintf(g_host_fq, sizeof g_host_fq, "%s.local", g_hostl);

    g_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (g_sock == M_BAD) { mlog(1, "Network announcement: no UDP socket%s", NULL); return -1; }
    int one = 1;
    setsockopt(g_sock, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof one);
#ifdef SO_REUSEPORT
    setsockopt(g_sock, SOL_SOCKET, SO_REUSEPORT, (const char *)&one, sizeof one);
#endif
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons(MDNS_PORT);
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(g_sock, (struct sockaddr *)&sa, sizeof sa)) {
        mlog(1, "Network announcement: UDP port 5353 is not available, so phones can't find pvsapp by "
                "themselves (type its address instead)%s", NULL);
        m_close(g_sock);
        g_sock = M_BAD;
        return -1;
    }
    int ttl = 255;
    setsockopt(g_sock, IPPROTO_IP, IP_MULTICAST_TTL, (const char *)&ttl, sizeof ttl);
    if (pvs_thread_start_detached(mdns_thread, NULL)) { m_close(g_sock); g_sock = M_BAD; return -1; }
    mlog(0, "Announced on the network as \"%s\" (_pvsapp._tcp), so the phone app finds it", g_inst);
    return 0;
}
