/* (Triforce) NetPlay's Self Host over the internet: the host's router asked (UPnP IGD) to forward the host's port to this PC,
   and its public address asked for the connect code. Found by SSDP (M-SEARCH, its LOCATION's device description), then SOAP
   to its WANIPConnection (or WANPPPConnection) service: AddPortMapping (an hour, renewed each half; a router that takes only
   lasting ones: 0), GetExternalIPAddress; DeletePortMapping when the host stops. On a thread of its own: Host is never kept
   waiting; host/netplay.c is told once (hos_np_upnp_done) */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET Sock;
#define BAD_SOCK INVALID_SOCKET
#define sock_close closesocket
#define strncasecmp _strnicmp
#else
#include "hos_paths.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
typedef int Sock;
#define BAD_SOCK (-1)
#define sock_close close
#endif
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void hos_log(const char *fmt, ...);
void hos_np_upnp_done(int ok, const char *public_ip, const char *why);   /* host/netplay.c */

#define LEASE_S 3600
static volatile LONG g_stop, g_on;
static HANDLE g_thread;
static int g_port, g_mapped, g_lease;
static char g_lan[64], g_ctl[512], g_svc[96];

static void timeouts(Sock s, int ms) {
#ifdef _WIN32
    DWORD t = (DWORD)ms;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&t, sizeof t), setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&t, sizeof t);
#else
    struct timeval t = {ms / 1000, (ms % 1000) * 1000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t), setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t);
#endif
}

/* a header's value in an HTTP reply (case not minded), "" none */
static void header(const char *reply, const char *name, char *out, size_t cap) {
    out[0] = 0;
    const size_t n = strlen(name);
    for (const char *p = reply; *p; p++) {
        if ((p == reply || p[-1] == '\n') && !strncasecmp(p, name, n) && p[n] == ':') {
            p += n + 1;
            while (*p == ' ' || *p == '\t') p++;
            size_t i = 0;
            while (*p && *p != '\r' && *p != '\n' && i + 1 < cap) out[i++] = *p++;
            out[i] = 0;
            return;
        }
    }
}

/* the router's device description's address, by SSDP; 0 none answered */
static int discover(char *loc, size_t cap) {
    static const char *const kinds[] = {"urn:schemas-upnp-org:device:InternetGatewayDevice:1",
                                        "urn:schemas-upnp-org:device:InternetGatewayDevice:2",
                                        "urn:schemas-upnp-org:service:WANIPConnection:1"};
    for (unsigned k = 0; k < sizeof kinds / sizeof *kinds; k++) {
        const Sock s = socket(AF_INET, SOCK_DGRAM, 0);
        if (s == BAD_SOCK) return 0;
        struct sockaddr_in me, to;
        memset(&me, 0, sizeof me), memset(&to, 0, sizeof to);
        me.sin_family = AF_INET, inet_pton(AF_INET, g_lan, &me.sin_addr);
        bind(s, (struct sockaddr *)&me, sizeof me);   /* (sent from our network's own address) */
        to.sin_family = AF_INET, to.sin_port = htons(1900), inet_pton(AF_INET, "239.255.255.250", &to.sin_addr);
        char msg[256];
        const int n = snprintf(msg, sizeof msg, "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\nST: %s\r\n\r\n", kinds[k]);
        timeouts(s, 2500);
        for (int t = 0; t < 2; t++) sendto(s, msg, n, 0, (struct sockaddr *)&to, sizeof to);
        char in[2048];
        int got;
        while ((got = (int)recv(s, in, sizeof in - 1, 0)) > 0) {
            in[got] = 0;
            header(in, "LOCATION", loc, cap);
            if (loc[0]) break;
        }
        sock_close(s);
        if (loc[0]) return 1;
    }
    return 0;
}

/* http://host:port/path parsed; 0 not that */
static int url_parts(const char *url, char *host, size_t hcap, int *port, const char **path) {
    if (strncmp(url, "http://", 7)) return 0;
    const char *h = url + 7, *e = h;
    while (*e && *e != ':' && *e != '/') e++;
    if ((size_t)(e - h) >= hcap) return 0;
    memcpy(host, h, (size_t)(e - h)), host[e - h] = 0;
    *port = 80;
    if (*e == ':') *port = atoi(e + 1);
    while (*e && *e != '/') e++;
    *path = *e ? e : "/";
    return 1;
}

