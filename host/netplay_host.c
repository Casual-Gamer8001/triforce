/* (Triforce) NetPlay's Host: the co-op server (host/netplay_server.h, the server's own src/server.h, the same file) inside the
   game, on a thread of its own, on the NetPlay tab's port; host/netplay.c joins it at 127.0.0.1. Stopped when its host leaves:
   everyone else told NP_ERR_ENDED */
#include "netplay_server.h"
#include "hos_paths.h"

void hos_log(const char *fmt, ...);

static volatile int g_stop, g_port;
static volatile LONG g_running, g_failed;
static HANDLE g_thread;

static void host_log(const char *line) { hos_log("netplay host: %s", line); }

static DWORD WINAPI host_main(void *arg) {
    (void)arg;
    np_server_log = host_log;
    max_lobbies = 1;   /* (the host's session alone) */
    if (np_server_run(g_port, NULL, &g_stop)) InterlockedExchange(&g_failed, 1);
    InterlockedExchange(&g_running, 0);
    return 0;
}

/* 1 serving on port; 0 not (the port taken, no thread) */
int hos_np_host_start(int port) {
    if (InterlockedCompareExchange(&g_running, 0, 0)) return g_port == port;
    if (g_thread) WaitForSingleObject(g_thread, 3000), CloseHandle(g_thread), g_thread = NULL;
    g_stop = 0, g_port = port;
    InterlockedExchange(&g_failed, 0), InterlockedExchange(&g_running, 1);
    g_thread = CreateThread(NULL, 0, host_main, NULL, 0, NULL);
    if (!g_thread) {
        InterlockedExchange(&g_running, 0);
        return 0;
    }
    for (int i = 0; i < 30 && InterlockedCompareExchange(&g_running, 0, 0); i++) Sleep(10);   /* (a port taken fails at once) */
    return !InterlockedCompareExchange(&g_failed, 0, 0);
}

/* everyone told the session ended, then the server gone */
void hos_np_upnp_close(void);   /* host/netplay_upnp.c */
void hos_np_host_stop(void) {
    hos_np_upnp_close();
    if (!g_thread) return;
    g_stop = 1;
    WaitForSingleObject(g_thread, 3000);
    CloseHandle(g_thread), g_thread = NULL;
}

int hos_np_hosting(void) { return InterlockedCompareExchange(&g_running, 0, 0) != 0; }

/* this PC's address on its network, as the others on it reach it (the way out a connected UDP socket picks; nothing is sent) */
int hos_np_host_address(char *out, size_t cap) {
    const Sock s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == BAD_SOCK) return 0;
    struct sockaddr_in to, me;
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET, to.sin_port = htons(53);
    inet_pton(AF_INET, "8.8.8.8", &to.sin_addr);
    socklen_t n = sizeof me;
    const int ok = !connect(s, (struct sockaddr *)&to, sizeof to) && !getsockname(s, (struct sockaddr *)&me, &n) &&
                   inet_ntop(AF_INET, &me.sin_addr, out, (socklen_t)cap);
    sock_close(s);
    return ok;
}
