/* ((Triforce VR) Whether a VR server runs as the game starts: VR goes on by it, no row (3D Style's Mode is the flat screen's
   style alone; with a headset its desktop window shows that style made from the headset's eyes). Looked for once a run, by
   the process's name, never waited for: none, and the game starts on the flat screen at once. On Windows a running server
   is asked for, not the registered runtime, so a PC with SteamVR installed and not open does not start it. HOS_VR=0: never,
   =1: as if one ran. C and C++, header-only: the host's side (host/nn_applet.c, nn_vi.c, mods.c) and the renderer's
   (vk_xr.cpp, vk_menu.cpp) each ask it */
#ifndef VR_SERVER_H
#define VR_SERVER_H
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#else
#include <dirent.h>
#include <stdio.h>
#endif

static inline int vr_server_running(void) {
    static int known = -1;
    if (known >= 0) return known;
    const char *env = getenv("HOS_VR");
    if (env && *env) return known = atoi(env) != 0;
    int found = 0;
#ifdef _WIN32
    /* (SteamVR's server, ALVR's through it; Meta's; Virtual Desktop's streamer) */
    static const wchar_t *const names[] = {L"vrserver.exe", L"OVRServer_x64.exe", L"VirtualDesktop.Streamer.exe"};
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe;
        pe.dwSize = sizeof pe;
        for (BOOL ok = Process32FirstW(snap, &pe); ok && !found; ok = Process32NextW(snap, &pe))
            for (size_t i = 0; i < sizeof names / sizeof names[0] && !found; i++) found = _wcsicmp(pe.szExeFile, names[i]) == 0;
        CloseHandle(snap);
    }
#else
    /* (WiVRn's, Monado's, SteamVR's: /proc/<pid>/comm, as vk_xr.cpp running_runtime finds them) */
    static const char *const names[] = {"wivrn-server", "monado-service", "vrserver"};
    DIR *proc = opendir("/proc");
    struct dirent *e;
    while (proc && !found && (e = readdir(proc))) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        char path[64], comm[32] = "";
        snprintf(path, sizeof path, "/proc/%s/comm", e->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        if (!fgets(comm, sizeof comm, f)) comm[0] = 0;
        fclose(f);
        comm[strcspn(comm, "\n")] = 0;
        for (size_t i = 0; i < sizeof names / sizeof names[0] && !found; i++) found = strcmp(comm, names[i]) == 0;
    }
    if (proc) closedir(proc);
#endif
    return known = found;
}
#endif