/* an HTTP request's reply (headers and body) into out; its status, 0 none */
static int http(const char *url, const char *method, const char *extra, const char *body, char *out, size_t cap) {
    char host[128];
    int port;
    const char *path;
    if (!url_parts(url, host, sizeof host, &port, &path)) return 0;
    const Sock s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == BAD_SOCK) return 0;
    timeouts(s, 3000);
    struct sockaddr_in to;
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET, to.sin_port = htons((unsigned short)port);
    if (inet_pton(AF_INET, host, &to.sin_addr) != 1 || connect(s, (struct sockaddr *)&to, sizeof to)) {
        sock_close(s);
        return 0;
    }
    char req[4096];
    const int n = snprintf(req, sizeof req, "%s %s HTTP/1.1\r\nHost: %s:%d\r\nConnection: close\r\n%sContent-Length: %d\r\n\r\n%s", method, path,
                           host, port, extra, body ? (int)strlen(body) : 0, body ? body : "");
    if (n <= 0 || n >= (int)sizeof req || send(s, req, n, 0) != n) {
        sock_close(s);
        return 0;
    }
    size_t len = 0;
    int got;
    while (len + 1 < cap && (got = (int)recv(s, out + len, cap - 1 - len, 0)) > 0) len += (size_t)got;
    out[len] = 0;
    sock_close(s);
    int status = 0;
    if (sscanf(out, "HTTP/%*s %d", &status) != 1) return 0;
    return status;
}

/* an element's text (its first, after from), "" none */
static const char *element(const char *xml, const char *name, char *out, size_t cap) {
    out[0] = 0;
    char open[64];
    snprintf(open, sizeof open, "<%s>", name);
    const char *p = strstr(xml, open);
    if (!p) {   /* (a prefixed one: <m:NewExternalIPAddress>, <u:errorCode>) */
        snprintf(open, sizeof open, ":%s>", name);
        p = strstr(xml, open);
        if (!p) return NULL;
    }
    p += strlen(open);
    size_t i = 0;
    while (*p && *p != '<' && i + 1 < cap) out[i++] = *p++;
    out[i] = 0;
    return p;
}

/* the router's WAN connection service and its control address, from its device description */
static int find_service(const char *loc) {
    static char desc[65536];
    if (http(loc, "GET", "", NULL, desc, sizeof desc) != 200) return 0;
    static const char *const svcs[] = {"urn:schemas-upnp-org:service:WANIPConnection:2", "urn:schemas-upnp-org:service:WANIPConnection:1",
                                       "urn:schemas-upnp-org:service:WANPPPConnection:1"};
    for (unsigned k = 0; k < sizeof svcs / sizeof *svcs; k++) {
        const char *p = strstr(desc, svcs[k]);
        if (!p) continue;
        char ctl[384];
        if (!element(p, "controlURL", ctl, sizeof ctl) || !ctl[0]) continue;
        snprintf(g_svc, sizeof g_svc, "%s", svcs[k]);
        if (!strncmp(ctl, "http://", 7)) snprintf(g_ctl, sizeof g_ctl, "%s", ctl);
        else {   /* (relative: to URLBase, or the description's own host) */
            char base[256], host[128];
            int port;
            const char *path;
            if (!element(desc, "URLBase", base, sizeof base) || !base[0]) snprintf(base, sizeof base, "%s", loc);
            if (!url_parts(base, host, sizeof host, &port, &path)) return 0;
            snprintf(g_ctl, sizeof g_ctl, "http://%s:%d%s%s", host, port, ctl[0] == '/' ? "" : "/", ctl);
        }
        return 1;
    }
    return 0;
}

/* a SOAP action on the service: its status; its reply in out */
static int soap(const char *action, const char *args, char *out, size_t cap) {
    char body[2048], extra[256];
    snprintf(body, sizeof body,
             "<?xml version=\"1.0\"?>\r\n<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
             "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:%s xmlns:u=\"%s\">%s</u:%s></s:Body></s:Envelope>\r\n",
             action, g_svc, args, action);
    snprintf(extra, sizeof extra, "Content-Type: text/xml; charset=\"utf-8\"\r\nSOAPAction: \"%s#%s\"\r\n", g_svc, action);
    return http(g_ctl, "POST", extra, body, out, cap);
}

/* the port mapped to us for lease seconds: 1; its error code in *err otherwise */
static int map(int lease, int *err) {
    char args[768], out[4096], code[16];
    snprintf(args, sizeof args,
             "<NewRemoteHost></NewRemoteHost><NewExternalPort>%d</NewExternalPort><NewProtocol>TCP</NewProtocol>"
             "<NewInternalPort>%d</NewInternalPort><NewInternalClient>%s</NewInternalClient><NewEnabled>1</NewEnabled>"
             "<NewPortMappingDescription>Triforce NetPlay</NewPortMappingDescription><NewLeaseDuration>%d</NewLeaseDuration>",
             g_port, g_port, g_lan, lease);
    const int st = soap("AddPortMapping", args, out, sizeof out);
    *err = 0;
    if (st == 200) return 1;
    element(out, "errorCode", code, sizeof code);
    *err = code[0] ? atoi(code) : st;
    return 0;
}

static void unmap(void) {
    char args[256], out[2048];
    snprintf(args, sizeof args, "<NewRemoteHost></NewRemoteHost><NewExternalPort>%d</NewExternalPort><NewProtocol>TCP</NewProtocol>", g_port);
    const int st = soap("DeletePortMapping", args, out, sizeof out);
    hos_log("netplay upnp: port %d closed on the router (%d)", g_port, st);
}

/* not reachable from the internet: a private or carrier (100.64/10) address */
static int private_ip(const char *ip) {
    unsigned a, b;
    if (sscanf(ip, "%u.%u", &a, &b) != 2) return 1;
    return a == 10 || a == 127 || (a == 172 && b >= 16 && b < 32) || (a == 192 && b == 168) || (a == 100 && b >= 64 && b < 128) || a == 0;
}

static DWORD WINAPI upnp_main(void *arg) {
    (void)arg;
    char loc[384] = "", ip[64] = "", out[4096];
    int err = 0;
    g_mapped = 0;
    if (!discover(loc, sizeof loc)) {
        hos_np_upnp_done(0, NULL, "your router did not answer (UPnP may be off)");
        return 0;
    }
    hos_log("netplay upnp: router found");
    if (!find_service(loc)) {
        hos_np_upnp_done(0, NULL, "your router has no UPnP port forwarding");
        return 0;
    }
    g_lease = LEASE_S;
    if (!map(g_lease, &err) && (err == 725 ? (g_lease = 0, !map(0, &err)) : 1)) {   /* (725: lasting ones only) */
        char why[96];
        snprintf(why, sizeof why, err == 718 ? "port %d is already forwarded to another device" : "your router refused to open port %d (error %d)", g_port, err);
        hos_np_upnp_done(0, NULL, why);
        return 0;
    }
    g_mapped = 1;
    hos_log("netplay upnp: port %d forwarded to this PC (lease %d s)", g_port, g_lease);
    if (soap("GetExternalIPAddress", "", out, sizeof out) != 200 || !element(out, "NewExternalIPAddress", ip, sizeof ip) || !ip[0]) {
        hos_np_upnp_done(0, NULL, "your router did not give its internet address");
        return 0;
    }
    if (private_ip(ip)) {
        hos_np_upnp_done(0, NULL, "your internet provider shares one address among many (carrier NAT)");
        return 0;
    }
    hos_np_upnp_done(1, ip, NULL);
    for (int s = 0; g_lease && !InterlockedCompareExchange(&g_stop, 0, 0); s++) {   /* (renewed each half lease) */
        Sleep(1000);
        if (s >= LEASE_S / 2) s = 0, map(g_lease, &err);
    }
    return 0;
}

/* the host's port asked to be forwarded to lan_ip (this PC's on its network); hos_np_upnp_done says how it went */
void hos_np_upnp_open(int port, const char *lan_ip) {
    if (InterlockedCompareExchange(&g_on, 1, 0)) return;
    g_port = port, InterlockedExchange(&g_stop, 0);
    snprintf(g_lan, sizeof g_lan, "%s", lan_ip);
    g_thread = CreateThread(NULL, 0, upnp_main, NULL, 0, NULL);
    if (!g_thread) InterlockedExchange(&g_on, 0);
}

/* the forward taken back (the host stopped) */
void hos_np_upnp_close(void) {
    if (!InterlockedCompareExchange(&g_on, 0, 1)) return;
    InterlockedExchange(&g_stop, 1);
    if (g_thread) WaitForSingleObject(g_thread, 15000), CloseHandle(g_thread), g_thread = NULL;
    if (g_mapped) unmap(), g_mapped = 0;
}
