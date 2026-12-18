/* Horizon OS layer, native host: process start and boot.

   What rtld and nn::init::Start do on hardware (see ports/zelda-totk/PORT.md, "How the game starts"), done here:
   map the guest window, load the relocated image (nx_image.py already linked it), make this host thread the
   guest main thread, run every module's DT_INIT in rtld's order (the SDK crt's _init: TLS registration with musl,
   then the module's constructors), then nninitStartup and nnMain.

   Usage: <game>.exe [image.bin] [--romfs <dir>] [--user <dir>] [--trace] [--prepare-shaders]
   Environment: HOS_TRACE=1 (log HLE calls), HOS_MEMORY_MB (memory the game is told it has),
                HOS_NVN_CONTINUE=1 (go on past nvnBootstrapLoader). */
#include "hos.h"
#include "hos_paths.h"
#include "oot_heart_containers.h"   /* ((Triforce) the Discord status's pieces of heart) */
#include "hos_instance.h"   /* ((Triforce) one game at a time for a game folder) */
#include "hos_bench.h"      /* ((Triforce, 11-19) benchmark mode: HOS_BENCHMARK */
#include "ws_floor.h"       /* ((Triforce) the game's memory kept in RAM: HOS_WS_FLOOR_MB) */
#include "../gpu/vk/vk_api.h"
#include "../gpu/vk/oot_cheat_items.h"
#include "../gpu/vk/oot_debug_link.h"   /* ((Triforce) the Game flags and Cutscenes pages' lines) */
#include "achievements.h"               /* ((Triforce) what an achievement asks of the save data: host/achievements.c) */
#include "save_files.h"                 /* ((Triforce) the title's file select: host/save_files.c) */
#include "flight_jump.h"                /* ((Triforce, 11-24) the no-clip flight's Jump: the game's Swap Jump Controls */
#include "pouch_live.h"                 /* ((Triforce, 11-24) the Inventory's items given to the game's live pouch */
#include "../gpu/vk/ultrawide_rows.h"   /* ((Triforce) the Ultrawide row's shapes: ultrawide_ratio) */
#include "../gpu/vk/output_sizes.h"   /* ((Triforce) the picture for the Output resolution and a shape: output_picture) */
#include "oot_teleport_check.h"   /* ((Triforce) 11-24: the teleport's follow-up: a dropped request sent again) */
#include "prepare_args.h"   /* ((Triforce, 11-24) a supervised --prepare-shaders run's arguments (gpu/vk/prepare_journal.h) */
#include "oot_fairy_move.h"   /* ((Triforce) NetPlay's Rebirth fairy along walls, floors and ceilings */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef HOOKSHOT_VERSION   /* (nx2/build.py gives it: the release and a fingerprint of the sources, nx2/version.py) */
#define HOOKSHOT_VERSION "unknown"
#endif
const char *hos_version(void) { return HOOKSHOT_VERSION; }   /* (discord_rpc.c's status) */
#if defined(_WIN32) || defined(__EMSCRIPTEN__)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#else
#include <windows.h>   /* (linux: host/posix's) */
#include <sys/mman.h>
#ifdef __linux__
#include <dirent.h>      /* ((Triforce, 12-08) shared_gpu_mb */
#include <sys/ioctl.h>   /* ((Triforce, 12-08) amd_apu_node */
#include <sys/prctl.h>
#include <sys/sysinfo.h>
#include <sys/stat.h>   /* ((Triforce) driver_env_choose) */
#endif
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/syscall.h>
#endif

/* ((Triforce VR) the 3D Style's Start in VR row Off (vr_start=0): VR never started, as HOS_VR=0 (gpu/vk/vr_server.h); a HOS_VR
   of the player's own kept. Before anything asks vr_server_running. And its Preferred VR Server (vr_server), told to
   gpu/vk/vk_xr.cpp, which chooses the runtime before the options are read there: HOS_VR_SERVER, the player's own kept */
static void vr_start_switch(void) {
    int hos_ini_option(const char *key, int otherwise);
    const int server = hos_ini_option("vr_server", 0);
    if (server > 0 && server < 4 && !getenv("HOS_VR_SERVER")) {
        char v[] = "HOS_VR_SERVER=0";
        v[sizeof v - 2] = (char)('0' + server);
#ifdef _WIN32
        _putenv(v);
#else
        setenv("HOS_VR_SERVER", v + sizeof v - 2, 0);
#endif
    }
    if (getenv("HOS_VR") || hos_ini_option("vr_start", 1)) return;
#ifdef _WIN32
    _putenv("HOS_VR=0");
#else
    setenv("HOS_VR", "0", 0);
#endif
}
/* (linux) the separator of the paths the executable's folder is joined with */
#ifdef _WIN32
#define SEP 92
#define SEP_S "\\"
#else
#define SEP '/'
#define SEP_S "/"
#endif

#ifdef A64_MEM_ZERO
/* web: guest address = wasm address; the guest window is wasm memory below the host's data (-sGLOBAL_BASE) */
extern char __global_base;
uint64_t hos_space_end;
#define GUEST_SPACE (hos_space_end)
#else
#define GUEST_SPACE HOS_GUEST_SPACE
#endif
#define IMAGE_BASE hos_image_base   /* (the lift's: Eden's layout) */

#ifdef _WIN32
/* Windows 11 runs a process whose window is not in front (another window focused, a second monitor's overlay) at
   efficiency speed (EcoQoS, the E-cores of a hybrid CPU) and may ignore its timer resolution request, which turns the
   1 ms waits the pacing and short sleeps rely on into 15.6 ms ones. Opting out keeps full speed and the 1 ms timer
   (ProcessPowerThrottling, 4: PROCESS_POWER_THROTTLING_EXECUTION_SPEED 0x1 and _IGNORE_TIMER_RESOLUTION 0x4 in the control
   mask, off in the state). The ignore-timer-resolution control needs Windows 11; on Windows 10 the call fails and execution
   speed alone is asked. HOS_POWER_THROTTLING=1 leaves Windows' throttling as it is (A/B runs).
   ((Triforce) the comment and the outcome after NX2navi's plat_power_full, chrg6's.) Returns 2: full speed and the timer
   kept, 1: full speed only, 0: neither (no such call here, or it failed), -1: left as it is by the switch */
static int no_power_throttling(void) {
    const char *e = getenv("HOS_POWER_THROTTLING");
    if (e && atoi(e)) return -1;
    typedef BOOL(WINAPI * SetInfo)(HANDLE, int, LPVOID, DWORD);
    SetInfo set = (SetInfo)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "SetProcessInformation");
    if (!set) return 0;
    struct { ULONG version, control, state; } s = {1, 0x1 | 0x4, 0};
    if (set(GetCurrentProcess(), 4, &s, sizeof s)) return 2;
    s.control = 0x1;
    return set(GetCurrentProcess(), 4, &s, sizeof s) ? 1 : 0;
}
#endif

#ifdef _WIN32
/* (Triforce) The game's memory kept in RAM under memory pressure: a soft working-set minimum (host/ws_floor.h, HOS_WS_FLOOR_MB) */
static void ws_floor(void) {
    uint64_t mb, ram_mb;
    unsigned long err;
    const int r = ws_floor_apply(getenv("HOS_WS_FLOOR_MB"), &mb, &ram_mb, &err);
    if (r > 0)
        hos_log("mem: the working set's minimum is %llu MB of the PC's %llu MB: Windows keeps that much of the game in RAM before "
                "it trims below it (HOS_WS_FLOOR_MB=0: Windows' own)", (unsigned long long)mb, (unsigned long long)ram_mb);
    else if (!r)
        hos_log("mem: the working set's minimum is Windows' own (HOS_WS_FLOOR_MB=0)");
    else
        hos_log("mem: a working set minimum of %llu MB was refused (error %lu): Windows' own stays", (unsigned long long)mb, err);
}
#endif

int hos_game_is_mkw(void) { return !strcmp(hos_main_build_id, "d00e4f399e411d0613aa8d26b1c02fef"); }

/* gen/hos_image.c (build.py lift) */
extern const uint64_t hos_main_stack_size;
extern const int hos_main_priority, hos_main_core, hos_module_count;
extern const uint64_t hos_module_init[];
extern const char *const hos_module_name[];
extern const uint64_t hos_entry_nninitStartup, hos_entry_nnMain;
extern const uint64_t hos_entry_init_libc0, hos_entry_init_libc1, hos_entry_init_libc2, hos_entry_nnosInitialize,
    hos_entry_nninitInitializeSdkModule;
/* nn_fs.c */
extern const char *hos_romfs_dir, *hos_user_dir;

/* HOS_LARGE_PAGES=1 or =<MB> (experiment): the game's heap in 2 MB pages, for fewer TLB misses (the game's threads spend
   their time on loads from a heap of 6.9 GB; 4 KB pages cover 8 MB of it in the CPU's second-level TLB, 2 MB pages 4 GB).
   (triforce: the heap alone, from HOS_HEAP_BASE up: the window is 512 GB here and large pages are physical memory at once.
   OoT asks for 6,894 MB; =1 takes 6,912.) That much is then physical memory from the start, locked, and Windows needs the
   account to hold "Lock pages in memory" (SeLockMemoryPrivilege; log off and on after it is granted): without it, or
   when Windows cannot find the memory in one piece, this logs why and uses normal pages. */
int hos_large_pages;   /* (hos_mem.c: freed pages are not discarded there) */
uint64_t hos_large_lo, hos_large_hi;   /* (the guest range in large pages: mkw_glue.c hos_commit, hos_mem.c) */
#if defined(_WIN32) && !defined(A64_MEM_ZERO)
#pragma comment(lib, "advapi32.lib")   /* (the token privilege calls) */
static void *reserve_large(void *at, SIZE_T size) {
    HANDLE token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) return NULL;
    TOKEN_PRIVILEGES tp = {0};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    const BOOL looked = LookupPrivilegeValueA(NULL, "SeLockMemoryPrivilege", &tp.Privileges[0].Luid);
    const BOOL adjusted = looked && AdjustTokenPrivileges(token, FALSE, &tp, 0, NULL, NULL);
    const DWORD err = GetLastError();
    CloseHandle(token);
    if (!adjusted || err == ERROR_NOT_ALL_ASSIGNED) {
        hos_log("mem: HOS_LARGE_PAGES: this account does not hold SeLockMemoryPrivilege (\"Lock pages in memory\"): "
                "normal pages");
        return NULL;
    }
    const SIZE_T large = GetLargePageMinimum();
    if (!large || size % large) return NULL;
    void *p = VirtualAlloc(at, size, MEM_RESERVE | MEM_COMMIT | MEM_LARGE_PAGES, PAGE_READWRITE);
    if (!p) hos_log("mem: HOS_LARGE_PAGES: %llu MB of large pages not available (error %lu): normal pages",
                    (unsigned long long)(size >> 20), GetLastError());
    return p;
}
#endif

#if !defined(_WIN32) && !defined(A64_MEM_ZERO)
extern int hos_guest_memfd;   /* (below) */
#endif
/* The guest window lives at the constant A64_HOST_BASE (rt/a64.h), so lifted code never loads its base. */
static int reserve_guest(void) {
#if defined(A64_MEM_ZERO)
    hos_space_end = (uint64_t)(uintptr_t)&__global_base & ~0xFFFFULL;
    return hos_space_end >= (1ULL << 30);
#elif defined(_WIN32)
    /* Committed but untouched pages cost no physical memory. Write-watched: the renderer's buffer cache asks which
       pages changed (GetWriteWatch) so that it uploads only those (soft write watch builds mark pages themselves). */
#if defined(A64_WRITE_TRACK)
    const DWORD watch = 0;
    if (getenv("HOS_LARGE_PAGES")) {
        /* three reservations: below the heap, the heap's large pages, above them (a commit never spans two: hos_commit) */
        uint64_t mb = strtoull(getenv("HOS_LARGE_PAGES"), NULL, 10);
        if (mb < 64) mb = 6912;
        const uint64_t n = ((mb << 20) + 0x1FFFFFULL) & ~0x1FFFFFULL;
        uint8_t *const base = (uint8_t *)A64_HOST_BASE;
        const ULONGLONG t0 = GetTickCount64();
        if (HOS_HEAP_BASE + n < GUEST_SPACE && VirtualAlloc(base, HOS_HEAP_BASE, MEM_RESERVE, PAGE_NOACCESS) == base) {
            if (reserve_large(base + HOS_HEAP_BASE, (SIZE_T)n) == base + HOS_HEAP_BASE &&
                VirtualAlloc(base + HOS_HEAP_BASE + n, GUEST_SPACE - HOS_HEAP_BASE - n, MEM_RESERVE, PAGE_NOACCESS)) {
                void hos_commit_init(void);
                hos_commit_init();
                hos_large_lo = HOS_HEAP_BASE, hos_large_hi = HOS_HEAP_BASE + n, hos_large_pages = 1;
                hos_log("mem: the game's heap is in large pages (%llu MB at %#llx, made in %llu ms)", (unsigned long long)(n >> 20),
                        (unsigned long long)HOS_HEAP_BASE, (unsigned long long)(GetTickCount64() - t0));
                return 1;
            }
            VirtualFree(base + HOS_HEAP_BASE, 0, MEM_RELEASE);
            VirtualFree(base, 0, MEM_RELEASE);
        }
    }
#else
    const DWORD watch = MEM_WRITE_WATCH;
#endif
    /* mkw-recomp: 512 GB reserved (write-watched: the renderer's change tracking, a 16 MB bitmap), committed as the
       runtime hands memory out (hos_commit) or on first touch */
    void hos_commit_init(void);
    hos_commit_init();
    return VirtualAlloc((void *)A64_HOST_BASE, GUEST_SPACE, MEM_RESERVE | watch, PAGE_NOACCESS) == (void *)A64_HOST_BASE;
#else
    /* (linux) the whole window readable and writable at once, its pages made as they are first touched (no commit
       step: MAP_NORESERVE). Decommitting is madvise (host/posix/win32_posix.c VirtualFree): the pages read as zero. */
    void hos_commit_init(void);
    hos_commit_init();   /* (the crash report) */
    /* The window is a memfd's, shared, so the Vulkan back end can hand the GPU the game's own pages as a dma-buf
       (udmabuf, gpu/vk/vk_memory.cpp import_dma_buf) instead of a host pointer: amdgpu checks every page of a host-pointer
       import again at each command submission, 15-45 ms a submission in Kokiri Forest. Pages of a shared mapping are freed
       with MADV_REMOVE, not MADV_DONTNEED (hos_posix_guest_discard). HOS_GUEST_MEMFD=0: anonymous memory, as before */
    {
        /* (only where /dev/udmabuf can be opened: a shared mapping's pages cannot be host-pointer imports (RADV:
           VK_ERROR_INVALID_EXTERNAL_HANDLE), so a pool udmabuf refused would be no import at all. A pool larger than udmabuf's
           size_limit_mb (64 MB unless raised) is imported as several dma-bufs bound into one sparse buffer, so no setting is
           needed. HOS_GUEST_MEMFD=1: the memfd all the same; =0: anonymous memory.
           (Triforce, 11-21) A size_limit_mb that cannot be read counts as udmabuf's default, 64 MB, as the renderer takes it
           (gpu/vk/vk_memory.cpp import_dma_buf): Flatpak and other sandboxes hide /sys/module while /dev/udmabuf opens, and the
           window stayed anonymous there, 15-45 ms a submission on AMD. Only a limit that reads 0 (udmabuf then refuses every
           dma-buf) keeps it anonymous) */
        const char *e = getenv("HOS_GUEST_MEMFD");
        int usable = 0;
        {
            const int u = open("/dev/udmabuf", O_RDWR | O_CLOEXEC);
            /* ((Triforce, 11-24, after Source A's) a /dev/udmabuf the player may not open (its group or a udev rule leaves the
               user out) says so: GPU imports then stay the slower host-pointer kind, on AMD's RADV above all. Never by running
               the game as root) */
            if (u < 0 && (errno == EACCES || errno == EPERM))
                hos_log("WARNING: /dev/udmabuf permission denied (%s); GPU imports may be slower, especially on AMD/RADV. Ask for "
                        "access through its device group or a udev rule for the device. Do not run the game as root",
                        strerror(errno));
            if (u >= 0) {
                close(u);
                usable = 1;
                FILE *f = fopen("/sys/module/udmabuf/parameters/size_limit_mb", "r");
                if (f) {
                    unsigned long long limit_mb = 0;
                    if (fscanf(f, "%llu", &limit_mb) == 1 && limit_mb == 0) usable = 0;
                    fclose(f);
                } else {
                    hos_log("mem: udmabuf's size_limit_mb cannot be read (in a container?): its default, 64 MB, assumed");
                }
            }
            if (!usable && !e)
                hos_log("mem: guest memory stays host-pointer imports for the GPU (slow submissions on AMD): %s",
                        u < 0 ? "/dev/udmabuf cannot be opened" : "udmabuf's size_limit_mb is 0");
        }
        if (e ? atoi(e) != 0 : usable) {
            const int fd = (int)syscall(SYS_memfd_create, "hookshot-guest", 1u /* MFD_CLOEXEC */ | 2u /* MFD_ALLOW_SEALING */);
            if (fd >= 0 && ftruncate(fd, (off_t)GUEST_SPACE) == 0) {
                fcntl(fd, 1033 /* F_ADD_SEALS */, 0x0002 /* F_SEAL_SHRINK */ | 0x0004 /* F_SEAL_GROW */);
                void *p = mmap((void *)A64_HOST_BASE, GUEST_SPACE, PROT_READ | PROT_WRITE,
                               MAP_SHARED | MAP_FIXED_NOREPLACE | MAP_NORESERVE, fd, 0);
                if (p == (void *)A64_HOST_BASE) {
                    hos_guest_memfd = fd;
                    hos_log("mem: the guest window is a memfd's (%d), shared with the GPU as dma-bufs", fd);
                    return 1;
                }
                if (p != MAP_FAILED) munmap(p, GUEST_SPACE);
            }
            if (fd >= 0) close(fd);
            hos_log("mem: no memfd for the guest window (errno %d): anonymous memory", errno);
        }
    }
    if (mmap((void *)A64_HOST_BASE, GUEST_SPACE, PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE | MAP_NORESERVE, -1, 0) != (void *)A64_HOST_BASE)
        return 0;
    /* (issue 312) no transparent huge pages in the guest window: the renderer imports its pools as userptr memory, and every
       collapse khugepaged makes in them changes their mappings, which the kernel answers by pinning the pages again at the
       next submission: ~250 ms a submit on RADV while the GPU sat idle. HOS_THP=1: as before */
    if (!getenv("HOS_THP")) madvise((void *)A64_HOST_BASE, GUEST_SPACE, MADV_NOHUGEPAGE);
#ifdef __linux__
    /* (HOS_NO_THP=1, experiment: none outside the window either. With THP "always" 400-450 MB of the host heap's and the binary's bss are huge
       pages, each resident whole when any of its 2 MB is touched) */
    if (getenv("HOS_NO_THP")) prctl(PR_SET_THP_DISABLE, 1, 0, 0, 0);
#endif
    return 1;
#endif
}

#if !defined(_WIN32) && !defined(A64_MEM_ZERO)
/* the guest window's memfd for the Vulkan back end (-1: anonymous memory), and freeing guest pages so that
   they read as zero again on either kind of mapping */
int hos_guest_memfd = -1;
int hos_posix_guest_memfd(void) { return hos_guest_memfd; }
int hos_posix_guest_discard(void *p, size_t n) {
    return madvise(p, n, hos_guest_memfd >= 0 ? MADV_REMOVE : MADV_DONTNEED);
}
#endif

/* The guest window, for the renderer (gpu/render/rx_buffer.cpp). */
uint8_t *hos_guest_base(void) { return A64_MEM; }
uint64_t hos_guest_size(void) { return GUEST_SPACE; }

/* Call guest code at `addr` as a fresh call from the top of the main thread's stack, with whatever arguments the
   caller put in x0-x7 (call_guest clears x0 and x1 first; call_guest_args keeps them). */
static void call_guest_args(Ctx *c, uint64_t addr, uint64_t sp, const char *what) {
    A64Fn f = a64_lookup(addr);
    if (!addr || !f) hos_fatal(c, "%s: no function at %#llx", what, (unsigned long long)addr);
    hos_log("boot: %s (%#llx)", what, (unsigned long long)addr);
    c->x[30] = 0;
    c->x[31] = sp;
    void hos_mem_checkpoint(const char *what);
    hos_mem_checkpoint(what);
    f(c);
}
static void call_guest(Ctx *c, uint64_t addr, uint64_t sp, const char *what) {
    c->x[0] = c->x[1] = 0;
    call_guest_args(c, addr, sp, what);
}

void hos_update_check(void);   /* (host/hos_update.c) */
#ifndef _WIN32
/* (linux) Saves live in $XDG_DATA_HOME/triforce/user (~/.local/share/triforce/user), so a rebuilt game folder still finds
   them. ((Triforce) 11-19: the folder builds before v0.5.3 used, $XDG_DATA_HOME/hookshot, is renamed to it the first time,
   in one step (triforce/ itself may hold the builder already, so the saves get a folder of their own there); if that cannot
   be done the saves stay in the old folder. The launcher looks in both, the new one first.)
   A user/ folder beside the executable from before is moved there the first time, entry by entry. Anything that
   cannot be moved keeps the old place. --user still wins.
   ((Triforce, 11-24, after Source A's) A symbolic link in it, to saves the player keeps elsewhere (a synced folder, another
   drive), is made again in the new place, to the same folder (or, to an entry that moves too, to where that one goes), and
   never entered. It was moved as it stood, and one written from where it stood ("../../saves") then named nothing; from
   another drive it was copied as the folder it names and delete_tree emptied that folder, which is not Triforce's: the next
   start found the link still here, kept the old place, and showed no saves. A user/ that is a link itself is the player's
   choice of place, and is used as it is. And the move is all or nothing: looked at first (with an entry the new place has
   already, the old place keeps them all), then moved; one that cannot go (a copy that fails on a full disk) brings back the
   entries that went before it, and a copied entry's old place goes only once all are there.) */
static int is_dir(const char *p) {
    const DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
static int is_link(const char *p) {
    struct stat st;
    return lstat(p, &st) == 0 && S_ISLNK(st.st_mode);
}
static const char *move_old, *move_from, *move_new;   /* (the user folder on the move, as realpath names it and as given, and the new place) */
static int moved_to(char *target, const char *dir) {   /* (a target under dir: named where it will be) */
    char there[MAX_PATH];
    const size_t n = dir && dir[0] == SEP ? strlen(dir) : 0;
    if (!n || strncmp(target, dir, n) || target[n] != SEP) return 0;
    snprintf(there, sizeof there, "%s%s", move_new, target + n);
    snprintf(target, MAX_PATH, "%s", there);
    return 1;
}
static int copy_link(const char *from, const char *to) {   /* (to what it names, in full; one that names nothing: as written) */
    char target[MAX_PATH];
    if (!realpath(from, target)) {
        const ssize_t n = readlink(from, target, sizeof target - 1);
        if (n < 0) return 0;
        target[n] = 0;
    }
    /* (to an entry that moves too: where it will be. One whose entry went first names nothing by now, so its text is
       checked too) */
    if (!moved_to(target, move_old)) moved_to(target, move_from);
    return symlink(target, to) == 0;
}
static int has_link(const char *p) {
    if (is_link(p)) return 1;
    if (!is_dir(p)) return 0;
    char pattern[MAX_PATH];
    snprintf(pattern, sizeof pattern, "%s" SEP_S "*", p);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    int found = 0;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
            char a[MAX_PATH];
            snprintf(a, sizeof a, "%s" SEP_S "%s", p, fd.cFileName);
            found = has_link(a);
        } while (!found && FindNextFileA(h, &fd));
        FindClose(h);
    }
    return found;
}
static int copy_tree(const char *from, const char *to) {
    if (is_link(from)) return copy_link(from, to);
    if (!is_dir(from)) {
        /* ((Triforce) 11-24: each file whole under its name, or not there: copied beside it first. A kill while a save
           was copied left a cut save under its name in the new folder) */
        char fresh[MAX_PATH + 8];
        snprintf(fresh, sizeof fresh, "%s.new", to);
        FILE *in = fopen(from, "rb"), *out = in ? fopen(fresh, "wb") : NULL;
        int ok = in && out;
        char buf[1 << 16];
        for (size_t n; ok && (n = fread(buf, 1, sizeof buf, in)) > 0;) ok = fwrite(buf, 1, n, out) == n;
        ok = ok && in && !ferror(in);
        if (in) fclose(in);
        if (out && fclose(out)) ok = 0;
        if (ok && !MoveFileExA(fresh, to, MOVEFILE_REPLACE_EXISTING)) ok = 0;
        if (!ok && out) remove(fresh);
        return ok;
    }
    if (!CreateDirectoryA(to, NULL) && !is_dir(to)) return 0;
    char pattern[MAX_PATH];
    snprintf(pattern, sizeof pattern, "%s" SEP_S "*", from);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    int ok = 1;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
            char a[MAX_PATH], b[MAX_PATH];
            snprintf(a, sizeof a, "%s" SEP_S "%s", from, fd.cFileName);
            snprintf(b, sizeof b, "%s" SEP_S "%s", to, fd.cFileName);
            ok = copy_tree(a, b);
        } while (ok && FindNextFileA(h, &fd));
        FindClose(h);
    }
    return ok;
}
static void delete_tree(const char *p) {
    if (!is_dir(p) || is_link(p)) {   /* (a link goes; what it names stays) */
        DeleteFileA(p);
        return;
    }
    char pattern[MAX_PATH];
    snprintf(pattern, sizeof pattern, "%s" SEP_S "*", p);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
            char a[MAX_PATH];
            snprintf(a, sizeof a, "%s" SEP_S "%s", p, fd.cFileName);
            delete_tree(a);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryA(p);
}
static const char *saves_dir(const char *beside) {
    static char dir[MAX_PATH];
    const char *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
    if (is_link(beside)) return beside;   /* ((Triforce, 11-24) a user/ that is a link: the player's place, used as it is) */
    if (xdg && xdg[0] == '/') snprintf(dir, sizeof dir, "%s", xdg);
    else if (home && home[0] == '/') {
        snprintf(dir, sizeof dir, "%s/.local", home);
        CreateDirectoryA(dir, NULL);
        snprintf(dir, sizeof dir, "%s/.local/share", home);
    } else return beside;
    CreateDirectoryA(dir, NULL);
    {
        char old[MAX_PATH];
        snprintf(old, sizeof old, "%s/hookshot", dir);
        snprintf(dir + strlen(dir), sizeof dir - strlen(dir), "/triforce");
        CreateDirectoryA(dir, NULL);
        snprintf(dir + strlen(dir), sizeof dir - strlen(dir), "/user");
        if (is_dir(old) && GetFileAttributesA(dir) == INVALID_FILE_ATTRIBUTES) {   /* (the old folder, and no new one yet) */
            if (MoveFileExA(old, dir, 0)) hos_log("saves: the save folder %s is now %s", old, dir);
            else {
                hos_log("saves: %s could not be renamed to %s (error %lu): the saves stay there", old, dir, (unsigned long)GetLastError());
                snprintf(dir, sizeof dir, "%s", old);
            }
        }
    }
    CreateDirectoryA(dir, NULL);
    if (GetFileAttributesA(dir) == INVALID_FILE_ATTRIBUTES) return beside;
    char pattern[MAX_PATH];
    snprintf(pattern, sizeof pattern, "%s" SEP_S "*", beside);
    int moved = 0, kept = 0;
    char real[MAX_PATH];
    move_old = realpath(beside, real), move_from = beside, move_new = dir;
    /* ((Triforce, 11-24) looked at first, then moved, all or nothing: see above) */
    struct { char *name; int copied; } *went = NULL;
    size_t n_went = 0;
    for (int move = 0; move < 2 && !kept; move++) {
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA(pattern, &fd);
        if (h == INVALID_HANDLE_VALUE) return dir;
        do {
            if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..") || (move && kept)) continue;
            char from[MAX_PATH], to[MAX_PATH];
            snprintf(from, sizeof from, "%s" SEP_S "%s", beside, fd.cFileName);
            snprintf(to, sizeof to, "%s" SEP_S "%s", dir, fd.cFileName);
            if (!move) {
                kept += GetFileAttributesA(to) != INVALID_FILE_ATTRIBUTES;
                continue;
            }
            void *more = realloc(went, (n_went + 1) * sizeof *went);
            char *name = more ? strdup(fd.cFileName) : NULL;
            if (more) went = more;
            if (!name) kept++;
            else if (!has_link(from) && MoveFileExA(from, to, 0)) went[n_went].name = name, went[n_went++].copied = 0;
            else if (copy_tree(from, to)) went[n_went].name = name, went[n_went++].copied = 1;
            else delete_tree(to), free(name), kept++;
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    for (size_t i = 0; i < n_went; i++) {   /* (all went: the copied ones' old places go; one did not: the others come back) */
        char from[MAX_PATH], to[MAX_PATH];
        snprintf(from, sizeof from, "%s" SEP_S "%s", beside, went[i].name);
        snprintf(to, sizeof to, "%s" SEP_S "%s", dir, went[i].name);
        if (!kept) {
            moved++;
            if (went[i].copied) delete_tree(from);
        } else if (went[i].copied) delete_tree(to);
        else if (!MoveFileExA(to, from, 0)) hos_log("saves: %s could not come back to %s", to, from);
        free(went[i].name);
    }
    free(went);
    if (kept) {
        hos_log("saves: %d of %s's entries could not go to %s: the saves stay in %s", kept, beside, dir, beside);
        return beside;
    }
    RemoveDirectoryA(beside);
    if (moved) {
        char note[MAX_PATH];
        const char *sep = strrchr(beside, SEP);
        snprintf(note, sizeof note, "%.*s" SEP_S "saves-moved.txt", sep ? (int)(sep - beside) : 0, beside);
        FILE *f = fopen(note, "w");
        if (f) {
            fprintf(f, "Triforce's saves are now in\n%s\n\nThey moved there from the user folder that was here.\n", dir);
            fclose(f);
        }
        hos_log("saves: moved from %s to %s", beside, dir);
    }
    return dir;
}
#endif

/* triforce_env.txt beside the game: NAME=VALUE lines set as environment variables before anything reads them, for the
   switches players are asked to test (RX_VK_NOOPT and the rest). Lines starting with # are notes. On Linux this runs
   before the window, so HOS_HEADLESS and HOS_WINDOW_SIZE are already set when the window is made.
   HOS_ENV_FILE=<path> reads that file instead: a scripted or A/B test run brings its own switches and leaves the
   player's triforce_env.txt as it is.
   (hookshot) triforce_env.txt is a file players pass around, so it sets only the game's own switches (RX_, HOS_,
   HOOKSHOT_, EDEN_, NVN_, TOTK_ and SDL_ names), never HOS_ENV_FILE or SDL's library override, and no value that is a
   path but RX_VK_DLSS_DIR's: the system's variables (the Vulkan loader's layers, PATH and the like) can load code, and
   the dump switches write files where they name. The file HOS_ENV_FILE names sets anything. */
static int env_line_allowed(const char *name, const char *value) {
    /* ((Triforce, 12-05) and the Vulkan loader's off switches for implicit layers, DISABLE_ names set to 1 alone
       (DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1, DISABLE_VK_LAYER_VALVE_steam_fossilize_1, DISABLE_RTSS_LAYER): a layer's own
       manifest names one, and set it only keeps that layer out of the game; nothing is loaded by it. A laptop whose start ended
       inside vkCreateInstance with an external monitor connected could not be asked to test one with a line here) */
    if (!strncmp(name, "DISABLE_", 8)) {
        for (const char *p = name; *p; p++)
            if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_')) return 0;
        return value[0] == '1' && !value[1];
    }
    static const char *const prefixes[] = {"RX_", "HOS_", "HOOKSHOT_", "EDEN_", "NVN_", "TOTK_", "SDL_"};
    int ok = 0;
    for (size_t i = 0; i < sizeof prefixes / sizeof *prefixes; i++) ok |= !strncmp(name, prefixes[i], strlen(prefixes[i]));
    if (!ok || !strcmp(name, "HOS_ENV_FILE") || !strcmp(name, "SDL_DYNAMIC_API")) return 0;
    /* (hookshot) nor the libraries SDL loads by name (SDL_VULKAN_LIBRARY, SDL_OPENGL_LIBRARY, SDL_VIDEO_GL_DRIVER,
       SDL_VIDEO_EGL_DRIVER...): a bare file name is looked for beside the game and in the current folder on Windows */
    if (!strncmp(name, "SDL_", 4) && (strstr(name, "_LIB") || strstr(name, "GL_DRIVER"))) return 0;
    for (const char *p = name; *p; p++)
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_')) return 0;
    /* ((Triforce, 11-23) HOS_LOG_FILE is a switch, not a file's name: 1, the log into triforce_log.txt whatever stderr is, so
       a player whose game is started from a terminal, Steam or a script can have the log file; the file is always the one
       beside the game) */
    if (!strcmp(name, "HOS_LOG_FILE")) return (value[0] == '0' || value[0] == '1') && !value[1];
    /* (hookshot) the switches that name a file to write or a folder take no value here, not even a bare name: one
       resolves in the game's folder (HOS_SAMPLE_FILE=triforce_vk.dll emptied the renderer) */
    const size_t nl = strlen(name);
    int names_file = (nl > 5 && (!strcmp(name + nl - 5, "_FILE") || !strcmp(name + nl - 4, "_DIR"))) ||
                     !strcmp(name, "RX_VK_FRAME_LOG") || !strcmp(name, "HOS_PRESENT_TRACE");
    /* (hookshot) and the test switches whose value is a file or folder under another name (HOS_AUDIO_DUMP=image.bin
       overwrote the game's image), or that press buttons and menu keys on a timer (a shared file erased a save from
       the file select) */
    static const char *const by_name[] = {
        "HOS_AUDIO_DUMP", "HOS_AUDIO_WB_DUMP", "HOS_SHADER_DUMP", "HOS_FS_OVERLAY", "HOS_MODS", "HOS_INPUT_LIVE",
        "HOS_INPUT_SCRIPT", "HOS_SAMPLE_ALL", "HOS_CHAIN", "HOS_WATCH", "HOOKSHOT_BUILDER_HOME", "RX_VK_SHOTS", "RX_VK_SHOT_GO",
        "RX_VK_FRAMELOG", "RX_VK_HANG_DUMP", "RX_VK_DUMP", "RX_VK_DUMP_SPV", "RX_VK_DUMP_MESH_SPV", "RX_VK_DUMP_STAGES",
        "RX_VK_DUMP_FAILED", "RX_VK_IR", "RX_VK_MENU_SCRIPT", "RX_DUMP_WGSL", "RX_DUMP_SLOW_WGSL", "RX_DUMP_TICS",
        "RX_WGSL_OVERRIDE"};
    for (size_t i = 0; i < sizeof by_name / sizeof *by_name; i++) names_file |= !strcmp(name, by_name[i]);
    names_file |= !strcmp(name, "HOS_CRASH_TEST");   /* ((Triforce) a crash on purpose: the environment's only (hos_crash_dialog.c) */
    /* RX_VK_DLSS_DIR: a folder on this PC, not a share (\\server\x or //server/x) or a device path */
    if (!strcmp(name, "RX_VK_DLSS_DIR"))
        return !((value[0] == '\\' || value[0] == '/') && (value[1] == '\\' || value[1] == '/'));
    if (names_file) return 0;
    const int drive = ((value[0] | 0x20) >= 'a' && (value[0] | 0x20) <= 'z' && value[1] == ':');
    return !strpbrk(value, "/\\") && !drive && value[0] != '~' && strcmp(value, ".") && strcmp(value, "..");
}
/* ((Triforce, 12-08) what triforce_env.txt set and left out, for the log: the file is read before the log opens (its notes on
   stderr went to no file), so a player looking for a test line in triforce_log.txt found none and could not tell it was taken
   (#bug-tracker 12-08, an Arc A750's "those lines are in my triforce_env.txt but I'm not seeing them in the log"). Each switch
   set with its value (only the game's switches, no paths, are taken from the file), and the lines left out; said once the log
   is open (env_note_log) */
static char env_note[1024];
static void env_note_add(const char *what) {
    const size_t n = strlen(env_note);
    if (n + strlen(what) + 3 < sizeof env_note) snprintf(env_note + n, sizeof env_note - n, "%s%s", n ? ", " : "", what);
}
static inline void env_note_log(void) {
    if (env_note[0]) hos_log("env: triforce_env.txt: %s", env_note);
}
static void load_hookshot_env(void) {
    char path[MAX_PATH + 32];
    const char *other = getenv("HOS_ENV_FILE");
    if (other && *other) {
        snprintf(path, sizeof path, "%s", other);
    } else {
        DWORD n = hos_game_path_a(path, MAX_PATH);
        while (n && path[n - 1] != 92 && path[n - 1] != 47) n--;
        memcpy(path + n, "triforce_env.txt", 17);
    }
    FILE *f = fopen(path, "r");
    if (!f) return;
    char set_names[256][64];   /* ((Triforce) the names the file set so far: its later lines replace them) */
    int set_n = 0;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char *s = line;
        if ((unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) s += 3;   /* (Notepad's BOM) */
        while (*s == ' ' || *s == 9) s++;
        size_t len = strlen(s);
        while (len && (s[len - 1] == 10 || s[len - 1] == 13 || s[len - 1] == ' ' || s[len - 1] == 9)) s[--len] = 0;
        if (!len || *s == '#' || !strchr(s, '=')) continue;
        char *eq = strchr(s, '=');
        *eq = 0;
        /* ((Triforce) a note after the value ("HOS_AUDIO=0  # mute"): cut at a '#' that follows a space or a tab, and the spaces
           before it, so the note is not read as part of the value: the renderer's switch rule (vk_memory.cpp env_value_off)
           read "0  # mute" as on) */
        for (char *v = eq + 1; *v; v++)
            if (*v == '#' && v > eq + 1 && (v[-1] == ' ' || v[-1] == 9)) {
                *v = 0;
                while (v > eq + 1 && (v[-1] == ' ' || v[-1] == 9)) *--v = 0;
                break;
            }
        if (!(other && *other) && !env_line_allowed(s, eq + 1)) {
            fprintf(stderr, "env: triforce_env.txt: %s left out (only the game's switches, and no paths, are taken from it)\n", s);
            char what[96];
            snprintf(what, sizeof what, "%.60s left out (not a game switch, or a path)", s);
            env_note_add(what);
            continue;
        }
        /* ((Triforce, 11-24) a switch set for this launch (in the environment before the file was read: a script's, a launcher's,
           HOS_FULLSCREEN=0 ./triforce) keeps its value: the file's line goes over it no longer. Within the file a later line
           still replaces an earlier one) */
        int by_file = 0;
        for (int i = 0; i < set_n; i++) by_file |= !strcmp(set_names[i], s);
        if (!by_file && getenv(s)) {
            fprintf(stderr, "env: triforce_env.txt: %s left out (set for this launch already, which goes first)\n", s);
            char what[96];
            snprintf(what, sizeof what, "%.60s left out (set for this launch already)", s);
            env_note_add(what);
            continue;
        }
        if (!by_file && set_n < (int)(sizeof set_names / sizeof *set_names) && strlen(s) < sizeof set_names[0])
            snprintf(set_names[set_n++], sizeof set_names[0], "%s", s);
        {
            char what[96];
            /* (a folder's value (RX_VK_DLSS_DIR) may hold the player's user name: never written, as bug_capture.c's rule) */
            const char *val = eq + 1;
            const int pathlike = strpbrk(val, "\\/:") != NULL;
            snprintf(what, sizeof what, "%.48s=%.32s", s, pathlike ? "(a folder)" : val);
            env_note_add(what);
        }
#ifdef _WIN32
        *eq = '=';
        _putenv(s);
#else
        setenv(s, eq + 1, 1);
#endif
    }
    fclose(f);
}

#ifdef __linux__
/* (Triforce, 11-21, Linux) Steam's Game Mode gives every game RADV_FORCE_VRS_CONFIG_FILE (its Half Rate Shading). While that
   file exists, RADV on RDNA 2 and newer puts a forced shading rate into every pipeline's key, whatever the file holds, 1x1 too:
   the pipelines prepared in Desktop Mode, or by the builder, missed the driver's caches and were all compiled again (on a Deck,
   over 25 minutes to the title, against under one). The variable goes before Vulkan is loaded, when it names a file that
   exists, unless HOS_HALF_RATE_SHADING=1 (triforce_env.txt can set it) keeps it; RADV_FORCE_VRS is left alone. What was done is
   said on stderr now and in the log with the boot: lines (driver_env_note). The slider is worth little here: RADV keeps fragment
   programs that read their position at full rate, and nearly all of this game's do */
static char driver_env_note[640];
static void driver_env_choose(void) {
    const char *v = getenv("RADV_FORCE_VRS_CONFIG_FILE");
    struct stat st;
    if (!v || !*v || stat(v, &st) != 0) return;
    const char *keep = getenv("HOS_HALF_RATE_SHADING");
    if (keep && !strcmp(keep, "1")) {
        snprintf(driver_env_note, sizeof driver_env_note,
                 "boot: RADV_FORCE_VRS_CONFIG_FILE=%s kept (HOS_HALF_RATE_SHADING=1: Steam's Half Rate Shading changes every "
                 "pipeline's key, so the driver's caches prepared without it miss)", v);
    } else {
        snprintf(driver_env_note, sizeof driver_env_note,
                 "boot: RADV_FORCE_VRS_CONFIG_FILE=%s dropped (Steam's Half Rate Shading changes every pipeline's key; "
                 "HOS_HALF_RATE_SHADING=1 keeps it)", v);
        unsetenv("RADV_FORCE_VRS_CONFIG_FILE");
    }
    fprintf(stderr, "%s\n", driver_env_note);
}

/* (Triforce, 11-22, the performance audit's PIPE-97, after Source A's and Source B's) Room in the driver's own shader
   cache for the pipelines the game prepares. The ~41,400 predicted pipelines are built into the driver's disk cache
   alone, and NVIDIA's and Mesa's caches hold 1 GiB unless told otherwise and trim themselves to it: Source A saw a
   full preparation stop at 1,026 MB with about 45% of it dropped, to be compiled again in play. Both drivers read
   their size from the environment when they load, so the Linux main sets 10 GiB for each before Vulkan loads, in the
   game's run and the builder's preparation alike, without overwriting: a size the player set stays. The cache only
   grows by what is built. The env file cannot set these two names (env_line_allowed). Not set here:
   __GL_SHADER_DISK_CACHE_SKIP_CLEANUP (the cache would then grow with every update's preparation).
   HOS_DRIVER_CACHE_ROOM=0, in the environment or triforce_env.txt: neither is set, as before. Windows' NVIDIA driver
   takes its size from its control panel: nothing is done there. One line for the log, as driver_env_choose's */
static char driver_room_line[320];
static void driver_cache_room(void) {
    const char *off = getenv("HOS_DRIVER_CACHE_ROOM");
    if (off && !strcmp(off, "0")) {
        snprintf(driver_room_line, sizeof driver_room_line,
                 "boot: the drivers' shader cache sizes left as they are (HOS_DRIVER_CACHE_ROOM=0)");
    } else {
        setenv("__GL_SHADER_DISK_CACHE_SIZE", "10737418240", 0);   /* (NVIDIA's, in bytes: 10 GiB) */
        setenv("MESA_SHADER_CACHE_MAX_SIZE", "10G", 0);            /* (Mesa's: RADV, the Steam Deck) */
        const char *nv = getenv("__GL_SHADER_DISK_CACHE_SIZE"), *mesa = getenv("MESA_SHADER_CACHE_MAX_SIZE");
        snprintf(driver_room_line, sizeof driver_room_line,
                 "boot: room in the drivers' shader caches: __GL_SHADER_DISK_CACHE_SIZE=%.64s, MESA_SHADER_CACHE_MAX_SIZE=%.64s "
                 "(a size set before the game stays; HOS_DRIVER_CACHE_ROOM=0 sets neither)", nv ? nv : "", mesa ? mesa : "");
    }
    fprintf(stderr, "%s\n", driver_room_line);
}

/* (Triforce, 11-22, the performance audit's PIPE-98, after Source A's) NVIDIA's Linux driver keeps no shader cache at
   all when __GL_SHADER_DISK_CACHE_PATH names a folder that is not there: it neither makes it nor falls back to
   ~/.cache/nvidia, and every one of the game's prepared pipelines is compiled again at each start (Source A: a
   preparation of 830.7 s against 51.0 s from a filled cache). So before Vulkan loads the Linux main makes the folder
   the variable names, with its parents, for the user alone (0700). The value is never changed, and nothing is made
   when the variable is not set: only a folder the player or a launcher named. One line when it cannot be made (a
   file in the way, no permission), on stderr and kept for the log. HOS_DRIVER_CACHE_FOLDER=0, in the environment or
   triforce_env.txt: nothing is made, as before. The driver files its cache by the program's file name, so the Linux
   binary's name stays "triforce" (nx2/build.py EXE; tests/test_driver_cache_folder.py pins it), and
   __GL_SHADER_DISK_CACHE_APP_NAME is never set: every player's cache would start over */
static char driver_folder_line[1200];
static void driver_cache_folder(void) {
    const char *off = getenv("HOS_DRIVER_CACHE_FOLDER");
    const char *path = getenv("__GL_SHADER_DISK_CACHE_PATH");
    char dir[1024];
    struct stat st;
    if ((off && !strcmp(off, "0")) || !path || !*path) return;
    const size_t len = strlen(path);
    if (len < sizeof dir) {
        memcpy(dir, path, len + 1);
        for (size_t i = 1; i < len; i++) {   /* (each parent in turn; one that is there already is no failure) */
            if (dir[i] != '/') continue;
            dir[i] = 0;
            mkdir(dir, 0700);
            dir[i] = '/';
        }
        mkdir(dir, 0700);
    }
    if (len < sizeof dir && stat(path, &st) == 0 && S_ISDIR(st.st_mode)) return;   /* (made, or there already) */
    snprintf(driver_folder_line, sizeof driver_folder_line,
             "boot: __GL_SHADER_DISK_CACHE_PATH=%.900s is not a folder and cannot be made one: NVIDIA's driver keeps no "
             "shader cache without it", path);
    fprintf(stderr, "%s\n", driver_folder_line);
}
#endif

int hos_oot_protect_hearts;
volatile int hos_oot_live_action;   /* (test runs) the live input file's "!cheat <action>": host/nn_hid.c */
/* ((Triforce, 11-24) the game's Swap Jump Controls, for the no-clip flight's Jump (host/flight_jump.h, host/nn_hid.c): 1 on,
   0 off, -1 not read yet. Read at Link's update once a second, oot_update_player_cheats) */
volatile int hos_oot_jump_swapped = -1;

int hos_oot_hearts_enabled(void) {
    int rx_option(int id, int otherwise);
    if (hos_bench_on()) return 1;   /* ((Triforce) benchmark mode: the hearts protected, whatever the Debug tab says) */
    const int menu = rx_option(HOS_OPT_CHEAT_HEARTS, -1);
    return menu < 0 ? hos_oot_protect_hearts : menu;
}

int hos_oot_is_player(Ctx *c, uint64_t actor) {
    if (recomp_load64(c, actor) != 0x84b6c460ULL) return 0;
    // Other actors share this vtable. The actor's resource record identifies Link.
    const uint64_t resource = recomp_load64(c, actor + 16);
    return resource && recomp_load32(c, resource + 88) == 0x79616c50 &&
           recomp_load16(c, resource + 92) == 0x7265 &&
           recomp_load8(c, resource + 94) == 0;
}

/* ((Triforce) FasterQuest's Movement speed) Link's character controller and the row's percent, as oot_player_speed
   saw them at his last update (0: none, which it is at 1x) */
static uint64_t oot_speed_controller;
static int oot_speed_percent = 100;
/* ((Triforce) the Difficulty's Speed (host/oot_difficulty.c, NetPlay's lobby: host/netplay_mobs.c): the enemies' controllers sped
   up and their percent, published once a frame) */
#define ENEMY_SPEED_MOST 96
static uint64_t enemy_speed_ctl[ENEMY_SPEED_MOST];
static uint32_t enemy_speed_pct[ENEMY_SPEED_MOST], enemy_speed_n, enemy_speed_scaled;
/* the game's thread: the enemies' character controllers to speed up and each one's percent (n; 0 none) */
void hos_oot_enemy_speed_set(const uint64_t *controllers, const uint32_t *percent, size_t n) {
    uint32_t count = 0;
    __atomic_store_n(&enemy_speed_n, 0, __ATOMIC_RELEASE);   /* (none read while the list is written) */
    for (size_t i = 0; i < n && count < ENEMY_SPEED_MOST; i++)
        if (controllers[i] && percent[i] != 100 && percent[i] >= 5)
            __atomic_store_n(&enemy_speed_pct[count], percent[i], __ATOMIC_RELAXED),
            __atomic_store_n(&enemy_speed_ctl[count], controllers[i], __ATOMIC_RELAXED), count++;
    __atomic_store_n(&enemy_speed_n, count, __ATOMIC_RELEASE);
}
/* the probe's: forward speeds of enemies scaled since the start */
uint32_t hos_oot_enemy_speed_scaled(void) { return __atomic_load_n(&enemy_speed_scaled, __ATOMIC_RELAXED); }

/* A character controller's forward speed being set (nx2/oot_patches.py patch_cct_speed: s0, in metres a second, or a frame
   when per_second is 0): Link's is scaled by the Movement speed row while it is above 1x and the player steers him (a scene's walk, as the
   one into a map, keeps its pace), and the physics step moves him by it with its collisions. Only speeds up to 15 m/s (his
   run is 4.5): a ledge climb sets some 55 for a frame, and scaled it threw him past the ledge. Every other controller, and
   Link's at 1x, as the game set it: the call returns at its first line */
void hos_oot_cct_speed(Ctx *c, uint64_t controller, int per_second) {
    if (!controller) return;
    if (controller != __atomic_load_n(&oot_speed_controller, __ATOMIC_RELAXED)) {
        /* ((Triforce) the Difficulty's Speed: an enemy our game runs, its controller and percent as published this frame
           (hos_oot_enemy_speed_set): its forward speed scaled the same way, up to
           30 m/s as scaled) */
        const uint32_t n = __atomic_load_n(&enemy_speed_n, __ATOMIC_ACQUIRE);
        for (uint32_t i = 0; i < n && i < ENEMY_SPEED_MOST; i++) {
            if (__atomic_load_n(&enemy_speed_ctl[i], __ATOMIC_RELAXED) != controller) continue;
            const int pct = (int)__atomic_load_n(&enemy_speed_pct[i], __ATOMIC_RELAXED);
            float speed;
            memcpy(&speed, &c->vreg[0][0], sizeof speed);
            const float scaled = speed * (pct / 100.0f);
            if (pct != 100 && fabsf(scaled) * (per_second ? 1.0f : 60.0f) <= 30.0f) {
                memcpy(&c->vreg[0][0], &scaled, sizeof scaled);
                __atomic_fetch_add(&enemy_speed_scaled, 1, __ATOMIC_RELAXED);
            }
            return;
        }
        return;
    }
    const int percent = __atomic_load_n(&oot_speed_percent, __ATOMIC_RELAXED);
    int hos_move_stick_held(void);   /* host/nn_hid.c */
    if (percent <= 100 || percent > 400 || !hos_move_stick_held()) return;
    float speed;
    memcpy(&speed, &c->vreg[0][0], sizeof speed);
    if (!(fabsf(speed) * (per_second ? 1.0f : 60.0f) <= 15.0f)) return;   /* (and not a number) */
    speed *= percent / 100.0f;
    memcpy(&c->vreg[0][0], &speed, sizeof speed);
}

/* ---- (Triforce) What the Discord status may say (host/discord_rpc.c, host/discord_activity.c) ----
   The map the game is in (Sequence_CurrentBanc), whether an event plays, a map loads, Link is the child, and his life, its
   most (quarter hearts), his rupees, Gold Skulltula tokens and pieces of heart: read on the game's thread at Link's update
   (oot_discord_refresh, every 2 s), and only while the Discord thread asks for them (hos_oot_discord_watch: connected, its
   row on, and a template of the player's that shows one of them; the default shows none, so nothing is read) or NetPlay is
   in a lobby (hos_oot_netplay_watch: its scene, puppets and enemies go by this map, with Discord closed or its status off
   too). Kept here for the Discord thread behind a small lock; the last ones known stay through loads and menus, where Link
   is not updated. */
static int oot_discord_watching, oot_netplay_watching;
static int oot_discord_busy;   /* (the lock: a few dozen bytes copied under it) */
static char oot_discord_map[80];
static int oot_discord_flags = -1;   /* (1 an event playing, 2 a map loading, 4 the child; -1 not read yet) */
static int oot_discord_stats[5] = {-1, -1, -1, -1, -1};
static void oot_discord_lock(void) {
    while (__atomic_exchange_n(&oot_discord_busy, 1, __ATOMIC_ACQUIRE))
        ;
}
static void oot_discord_unlock(void) { __atomic_store_n(&oot_discord_busy, 0, __ATOMIC_RELEASE); }
void hos_oot_discord_watch(int on) { __atomic_store_n(&oot_discord_watching, on ? 1 : 0, __ATOMIC_RELAXED); }
void hos_oot_netplay_watch(int on) { __atomic_store_n(&oot_netplay_watching, on ? 1 : 0, __ATOMIC_RELAXED); }
/* Link's life and its most in quarter hearts, his rupees, Gold Skulltula tokens and pieces of heart, each -1 when not known;
   0 before any */
int hos_oot_stats(int *life, int *max_life, int *rupees, int *tokens, int *pieces) {
    oot_discord_lock();
    const int have = oot_discord_flags >= 0;
    *life = oot_discord_stats[0], *max_life = oot_discord_stats[1], *rupees = oot_discord_stats[2];
    *tokens = oot_discord_stats[3], *pieces = oot_discord_stats[4];
    oot_discord_unlock();
    return have;
}
/* ((Triforce, 11-27, a player's report: the status said only "Playing Triforce" with the time) The map and the state for the
   Discord status, from the copy kept for it here. discord_rpc.c read hos_oot_current_map/hos_oot_state, the control bridge's
   copy, which only HOS_CONTROL fills: the place, the age and the stats never showed for any player */
int hos_oot_discord_map(char *out, size_t cap) {
    oot_discord_lock();
    const int have = oot_discord_map[0] != 0;
    if (have) snprintf(out, cap, "%s", oot_discord_map);
    oot_discord_unlock();
    return have;
}
int hos_oot_discord_state(int *event, int *loading, int *child) {
    oot_discord_lock();
    const int f = oot_discord_flags;
    oot_discord_unlock();
    if (f < 0) return 0;
    *event = f & 1, *loading = (f >> 1) & 1, *child = (f >> 2) & 1;
    return 1;
}

#if defined(_WIN32) || defined(__linux__)   /* (the debug tools: host/posix has what they call) */
/* QueryGetPouchContentNumByActorName (f_82a3c260): f_805b63e0(pouch manager, &name, 0, 0) counts one content. */
static int oot_pouch_count(Ctx *c, const char *name) {
    const uint64_t manager = recomp_load64(c, 0x84e98e28ULL);
    A64Fn count = a64_lookup(0x805b63e0ULL);
    if (!manager || !count || strlen(name) >= 0x60) return -1;
    const Ctx saved = *c;
    const uint64_t frame = (c->x[31] - 0x80) & ~0xfULL;
    memcpy(A64_PTR(frame + 0x10), name, strlen(name) + 1);
    recomp_store64_sp(c, frame, frame + 0x10);
    c->x[31] = frame;
    c->x[0] = manager, c->x[1] = frame, c->x[2] = 0, c->x[3] = 0;
    count(c);
    const int n = (int)(int32_t)c->x[0];
    *c = saved;
    return n;
}

/* ((Triforce, 11-24) The live pouch changed through the game's own add and remove, as its event action
   OneShotAddOrRemovePouchContent (f_828d4a70) calls them. The game asks the pouch manager whether Link has an item
   (QueryIsExistInPouch: f_805b63e0 over the manager's own lists), not GameData: an item set in GameData alone showed in the
   save and on the Inventory page, and the game did not see it (the owner, 11-24: "item unlocks not detecting in game").
   f_8112d570(manager, &name, 0, count, reason, 0, 0, 0; a byte 0 on the stack) adds, reason 9 being "Script" in the
   action's table (PickUp, Use, Put, Break, Sell, Buy, Borrow, Event, Seq, Script, EnemyMuseum, EnemyMuseumRestore);
   f_833c4fa0(manager, &name, count, 0, 0, 0) removes. The name as the action passes it: a pointer to its text, the size
   of its buffer, then the buffer. 1 when the game took it: an add says so in bit 0 of what it returns (what the action
   passes on as "added"), a remove says nothing and is taken; 0 not asked or refused. The pouch writes GameData itself, a
   frame later and by the difference, so GameData's count is not set again over a change the pouch took (a Stock set to
   23 and the pouch's +3 after it made 26). HOS_POUCH_LIVE=0: GameData alone, as before (host/pouch_live.h) */
static int oot_pouch_change(Ctx *c, const char *name, int delta) {
    const uint64_t manager = recomp_load64(c, 0x84e98e28ULL);
    A64Fn add = a64_lookup(0x8112d570ULL), take = a64_lookup(0x833c4fa0ULL);
    const size_t len = strlen(name);
    if (!manager || !add || !take || !delta || len >= POUCH_NAME_ROOM) return 0;
    const Ctx saved = *c;
    const uint64_t frame = (c->x[31] - 0x100) & ~0xfULL;   /* (frame: the stack argument; frame + 0x10: the name) */
    const uint64_t text = frame + 0x10;
    recomp_store64_sp(c, frame, 0);
    recomp_store64_sp(c, text, text + 0xc);
    recomp_store32_sp(c, text + 8, POUCH_NAME_ROOM);
    memcpy(A64_PTR(text + 0xc), name, len + 1);
    c->x[31] = frame;
    c->x[0] = manager, c->x[1] = text;
    int took = 1;
    if (delta > 0) {
        c->x[2] = 0, c->x[3] = (uint64_t)(uint32_t)delta, c->x[4] = POUCH_REASON_SCRIPT, c->x[5] = 0, c->x[6] = 0, c->x[7] = 0;
        add(c);
        took = (int)(c->x[0] & 1);
    } else {
        c->x[2] = (uint64_t)(uint32_t)-delta, c->x[3] = 0, c->x[4] = 0, c->x[5] = 0;
        take(c);
    }
    *c = saved;
    return took;
}

static int oot_item_get(Ctx *c, const char *name);
static int oot_item_give(Ctx *c, const char *name, int count);

static void oot_edit_pouch(Ctx *c, int action) {
    static const char *const items[] = {
        "Item_DekuSeed", "Item_DekuNut", "Item_DekuStick", "Item_Bomb", "Item_Arrow_Normal"
    };
    const unsigned item = (unsigned)(action - 200) / 32;
    const int delta = (action - 200) % 32 - 10;
    if (item >= sizeof items / sizeof items[0] || !delta || delta < -10 || delta > 10) return;
    const int have = oot_item_get(c, items[item]);
    if (have < 0) return;
    const int want = have + delta < 0 ? 0 : have + delta > 999 ? 999 : have + delta;
    oot_item_give(c, items[item], want);
    hos_log("cheats: inventory %s: %d -> %d", items[item], have, want);
}

/* The Inventory page (gpu/vk/oot_cheat_items.h): counts go to the menu twice a second, edits come back as actions. */
#define OOT_ITEM_NAME(label, name, kind) name,
#define OOT_ITEM_KIND(label, name, kind) kind,
#define OOT_NO_SECTION(name)
static const char *const oot_item_names[] = {OOT_CHEAT_ITEMS(OOT_NO_SECTION, OOT_ITEM_NAME)};
static const unsigned char oot_item_kinds[] = {OOT_CHEAT_ITEMS(OOT_NO_SECTION, OOT_ITEM_KIND)};
#define OOT_ITEM_COUNT (sizeof oot_item_names / sizeof oot_item_names[0])

static int oot_gamedata_bool(Ctx *c, uint32_t hash, int *value);
static int oot_gamedata_string(Ctx *c, uint32_t hash, char *buf, size_t size);
static int oot_first_night_fix(Ctx *c, const char *map);   /* (below, after the tools it uses) */
static int oot_adult_map_fix(Ctx *c, const char *map);     /* (below too) */

static void oot_inventory_refresh(Ctx *c, int64_t now) {
    void rx_option_set(int id, int value);
    static int64_t next;
    if (now < next) return;
    next = now + 500000000LL;
    /* (a save is loaded once the pouch answers: before that GameData holds a new game's values, shown as unknown) */
    const int loaded = oot_pouch_count(c, oot_item_names[0]) >= 0;
    {   /* (the map Link is in, Sequence_CurrentBanc: the first night's time lock is repaired by it) */
        char map[80] = "";
        if (loaded && oot_gamedata_string(c, 0x1d6189dau, map, sizeof map) && map[0])
            oot_first_night_fix(c, map), oot_adult_map_fix(c, map);   /* ((Triforce, 11-30) and the adult's maps, #1576602300313506086) */
        /* ((Triforce) the map and Link's age, logged when either changes: the window after a crash says "while you were
           playing" from these lines (host/hos_crash_dialog.h), and a log's reader sees where a problem happened */
        static char logged[100];
        int child = 1;
        char line[100];
        if (map[0]) {
            snprintf(line, sizeof line, "%s (%s)", map,
                     oot_gamedata_bool(c, 0xcea220d3u, &child) ? (child ? "child" : "adult") : "age not known");
            if (strcmp(line, logged)) hos_log("map: %s", line), snprintf(logged, sizeof logged, "%s", line);
        }
        /* ((Triforce) and the renderer's Simulated turf page, whose values are each area's: the map when it changes, "" none,
           gpu/vk/vk_api.h HOS_OPT_SIM_TURF_AREA) */
        static char said[80];
        if (strcmp(map, said)) {
            for (const char *p = map; *p; p++) rx_option_set(HOS_OPT_SIM_TURF_AREA_TEXT, (unsigned char)*p);
            rx_option_set(HOS_OPT_SIM_TURF_AREA, map[0] != 0);
            snprintf(said, sizeof said, "%s", map);
        }
    }
    for (unsigned i = 0; i < OOT_ITEM_COUNT; i++)
        rx_option_set(OOT_CHEAT_ITEM_BASE + (int)i, loaded ? oot_item_get(c, oot_item_names[i]) : -1);
    {   /* Link's age for the Debug tab's Switch age row: 0 child, 1 adult, -1 no save loaded (Sequence_IsChildhood) */
        int child = 1;
        rx_option_set(OOT_CHEAT_AGE_ID, loaded && oot_gamedata_bool(c, 0xcea220d3u, &child) ? (child ? 0 : 1) : -1);
    }
}

static void oot_inventory_edit(Ctx *c, int action) {
    const unsigned item = (unsigned)(action - OOT_CHEAT_ITEM_ACTION) / 256, op = (unsigned)(action - OOT_CHEAT_ITEM_ACTION) % 256;
    if (item >= OOT_ITEM_COUNT) return;
    const char *name = oot_item_names[item];
    const int have = oot_item_get(c, name);
    if (have < 0) {
        hos_log("cheats: inventory %s: the game's save data has no such item", name);
        return;
    }
    int want = have;
    if (op == 200) want = have > 0 ? 0 : 1;   /* unlock / relock */
    else if (op < 128) want = have + (int)op - 64;
    want = want < 0 ? 0 : want > 999 ? 999 : want;
    if (want == have) return;
    oot_item_give(c, name, want);
    hos_log("cheats: inventory %s: %d -> %d", name, have, want);
}

static void oot_set_time(Ctx *c, unsigned hour) {
    // ExecuteWmSetTime passes seconds since midnight to the world manager.
    const uint64_t singleton = recomp_load64(c, 0x84c9e898ULL);
    const uint64_t world = singleton ? recomp_load64(c, singleton) : 0;
    A64Fn set_time = a64_lookup(0x834722d0ULL);
    if (!set_time || !world || !recomp_load64(c, world + 0x510)) {
        hos_log("cheats: world clock unavailable");
        return;
    }
    const Ctx saved = *c;
    c->x[0] = world;
    c->x[1] = hour * 3600;
    set_time(c);
    *c = saved;
    hos_log("cheats: requested %02u:00", hour);
}

/* Cross-map teleport (build e0f3ccfa). Map changes in this game only run through an event: an entrance actor
   requests the Dm_SY_BancChangeGo event with NextBanc / NextStartPos / BootEventName arguments, the event calls
   GameSystemActor's ReserveBancChange, and the sequence's ChangeBancOnEvent loads the map when the event ends.
   This builds the same event request (see work/oot-teleport-research.md). The menu labels in gpu/vk/vk_menu.cpp
   (teleport_names) follow this table's order. */
typedef struct {
    const char *child_banc, *child_start, *child_boot;
    const char *adult_banc, *adult_start, *adult_boot;
} OotDestination;
static const OotDestination oot_destinations[] = {   /* (generated: work/oot-teleport-tools/write_destinations.py) */
    {"KokiriForest_Child", "LostWoodBridge_FrontOfHyruleField", "Dm_SY_BancChangeArrive",
     "KokiriForest_Adult", "LostWoodBridge_FrontOfHyruleField", "Dm_SY_BancChangeArrive"},   /* Kokiri Forest */
    {"HyruleField_Child", "HyruleField_FrontOfLostWoodBridge", "Dm_SY_BancChangeArrive",
     "HyruleField_Adult", "HyruleField_FrontOfLostWoodBridge", "Dm_SY_BancChangeArrive"},   /* Hyrule Field */
    {"KakarikoVillage_Child", "KakarikoVillage_Entrance", "Dm_SY_BancChangeArrive_KakarikoVillage_01",
     "KakarikoVillage_Adult", "KakarikoVillage_Entrance", "Dm_SY_BancChangeArrive_KakarikoVillage_01"},   /* Kakariko Village */
    {"Market_Child", "Market_Entrance", "Dm_SY_BancChangeArrive_Market_02",
     "Market_Adult", "Market_Entrance", "Dm_SY_BancChangeArrive_Market_02"},   /* Market */
    {"HyruleCastle", "HyruleCastle_Entrance", "Dm_SY_BancChangeArrive_HyruleCastle_01",
     "GanonCastle", "GanonCastleEntrance", "Dm_SY_BancChangeArrive_GanonCastle_01"},   /* Hyrule Castle */
    {"LostWood_Child", "LostWood_FrontOfSacredForestMeadow", "Dm_SY_BancChangeArrive_LostWood",
     "LostWood_Adult", "LostWood_FrontOfSacredForestMeadow", "Dm_SY_BancChangeArrive_LostWood"},   /* Lost Woods */
    {"SacredForestMeadow_Child", "OutsideOfForestTemple", "Dm_SY_BancChangeArrive_SacredForestMeadow_01",
     "SacredForestMeadow_Adult", "OutsideOfForestTemple", "Dm_SY_BancChangeArrive_SacredForestMeadow_01"},   /* Sacred Forest Meadow */
    {"HyruleField_Child", "LakeHylia_FromGerudoValley", "Dm_SY_BancChangeArrive_LakeHylia_02",
     "HyruleField_Adult", "LakeHylia_FromGerudoValley", "Dm_SY_BancChangeArrive_LakeHylia_02"},   /* Lake Hylia */
    {"Graveyard_Child", "GraveYard_KakarikoSide", "Dm_SY_BancChangeArrive_Graveyard_01",
     "Graveyard_Adult", "GraveYard_KakarikoSide", "Dm_SY_BancChangeArrive_Graveyard_01"},   /* Graveyard */
    {"DeathMountainTrail_Child", "MountainTrail_KakarikoSide", "Dm_SY_BancChangeArrive_DeathMountainTrail_01",
     "DeathMountainTrail_Adult", "MountainTrail_KakarikoSide", "Dm_SY_BancChangeArrive_DeathMountainTrail_01"},   /* Death Mountain Trail */
    {"DeathMountainCrater_Child", "Crater_GoronCitySide", "DeathMountainCrater_Arrive",
     "DeathMountainCrater_Adult", "Crater_GoronCitySide", "DeathMountainCrater_Arrive"},   /* Death Mountain Crater */
    {"GoronCity_Child", "GoronCity_MountainTrailSide", "Dm_SY_BancChangeArrive_GoronCity_01",
     "GoronCity_Adult", "GoronCity_MountainTrailSide", "Dm_SY_BancChangeArrive_GoronCity_01"},   /* Goron City */
    {"ZoraRiver_Child", "ZoraRiver_Entrance", "Dm_SY_BancChangeArrive",
     "ZoraRiver_Adult", "ZoraRiver_Entrance", "Dm_SY_BancChangeArrive"},   /* Zora's River */
    {"ZoraDomain_Child", "ZoraDomain_FromZoraRiver", "Dm_SY_BancChangeArrive",
     "ZoraDomain_Adult", "ZoraDomain_FromZoraRiver", "Dm_SY_BancChangeArrive"},   /* Zora's Domain */
    {"ZoraFountain_Child", "ZoraFountain_FromZoraDomain", "Dm_SY_BancChangeArrive",
     "ZoraFountain_Adult", "ZoraFountain_FromZoraDomain", "Dm_SY_BancChangeArrive"},   /* Zora's Fountain */
    {"GerudoValley_Child", "GerudoValley_Entrance", "FromHyruleField_ArriveGerudoValley",
     "GerudoValley_Adult", "GerudoValley_Entrance", "FromHyruleField_ArriveGerudoValley"},   /* Gerudo Valley */
    {NULL, NULL, NULL,
     "GerudoFortress_Adult", "GerudoFortress_FromHountedWasteland", "Dm_SY_BancChangeArrive_GerudoFortress_02"},   /* Gerudo Fortress */
    {"HountedWasteland_Child", "HountedWasteland_FromGerudoFortress", "FromGerudoFortress_ArriveWateland",
     "HountedWasteland_Adult", "HountedWasteland_FromGerudoFortress", "FromGerudoFortress_ArriveWateland"},   /* Haunted Wasteland */
    {"DesertColossus_Child", "DesertColossus_FromHountedWasteland", "Dm_SY_BancChangeArrive_DesertColossus_01",
     "DesertColossus_Adult", "DesertColossus_FromHountedWasteland", "Dm_SY_BancChangeArrive_DesertColossus_01"},   /* Desert Colossus */
    {"InsideTheDekuTree", "Entrance", "Dm_SY_BancChangeArrive_InsideTheDekuTree_01",
     "InsideTheDekuTree", "Entrance", "Dm_SY_BancChangeArrive_InsideTheDekuTree_01"},   /* Inside the Deku Tree */
    {"DodongoCavern", "DodongoCavern_MountainTrailSide", "Dm_SY_BancChangeArrive",
     "DodongoCavern", "DodongoCavern_MountainTrailSide", "Dm_SY_BancChangeArrive"},   /* Dodongo's Cavern */
    {"InsideJabuJabuBelly", "InsideJabuJabuBelly_FromZoraFountain", "Dm_SY_BancChangeArrive",
     "InsideJabuJabuBelly", "InsideJabuJabuBelly_FromZoraFountain", "Dm_SY_BancChangeArrive"},   /* Jabu-Jabu's Belly */
    {"ForestTemple", "ForestTemple", "Dm_SY_BancChangeArrive",
     "ForestTemple", "ForestTemple", "Dm_SY_BancChangeArrive"},   /* Forest Temple */
    {"FireTemple", "FireTemple", "Dm_SY_BancChangeArrive",
     "FireTemple", "FireTemple", "Dm_SY_BancChangeArrive"},   /* Fire Temple */
    {"WaterTemple", "WaterTemple_FromLakeHylia", "SageOfWater_Arrival_WaterTemple",
     "WaterTemple", "WaterTemple_FromLakeHylia", "SageOfWater_Arrival_WaterTemple"},   /* Water Temple */
    {"ShadowTemple", "Entrance", "ShadowTemple_Arrive",
     "ShadowTemple", "Entrance", "ShadowTemple_Arrive"},   /* Shadow Temple */
    {"SpiritTemple", "SpiritTemple_FromRightHand", "Dm_SY_BancChangeArrive",
     "SpiritTemple", "SpiritTemple_FromRightHand", "Dm_SY_BancChangeArrive"},   /* Spirit Temple */
    {"BottomOfTheWell", "Well_KakarikoSide", "Dm_SY_BancChangeArrive",
     "BottomOfTheWell", "Well_KakarikoSide", "Dm_SY_BancChangeArrive"},   /* Bottom of the Well */
    {"IceCavern", "IceCavern_FromZoraFountain", "SageOfWater_Arrival_IceCavern",
     "IceCavern", "IceCavern_FromZoraFountain", "SageOfWater_Arrival_IceCavern"},   /* Ice Cavern */
    {"GerudoTrainingGround", "GerudoTrainingGround_FromGerudoFortress", "FromGerudoFortress_ArriveTrainingGround",
     "GerudoTrainingGround", "GerudoTrainingGround_FromGerudoFortress", "FromGerudoFortress_ArriveTrainingGround"},   /* Gerudo Training Ground */
    {"InsideGanonCastle", "Entrance", "Dm_SY_BancChangeArrive_InsideGanonCastle_01",
     "InsideGanonCastle", "Entrance", "Dm_SY_BancChangeArrive_InsideGanonCastle_01"},   /* Ganon's Castle */
};
#define OOT_AGE_ACTION 999   /* (the Cheats page's Age row) */
#define OOT_TELEPORT_ACTION 1000   /* (pouch edits use 200 to 348) */
#define OOT_GAMEDATA_SLOT 0x84c9e180ULL   /* GameDataMgr, as ReserveBancChange's readers load it */
#define OOT_EVENTMGR_SLOT 0x84c9e090ULL   /* EventMgr, as SeqOneShotRequestEvent loads it */
#define OOT_EVENT_ARG_SIZE 0x1b20ULL      /* EventRequestArg: SeqOneShotRequestEvent reserves this much stack */

static uint64_t oot_singleton(Ctx *c, uint64_t slot) {
    const uint64_t holder = recomp_load64(c, slot);
    return holder ? recomp_load64(c, holder) : 0;
}

/* GameDataMgr getters by MurMur3 name hash: f_8022d9c0 (bool) and f_80cd0ea0 (String64). 1 when found. */
static int oot_gamedata_bool(Ctx *c, uint32_t hash, int *value) {
    const uint64_t mgr = oot_singleton(c, OOT_GAMEDATA_SLOT);
    A64Fn get = a64_lookup(0x8022d9c0ULL);
    if (!mgr || !get) return 0;
    const Ctx saved = *c;
    const uint64_t out = (c->x[31] - 0x40) & ~0xfULL;
    recomp_store64_sp(c, out, 0);
    c->x[31] = out;
    c->x[0] = mgr, c->x[1] = out, c->x[2] = hash;
    get(c);
    const int found = (int)(c->x[0] & 1);
    *value = recomp_load8(c, out) & 1;
    *c = saved;
    return found;
}

static int oot_gamedata_string(Ctx *c, uint32_t hash, char *buf, size_t size) {
    const uint64_t mgr = oot_singleton(c, OOT_GAMEDATA_SLOT);
    A64Fn get = a64_lookup(0x80cd0ea0ULL);
    buf[0] = 0;
    if (!mgr || !get) return 0;
    const Ctx saved = *c;
    const uint64_t out = (c->x[31] - 0x40) & ~0xfULL;
    recomp_store64_sp(c, out, 0);
    c->x[31] = out;
    c->x[0] = mgr, c->x[1] = out, c->x[2] = hash;
    get(c);
    const int found = (int)(c->x[0] & 1);
    const uint64_t text = recomp_load64(c, out);
    *c = saved;
    if (!found || !text) return 0;
    for (size_t i = 0; i + 1 < size; i++) {
        buf[i] = (char)recomp_load8(c, text + i);
        buf[i + 1] = 0;
        if (!buf[i]) break;
    }
    return 1;
}

/* One argument of an EventRequestArg: the array of 200-byte entries at arg+8, capacity arg+0, count arg+16.
   Entry: +0 type (1 string pointer, 4 bool), +8 name buffer, +16 its capacity, +152 the value. As
   QueryBancChangeEventRequestArg (f_829df380) fills them. A string value is a pointer the request does not copy. */
static int oot_event_arg(Ctx *c, uint64_t arg, const char *name, uint32_t type, uint64_t value) {
    const uint32_t capacity = recomp_load32(c, arg), count = recomp_load32(c, arg + 16);
    if (count >= capacity) return 0;
    const uint64_t entry = recomp_load64(c, arg + 8) + (uint64_t)count * 200;
    const uint64_t name_buf = recomp_load64(c, entry + 8);
    const uint32_t name_cap = recomp_load32(c, entry + 16);
    const size_t length = strlen(name);
    void *to = name_buf && length + 1 <= name_cap ? hos_guest_range(name_buf, length + 1) : NULL;   /* ((Triforce) guest memory only) */
    if (!to) return 0;
    memcpy(to, name, length + 1);
    if (type == 4) recomp_store8(c, entry + 152, value & 1);
    else recomp_store64(c, entry + 152, value);
    recomp_store32(c, entry, type);
    recomp_store32(c, arg + 16, count + 1);
    return 1;
}

static struct {
    int64_t requested_at, check_at;
    unsigned destination;
    /* ((Triforce) 11-24, oot_teleport_followup) the follow-up sent this request again: not a third time; and the map of
       the last request sent from the menu, which the follow-up checks ("" none, and for the crawl's, which asks again
       itself) */
    int resent;
    char pending[80];
    const char *why, *banc;   /* ((Triforce) the last call's: why it was not sent, the map it was sent to (the control bridge's reply) */
    /* ((Triforce) Switch age's change, when the game answered its map change 0: Sequence_IsChildhood's new value (1 child,
       0 adult; -1 none), queued once the change is seen under way, until age_until (oot_teleport_followup) */
    int age_want;
    int64_t age_until;
} teleport = {.age_want = -1};
static uint64_t teleport_result;   /* ((Triforce) the last request's own result, oot_teleport: benchmark mode's retry */
static int teleport_child = -1;    /* ((Triforce) the age oot_teleport picks the map for (Switch age's, ahead of the game's), -1 the game's */

/* (Triforce, lab) The pipeline crawl's commands, from the live input file (host/nn_hid.c). "!banc <map> <entry> <event>
   [child|adult]" asks for a map change to any map by its names, as the game's own entrance actors do (the names are in the
   maps' files: Banc/GameBancParam, the StartPos actors, the entrance actors' NextEventName); "!pos <x> <y> <z>" puts Link
   there with his controller's ChangePosition, and holds him there after "!hold 1" (no falling between two places);
   "!where" says the map, whether it loads, whether an event plays and where Link is. D:\src\lab\hookshot\crawl drives
   them to draw every map's actors once, for the pipeline list; nothing sends them in play. */
static struct {
    SRWLOCK lock;
    char banc[96], start[96], boot[128], go[96];   /* (go: the leaving event, "" the usual Dm_SY_BancChangeGo) */
    int banc_pending, age;   /* (age: -1 as it is, 0 adult, 1 child) */
    float pos[3];
    int pos_pending, hold, where;
    int64_t retry_at;
    char give[96];   /* ("!give <pouch content name> <delta>": the Inventory page's edit by name, for the lab) */
    int give_delta, give_pending;
    char assign[96];   /* ("!assign <item>": the item ZR uses, as the radial menus put one there; for the lab) */
    int assign_pending;
} crawl = {SRWLOCK_INIT};
static const char *crawl_banc, *crawl_start, *crawl_boot, *crawl_go;   /* (set while oot_teleport serves a "!banc") */
void hos_oot_live_crawl(const char *line) {
    AcquireSRWLockExclusive(&crawl.lock);
    char age[16] = "";
    float x, y, z;
    int on;
    if (!strncmp(line, "!banc ", 6)) {
        crawl.go[0] = 0;   /* ("!banc <map> <entry> <event> [child|adult|keep [<leaving event>]]") */
        if (sscanf(line + 6, "%95s %95s %127s %15s %95s", crawl.banc, crawl.start, crawl.boot, age, crawl.go) >= 3) {
            crawl.age = !strcmp(age, "child") ? 1 : !strcmp(age, "adult") ? 0 : -1;
            crawl.banc_pending = 1, crawl.retry_at = 0;
        }
    } else if (!strncmp(line, "!pos ", 5)) {
        if (sscanf(line + 5, "%f %f %f", &x, &y, &z) == 3) crawl.pos[0] = x, crawl.pos[1] = y, crawl.pos[2] = z, crawl.pos_pending = 1;
    } else if (!strncmp(line, "!hold ", 6)) {
        if (sscanf(line + 6, "%d", &on) == 1) crawl.hold = on != 0;
    } else if (!strncmp(line, "!where", 6)) {
        crawl.where = 1;
    } else if (!strncmp(line, "!give ", 6)) {
        if (sscanf(line + 6, "%95s %d", crawl.give, &crawl.give_delta) == 2) crawl.give_pending = 1;
    } else if (!strncmp(line, "!items", 6)) {
        crawl.give_pending = 2;
    } else if (!strncmp(line, "!assign ", 8)) {
        if (sscanf(line + 8, "%95s", crawl.assign) == 1) crawl.assign_pending = 1;
    }
    ReleaseSRWLockExclusive(&crawl.lock);
}

static void oot_teleport_minimap(Ctx *c);   /* (below, after the game's own setters) */

static int oot_teleport(Ctx *c, uint64_t actor, unsigned index) {
    teleport.why = "no such destination", teleport.banc = NULL;   /* ((Triforce) the control bridge's reply: why not, or where) */
    if (!crawl_banc && index >= sizeof oot_destinations / sizeof oot_destinations[0]) return 0;
    const int64_t now = hos_now_ns();
    if (teleport.requested_at && now - teleport.requested_at < 8000000000LL) {
        hos_log("cheats: teleport ignored, a request is still in progress");
        teleport.why = "another teleport is still in progress (one every 8 s)";
        return 0;
    }
    const uint64_t events = oot_singleton(c, OOT_EVENTMGR_SLOT);
    A64Fn make_arg = a64_lookup(0x80d99f10ULL), request = a64_lookup(0x80d9a820ULL);
    A64Fn set_link = a64_lookup(0x802dc440ULL), release_link = a64_lookup(0x8022b6f0ULL);
    if (!events || !make_arg || !request || !set_link || !release_link) {
        hos_log("cheats: teleport unavailable (event manager %#llx)", (unsigned long long)events);
        teleport.why = "the game's event manager is not there yet";
        return 0;
    }
    if (recomp_load64(c, events + 104)) {   /* (the Main sequence's "Event" test: an event is playing) */
        hos_log("cheats: teleport waits until the current event ends");
        teleport.why = "an event is playing (a cutscene, a map change's)";
        return 0;
    }
    int loading = 0, child = 1;
    if (oot_gamedata_bool(c, 0xef2b60c2u, &loading) && loading) {   /* Sequence_IsLoadingBanc */
        hos_log("cheats: teleport ignored while a map loads");
        teleport.why = "a map is loading";
        return 0;
    }
    if (teleport_child >= 0) child = teleport_child;   /* (Switch age: the other age's map, Link's age set after the request) */
    else if (!oot_gamedata_bool(c, 0xcea220d3u, &child)) hos_log("cheats: Sequence_IsChildhood not found, using child maps");
    const OotDestination *d = &oot_destinations[crawl_banc ? 0 : index];
    const char *banc = child ? d->child_banc : d->adult_banc;
    const char *start = child ? d->child_start : d->adult_start;
    const char *boot = child ? d->child_boot : d->adult_boot;
    if (crawl_banc) banc = crawl_banc, start = crawl_start, boot = crawl_boot;   /* (the crawl's "!banc": any map) */
    if (!banc) {
        hos_log("cheats: teleport %u has no %s map", index, child ? "child" : "adult");
        teleport.why = child ? "this destination has no map for the child" : "this destination has no map for the adult";
        return 0;
    }

    /* The event reads its string arguments after this request returns, so they live in memory that stays. */
    static uint64_t strings;
    if (!strings) strings = hos_sys_alloc(512, 16);
    if (!strings) return teleport.why = "out of memory", 0;
    memset(A64_PTR(strings), 0, 512);
    memcpy(A64_PTR(strings), banc, strlen(banc) + 1);
    memcpy(A64_PTR(strings + 128), start, strlen(start) + 1);
    memcpy(A64_PTR(strings + 256), boot, strlen(boot) + 1);

    const char *event_env = getenv("HOS_OOT_TELEPORT_EVENT");
    const char *event = event_env && *event_env ? event_env : "Dm_SY_BancChangeGo";
    if (crawl_banc && crawl_go && *crawl_go) event = crawl_go;   /* (the crawl: the leaving event some maps' own exits use) */
    const char *starter_env = getenv("HOS_OOT_TELEPORT_STARTER");
    const int with_starter = !(starter_env && !strcmp(starter_env, "0"));

    const Ctx saved = *c;
    const uint64_t arg = (c->x[31] - OOT_EVENT_ARG_SIZE - 0x100) & ~0xfULL;
    c->x[31] = arg;
    c->x[0] = arg;
    make_arg(c);
    int ok = 1;
    {   /* the event's name: arg+6800 points at its buffer, arg+6808 the capacity */
        const uint64_t buf = recomp_load64(c, arg + 6800);
        const uint32_t cap = recomp_load32(c, arg + 6808);
        void *to = buf && strlen(event) + 1 <= cap ? hos_guest_range(buf, strlen(event) + 1) : NULL;   /* ((Triforce) guest memory only) */
        if (!to) ok = 0;
        else memcpy(to, event, strlen(event) + 1);
    }
    ok = ok && oot_event_arg(c, arg, "NextBanc", 1, strings);
    ok = ok && oot_event_arg(c, arg, "NextStartPos", 1, strings + 128);
    ok = ok && oot_event_arg(c, arg, "BootEventName", 1, strings + 256);
    ok = ok && oot_event_arg(c, arg, "IsCheckAir", 4, 0);
    if (ok && with_starter) {   /* the starter actor (arg+0x1950), as OneShotEventMemberRequestEventByEventName sets it */
        c->x[31] = arg;
        c->x[0] = arg + 0x1950, c->x[1] = actor, c->x[2] = 0;
        set_link(c);
    }
    uint64_t result = 0;
    if (ok) {
        c->x[31] = arg;
        c->x[0] = events, c->x[1] = arg;
        request(c);
        result = c->x[0];
    }
    /* SeqOneShotRequestEvent's cleanup of the arg's two actor links */
    for (unsigned i = 0; i < 2; i++) {
        const uint64_t link = arg + (i ? 0x1950 : 0x1968);
        recomp_store64(c, link, 0x84994b20ULL);
        c->x[31] = arg;
        c->x[0] = link;
        release_link(c);
    }
    *c = saved;
    if (ok && result) oot_teleport_minimap(c);   /* (only once the event manager takes the request: 0, it did not, and Link stays) */
    teleport_result = ok ? result : 0;   /* ((Triforce) benchmark mode: 0 = the event manager did not take it) */
    const int refused = crawl_banc && (!ok || !result);   /* (the crawl: asked again soon, not after the 8 s of a request under way) */
    teleport.requested_at = refused ? 0 : now;
    teleport.check_at = refused ? 0 : now + 1500000000LL;
    teleport.destination = index;
    teleport.resent = 0;   /* ((Triforce) 11-24: a new request: the follow-up may send it once more) */
    snprintf(teleport.pending, sizeof teleport.pending, "%s", ok && !crawl_banc ? banc : "");
    hos_log("cheats: teleport %s to %s at %s (boot %s, event %s, starter %d): request %s, result %#llx",
            child ? "child" : "adult", banc, start, boot, event, with_starter, ok ? "sent" : "not built",
            (unsigned long long)result);
    if (ok) teleport.banc = banc;   /* ((Triforce) the control bridge's reply) */
    else teleport.why = "the game's event request could not be built";
    if (crawl_banc) return ok && result != 0;   /* (the crawl asks again until the event manager takes the request) */
    return ok;   /* (sent; the request's own result is only logged) */
}

/* Writes a GameData bool directly: GameDataMgr+32 is the (hash, index) table (+44 its size), the bools are 24-byte
   entries at GameDataMgr+24 (+16 their count) with the value at +22, as f_8022d9c0 reads them. 1 when found. */
static int oot_gamedata_set_bool(Ctx *c, uint32_t hash, int value) {
    const uint64_t mgr = oot_singleton(c, OOT_GAMEDATA_SLOT);
    if (!mgr) return 0;
    const uint64_t table = recomp_load64(c, mgr + 32);
    const uint32_t size = recomp_load32(c, mgr + 44);
    if (!table || !size) return 0;
    for (uint32_t probe = 0, slot = hash % size; probe < size; probe++, slot = (slot + 1) % size) {
        const uint32_t key = recomp_load32(c, table + slot * 8ULL);
        if (!key) return 0;
        if (key != hash) continue;
        const uint32_t index = recomp_load32(c, table + slot * 8ULL + 4), count = recomp_load32(c, mgr + 16);
        if (index >= count) return 0;
        recomp_store8(c, recomp_load64(c, mgr + 24) + index * 24ULL + 22, value ? 1 : 0);
        return 1;
    }
    return 0;
}

/* ---- (Triforce, 11-13) The inventory in GameData ----
   The items are GameData: struct "Pouch" (0x3da094e3) has a struct for each item, whose member "Stock" (0x22344481) is an
   Int, the item's count; struct 0xade0ef78 has a Bool for each item, "got it once". The names' hashes are MurmurHash3
   (seed 0), as the game's getters take them. Layout and setters as tangerineturtle1/NX2navi's co-op reads and writes
   them (runtime/coop_game.c, MIT): the Int container at GameDataMgr+0xc8 (count +8, entries +0x10, the (hash, index)
   table +0x18, its size +0x24; 40-byte entries, the current value at +0x1c), the structs' table at +0xc10 (count,
   +8 entries of 32 bytes, +0x10 table, +0x1c size; an entry's members: +8 a table of (member hash, value hash) pairs,
   +0x14 its size). Writes go through the game's own SetInt (0x80183b70) and SetBool (0x806a2b20; NX2navi names them from main, which is at 0x80020000 here): x0 the manager, x1 the
   value, x2 the hash. They queue the change, and the game's per-frame drain writes the current and the saved value and
   does its own bookkeeping, as for a change the game made. The event the Inventory page called before
   (OneShotAddOrRemovePouchContent) answered "done" and added nothing, outside an event of the game's own. */
static uint32_t oot_murmur3(const char *text) {
    const size_t n = strlen(text);
    uint32_t h = 0;
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        uint32_t k;
        memcpy(&k, text + i, 4);
        k *= 0xcc9e2d51u, k = k << 15 | k >> 17, k *= 0x1b873593u;
        h ^= k, h = h << 13 | h >> 19, h = h * 5 + 0xe6546b64u;
    }
    uint32_t k = 0;
    switch (n & 3) {
    case 3: k ^= (uint32_t)(uint8_t)text[i + 2] << 16;   /* fall through */
    case 2: k ^= (uint32_t)(uint8_t)text[i + 1] << 8;    /* fall through */
    case 1: k ^= (uint8_t)text[i], k *= 0xcc9e2d51u, k = k << 15 | k >> 17, k *= 0x1b873593u, h ^= k;
    }
    h ^= (uint32_t)n;
    h ^= h >> 16, h *= 0x85ebca6bu, h ^= h >> 13, h *= 0xc2b2ae35u, h ^= h >> 16;
    return h;
}

/* the index a (hash, index) table of size cells gives for hash, -1 none (open addressing from hash % size) */
static int64_t oot_gd_lookup(Ctx *c, uint64_t table, uint32_t size, uint32_t hash) {
    if (!table || !size || size > (1u << 22) || !hash) return -1;
    for (uint32_t probe = 0, slot = hash % size; probe < size; probe++, slot = slot + 1 == size ? 0 : slot + 1) {
        const uint32_t key = recomp_load32(c, table + slot * 8ULL);
        if (!key) return -1;
        if (key == hash) return recomp_load32(c, table + slot * 8ULL + 4);
    }
    return -1;
}

/* a struct's entry by its hash, 0 none */
static uint64_t oot_gd_struct(Ctx *c, uint64_t mgr, uint32_t hash) {
    const int64_t i = oot_gd_lookup(c, recomp_load64(c, mgr + 0xc20), recomp_load32(c, mgr + 0xc2c), hash);
    const uint64_t entries = recomp_load64(c, mgr + 0xc18);
    return i < 0 || !entries || (uint64_t)i >= recomp_load32(c, mgr + 0xc10) ? 0 : entries + (uint64_t)i * 0x20;
}

/* the value hash of a struct's member, 0 none (the members' table is searched whole: a few dozen pairs) */
static uint32_t oot_gd_member(Ctx *c, uint64_t entry, uint32_t member) {
    const uint64_t table = entry ? recomp_load64(c, entry + 8) : 0;
    const uint32_t size = entry ? recomp_load32(c, entry + 0x14) : 0;
    if (!table || !size || size > 65536) return 0;
    for (uint32_t i = 0; i < size; i++)
        if (recomp_load32(c, table + 8ULL * i) == member) return recomp_load32(c, table + 8ULL * i + 4);
    return 0;
}

/* an Int's entry by its hash, 0 none */
static uint64_t oot_gd_int(Ctx *c, uint64_t mgr, uint32_t hash) {
    const int64_t i = oot_gd_lookup(c, recomp_load64(c, mgr + 0xc8 + 0x18), recomp_load32(c, mgr + 0xc8 + 0x24), hash);
    const uint64_t entries = recomp_load64(c, mgr + 0xc8 + 0x10);
    return i < 0 || !entries || (uint64_t)i >= recomp_load32(c, mgr + 0xc8 + 8) ? 0 : entries + (uint64_t)i * 0x28;
}

/* the hash of an item's count (its Pouch struct's Stock), 0 when the Pouch has no such item */
static uint32_t oot_item_stock_hash(Ctx *c, uint64_t mgr, const char *name) {
    const uint32_t item = oot_gd_member(c, oot_gd_struct(c, mgr, 0x3da094e3u), oot_murmur3(name));
    return item ? oot_gd_member(c, oot_gd_struct(c, mgr, item), 0x22344481u) : 0;
}

/* the game's own SetInt / SetBool: 1 when called */
static int oot_gd_set(Ctx *c, uint64_t mgr, uint32_t hash, uint32_t value, int is_bool) {
    A64Fn set = a64_lookup(is_bool ? 0x806a2b20ULL : 0x80183b70ULL);
    if (!set || !mgr || !hash) return 0;
    const Ctx saved = *c;
    c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
    c->x[0] = mgr, c->x[1] = value, c->x[2] = hash;
    set(c);
    *c = saved;
    return 1;
}

/* The first adult night's time lock. f_8347c020, which the clock's update f_803edf70 asks twice a frame, holds the clock
   (zeroes its step and puts it back at the hour, before a time request is taken: the Sun's Song's 06:00 lasts one frame) while
   quest Meet_DekuTree (0x4dbca27f) is past its step Ready, the game's first quest, so from the opening on, and either the Bool
   HyruleField_ArriveEntrance (0x804aec99) is 0, at 06:00 (the child's morning until Goto_HyruleCastle sets it), or
   HrlField_HasEnteredFirstTime_Adult (0x8592aa82) is 1, at 20:00 (f_8347c450's hours at 0x83ca34e8). ((Triforce, 11-30)
   0x8592aa82 is HrlField_HasEnteredFirstTime_Adult by its MurmurHash3; this said HrlField_isFirstNightTime_Adult, which is
   0xf1024b60 and no hold reads.) Two event flows in the whole romfs name it: the first time Link becomes an adult Sheik's
   cutscene sets it (Dm_TimeTemple_0055, its Event252), and the adult Market's gate into Hyrule Field, whose arrival is
   Dm_SY_BancChangeArrive's entry Dm_SY_BancChangeArrive_HyruleField_02 (Banc/Market/Market_Adult_Static), clears it as its
   first event (Event257, Event434). So the night is the adult Temple of Time's and Market's until Link first walks out of
   the gate, and that is left to the game. What the game never clears is repaired here, once no event plays, through the
   game's own Bool setter (oot_gd_set: the live value and the save's copy; the live byte alone, as this wrote it before,
   came back as 1 at the next load, and the gate's clear saw 0 and skipped):
   - a child holding it (became an adult and went back before the gate: no child's way out clears it, #1064), anywhere;
   - an adult holding it in Hyrule Field's map (HyruleField_Adult, with Lon Lon Ranch and Lake Hylia): out without the
     gate's arrival, or a save the earlier live-only clear left with 1 saved, which is held at 20:00 for good there.
   An adult in any other map (the Market and Temple of Time: the first night itself) keeps it. HOS_OOT_FIRST_NIGHT_FIX=0
   turns the repair off for a run. Returns 1 when it cleared the flag. Asked by oot_inventory_refresh, twice a second while
   a save is loaded. */
static int oot_first_night_fix(Ctx *c, const char *map) {
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("HOS_OOT_FIRST_NIGHT_FIX");
        on = !(e && *e && atoi(e) == 0);
    }
    if (!on || !map[0]) return 0;
    const uint64_t events = oot_singleton(c, OOT_EVENTMGR_SLOT);
    if (events && recomp_load64(c, events + 104)) return 0;   /* (the Main sequence's "Event" test: an event is playing) */
    int set = 0, child = 0;
    if (!oot_gamedata_bool(c, 0x8592aa82u, &set) || !set) return 0;
    if (!oot_gamedata_bool(c, 0xcea220d3u, &child)) return 0;   /* (Sequence_IsChildhood) */
    const int field = !strncmp(map, "HyruleField", 11);
    if (!child && !field) return 0;   /* (the adult Market and Temple of Time: the game's first night, its gate clears it) */
    if (!oot_gd_set(c, oot_singleton(c, OOT_GAMEDATA_SLOT), 0x8592aa82u, 0, 1)) return 0;
    hos_log("oot: cleared the first adult night's time lock (HrlField_HasEnteredFirstTime_Adult) for %s in %s, where "
            "the game's own clear at the Market's gate cannot come", child ? "a child" : "an adult", map);
    return 1;
}

/* ((Triforce, 11-30) #1576602300313506086) The adult's maps. Both of them ask the same thing of an adult: the pause menu's
   Map page (f_80b47d70, from UIMapMenuScreen f_834012c0; "Unavailable right now.", MapMessage_01, when it answers no) and
   the HUD's minimap (f_805a2cf0) say yes for the child (the player's PlayerGameParam IsChild, kept at +0x5c0 of the player's
   info) and, for the adult, only once HavePlayedEvent.Dm_TimeTemple_0065 (Bool 0xc1b29b0a, saved; struct HavePlayedEvent
   0x2b05cbb9, member 0xc367dcdc) is 1. Dm_TimeTemple_0065 is the adult's first step out of the Temple of Time into the
   ruined Market (Navi, the Market's name): Market_Adult_Static places a 2 x 2.5 x 3 m Area at the temple's door, there while
   the flag is 0, and Market_Adult_Prefab_50e3's logic asks for the event when Link is in it (and challenge AllSage is at its
   step Step01). Nothing else in the romfs plays it or sets the flag. An adult who leaves the temple any other way (a teleport
   or the age switch of the Debug tab, the no-clip flight) never has it: no map page and no minimap as an adult, in every
   area, for good, and a save made from then on keeps it. Repaired here once no event plays, through the game's own Bool
   setter (oot_gd_set: the live value and the save's copy), for an adult in any map but the Market (the Temple of Time is in
   it: the game's own first walk out, still to come), the Chamber of Sages (where the first adult wakes) and the dream world
   (Sequence_IsInDreamWorld hides the maps there by itself). HOS_OOT_ADULT_MAP_FIX=0 turns it off for a run. Returns 1 when
   it set the flag. Asked by oot_inventory_refresh, twice a second while a save is loaded. */
static int oot_adult_map_fix(Ctx *c, const char *map) {
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("HOS_OOT_ADULT_MAP_FIX");
        on = !(e && *e && atoi(e) == 0);
    }
    if (!on || !map[0]) return 0;
    if (!strncmp(map, "Market", 6) || !strncmp(map, "SageRoom", 8) || !strncmp(map, "DreamWorld", 10)) return 0;
    const uint64_t events = oot_singleton(c, OOT_EVENTMGR_SLOT);
    if (events && recomp_load64(c, events + 104)) return 0;   /* (the Main sequence's "Event" test: an event is playing) */
    int child = 1, played = 1;
    if (!oot_gamedata_bool(c, 0xcea220d3u, &child) || child) return 0;   /* (Sequence_IsChildhood) */
    if (!oot_gamedata_bool(c, 0xc1b29b0au, &played) || played) return 0;   /* HavePlayedEvent.Dm_TimeTemple_0065 */
    if (!oot_gd_set(c, oot_singleton(c, OOT_GAMEDATA_SLOT), 0xc1b29b0au, 1, 1)) return 0;
    hos_log("oot: the adult's map and minimap: set HavePlayedEvent.Dm_TimeTemple_0065 in %s (the first walk out of the Temple "
            "of Time, which opens them, was never made)", map);
    return 1;
}

/* A map-hiding area sets the saved flag MapIconDeactivateByAreaActor while Link is in it and shows the minimap again as he
   walks out. The teleport's map change takes him out without that: the flag stayed set, and no area had a minimap from then
   on, in that save and every one made from it. oot_teleport clears it once its request is taken; the map he arrives in sets it
   again where it hides its own. Through the game's own Bool setter (oot_gd_set: it queues the change for the live value and
   the save's copy; the live byte alone restored the HUD until the next load, and saves kept the old hidden value). A save it
   is already stuck in is mended by its next teleport. */
static void oot_teleport_minimap(Ctx *c) {
    int hidden = 0;
    if (!oot_gamedata_bool(c, 0x9a4dd779u, &hidden) || !hidden) return;   /* MapIconDeactivateByAreaActor */
    if (oot_gd_set(c, oot_singleton(c, OOT_GAMEDATA_SLOT), 0x9a4dd779u, 0, 1))
        hos_log("cheats: teleport: the area left had hidden the minimap (MapIconDeactivateByAreaActor): restore queued");
    else   /* (another game build: say so, a report's log then shows why the minimap stayed away) */
        hos_log("cheats: teleport: the area left had hidden the minimap (MapIconDeactivateByAreaActor): the game's Bool setter "
                "or its game data manager not found, left hidden");
}

/* a Bool's entry by its hash, 0 none (24-byte entries, the current value at +22, as oot_gamedata_set_bool has them) */
static uint64_t oot_gd_bool(Ctx *c, uint64_t mgr, uint32_t hash) {
    const int64_t i = oot_gd_lookup(c, recomp_load64(c, mgr + 32), recomp_load32(c, mgr + 44), hash);
    const uint64_t entries = recomp_load64(c, mgr + 24);
    return i < 0 || !entries || (uint64_t)i >= recomp_load32(c, mgr + 16) ? 0 : entries + (uint64_t)i * 24;
}

/* An item's count as GameData has it: its Pouch struct's Stock, or 1 / 0 of its "got it once" flag where it has only
   that (the songs). -1: the save data has no such item */
static int oot_item_get(Ctx *c, const char *name) {
    const uint64_t mgr = oot_singleton(c, OOT_GAMEDATA_SLOT);
    if (!mgr) return -1;
    const uint32_t stock = oot_item_stock_hash(c, mgr, name);
    uint64_t entry = stock ? oot_gd_int(c, mgr, stock) : 0;
    if (entry) return (int)recomp_load32(c, entry + 0x1c);
    const uint32_t first = oot_gd_member(c, oot_gd_struct(c, mgr, 0xade0ef78u), oot_murmur3(name));
    entry = first ? oot_gd_bool(c, mgr, first) : 0;
    return entry ? recomp_load8(c, entry + 22) & 1 : -1;
}

/* What the bags hold, as the game's files have it (each bag's GameParameter/ExpansionMaxNumActor: "GameData" the name of
   the size in the capacity struct 0xf80f8077, "MaxNum" the size). The game raises the size when it gives a bag; a bag or
   ammunition set from here does the same, so that what is given can be carried and used. */
static const struct { const char *bag, *what; int max; } oot_bags[] = {
    {"Item_BombBag_Small", "Bomb", 20},      {"Item_BombBag_Medium", "Bomb", 30},      {"Item_BombBag_Large", "Bomb", 40},
    {"Item_Quiver_Small", "Arrow", 30},      {"Item_Quiver_Medium", "Arrow", 40},      {"Item_Quiver_Large", "Arrow", 50},
    {"Item_BulletBag_Small", "DekuSeed", 30}, {"Item_BulletBag_Medium", "DekuSeed", 40}, {"Item_BulletBag_Large", "DekuSeed", 50},
    {"Item_NutBag_Small", "DekuNut", 20},    {"Item_NutBag_Medium", "DekuNut", 30},    {"Item_NutBag_Large", "DekuNut", 40},
    {"Item_StickBag_Small", "DekuStick", 10}, {"Item_StickBag_Medium", "DekuStick", 20}, {"Item_StickBag_Large", "DekuStick", 30},
    {"Item_Wallet_Medium", "Rupee", 500},    {"Item_Wallet_Large", "Rupee", 1000},
};
static const struct { const char *item, *what; } oot_ammo[] = {
    {"Item_Bomb", "Bomb"}, {"Item_Bombchu", "Bomb"}, {"Item_Arrow_Normal", "Arrow"}, {"Item_DekuSeed", "DekuSeed"},
    {"Item_DekuNut", "DekuNut"}, {"Item_DekuStick", "DekuStick"},
};
#define OOT_BAGS (sizeof oot_bags / sizeof oot_bags[0])

/* a size of the capacity struct: its Int's hash (0 none), and its value now through *value */
static uint32_t oot_capacity(Ctx *c, uint64_t mgr, const char *what, int *value) {
    const uint32_t hash = oot_gd_member(c, oot_gd_struct(c, mgr, 0xf80f8077u), oot_murmur3(what));
    const uint64_t entry = hash ? oot_gd_int(c, mgr, hash) : 0;
    if (value) *value = entry ? (int)recomp_load32(c, entry + 0x1c) : 0;
    return entry ? hash : 0;
}

/* (Triforce VR) for host/vr_game.c's item panel: an item's count by the game's own query, a bag's size (0 none) */
int hos_oot_pouch_count(Ctx *c, const char *name) { return oot_pouch_count(c, name); }
int hos_oot_capacity(Ctx *c, const char *what) {
    const uint64_t mgr = oot_singleton(c, OOT_GAMEDATA_SLOT);
    int value = 0;
    return mgr && oot_capacity(c, mgr, what, &value) ? value : 0;
}

/* a count of the Pouch set (and the item marked as got once), 1 when the Pouch has the item */
static int oot_pouch_set(Ctx *c, uint64_t mgr, const char *name, int count) {
    const uint32_t stock = oot_item_stock_hash(c, mgr, name);
    if (!stock || !oot_gd_int(c, mgr, stock)) return 0;
    oot_gd_set(c, mgr, stock, (uint32_t)(count < 0 ? 0 : count), 0);
    const uint32_t first = oot_gd_member(c, oot_gd_struct(c, mgr, 0xade0ef78u), oot_murmur3(name));
    if (count > 0 && first) oot_gd_set(c, mgr, first, 1, 1);   /* ("got it once": as the game marks what was got) */
    return 1;
}

/* An item's count set, through the game's own setters: 1 done, 0 the save data has no such item */
static int oot_item_give(Ctx *c, const char *name, int count) {
    const uint64_t mgr = oot_singleton(c, OOT_GAMEDATA_SLOT);
    if (!mgr) return 0;
    for (unsigned i = 0; i < OOT_BAGS; i++) {   /* a bag: the size it gives, or without it the largest bag left */
        if (strcmp(name, oot_bags[i].bag)) continue;
        int size = 0, best = count > 0 ? oot_bags[i].max : !strcmp(oot_bags[i].what, "Rupee") ? 200 : 0;
        const uint32_t hash = oot_capacity(c, mgr, oot_bags[i].what, &size);
        for (unsigned k = 0; k < OOT_BAGS; k++)
            if (k != i && !strcmp(oot_bags[k].what, oot_bags[i].what) && oot_bags[k].max > best && oot_item_get(c, oot_bags[k].bag) > 0)
                best = oot_bags[k].max;
        if (hash && best != size) oot_gd_set(c, mgr, hash, (uint32_t)best, 0);
    }
    for (unsigned i = 0; count > 0 && i < sizeof oot_ammo / sizeof oot_ammo[0]; i++) {   /* ammunition: a bag that holds it */
        if (strcmp(name, oot_ammo[i].item)) continue;
        int size = 0, fits = -1, largest = -1;
        const uint32_t hash = oot_capacity(c, mgr, oot_ammo[i].what, &size);
        for (unsigned k = 0; k < OOT_BAGS; k++) {
            if (strcmp(oot_bags[k].what, oot_ammo[i].what)) continue;
            if (largest < 0 || oot_bags[k].max > oot_bags[largest].max) largest = (int)k;
            if (oot_bags[k].max >= count && (fits < 0 || oot_bags[k].max < oot_bags[fits].max)) fits = (int)k;
        }
        if (largest >= 0 && count > oot_bags[largest].max) count = oot_bags[largest].max, fits = largest;
        if (hash && fits >= 0 && count > size) {
            oot_pouch_set(c, mgr, oot_bags[fits].bag, 1);
            oot_gd_set(c, mgr, hash, (uint32_t)oot_bags[fits].max, 0);
        }
    }
    /* ((Triforce) a weapon that shoots ammunition (the Fairy Bow, the Fairy Slingshot) unlocked with none of its bags held: every
       arrow or seed picked up after stayed 0, so it comes with its smallest bag first, as the game's chest gives it. A bag held
       already, or none known, gives none) */
    static const struct { const char *weapon, *what; } oot_weapon_ammo[] = {
        {"Weapon_Range_Bow", "Arrow"}, {"Weapon_Range_SlingShot", "DekuSeed"},
    };
    for (unsigned i = 0; count > 0 && i < sizeof oot_weapon_ammo / sizeof oot_weapon_ammo[0]; i++) {
        if (strcmp(name, oot_weapon_ammo[i].weapon)) continue;
        int known = 0, held = 0, smallest = -1;
        for (unsigned k = 0; k < OOT_BAGS; k++) {
            if (strcmp(oot_bags[k].what, oot_weapon_ammo[i].what)) continue;
            const int n = oot_item_get(c, oot_bags[k].bag);
            known |= n >= 0, held |= n > 0;
            if (smallest < 0 || oot_bags[k].max < oot_bags[smallest].max) smallest = (int)k;
        }
        if (known && !held && smallest >= 0) {
            const int gave = oot_item_give(c, oot_bags[smallest].bag, 1);
            hos_log("cheats: %s comes with %s%s", name, oot_bags[smallest].bag, gave ? "" : " (not given: no such item)");
        }
    }
    {   /* ((Triforce, 11-24) the live pouch, through the game's own add or remove: host/pouch_live.h */
        static int live_on = -1;
        if (live_on < 0) live_on = pouch_live_env(getenv("HOS_POUCH_LIVE"));
        const int live = oot_pouch_count(c, name), delta = pouch_live_delta(live_on, live, count);
        const int took = delta && oot_pouch_change(c, name, delta);
        if (delta)
            hos_log("cheats: pouch %s: %d -> %d %s", name, live, count,
                    took ? "taken by the game's pouch (it writes GameData)" : "refused by the game's pouch: GameData set");
        if (took) return 1;   /* (the pouch writes the count: setting it too counted the change twice) */
    }
    if (oot_pouch_set(c, mgr, name, count)) return 1;
    const uint32_t first = oot_gd_member(c, oot_gd_struct(c, mgr, 0xade0ef78u), oot_murmur3(name));
    if (first && oot_gd_bool(c, mgr, first)) return oot_gd_set(c, mgr, first, count > 0, 1);   /* (a song: its flag) */
    return 0;
}

/* Age toggle: flips Sequence_IsChildhood (what the Temple of Time event sets) and reloads the current map, or the
   Market when this map is not in oot_destinations, through the teleport so the other age's map and Link load. ((Triforce)
   1: the map change was sent (teleport.banc its map); 0: not, teleport.why says why (the control bridge's reply)) */
static int oot_toggle_age(Ctx *c, uint64_t actor) {
    int child = 1;
    if (!oot_gamedata_bool(c, 0xcea220d3u, &child)) {
        hos_log("cheats: age toggle: Sequence_IsChildhood not found");
        teleport.why = "Link's age is not in the game's data (Sequence_IsChildhood not found)", teleport.banc = NULL;
        return 0;
    }
    char current[80];
    oot_gamedata_string(c, 0x1d6189dau, current, sizeof current);   /* Sequence_CurrentBanc */
    unsigned target = 3;   /* Market (the Temple of Time is in it) */
    for (unsigned i = 0; i < sizeof oot_destinations / sizeof oot_destinations[0]; i++) {
        const OotDestination *d = &oot_destinations[i];
        const char *other = child ? d->adult_banc : d->child_banc;
        if (other && ((d->child_banc && !strcmp(d->child_banc, current)) || (d->adult_banc && !strcmp(d->adult_banc, current)))) {
            target = i;
            break;
        }
    }
    /* ((Triforce) the game keeps Link's age twice, in play and in the save, and the save's copy is the one a save holds: a write
       of the byte in play alone (as this did) changed Link on screen but not in the save, and a save made after it loaded
       him at the old age where one map serves both (InsideGanonCastle: an adult saved there loaded as a child, with the
       adult's sword and shield). So the map change is asked for first, for the other age's map, and once the game has taken
       it the age goes through the game's own Bool setter (oot_gd_set), which queues the save's copy with the one in play.
       The setter drops a queued value equal to the one in play, so nothing writes that byte before it */
    if (!a64_lookup(0x806a2b20ULL)) {
        hos_log("cheats: age toggle: the game's Bool setter (0x806a2b20) not found");
        teleport.why = "Link's age could not be written (the game's setter not found)", teleport.banc = NULL;
        return 0;
    }
    hos_log("cheats: age toggle: %s -> %s, reloading via destination %u (current map \"%s\")",
            child ? "child" : "adult", child ? "adult" : "child", target, current);
    teleport_child = !child;
    const int sent = oot_teleport(c, actor, target);
    teleport_child = -1;
    if (!sent) {
        hos_log("cheats: age toggle not done, the map change was not requested");
        return 0;
    }
    teleport.age_want = -1;
    if (teleport_result) {
        oot_gd_set(c, oot_singleton(c, OOT_GAMEDATA_SLOT), 0xcea220d3u, (uint32_t)!child, 1);
        hos_log("cheats: age toggle: Link's age set to the %s's, in play and in the save", child ? "adult" : "child");
    } else {
        /* (answered 0: the game sometimes drops such a request (oot_teleport_check.h). The age waits until the follow-up sees
           the change under way, so no save made meanwhile holds it with Link where he was; dropped, Link stays his age) */
        teleport.age_want = !child;
        teleport.age_until = hos_now_ns() + 8000000000LL;
        hos_log("cheats: age toggle: the map change was answered 0: Link's age waits for it to be under way");
    }
    return 1;
}

static void oot_teleport_followup(Ctx *c, uint64_t actor) {
    if (teleport.age_want >= 0) {   /* ((Triforce) Switch age's change, waiting for its map change (oot_toggle_age) */
        char reserved[80] = "", here[80] = "";
        oot_gamedata_string(c, 0xee27bf71u, reserved, sizeof reserved);   /* Sequence_ReservedNextBanc */
        oot_gamedata_string(c, 0x1d6189dau, here, sizeof here);           /* Sequence_CurrentBanc */
        if (teleport.pending[0] && (!strcmp(reserved, teleport.pending) || !strcmp(here, teleport.pending))) {
            oot_gd_set(c, oot_singleton(c, OOT_GAMEDATA_SLOT), 0xcea220d3u, (uint32_t)teleport.age_want, 1);
            hos_log("cheats: age toggle: the map change to %s is under way: Link's age set to the %s's", teleport.pending,
                    teleport.age_want ? "child" : "adult");
            teleport.age_want = -1;
        } else if (hos_now_ns() > teleport.age_until) {
            hos_log("cheats: age toggle: the map change to %s did not come in 8 s: Link stays his age", teleport.pending);
            teleport.age_want = -1;
        }
    }
    if (!teleport.check_at || hos_now_ns() < teleport.check_at) return;
    teleport.check_at = 0;
    char next[80] = "", current[80] = "";
    oot_gamedata_string(c, 0xee27bf71u, next, sizeof next);     /* Sequence_ReservedNextBanc */
    oot_gamedata_string(c, 0x1d6189dau, current, sizeof current);   /* Sequence_CurrentBanc */
    const uint64_t events = oot_singleton(c, OOT_EVENTMGR_SLOT);
    const int playing = events && recomp_load64(c, events + 104) ? 1 : 0;
    int loading = 0;
    oot_gamedata_bool(c, 0xef2b60c2u, &loading);   /* Sequence_IsLoadingBanc */
    hos_log("cheats: teleport check: reserved \"%s\", current \"%s\", event playing %d", next, current, playing);
    /* ((Triforce) 11-24) dropped by the game, as a request a few frames after a save has loaded is: sent once more, the
       8 s guard aside (oot_teleport_check.h). Not in benchmark mode, whose tour asks again itself for a request the event
       manager refused and for one that brought no map change (oot_bench_tick, host/hos_bench.c): one retry a request */
    if (oot_teleport_dropped(next, current, teleport.pending, playing, loading, teleport_result, teleport.resent, hos_bench_on())) {
        hos_log("cheats: teleport to %s dropped by the game (answered 0, nothing reserved, no event): sending it again",
                teleport.pending);
        teleport.requested_at = 0;
        const int age = teleport.age_want;   /* ((Triforce) Switch age's: the same age's map again, its change still waiting */
        teleport_child = age;
        const int sent = oot_teleport(c, actor, teleport.destination);
        teleport_child = -1;
        teleport.resent = 1;   /* (oot_teleport set it for a new request: this one is the same) */
        if (!sent) hos_log("cheats: the dropped teleport was not sent again");
        if (age >= 0 && sent && teleport_result) {
            oot_gd_set(c, oot_singleton(c, OOT_GAMEDATA_SLOT), 0xcea220d3u, (uint32_t)age, 1);
            hos_log("cheats: age toggle: the map change sent again was taken: Link's age set to the %s's", age ? "child" : "adult");
            teleport.age_want = -1;
        }
    }
}

/* (Triforce) the control bridge (host/control.c, HOS_CONTROL): the map the game is in (Sequence_CurrentBanc), read on the
   game's thread with the player's update every 250 ms and kept for the bridge's thread; the last one known (it stays through
   loads and menus, where Link is not updated). And the debug teleport by destination, as the Debug tab asks for it: taken at
   the next update of the player, in play, and what came of it (sent, or refused and why) kept for the bridge's reply.
   Without HOS_CONTROL nothing asks: oot_map_refresh returns at once, and the take reads one int */
static SRWLOCK oot_map_lock = SRWLOCK_INIT;
static char oot_map[80];
static int oot_flags = -1;   /* (1 an event playing, 2 a map loading, 4 the child; -1 not read yet) */
static void oot_map_refresh(Ctx *c, int64_t now) {
    extern volatile int hos_control_on;
    if (!hos_control_on) return;
    static int64_t next;
    if (now < next) return;
    next = now + 250000000LL;
    char map[80];
    if (!oot_gamedata_string(c, 0x1d6189dau, map, sizeof map) || !map[0]) return;   /* Sequence_CurrentBanc */
    int loading = 0, child = 1;
    oot_gamedata_bool(c, 0xef2b60c2u, &loading);   /* Sequence_IsLoadingBanc */
    oot_gamedata_bool(c, 0xcea220d3u, &child);     /* Sequence_IsChildhood */
    const uint64_t events = oot_singleton(c, OOT_EVENTMGR_SLOT);
    const int flags = (events && recomp_load64(c, events + 104) ? 1 : 0) | (loading ? 2 : 0) | (child ? 4 : 0);
    AcquireSRWLockExclusive(&oot_map_lock);
    memcpy(oot_map, map, sizeof oot_map);
    oot_flags = flags;
    ReleaseSRWLockExclusive(&oot_map_lock);
}
/* (with the map) whether an event (a cutscene, a map change's) is playing, a map is loading, Link is the child: 0 before any */
int hos_oot_state(int *event, int *loading, int *child) {
    AcquireSRWLockShared(&oot_map_lock);
    const int f = oot_flags;
    ReleaseSRWLockShared(&oot_map_lock);
    if (f < 0) return 0;
    *event = f & 1, *loading = (f >> 1) & 1, *child = (f >> 2) & 1;
    return 1;
}
int hos_oot_current_map(char *out, size_t cap) {
    AcquireSRWLockShared(&oot_map_lock);
    const int have = oot_map[0] != 0;
    if (have) snprintf(out, cap, "%s", oot_map);
    ReleaseSRWLockShared(&oot_map_lock);
    return have;
}
int hos_oot_destination(int index, const char **child, const char **adult) {
    if (index < 0 || index >= (int)(sizeof oot_destinations / sizeof oot_destinations[0])) return 0;
    *child = oot_destinations[index].child_banc, *adult = oot_destinations[index].adult_banc;
    return 1;
}
/* The bridge's teleport: asked on its thread, taken at the player's next update (oot_bridge_teleport_take), and what came
   of it kept for the bridge, by ticket. A later ask replaces one not taken yet. (oot_map_lock) */
#define OOT_BRIDGE_AGE 0x10000   /* (oot_bridge_tp.asked: the age switch to the child, | 1 to the adult; not a destination) */
static struct {
    int asked;    /* the destination + 1 waiting to be taken, OOT_BRIDGE_AGE | adult the age switch; 0 none */
    int ticket;   /* the last ask's */
    int taking;   /* the ticket taken by the player's update and not done yet (it is not replaced meanwhile) */
    int done_ticket, result, accepted;   /* the last one taken: 1 sent, -1 refused, 2 (the age switch) Link was that age
                                            already; accepted: the event manager's answer */
    char why[96], map[80];
} oot_bridge_tp;
int hos_oot_teleport_ask(int index) {
    if (index < 0 || index >= (int)(sizeof oot_destinations / sizeof oot_destinations[0])) return 0;
    AcquireSRWLockExclusive(&oot_map_lock);
    const int ticket = ++oot_bridge_tp.ticket;
    __atomic_store_n(&oot_bridge_tp.asked, index + 1, __ATOMIC_RELAXED);   /* (read without the lock first: take) */
    ReleaseSRWLockExclusive(&oot_map_lock);
    return ticket;
}
/* The bridge's age switch to the adult (1) or the child (0): the Debug tab's Switch age (oot_toggle_age), asked and taken as
   a teleport is, with the same tickets, result and cancel. The age wanted goes with it and is checked when it is taken (the
   bridge's sample of Link's age can be old): already that age, nothing is done (result 2) */
int hos_oot_age_ask(int adult) {
    AcquireSRWLockExclusive(&oot_map_lock);
    const int ticket = ++oot_bridge_tp.ticket;
    __atomic_store_n(&oot_bridge_tp.asked, OOT_BRIDGE_AGE | (adult ? 1 : 0), __ATOMIC_RELAXED);
    ReleaseSRWLockExclusive(&oot_map_lock);
    return ticket;
}
/* 1 sent (map: the map it goes to; accepted: whether the game's event manager took the request), -1 refused (why: the
   reason), 2 (the age switch) Link was that age already, nothing done, 0 not taken yet (or being taken), -2 replaced by a
   later ask or cancelled */
int hos_oot_teleport_result(int ticket, char *why, size_t why_cap, char *map, size_t map_cap, int *accepted) {
    AcquireSRWLockShared(&oot_map_lock);
    int r = -2;
    if (oot_bridge_tp.done_ticket == ticket) {
        r = oot_bridge_tp.result, *accepted = oot_bridge_tp.accepted;
        snprintf(why, why_cap, "%s", oot_bridge_tp.why);
        snprintf(map, map_cap, "%s", oot_bridge_tp.map);
    } else if (oot_bridge_tp.taking == ticket || (oot_bridge_tp.ticket == ticket && oot_bridge_tp.asked)) r = 0;
    ReleaseSRWLockShared(&oot_map_lock);
    return r;
}
void hos_oot_teleport_cancel(int ticket) {   /* (the bridge gave up waiting: not taken later behind its back) */
    AcquireSRWLockExclusive(&oot_map_lock);
    if (oot_bridge_tp.ticket == ticket) __atomic_store_n(&oot_bridge_tp.asked, 0, __ATOMIC_RELAXED);
    ReleaseSRWLockExclusive(&oot_map_lock);
}
static int oot_bridge_teleport_take(int *ticket) {   /* (the player's update) the destination + 1 asked for, or 0 */
    if (!__atomic_load_n(&oot_bridge_tp.asked, __ATOMIC_RELAXED)) return 0;
    AcquireSRWLockExclusive(&oot_map_lock);
    const int asked = oot_bridge_tp.asked;
    *ticket = oot_bridge_tp.ticket;
    if (asked) oot_bridge_tp.taking = *ticket;   /* (still "not taken yet" to the bridge until done) */
    __atomic_store_n(&oot_bridge_tp.asked, 0, __ATOMIC_RELAXED);
    ReleaseSRWLockExclusive(&oot_map_lock);
    return asked;
}
static void oot_bridge_teleport_done(int ticket, int sent) {   /* sent: 1, 0 refused (teleport.why), 2 already that age */
    AcquireSRWLockExclusive(&oot_map_lock);
    if (sent == 2) {
        oot_bridge_tp.done_ticket = ticket, oot_bridge_tp.result = 2, oot_bridge_tp.taking = 0, oot_bridge_tp.accepted = 0;
        oot_bridge_tp.why[0] = oot_bridge_tp.map[0] = 0;
        ReleaseSRWLockExclusive(&oot_map_lock);
        return;
    }
    oot_bridge_tp.done_ticket = ticket, oot_bridge_tp.result = sent ? 1 : -1, oot_bridge_tp.taking = 0;
    oot_bridge_tp.accepted = sent && teleport_result != 0;
    snprintf(oot_bridge_tp.why, sizeof oot_bridge_tp.why, "%s", sent || !teleport.why ? "" : teleport.why);
    snprintf(oot_bridge_tp.map, sizeof oot_bridge_tp.map, "%s", sent && teleport.banc ? teleport.banc : "");
    ReleaseSRWLockExclusive(&oot_map_lock);
}

/* ---- (Triforce) A save file's card on the file select (host/save_files.c, on unless HOS_SAVE_FILES=0): what the game's own
   load list shows of a save, told from the running game and not read out of the save. Every two seconds at Link's update,
   while a save is loaded: the map he is on (Sequence_CurrentBanc, as the teleport reads it), which Spiritual Stones and
   medallions he holds (their Pouch names are gpu/vk/oot_cheat_items.h's), and the game's count of his life. Nothing is
   written into the game.
   His life: the Int of GameData that holds his most life, in quarters of a heart. Its name is not known to this
   repository, and none of the game's is taken from its files: the names below are the ones games of this engine have used,
   tried once a run, the first the save data has taken, and the log says which (or that none is: the card has no hearts
   then) */
static int oot_max_life(Ctx *c) {
    static const char *const names[] = {"PlayerStatus.MaxLife", "MaxLife", "Player.MaxLife", "PlayerStatus.MaxHeart", "MaxHeart"};
    static uint32_t hash;
    static int tried;
    const uint64_t mgr = oot_singleton(c, OOT_GAMEDATA_SLOT);
    if (!mgr) return 0;
    if (!tried) {
        tried = 1;
        for (unsigned i = 0; i < sizeof names / sizeof names[0] && !hash; i++) {
            const uint64_t entry = oot_gd_int(c, mgr, oot_murmur3(names[i]));
            if (!entry) continue;
            hash = oot_murmur3(names[i]);
            hos_log("save files: the card's hearts: the save data's %s is %d", names[i], (int)recomp_load32(c, entry + 0x1c));
        }
        if (!hash) hos_log("save files: the card's hearts: the save data has none of the names tried for Link's life: no hearts on the cards");
    }
    const uint64_t entry = hash ? oot_gd_int(c, mgr, hash) : 0;
    return entry ? (int)recomp_load32(c, entry + 0x1c) : 0;
}
static void oot_save_card_tick(Ctx *c, int64_t now) {
    static const char *const held[SAVE_CARD_ITEMS] = {"Item_Stone_Forest", "Item_Stone_Fire",  "Item_Stone_Water",  "Item_Medal_Light", "Item_Medal_Forest",
                                                      "Item_Medal_Fire",   "Item_Medal_Water", "Item_Medal_Spirit", "Item_Medal_Shadow"};
    static int64_t next;
    if (!hos_save_files_on() || now < next) return;
    next = now + 2000000000LL;
    if (oot_pouch_count(c, oot_item_names[0]) < 0) return;   /* (no save loaded: GameData holds a new game's values) */
    char map[64];
    int items = 0;
    oot_gamedata_string(c, 0x1d6189dau, map, sizeof map);   /* Sequence_CurrentBanc */
    for (int i = 0; i < SAVE_CARD_ITEMS; i++)
        if (oot_item_get(c, held[i]) > 0) items |= 1 << i;
    hos_save_card_note(map, items, oot_max_life(c), now);
}

/* ---- (Triforce) Game flags by name and events by name: the Debug tab's two pages ----
   After NX2navi's F9 panel (its flags by name and its cutscene starter; that code is not the owner's and none of it
   is here: this is written on what the tools above already had of build e0f3ccfa). A flag is a Bool of GameData, which
   the game knows by the MurmurHash3 of its name alone; an event is started by the name of its file. The pages read both
   lists of names from the player's own game files (gpu/vk/debug_names.h) and send what they want as lines
   (gpu/vk/oot_debug_link.h), read here at Link's update, on the game's thread, as the other tools' actions are.

   A flag is read where oot_gd_bool finds it and changed through the game's own SetBool (oot_gd_set), so that what follows
   a change of the game's own follows this one too; never while no save is loaded, and never one the save data does not
   have. An event is asked of the event manager as oot_teleport asks for its map change, with no arguments and Link as
   its starter; not while another plays, a map loads or no save is loaded. */
static void oot_link_say(int kind, const char *text) {
    void rx_option_set(int id, int value);
    for (const char *t = text; *t; t++) rx_option_set(HOS_OPT_DEBUG_TEXT, (unsigned char)*t);
    rx_option_set(HOS_OPT_DEBUG_SAID, kind);
}

/* a flag as the page shows it: '1' set, '0' not, '-' the save data has no such flag, '?' no save is loaded */
static char oot_flag_state(Ctx *c, int loaded, uint32_t hash) {
    const uint64_t mgr = loaded ? oot_singleton(c, OOT_GAMEDATA_SLOT) : 0;
    if (!mgr) return '?';
    const uint64_t entry = oot_gd_bool(c, mgr, hash);
    return !entry ? '-' : recomp_load8(c, entry + 22) & 1 ? '1' : '0';
}

/* A flag set or cleared through the game's own setter: 1 asked of the game, 0 not (no save loaded, or the save data
   has no such flag: nothing is called and nothing written then) */
static int oot_flag_set(Ctx *c, int loaded, uint32_t hash, int value) {
    const uint64_t mgr = loaded ? oot_singleton(c, OOT_GAMEDATA_SLOT) : 0;
    if (!mgr || !hash || !oot_gd_bool(c, mgr, hash)) return 0;
    return oot_gd_set(c, mgr, hash, value ? 1u : 0u, 1);
}

/* An event asked of the event manager by its name, Link its starter: what became of it in words (says), 1 when the
   request was made. The request as oot_teleport builds it, without arguments */
static int oot_start_event(Ctx *c, uint64_t actor, int loaded, const char *name, char *says, size_t cap) {
    const uint64_t events = oot_singleton(c, OOT_EVENTMGR_SLOT);
    A64Fn make_arg = a64_lookup(0x80d99f10ULL), request = a64_lookup(0x80d9a820ULL);
    A64Fn set_link = a64_lookup(0x802dc440ULL), release_link = a64_lookup(0x8022b6f0ULL);
    int loading = 0;
    if (!loaded) return snprintf(says, cap, "Load a save first."), 0;
    if (!oot_name_ok(name)) return snprintf(says, cap, "That is not an event's name."), 0;
    if (!events || !make_arg || !request || !set_link || !release_link) return snprintf(says, cap, "The event manager is not there."), 0;
    if (recomp_load64(c, events + 104)) return snprintf(says, cap, "Another event is playing."), 0;
    if (oot_gamedata_bool(c, 0xef2b60c2u, &loading) && loading) return snprintf(says, cap, "A map is loading."), 0;   /* Sequence_IsLoadingBanc */
    if (teleport.requested_at && hos_now_ns() - teleport.requested_at < 8000000000LL) return snprintf(says, cap, "A teleport is under way."), 0;
    const Ctx saved = *c;
    const uint64_t arg = (c->x[31] - OOT_EVENT_ARG_SIZE - 0x100) & ~0xfULL;
    c->x[31] = arg;
    c->x[0] = arg;
    make_arg(c);
    int ok = 1;
    {   /* the event's name: arg+6800 points at its buffer, arg+6808 the capacity */
        const uint64_t buf = recomp_load64(c, arg + 6800);
        const uint32_t room = recomp_load32(c, arg + 6808);
        void *to = buf && strlen(name) + 1 <= room ? hos_guest_range(buf, strlen(name) + 1) : NULL;   /* ((Triforce) guest memory only) */
        if (!to) ok = 0;
        else memcpy(to, name, strlen(name) + 1);
    }
    uint64_t result = 0;
    if (ok) {
        c->x[31] = arg;
        c->x[0] = arg + 0x1950, c->x[1] = actor, c->x[2] = 0;
        set_link(c);
        c->x[31] = arg;
        c->x[0] = events, c->x[1] = arg;
        request(c);
        result = c->x[0];
    }
    for (unsigned i = 0; i < 2; i++) {   /* (the arg's two actor links let go, as SeqOneShotRequestEvent does) */
        const uint64_t link = arg + (i ? 0x1950 : 0x1968);
        recomp_store64(c, link, 0x84994b20ULL);
        c->x[31] = arg;
        c->x[0] = link;
        release_link(c);
    }
    *c = saved;
    hos_log("cheats: event %s: request %s, result %#llx", name, ok ? "sent" : "not built", (unsigned long long)result);
    if (!ok) return snprintf(says, cap, "The request could not be built."), 0;
    snprintf(says, cap, result ? "%s asked of the game." : "The game did not take %s.", name);
    return 1;
}

/* The pages' lines taken and answered, at Link's update (now: hos_now_ns): a line read whole before it is acted on; the
   watched flags' states twice a second, and at once after a line. Nothing is read of the game while no line came and no
   flag is watched */
static void oot_link_tick(Ctx *c, uint64_t actor, int64_t now) {
    int rx_option(int id, int otherwise);
    static uint32_t watch[OOT_WATCH_MAX];
    static int watching;
    static int64_t next;
    static char line[OOT_LINE_MAX + 1];
    static size_t used;
    static int long_line;
    int loaded = -1, byte;   /* (a save is loaded once the pouch answers, as the Inventory page has it: asked once a tick at most) */
    while ((byte = rx_option(HOS_OPT_DEBUG_ASK, 0)) > 0) {
        if (byte != '\n') {
            if (used < OOT_LINE_MAX) line[used++] = (char)byte;
            else long_line = 1;
            continue;
        }
        line[used] = 0;
        const int whole = !long_line;
        used = 0, long_line = 0;
        OotAsk ask;
        if (!whole || !oot_ask_parse(line, &ask)) continue;   /* (not a line of the pages': dropped) */
        if (loaded < 0) loaded = oot_pouch_count(c, oot_item_names[0]) >= 0;
        if (ask.kind == 'W') {
            memcpy(watch, ask.watch, sizeof watch);
            watching = ask.count;
        } else if (ask.kind == 'F') {
            const int done = oot_flag_set(c, loaded, ask.hash, ask.value);
            hos_log("cheats: flag %08x %s: %s", (unsigned)ask.hash, ask.value ? "set" : "cleared",
                    done ? "asked of the game" : loaded ? "the save data has no such flag" : "no save is loaded");
            oot_link_say(OOT_SAID_STATUS, done ? (ask.value ? "Flag set." : "Flag cleared.") : loaded ? "The save data has no such flag." : "Load a save first.");
        } else {
            char says[160];
            oot_start_event(c, actor, loaded, ask.name, says, sizeof says);
            oot_link_say(OOT_SAID_STATUS, says);
        }
        next = now + 100000000LL;   /* (the states soon: a change is made at the game's next frame) */
    }
    if (!watching || now < next) return;
    next = now + 500000000LL;
    if (loaded < 0) loaded = oot_pouch_count(c, oot_item_names[0]) >= 0;
    char states[16 + OOT_WATCH_MAX];
    int at = snprintf(states, sizeof states, "%08x ", (unsigned)oot_watch_sum(watch, watching));
    for (int i = 0; i < watching; i++) states[at++] = oot_flag_state(c, loaded, watch[i]);
    states[at] = 0;
    oot_link_say(OOT_SAID_FLAGS, states);
}

/* ---- (Triforce) Achievements (host/achievements.c, on unless HOS_ACHIEVEMENTS=0): what the save data has of a
   condition's name, read as the pages above and the Inventory page read it, and nothing written. Asked once a second at
   Link's update, and only while a save is loaded: before that GameData holds a new game's values */
static int oot_achievement_probe(void *ctx, int kind, const char *what) {
    Ctx *c = (Ctx *)ctx;
    if (kind == ACH_ITEM) return oot_item_get(c, what);
    const char state = oot_flag_state(c, 1, oot_name_hash(what, strlen(what)));
    return state == '1' ? 1 : state == '0' ? 0 : -1;
}

static void oot_achievements_tick(Ctx *c, int64_t now) {
    static int64_t next;
    if (!hos_achievements_on() || now < next) return;
    next = now + 1000000000LL;
    if (oot_pouch_count(c, oot_item_names[0]) < 0) return;
    hos_achievements_check(oot_achievement_probe, c, now);
}

static uint64_t oot_gameplay_view(Ctx *c) {
    const uint64_t singleton = recomp_load64(c, 0x84ca6bc0ULL);
    const uint64_t manager = singleton ? recomp_load64(c, singleton) : 0;
    const uint64_t cameras = manager && recomp_load32(c, manager + 32) ? recomp_load64(c, manager + 40) : 0;
    const uint64_t camera = cameras ? recomp_load64(c, cameras) : 0;
    return camera ? recomp_load64(c, camera + 120) : 0;
}

static float oot_load_float(Ctx *c, uint64_t addr) {
    const uint32_t bits = recomp_load32(c, addr);
    float value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

/* ((Triforce, 11-19) benchmark mode, host/hos_bench.c) its tour at Link's update: the map's state while it waits for play or for
   an arrival (nothing is read of the game while a scene is measured), and the teleports it asks for, sent at once: its own
   pace, not the 8 s a teleport from the menu keeps between two */
static void oot_bench_tick(Ctx *c, uint64_t actor, int64_t now) {
    if (!hos_bench_on() || !hos_bench_link_wants_state()) return;
    char current[80];
    int loading = 0;
    oot_gamedata_string(c, 0x1d6189dau, current, sizeof current);   /* Sequence_CurrentBanc */
    oot_gamedata_bool(c, 0xef2b60c2u, &loading);                    /* Sequence_IsLoadingBanc */
    const uint64_t events = oot_singleton(c, OOT_EVENTMGR_SLOT);
    const int event = events && recomp_load64(c, events + 104) ? 1 : 0;
    const int want = hos_bench_link(now, actor, current, loading, event);
    if (want < 0) return;
    teleport.requested_at = 0;
    teleport_result = 0;
    const int sent = oot_teleport(c, actor, (unsigned)want);
    hos_bench_teleport_sent(want, sent && teleport_result != 0);   /* (a request the event manager refused: asked again soon) */
}
static _Thread_local uint64_t flight_transform_controller;
static _Thread_local uint64_t flight_pose_actor;
static _Thread_local float flight_transform_yaw;
static int64_t flight_player_seen;
static int flight_event_playing;   /* ((Triforce) an event plays (a text box, a cutscene): no double-tap of Jump takes off then */

/* ((Triforce) FasterQuest's Movement speed, HOS_OPT_CHEAT_SPEED in percent) Link's controller (vtable 0x84c54f10, the
   one OneShotPhysicsCctChangePosition moves, found from his components as the flight finds it) and the percent, for
   hos_oot_cct_speed, which scales the forward speed the game sets on it. At 1x no controller is looked for and none is
   kept. (The controller's speed rate beside it, +476, is no use: the game sets it again before each step.) */
static void oot_player_speed(Ctx *c, uint64_t components) {
    int rx_option(int id, int otherwise);
    static int logged = 100;
    int percent = rx_option(HOS_OPT_CHEAT_SPEED, 100);
    if (percent < 100 || percent > 400) percent = 100;
    uint64_t controller = 0;
    if (percent > 100) {
        static const unsigned offsets[] = {80, 32, 16, 8};
        controller = components;
        for (unsigned i = 0; controller && i < sizeof offsets / sizeof offsets[0]; i++) controller = recomp_load64(c, controller + offsets[i]);
        if (controller && recomp_load64(c, controller) != 0x84c54f10ULL) controller = 0;
    }
    __atomic_store_n(&oot_speed_controller, controller, __ATOMIC_RELAXED);
    __atomic_store_n(&oot_speed_percent, percent, __ATOMIC_RELAXED);
    if (percent != logged) hos_log("movement speed %d%%", percent);
    logged = percent;
}

/* ((Triforce) the Discord status's state above, every 2 s while it is asked for: GameData read where the game's own getters
   keep it (the map's String64 and two Bools through them, the Ints through oot_gd_int), the tokens and the held pieces
   counted as the Cheats page counts them. Reads only */
static void oot_discord_refresh(Ctx *c, int64_t now) {
    static int64_t next;
    const int asked = __atomic_load_n(&oot_discord_watching, __ATOMIC_RELAXED) || __atomic_load_n(&oot_netplay_watching, __ATOMIC_RELAXED);
    if (!asked || now < next) return;
    next = now + 2000000000LL;
    char map[80];
    if (!oot_gamedata_string(c, 0x1d6189dau, map, sizeof map) || !map[0]) return;   /* Sequence_CurrentBanc */
    int loading = 0, child = 1;
    oot_gamedata_bool(c, 0xef2b60c2u, &loading);   /* Sequence_IsLoadingBanc */
    oot_gamedata_bool(c, 0xcea220d3u, &child);     /* Sequence_IsChildhood */
    const uint64_t events = oot_singleton(c, OOT_EVENTMGR_SLOT);
    const int flags = (events && recomp_load64(c, events + 104) ? 1 : 0) | (loading ? 2 : 0) | (child ? 4 : 0);
    int stats[5] = {-1, -1, -1, -1, -1};
    static const uint32_t hashes[3] = {0x31ab5580u, 0xfbe01da1u, 0xa77921d7u};   /* PlayerStatus.Life, .MaxLife, .CurrentRupee */
    const uint64_t mgr = oot_singleton(c, OOT_GAMEDATA_SLOT);
    for (int i = 0; i < 3 && mgr; i++) {
        const uint64_t entry = oot_gd_int(c, mgr, hashes[i]);
        const int v = entry ? (int)recomp_load32(c, entry + 0x1c) : -1;
        if (v >= 0 && v < 100000) stats[i] = v;
    }
    /* (the Gold Skulltula tokens, -1 none; the pieces of heart he found: from those he holds, 0-3, his most life and the boss
       containers he took (host/oot_heart_containers.c); -1 until their ids are read) */
    stats[3] = oot_pouch_count(c, "Item_Token_Gold");
    stats[4] = heart_pieces_total(stats[1], hos_oot_heart_containers_taken(), oot_pouch_count(c, "Obj_Heart_Piece"));
    oot_discord_lock();
    memcpy(oot_discord_map, map, sizeof oot_discord_map);
    oot_discord_flags = flags;
    memcpy(oot_discord_stats, stats, sizeof oot_discord_stats);
    oot_discord_unlock();
}

static void oot_update_player_cheats(Ctx *c, uint64_t actor, uint64_t components) {
    int rx_option(int id, int otherwise);
    static uint64_t flying_actor, marked_actor, marked_controller;
    static int64_t last_tick, last_player_tick;
    static float target[3], velocity[3], mark[3], yaw;
    const int flying = rx_option(HOS_OPT_CHEAT_FLIGHT, 0) > 0;
    if (!flying) flying_actor = 0;
    const int64_t now = hos_now_ns();
    __atomic_store_n(&flight_player_seen, now, __ATOMIC_RELAXED);
    {
        void hos_oot_map_tick(void);   /* ((Triforce) host/oot_map.c: the way into his room he came by, for the Map page */
        hos_oot_map_tick();
    }
    {
        const uint64_t events = oot_singleton(c, OOT_EVENTMGR_SLOT);
        __atomic_store_n(&flight_event_playing, events && recomp_load64(c, events + 104) ? 1 : 0, __ATOMIC_RELAXED);
    }
    if (marked_actor != actor || now - last_player_tick > 2000000000LL) marked_controller = 0;
    last_player_tick = now;
    int action = rx_option(HOS_OPT_CHEAT_ACTION, 0);
    if (!action) action = __atomic_exchange_n(&hos_oot_live_action, 0, __ATOMIC_RELAXED);
    int bridge_ticket = 0;   /* ((Triforce) the control bridge's teleport or age switch, host/control.c: what came of it is kept for its reply) */
    int bridge_adult = -1;   /* (the bridge's age switch: the age wanted, 1 the adult) */
    if (!action) {
        const int asked = oot_bridge_teleport_take(&bridge_ticket);
        if (asked & OOT_BRIDGE_AGE) action = OOT_AGE_ACTION, bridge_adult = asked & 1;
        else if (asked) action = OOT_TELEPORT_ACTION + asked - 1;
    }
    {   /* ((Triforce) input recordings, host/input_movie.c) a playback gives the recording's actions at their frame and takes
           none of the player's (the menu's, HOS_INPUT_LIVE's, the bridge's, which is told so). Nothing played: as it was */
        int hos_input_movie_action(int live, int *dropped);
        int dropped;
        const int live = action;
        action = hos_input_movie_action(live, &dropped);
        if (dropped && bridge_ticket) {
            teleport.why = "an input recording is playing: its own teleports and age switches are taken";
            oot_bridge_teleport_done(bridge_ticket, 0);
            bridge_ticket = 0;
        }
        if (action != live) bridge_adult = -1;   /* (the recording's age switch: a switch, as it was taken) */
    }
    int taken = action;   /* ((Triforce) what the game took, for an input recording: not an age switch to the age Link has) */
    oot_map_refresh(c, now);   /* ((Triforce) the control bridge's map and state; nothing without HOS_CONTROL) */
    oot_teleport_followup(c, actor);
    {   /* ((Triforce, 11-24) the game's Swap Jump Controls, once a second, for the no-clip flight's Jump: host/flight_jump.h) */
        static int64_t next_jump_read;
        int swapped = 0;
        if (now >= next_jump_read) {
            next_jump_read = now + 1000000000LL;
            const int was = hos_oot_jump_swapped, is = oot_gamedata_bool(c, FLIGHT_JUMP_HASH, &swapped) ? swapped : -1;
            if (is != was) {
                hos_oot_jump_swapped = is;
                hos_log("cheats: the game's Jump is %s (Swap Jump Controls %s): no-clip flight takes off with it", is > 0 ? "B" : "X",
                        is < 0 ? "not found" : is ? "on" : "off");
            }
        }
    }
    oot_bench_tick(c, actor, now);   /* ((Triforce, 11-19) benchmark mode: its tour, host/hos_bench.c */
    oot_inventory_refresh(c, now);
    oot_link_tick(c, actor, now);   /* ((Triforce) the Game flags and Cutscenes pages) */
    {   /* ((Triforce) NetPlay's death: Respawn's game over, asked for when the game does not (host/oot_death.c) */
        int hos_oot_death_ask(void);
        char says[96];
        if (hos_oot_death_ask()) oot_start_event(c, actor, 1, "Delayed_GameOver", says, sizeof says);
        int hos_oot_death_probe_event(char out[80]);
        char ev[80];
        if (hos_oot_death_probe_event(ev)) oot_start_event(c, actor, 1, ev, says, sizeof says), hos_log("death probe: asked for %s: %s", ev, says);
        int hos_netplay_boss_movie(char out[80]);   /* ((Triforce, 12-17) NetPlay: a boss's intro movie, its owner's intro playing */
        if (hos_netplay_boss_movie(ev)) oot_start_event(c, actor, 1, ev, says, sizeof says), hos_log("netplay: bosses: the intro movie %s: %s", ev, says);
        int hos_netplay_boss_flag(char out[80]);    /* (and its fight's flags, raised once our copy follows its owner's fight) */
        if (hos_netplay_boss_flag(ev))
            hos_log("netplay: bosses: %s: %s", ev, oot_flag_set(c, 1, oot_name_hash(ev, strlen(ev)), 1) ? "raised" : "not in the save data");
#if defined(_WIN32) || defined(__linux__)
        {   /* (a revive: a Fairy in a bottle (theirs, or one of their slots set to it for the while), the game over let run (its
               fairy revives him), the slot put back as it was once he is up) */
            int hos_oot_death_revive_take(void), hos_oot_link_life(void);
            int hos_oot_bottle_plan(uint32_t item_key[5], uint32_t valid_key[5], int valid[5], uint32_t item[5], int *borrow, uint32_t *fairy);
            void hos_oot_death_revive_go(void), oot_link_state_at(char out[48], uint32_t at);
            static int phase, valid[5], borrow, kept;
            static uint32_t item_key[5], valid_key[5], item[5], fairy;
            static int64_t at, up_at;
            const uint64_t gdm = oot_singleton(c, OOT_GAMEDATA_SLOT);
            const A64Fn enum_set = a64_lookup(0x80400980ULL);
            {   /* (our bottled fairy given to a fallen player by us: the bottle emptied, then it is sent) */
                int hos_oot_fairy_give_take(uint32_t *item_key, uint32_t *empty);
                void hos_oot_fairy_given(int to);
                uint32_t gk = 0, ge = 0;
                const int to = hos_oot_fairy_give_take(&gk, &ge);
                if (to && gdm && enum_set) {
                    const Ctx saved = *c;
                    c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
                    c->x[0] = gdm, c->x[1] = ge, c->x[2] = gk, c->x[3] = 0;
                    enum_set(c);
                    *c = saved;
                    hos_oot_fairy_given(to);
                }
            }
            if (!phase && hos_oot_death_revive_take()) {
                kept = hos_oot_bottle_plan(item_key, valid_key, valid, item, &borrow, &fairy) && gdm && enum_set;
                if (kept && borrow >= 0) {
                    const Ctx saved = *c;
                    c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
                    c->x[0] = gdm, c->x[1] = fairy, c->x[2] = item_key[borrow], c->x[3] = 0;
                    enum_set(c);
                    *c = saved;
                    if (!valid[borrow]) oot_gd_set(c, gdm, valid_key[borrow], 1, 1);
                    phase = 1, at = now;   /* (the game over let run a frame on, the bottle set) */
                } else if (kept) phase = 1, at = now;   /* (every slot a Fairy or the Letter: theirs it is, put back after) */
                else hos_log("netplay death: the revive's bottles could not be read: nothing changed");
            } else if (phase == 1) {
                phase = 2, up_at = 0, hos_oot_death_revive_go();
            } else if (phase == 2) {
                char st[48];
                oot_link_state_at(st, 0x244);
                const int up = hos_oot_link_life() > 0 && strncmp(st, "Dead", 4) && strncmp(st, "Evt", 3);
                if (up && !up_at) up_at = now;
                if (!up) up_at = 0;
                if ((up_at && now - up_at > 1500000000LL) || now - at > 30000000000LL) {
                    for (int i = 0; kept && i < 5; i++) {   /* (all five as they were before: their own Fairy kept, the borrowed one back) */
                        const Ctx saved = *c;
                        c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
                        c->x[0] = gdm, c->x[1] = item[i], c->x[2] = item_key[i], c->x[3] = 0;
                        enum_set(c);
                        *c = saved;
                        oot_gd_set(c, gdm, valid_key[i], (uint32_t)valid[i], 1);
                    }
                    hos_log("netplay death: revive %s; the bottles put back as they were", up_at ? "done" : "timed out");
                    phase = 0;
                }
            }
        }
#endif
    }
    oot_achievements_tick(c, now);   /* ((Triforce) host/achievements.c) */
    oot_save_card_tick(c, now);      /* ((Triforce) host/save_files.c: this save file's card) */
    oot_discord_refresh(c, now);     /* ((Triforce) host/discord_rpc.c: a status of the player's that names the place) */
    oot_player_speed(c, components);   /* ((Triforce) FasterQuest's Movement speed) */
    {   /* ((Triforce) Gameplay's Difficulty: host/oot_difficulty.c) */
        void hos_oot_difficulty_frame(int event);
        const uint64_t events = oot_singleton(c, OOT_EVENTMGR_SLOT);
        hos_oot_difficulty_frame(events && recomp_load64(c, events + 104) ? 1 : 0);
    }
    if (action >= OOT_CHEAT_ITEM_ACTION && action < OOT_CHEAT_ITEM_ACTION + 256 * (int)OOT_ITEM_COUNT) {
        oot_inventory_edit(c, action);
    } else if (action == OOT_AGE_ACTION) {
        int child = 1;   /* ((Triforce) the bridge's: Link's age now, not its sample's; already the age wanted, nothing to flip) */
        if (bridge_adult >= 0 && oot_gamedata_bool(c, 0xcea220d3u, &child) && (!child) == bridge_adult) {
            hos_log("cheats: age toggle: Link is the %s already", child ? "child" : "adult");
            oot_bridge_teleport_done(bridge_ticket, 2);
            taken = 0;
        } else {
            const int sent = oot_toggle_age(c, actor);
            if (bridge_ticket) oot_bridge_teleport_done(bridge_ticket, sent);
        }
    } else if (action >= OOT_TELEPORT_ACTION) {
        const int sent = oot_teleport(c, actor, (unsigned)(action - OOT_TELEPORT_ACTION));
        if (bridge_ticket) oot_bridge_teleport_done(bridge_ticket, sent);
    } else if (action >= 200) {
        oot_edit_pouch(c, action);
    } else if (action >= 100 && action < 124) {
        oot_set_time(c, action - 100);
    }
    {
        void hos_input_movie_action_taken(int a);
        hos_input_movie_action_taken(taken);   /* ((Triforce) recording: the action at its frame; else one load and back) */
    }
    /* (Triforce, lab) the crawl's commands: see crawl above */
    static float crawl_target[3];
    static int crawl_holding;
    static uint64_t crawl_actor;
    int crawl_goto = 0;
    {
        char b[96], s[96], e[128], g[96];
        int try_banc = 0, age = -1, where = 0, hold;
        AcquireSRWLockExclusive(&crawl.lock);
        if (crawl.banc_pending && now >= crawl.retry_at) {
            memcpy(b, crawl.banc, sizeof b), memcpy(s, crawl.start, sizeof s), memcpy(e, crawl.boot, sizeof e);
            memcpy(g, crawl.go, sizeof g);
            age = crawl.age, try_banc = 1;
        }
        if (crawl.pos_pending) crawl.pos_pending = 0, memcpy(crawl_target, crawl.pos, sizeof crawl_target), crawl_goto = 1;
        where = crawl.where, crawl.where = 0;
        hold = crawl.hold;
        char give[96] = "";
        int give_delta = 0;
const int give_pending = crawl.give_pending;
        if (give_pending) crawl.give_pending = 0, memcpy(give, crawl.give, sizeof give), give_delta = crawl.give_delta;
        char assign[96] = "";
        if (crawl.assign_pending) crawl.assign_pending = 0, memcpy(assign, crawl.assign, sizeof assign);
        ReleaseSRWLockExclusive(&crawl.lock);
        if (assign[0]) {
            void oot_enum_set(Ctx *c, const char *name, const char *value);   /* host/radial_menu_game.c */
            int oot_childhood(void);
            oot_enum_set(c, oot_childhood() ? "PlayerStatus.AssignableItem.Child" : "PlayerStatus.AssignableItem.Adult", assign);
            hos_log("cheats: crawl: assign %s to ZR (%s)", assign, oot_childhood() ? "child" : "adult");
        }
        if (give_pending == 1 && give[0]) {
            const int had = oot_item_get(c, give);
            const int done = had >= 0 && oot_item_give(c, give, had + give_delta);
            hos_log("cheats: crawl: give %s %+d: GameData had %d (-1: no such item), the pouch %d: %s", give, give_delta, had,
                    oot_pouch_count(c, give), done ? "set" : "not set");
        }
        if (give_pending == 2) {   /* ("!items": every item of the Inventory page as the pouch and GameData have it) */
            const uint64_t mgr = oot_singleton(c, OOT_GAMEDATA_SLOT);
            const uint64_t pouch = mgr ? oot_gd_struct(c, mgr, 0x3da094e3u) : 0;
            hos_log("cheats: crawl: items: manager %#llx (the other holder: %#llx), Pouch struct %#llx with %u member cells, %u Ints",
                    (unsigned long long)mgr, (unsigned long long)recomp_load64(c, 0x84ea42a8ULL), (unsigned long long)pouch,
                    pouch ? recomp_load32(c, pouch + 0x14) : 0, mgr ? recomp_load32(c, mgr + 0xc8 + 8) : 0);
            char line[400], num[16];
            size_t used = 0;
            for (unsigned i = 0; mgr && i < OOT_ITEM_COUNT; i++) {
                snprintf(num, sizeof num, "%d", oot_item_get(c, oot_item_names[i]));
                used += (size_t)snprintf(line + used, sizeof line - used, " %s=%d/%s", oot_item_names[i],
                                         oot_pouch_count(c, oot_item_names[i]), num);
                if (used > 280 || i + 1 == OOT_ITEM_COUNT) hos_log("cheats: crawl: items (pouch/GameData):%s", line), used = 0;
            }
            /* (the member hashes of the Pouch and of the "got it once" struct: which names the game has, by MurmurHash3) */
            static const uint32_t dumps[3] = {0x3da094e3u, 0xade0ef78u, 0xf80f8077u};
            for (unsigned d = 0; mgr && d < 3; d++) {
                const uint64_t e = oot_gd_struct(c, mgr, dumps[d]);
                const uint64_t table = e ? recomp_load64(c, e + 8) : 0;
                const uint32_t size = e ? recomp_load32(c, e + 0x14) : 0;
                used = 0;
                for (uint32_t i = 0; table && size <= 65536 && i < size; i++) {
                    const uint32_t m = recomp_load32(c, table + 8ULL * i);
                    const uint64_t cap = m && d == 2 ? oot_gd_int(c, mgr, recomp_load32(c, table + 8ULL * i + 4)) : 0;
                    if (m && d == 2) used += (size_t)snprintf(line + used, sizeof line - used, " %08x=%d", m, cap ? (int)recomp_load32(c, cap + 0x1c) : -1);
                    else if (m) used += (size_t)snprintf(line + used, sizeof line - used, " %08x", m);
                    if (used > 280 || (i + 1 == size && used)) hos_log("cheats: crawl: members %08x:%s", dumps[d], line), used = 0;
                }
            }
        }
        if (try_banc) {
            int child = 1;
            const int known = oot_gamedata_bool(c, 0xcea220d3u, &child);   /* Sequence_IsChildhood */
            const int flip = known && age >= 0 && age != child;
            if (flip) oot_gamedata_set_bool(c, 0xcea220d3u, age);
            crawl_banc = b, crawl_start = s, crawl_boot = e, crawl_go = g;
            const int ok = oot_teleport(c, actor, 0);
            crawl_banc = NULL;
            if (!ok && flip) oot_gamedata_set_bool(c, 0xcea220d3u, child);
            AcquireSRWLockExclusive(&crawl.lock);
            if (ok) crawl.banc_pending = 0;
            else crawl.retry_at = now + 2000000000LL;
            ReleaseSRWLockExclusive(&crawl.lock);
            if (ok) crawl_holding = 0, crawl_goto = 0;
        }
        if (where) {
            char current[80];
            int loading = 0, child = 1;
            oot_gamedata_string(c, 0x1d6189dau, current, sizeof current);   /* Sequence_CurrentBanc */
            oot_gamedata_bool(c, 0xef2b60c2u, &loading);                    /* Sequence_IsLoadingBanc */
            oot_gamedata_bool(c, 0xcea220d3u, &child);
            const uint64_t events = oot_singleton(c, OOT_EVENTMGR_SLOT);
            hos_log("cheats: crawl: where: map \"%s\" loading %d event %d child %d pos %.1f %.1f %.1f", current, loading,
                    events && recomp_load64(c, events + 104) ? 1 : 0, child, oot_load_float(c, actor + 796),
                    oot_load_float(c, actor + 800), oot_load_float(c, actor + 804));
        }
        if (crawl_goto) crawl_holding = hold, crawl_actor = actor;
        if (!hold || crawl_actor != actor) crawl_holding = 0;   /* (another Link: another map) */
    }
    if (!flying && action != 2 && action != 3 && !crawl_goto && !crawl_holding) return;

    // Follow OneShotPhysicsCctChangePosition to Link's controller.
    const unsigned offsets[] = {80, 32, 16, 8};
    uint64_t controller = components;
    for (unsigned i = 0; i < sizeof offsets / sizeof offsets[0]; i++) {
        controller = recomp_load64(c, controller + offsets[i]);
        if (!controller) return;
    }
    const uint64_t vtable = recomp_load64(c, controller);
    if (vtable != 0x84c54f10ULL || recomp_load64(c, vtable + 0xe8) != 0x806d2530ULL) return;
    A64Fn change_position = a64_lookup(0x806d2530ULL);
    if (!change_position) return;

    if (action == 2) {
        for (unsigned i = 0; i < 3; i++) {
            const uint32_t bits = recomp_load32(c, actor + 796 + i * 4);
            memcpy(&mark[i], &bits, sizeof bits);
        }
        marked_actor = actor;
        marked_controller = controller;
        hos_log("cheats: marked position %.2f %.2f %.2f", mark[0], mark[1], mark[2]);
    }
    if (crawl_goto || (crawl_holding && !flying)) {   /* (the crawl: Link put at its place, and kept there while held) */
        const Ctx saved = *c;
        const uint64_t arg = c->x[31] - 16;
        for (unsigned i = 0; i < 3; i++) {
            uint32_t bits;
            memcpy(&bits, &crawl_target[i], sizeof bits);
            recomp_store32_sp(c, arg + i * 4, bits);
        }
        recomp_store32_sp(c, arg + 12, 0);
        c->x[31] = arg;
        c->x[0] = controller;
        c->x[1] = arg;
        change_position(c);
        *c = saved;
        if (crawl_goto)
            hos_log("cheats: crawl: Link put at %.1f %.1f %.1f%s", crawl_target[0], crawl_target[1], crawl_target[2],
                    crawl_holding ? ", held" : "");
        if (!flying && action != 2 && action != 3) return;
    }
    const int returning = action == 3 && marked_controller == controller;
    if (action == 3 && !returning) hos_log("cheats: no mark for this player controller");
    if (!flying && !returning) return;
    const int64_t elapsed = now - last_tick;
    if (flying_actor != actor)
        yaw = atan2f(oot_load_float(c, actor + 816), oot_load_float(c, actor + 840));
    if (returning) {
        memcpy(target, mark, sizeof target);
        memset(velocity, 0, sizeof velocity);
        flying_actor = flying ? actor : 0;
    } else if (flying_actor != actor || elapsed < 0 || elapsed > 250000000) {
        for (unsigned i = 0; i < 3; i++) target[i] = oot_load_float(c, actor + 796 + i * 4);
        memset(velocity, 0, sizeof velocity);
        flying_actor = actor;
        last_tick = now;
        return;
    } else if (elapsed == 0) {
        return;
    }
    last_tick = now;

    DWORD foreground = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
    if (!returning) {
        const float dt = fminf((float)elapsed * 1e-9f, 0.05f);
        float desired[3] = {0};
        if (foreground == GetCurrentProcessId() && !rx_option(1, 0) && !rx_option(HOS_OPT_CHEAT_CAMERA, 0)) {
            uint64_t hos_flight_input(void);
            const uint64_t axes = hos_flight_input();
            const float right = (int16_t)axes / 32767.0f, forward = (int16_t)(axes >> 16) / 32767.0f;
            const int vertical = (GetAsyncKeyState(VK_PRIOR) < 0) - (GetAsyncKeyState(VK_NEXT) < 0);
            const uint64_t view = oot_gameplay_view(c);
            float rx = 1, rz = 0;
            if (view && recomp_load64(c, view) == 0x84c18a88ULL) {
                const float x = oot_load_float(c, view + 8), z = oot_load_float(c, view + 16);
                const float length = hypotf(x, z);
                if (length > 0.01f) rx = x / length, rz = z / length;
            }
            desired[0] = rx * right + rz * forward;
            desired[1] = vertical ? vertical : (int16_t)(axes >> 32);
            desired[2] = rz * right - rx * forward;
        }
        const float length = sqrtf(desired[0] * desired[0] + desired[1] * desired[1] + desired[2] * desired[2]);
        const float speed = 4.0f / fmaxf(1.0f, length);
        const float blend = 1.0f - expf(-12.0f * dt);
        for (unsigned i = 0; i < 3; i++) {
            velocity[i] += (desired[i] * speed - velocity[i]) * blend;
            target[i] += velocity[i] * dt;
        }
        if (hypotf(desired[0], desired[2]) > 0.08f) {
            const float delta = remainderf(atan2f(desired[0], desired[2]) - yaw, 6.28318531f);
            yaw += fmaxf(-8.0f * dt, fminf(delta, 8.0f * dt));
        }
    }

    const Ctx saved = *c;
    const uint64_t arg = c->x[31] - 16;
    for (unsigned i = 0; i < 3; i++) {
        uint32_t bits;
        memcpy(&bits, &target[i], sizeof bits);
        recomp_store32_sp(c, arg + i * 4, bits);
    }
    recomp_store32_sp(c, arg + 12, 0);
    c->x[31] = arg;
    c->x[0] = controller;
    c->x[1] = arg;
    flight_transform_yaw = yaw;
    flight_pose_actor = flying && !returning ? actor : 0;
    flight_transform_controller = flying && !returning ? controller : 0;
    change_position(c);
    flight_transform_controller = 0;
    *c = saved;
    if (returning) hos_log("cheats: returned to %.2f %.2f %.2f", mark[0], mark[1], mark[2]);
}
#endif

/* ((Triforce) host/discord_rpc.c) when Link's update last ran (hos_now_ns), 0 never: the place in the Discord status is his
   map's while he has been seen lately */
int64_t hos_oot_player_seen_ns(void) {
#if defined(_WIN32) || defined(__linux__)
    return __atomic_load_n(&flight_player_seen, __ATOMIC_RELAXED);
#else
    return 0;
#endif
}

/* ((Triforce) host/oot_heart_containers.c, on the game's thread: the boss heart containers taken) a Bool64bitKey flag of the
   game data, the kind named by an actor's 64-bit placement id: 1 set, 0 not, -1 not known. Their container is at
   GameDataMgr + 0xc58 (the game's f_80e1f1c0 hands that to its loader, f_805ce6b0): the count (u32) at +0, the entries at +8,
   16 bytes each, the id (u64) at +0 and the value at +12 (a save's taken heart pieces and containers read 1 there, the rest
   0). *at keeps where id was found, so a read after the first is one entry, not a search (-1: not found yet). Read only,
   each address checked to be the guest's */
int hos_oot_gamedata_bool64(uint64_t id, int *at) {
    const uint64_t *holder = hos_guest_range(0x84c9e180ULL, 8);   /* (OOT_GAMEDATA_SLOT) */
    const uint64_t *mgr_at = holder && *holder ? hos_guest_range(*holder, 8) : NULL;
    const uint64_t mgr = mgr_at ? *mgr_at : 0;
    const uint8_t *head = mgr ? hos_guest_range(mgr + 0xc58, 16) : NULL;
    if (!head) return -1;
    uint32_t count;
    uint64_t entries, k;
    memcpy(&count, head, 4), memcpy(&entries, head + 8, 8);
    if (!count || count > (1u << 20) || entries < 0x100000) return -1;
    const uint8_t *e = hos_guest_range(entries, (uint64_t)count * 16);
    if (!e) return -1;
    if (*at >= 0 && (uint32_t)*at < count && (memcpy(&k, e + (size_t)*at * 16, 8), k == id)) return e[(size_t)*at * 16 + 12] != 0;
    for (uint32_t i = 0; i < count; i++) {
        memcpy(&k, e + (size_t)i * 16, 8);
        if (k == id) {
            *at = (int)i;
            return e[(size_t)i * 16 + 12] != 0;
        }
    }
    return -1;
}

int hos_oot_flight_shortcut_ready(void) {
#if defined(_WIN32) || defined(__linux__)   /* (the debug tools: host/posix has what they call) */
    const int64_t seen = __atomic_load_n(&flight_player_seen, __ATOMIC_RELAXED);
    /* ((Triforce) not while an event plays: a double press closing a text box set Link flying) */
    return seen && hos_now_ns() - seen < 250000000 && !__atomic_load_n(&flight_event_playing, __ATOMIC_RELAXED);
#else
    return 0;
#endif
}

#if defined(_WIN32) || defined(__linux__)   /* (the debug tools: host/posix has what they call) */
static void oot_write_flight_rotation(Ctx *c, uint64_t matrix) {
    const float s = sinf(flight_transform_yaw), co = cosf(flight_transform_yaw);
    const float rotation[3][3] = {{co, 0, s}, {0, 1, 0}, {-s, 0, co}};
    for (unsigned row = 0; row < 3; row++) {
        for (unsigned col = 0; col < 3; col++) {
            uint32_t bits;
            memcpy(&bits, &rotation[row][col], sizeof bits);
            recomp_store32(c, matrix + row * 16 + col * 4, bits);
        }
    }
}
#endif

void hos_oot_flight_rotation(Ctx *c, uint64_t controller, uint64_t matrix) {
#if defined(_WIN32) || defined(__linux__)   /* (the debug tools: host/posix has what they call) */
    if (flight_transform_controller == controller) oot_write_flight_rotation(c, matrix);
#else
    (void)c;
    (void)controller;
    (void)matrix;
#endif
}

void hos_oot_flight_pose(Ctx *c, uint64_t actor, uint64_t matrix) {
#if defined(_WIN32) || defined(__linux__)   /* (the debug tools: host/posix has what they call) */
    if (flight_pose_actor == actor) {
        flight_pose_actor = 0;
        oot_write_flight_rotation(c, matrix);
    }
#else
    (void)c;
    (void)actor;
    (void)matrix;
#endif
}

/* ((Triforce) input recordings, host/input_movie.c) HOS_INPUT_SYNC: Link put at a position through the game's own move of
   his character controller (OneShotPhysicsCctChangePosition, found from his components as the Mark / Return cheats find
   it: oot_update_player_cheats), so his physics body moves with him; 0 when the controller or the move is not there */
#if defined(_WIN32) || defined(__linux__)   /* (the debug tools: host/posix has what they call) */
static int oot_put_link(Ctx *c, uint64_t components, const float pos[3]) {
    static const unsigned offsets[] = {80, 32, 16, 8};
    uint64_t controller = components;
    for (unsigned i = 0; controller && i < sizeof offsets / sizeof offsets[0]; i++) controller = recomp_load64(c, controller + offsets[i]);
    if (!controller || recomp_load64(c, controller) != 0x84c54f10ULL || recomp_load64(c, 0x84c54f10ULL + 0xe8) != 0x806d2530ULL)
        return 0;
    A64Fn change_position = a64_lookup(0x806d2530ULL);
    if (!change_position) return 0;
    const Ctx saved = *c;
    const uint64_t arg = c->x[31] - 16;
    for (unsigned i = 0; i < 3; i++) {
        uint32_t bits;
        memcpy(&bits, &pos[i], sizeof bits);
        recomp_store32_sp(c, arg + i * 4, bits);
    }
    recomp_store32_sp(c, arg + 12, 0);
    c->x[31] = arg;
    c->x[0] = controller;
    c->x[1] = arg;
    flight_pose_actor = 0;
    flight_transform_controller = 0;
    change_position(c);
    *c = saved;
    return 1;
}
#endif

uint64_t oot_link_actor(void);   /* host/vr_game.c */
#include "netplay_tp_starts.h"
/* ((Triforce) NetPlay's Teleport to (host/netplay_tp.c), the game's thread: a map change to banc through the teleport's own
   request, its way in the debug menu's destinations' first (tried there), else the game's own entrances' (tp_starts; a map's
   _Alternative by its plain one's); 1 sent, 0 not now (*why), -1 never: no way into that map known (a fight's room) */
int hos_oot_netplay_teleport(Ctx *c, const char *banc, const char **why) {
    const char *start = NULL, *boot = NULL;
    for (unsigned i = 0; !start && i < sizeof oot_destinations / sizeof oot_destinations[0]; i++) {
        const OotDestination *d = &oot_destinations[i];
        if (d->child_banc && !strcmp(d->child_banc, banc)) start = d->child_start, boot = d->child_boot;
        else if (d->adult_banc && !strcmp(d->adult_banc, banc)) start = d->adult_start, boot = d->adult_boot;
    }
    char base[96];
    snprintf(base, sizeof base, "%s", banc);
    char *alt = strstr(base, "_Alternative");
    if (alt && !alt[12]) *alt = 0;
    for (unsigned i = 0; !start && i < sizeof tp_starts / sizeof tp_starts[0]; i++)
        if (!strcmp(tp_starts[i].map, base)) start = tp_starts[i].start, boot = tp_starts[i].boot;
    if (!start) return *why = "no way into that map", -1;
    const uint64_t actor = oot_link_actor();
    if (!actor) return *why = "Link is not there", 0;
    crawl_banc = banc, crawl_start = start, crawl_boot = boot, crawl_go = NULL;
    const int ok = oot_teleport(c, actor, 0);
    crawl_banc = crawl_start = crawl_boot = crawl_go = NULL;
    if (!ok) *why = teleport.why ? teleport.why : "the game did not take the map change";
    return ok;
}
/* ((Triforce) NetPlay's Teleport to: Link put at pos, as Mark / Return put him; 0 not there */
int hos_oot_netplay_put_link(Ctx *c, const float pos[3]) {
#if defined(_WIN32) || defined(__linux__)
    const uint64_t actor = oot_link_actor();
    const uint64_t components = actor ? recomp_load64(c, actor + 624) : 0;
    return components && oot_put_link(c, components, pos);
#else
    (void)c, (void)pos;
    return 0;
#endif
}

void hos_oot_lift_player(Ctx *c, uint64_t actor) {
#if defined(_WIN32) || defined(__linux__)   /* (the debug tools: host/posix has what they call) */
    flight_pose_actor = 0;
    if (recomp_load64(c, actor) != 0x84b45e18ULL) return;
    const uint64_t components = recomp_load64(c, actor + 624);
    const uint64_t movement = components ? recomp_load64(c, components + 800) : 0;
    if (movement < HOS_HEAP_BASE + 0x1d50 || recomp_load64(c, movement + 24) != actor ||
        !hos_oot_is_player(c, movement - 0x1d50)) return;
    {   /* ((Triforce) his model noted for Right handed Link's mirror: host/oot_right_handed.c) */
        void oot_rh_lift(Ctx *c, uint64_t actor);
        oot_rh_lift(c, actor);
    }
    {   /* ((Triforce VR) his bones found for the arms, his head's materials kept hidden in first person: host/vr_body.c) */
        void vr_body_lift(Ctx *c, uint64_t actor);
        vr_body_lift(c, actor);
    }
    void hos_oot_note_link(uint64_t components);   /* host/oot_high_fps.c: his driven body's target above 60 fps (here, in the
                                                     debug tools' block, as the player's other hooks: built on both) */
    hos_oot_note_link(components);
    {   /* ((Triforce) the Skip opening row, host/oot_opening.c: the opening has let Link go, so later events keep their own
           skip. Asked only while one of the opening's requests is the current one, which it never is with the row Off) */
        int hos_oot_opening_armed(void);
        int hos_oot_opening(Ctx *c, int mode);
        if (hos_oot_opening_armed()) {
            const uint64_t events = oot_singleton(c, OOT_EVENTMGR_SLOT);
            if (!(events && recomp_load64(c, events + 104))) hos_oot_opening(c, 3);
        }
    }

    // Link can be updated by different guest workers on successive frames.
    static SRWLOCK cheats_lock = SRWLOCK_INIT;
    if (!TryAcquireSRWLockExclusive(&cheats_lock)) return;
    oot_update_player_cheats(c, actor, components);
    {   /* ((Triforce) the radial menus and the Assignable D-Pad: what the pad read asked of the game (an item on its item button,
           a gear put on, the pouch told), through the game's own setters, here as the Inventory page's edits above; nothing
           queued: one load (host/radial_menu_game.c) */
        void hos_radial_player(Ctx *c);
        hos_radial_player(c);
    }
    void hos_oot_state_tap(uint64_t actor);   /* ((Triforce) the control bridge's copied snapshot and per-connection samples */
    hos_oot_state_tap(actor);
    /* ((Triforce) input recordings, host/input_movie.c) the marks and anchors, and a replay held to them: Link's position
       (+0x31c, as the state tap reads it) after each update; nothing read with nothing recorded or played */
    int hos_input_movie_active(void);
    if (hos_input_movie_active()) {
        int hos_input_movie_link(const float pos[3], float to[3]);
        float pos[3], to[3];
        for (int i = 0; i < 3; i++) {
            const uint32_t bits = (uint32_t)recomp_load32(c, actor + 0x31c + 4 * (uint64_t)i);
            memcpy(&pos[i], &bits, 4);
        }
        if (hos_input_movie_link(pos, to) && !oot_put_link(c, components, to)) {   /* (HOS_INPUT_SYNC: put back) */
            static int said;
            if (!said++) hos_log("input: HOS_INPUT_SYNC: Link's character controller was not found: he is not put back");
        }
    }
    ReleaseSRWLockExclusive(&cheats_lock);
#else
    (void)c;
    (void)actor;
#endif
}

#if defined(_WIN32) || defined(__linux__)   /* (the debug tools: host/posix has what they call) */
static void oot_build_free_view(Ctx *c, uint64_t view, uint64_t out) {
    int rx_option(int id, int otherwise);
    static uint64_t active_view;
    static int64_t last_tick;
    static double eye[3], yaw, pitch;
    const int64_t now = hos_now_ns();
    const int64_t elapsed = now - last_tick;

    if (!view) {
        active_view = 0;
        return;
    }
    if (active_view != view || elapsed > 500000000) {
        double target[3];
        memcpy(eye, A64_PTR(view + 96), sizeof eye);
        memcpy(target, A64_PTR(view + 120), sizeof target);
        const double x = eye[0] - target[0], y = eye[1] - target[1], z = eye[2] - target[2];
        yaw = atan2(x, z);
        pitch = atan2(y, hypot(x, z));
        active_view = view;
        hos_log("cheats: free camera at %.2f %.2f %.2f", eye[0], eye[1], eye[2]);
    }
    last_tick = now;
    DWORD foreground = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
    const double dt = elapsed > 0 && elapsed < 100000000 ? (double)elapsed * 1e-9 : 0;
    const int control = foreground == GetCurrentProcessId() && !rx_option(1, 0);
    int height = 0;
    uint64_t hos_free_camera_input(int *height);
    const uint64_t input = control ? hos_free_camera_input(&height) : 0;
    if (control) {
        yaw -= 1.6 * dt * (int16_t)(input >> 32) / 32767.0;
        pitch -= 1.2 * dt * (int16_t)(input >> 48) / 32767.0;
        pitch = fmax(-1.55, fmin(1.55, pitch));
    }
    const double sy = sin(yaw), cy = cos(yaw), sp = sin(pitch), cp = cos(pitch);
    const double axes[3][3] = {{cy, 0, -sy}, {-sp * sy, cp, -sp * cy}, {cp * sy, sp, cp * cy}};
    if (control) {
        const double step = dt * (GetAsyncKeyState(VK_CONTROL) < 0 ? 30.0 : 8.0);
        const double right = (int16_t)input / 32767.0;
        const double forward = (int16_t)(input >> 16) / 32767.0;
        const int key_height = (GetAsyncKeyState(VK_PRIOR) < 0) - (GetAsyncKeyState(VK_NEXT) < 0);
        eye[1] += step * (key_height ? key_height : height);
        for (int i = 0; i < 3; i++)
            eye[i] += step * (right * axes[0][i] - forward * axes[2][i]);
    }
    for (int row = 0; row < 3; row++) {
        const double *axis = axes[row];
        const float values[4] = {(float)axis[0], (float)axis[1], (float)axis[2],
            (float)-(axis[0] * eye[0] + axis[1] * eye[1] + axis[2] * eye[2])};
        for (int col = 0; col < 4; col++) {
            uint32_t bits;
            memcpy(&bits, &values[col], sizeof bits);
            recomp_store32(c, out + (row * 4 + col) * 4, bits);
        }
    }
}
#endif

/* ((Triforce) NetPlay's Rebirth (host/oot_death.c): Link's body hidden, the fairy flown from above where he fell, the camera
   3 m behind it and a little above, its turn the right stick's; the fairy drawn where the camera looks (vk_menu.cpp) */
extern volatile float hos_wide_ratio;
static volatile int fairy_flying;
static volatile float fairy_at[3];
/* (host/netplay.c: our fairy where it is, 1 while it flies) */
int hos_oot_fairy_pos(float out[3]) {
    if (!fairy_flying) return 0;
    for (int i = 0; i < 3; i++) out[i] = fairy_at[i];
    return 1;
}
/* ((Triforce) the gameplay view as it was last made (its 3x4 world-to-camera rows, hos_oot_free_view) and its vertical angle
   (host/oot_fov.c): a point of the world onto the picture, x and y 0 to 1 from the top left, and its distance (1; 0 behind
   the camera or no view lately) */
static float play_view[12];
static volatile int64_t play_view_at;
extern volatile float hos_play_fov;
int hos_play_project(const float p[3], float out[3]) {
    if (hos_now_ns() - play_view_at > 500000000LL || !(hos_play_fov > 0.05f)) return 0;
    float v[12];
    memcpy(v, play_view, sizeof v);
    const float x = v[0] * p[0] + v[1] * p[1] + v[2] * p[2] + v[3], y = v[4] * p[0] + v[5] * p[1] + v[6] * p[2] + v[7],
                z = v[8] * p[0] + v[9] * p[1] + v[10] * p[2] + v[11];
    if (z > -0.1f) return 0;
    const float t = tanf(hos_play_fov * 0.5f), aspect = hos_wide_ratio > 0 ? hos_wide_ratio : 16.0f / 9.0f;
    out[0] = 0.5f + 0.5f * x / (-z * t * aspect), out[1] = 0.5f - 0.5f * y / (-z * t), out[2] = -z;
    return 1;
}
/* ((Triforce) the Rebirth fairy's ray (host/oot_fairy_move.h): Havok's own ray cast in the game's physics world,
   hknpWorld::castRay (the world's vtable + 0x448: the query, a collector), its query as the game's AI ray nodes make it
   (f_804e9cc0) but with a filter of ours. The game's (the layer's + 0x138, at the query's + 0x08: asked at the broadphase (its
   vtable + 0x28) and for each body (+ 0x30, f_80253750)) takes the query's user data for the node that asked, and reads each hit
   body's owner's + 0x150, which a fallen Link's ragdoll did not have (12-17 lab fairy-c: the game's crash on the first ray down;
   fairy-d: with no node). Ours says yes to everything (each slot a `mov w0, #1; ret`, f_800219f0); what a hit body is to the
   fairy is fairy_body_kind's. A body passed through: the ray again from 2 cm beyond it, at most twelve times. The water (a body
   of no actor's) is met from above, so the fairy skims it and its camera stays out of it; from under it a ray meets it at once
   (12-17 lab fairy-l), so a fairy under water moves freely until it is out.
   The query: +0x00 the layer's + 0xf0, +0x08 the filter, +0x10 the material 0xffff, +0x14 the filter info 0, +0x18 the user
   data 0, +0x20 0x00fb0001, +0x28 the flags (0; 8, the AI nodes' own unless asked otherwise, also hits from inside: from inside
   Link's fallen body it met each of his parts, 12-17 lab fairy-n), +0x40 the start (doubles), +0x60 the way (doubles; w 1, the
   most of it), +0x80 its inverse (floats, 3.4e38 for a 0; w its length). The collector is Havok's closest-hit one (its vtable
   through the GOT at 0x84cbf440, + 0x10; its reset at + 0x28), set up as the nodes' own cast (f_804e9c00) sets it; its hit at
   + 0x20: the normal at +0x00, the place (doubles) at +0x10, the share (double) at +0x28. The world: [[[0x84c9df00]] + 0xc0]
   the physics' layers, + 0xc8 + 8 x layer one's, its hknpWorld at + 0xe0. On the game's thread at the gameplay camera's matrix
   (a ModuleSystem worker), the query, collector and filter below the game's own stack. HOS_FAIRY_WALLS=0: through walls as
   before; HOS_FAIRY_RAY_LAYER and HOS_FAIRY_RAY_INSIDE=1 (flags 8) for the lab; HOS_FAIRY_PROBE=1: its place, rays and hits
   each second, the first bodies it meets, and at the start its floor and, over water, a fairy brought up out of it */
#define FAIRY_CLOSEST_HIT_GOT 0x84cbf440ULL
#define FAIRY_PHYSICS_GOT 0x84c9df00ULL
#define FAIRY_OWNER_INFO_GOT 0x84cd79a0ULL   /* (the usual owner's + 0x88: its + 0x150 read in place, as the game's filter does) */
#define FAIRY_SAY_YES 0x800219f0ULL          /* (mov w0, #1; ret) */
static int fairy_rays, fairy_hits, fairy_passed;   /* (this flight's: HOS_FAIRY_PROBE's lines) */
static uint32_t fairy_last_id;   /* (the body of the last ray's hit, and what it is: HOS_FAIRY_PROBE's lines) */
static int fairy_last_kind, fairy_in_water;
static int fairy_probe(void) {
    static int on = -1;
    if (on < 0) on = getenv("HOS_FAIRY_PROBE") != NULL;
    return on;
}
static int fairy_heap(uint64_t a, uint64_t n) {
    return a >= HOS_HEAP_BASE && a - HOS_HEAP_BASE < hos_heap_size && n <= hos_heap_size - (a - HOS_HEAP_BASE);
}
static uint64_t fairy_call(Ctx *c, uint64_t fn, uint64_t sp, uint64_t a0, uint64_t a1, uint64_t a2) {
    const A64Fn f = fn ? a64_lookup(fn) : NULL;
    if (!f) return ~0ULL;
    const Ctx saved = *c;
    c->x[31] = sp, c->x[0] = a0, c->x[1] = a1, c->x[2] = a2;
    f(c);
    const uint64_t r = c->x[0];
    *c = saved;
    return r;
}
/* (what a hit body is to the fairy, the first ones named: 0 solid, 1 passed through, 2 of no actor's (the water's). The hit names
   its body (+0x58, the whole id: its serial in the top byte) and the body's user data (+0x78), the owner Phive gave it (a
   record's + 0xb8, host/vr_physics.c). Passed through: an owner whose info, as the game's filter takes it (in place at + 0x150
   for the usual kind, its + 0x88 otherwise), is none (a ragdoll's, 12-17 lab fairy-c), or has + 0xb bit 3 (not for queries), or
   the layer (the word at + 8, bits 0-5) of Link's own body, 3 (12-17 lab fairy-h: his fallen body under the fairy and behind its
   camera, layer words 0x1883 and 0x1643; the cavern's walls and floors were layers 6, 7, 8 and 14). No owner: the water's
   (12-17 lab fairy-k, Zora's Domain) */
static int fairy_body_kind(Ctx *c, uint64_t world, uint64_t hit, uint64_t sp) {
    const uint32_t id = (uint32_t)recomp_load32(c, hit + 0x58);
    uint64_t owner = recomp_load64(c, hit + 0x78);
    if (!fairy_heap(owner, 0x158)) {   /* (else its record's) */
        const uint64_t vt = recomp_load64(c, world), rec = vt ? fairy_call(c, recomp_load64(c, vt + 0x118), sp, world, id, 0) : 0;
        owner = rec != ~0ULL && fairy_heap(rec, 0xc0) ? recomp_load64(c, rec + 0xb8) : 0;
    }
    const uint64_t owner_vt = fairy_heap(owner, 0x158) ? recomp_load64(c, owner) : 0;
    uint64_t info = 0;
    if (owner_vt) {
        const uint64_t get = recomp_load64(c, owner_vt + 0x88);
        info = get == recomp_load64(c, FAIRY_OWNER_INFO_GOT) ? recomp_load64(c, owner + 0x150) : fairy_call(c, get, sp, owner, 0, 0);
        if (info == ~0ULL || !fairy_heap(info, 0x30)) info = 0;
    }
    const uint32_t layer = info ? (uint32_t)recomp_load32(c, info + 8) : 0;
    const int kind = !owner_vt ? 2 : !info || (recomp_load8(c, info + 0xb) & 8) || (layer & 0x3f) == 3 ? 1 : 0;
    if (fairy_probe()) {
        static uint32_t named[16];
        static int n_named;
        int seen = 0;
        for (int i = 0; i < n_named; i++) seen |= named[i] == id;
        if (!seen && n_named < 16)
            named[n_named++] = id, hos_log("netplay death: the fairy met body %#x: owner %#llx%s, layer word %#x%s", id, (unsigned long long)owner,
                                           owner_vt ? "" : " (none: water)", layer, kind == 1 ? ": passed through" : "");
    }
    return kind;
}
static int fairy_ray(void *ctx, const double from[3], const double to[3], double *share, double normal[3]) {
    static int off = -1, layer, inside;
    if (off < 0) {
        const char *e = getenv("HOS_FAIRY_WALLS");
        off = e && e[0] == '0';
        e = getenv("HOS_FAIRY_RAY_LAYER"), layer = e ? atoi(e) & 1 : 0;
        e = getenv("HOS_FAIRY_RAY_INSIDE"), inside = e && e[0] == '1';
        hos_log("netplay death: the fairy %s (Havok's ray cast, layer %d%s)",
                off ? "flies through walls (HOS_FAIRY_WALLS=0)" : "keeps off walls", layer, inside ? ", hits from inside (flags 0)" : "");
    }
    if (off) return 0;
    Ctx *c = (Ctx *)ctx;
    const uint64_t got = recomp_load64(c, FAIRY_PHYSICS_GOT), physics = got ? recomp_load64(c, got) : 0;
    const uint64_t layers = fairy_heap(physics, 0xc8) ? recomp_load64(c, physics + 0xc0) : 0;
    const uint64_t obj = fairy_heap(layers, 0xd8) ? recomp_load64(c, layers + 0xc8 + 8 * (uint64_t)layer) : 0;
    const uint64_t world = fairy_heap(obj, 0x140) ? recomp_load64(c, obj + 0xe0) : 0;
    const uint64_t world_vt = fairy_heap(world, 8) ? recomp_load64(c, world) : 0;
    const uint64_t cast_at = world_vt ? recomp_load64(c, world_vt + 0x448) : 0;
    const uint64_t coll_vt = recomp_load64(c, FAIRY_CLOSEST_HIT_GOT), reset_at = coll_vt ? recomp_load64(c, coll_vt + 0x28) : 0;
    if (!cast_at || !reset_at) return 0;   /* (no physics now: a map loading) */
    const uint64_t frame = (c->x[31] - 0x800) & ~0x3fULL, query = frame + 0x200, coll = frame + 0x300, yes = frame + 0x480;
    {   /* (our filter: its vtable just after it, every slot a yes) */
        const uint64_t table = yes + 0x10, say_yes = FAIRY_SAY_YES;
        memcpy(A64_PTR(yes), &table, 8);
        for (int i = 0; i < 24; i++) memcpy(A64_PTR(table + 8 * (uint64_t)i), &say_yes, 8);
    }
    double start[3] = {from[0], from[1], from[2]};
    const double way[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
    const double full = sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
    double done = 0;   /* (of the whole ray: passed through before this cast) */
    if (!(full > 1e-6)) return 0;
    for (int pass = 0; pass < 13; pass++) {   /* (Link's fallen body: a dozen parts about where the fairy starts) */
        const double k = 1 - done;   /* (what is left of it) */
        const double w[3] = {way[0] * k, way[1] * k, way[2] * k};
        memset(A64_PTR(query), 0, 0xa0), memset(A64_PTR(coll), 0, 0x100);
        const uint64_t first = recomp_load64(c, obj + 0xf0), material = 0xffff, user = 0;
        const uint32_t kind = 0x00fb0001, flags = inside ? 8 : 0;
        memcpy(A64_PTR(query), &first, 8), memcpy(A64_PTR(query + 0x08), &yes, 8);
        memcpy(A64_PTR(query + 0x10), &material, 8), memcpy(A64_PTR(query + 0x18), &user, 8);
        memcpy(A64_PTR(query + 0x20), &kind, 4), memcpy(A64_PTR(query + 0x28), &flags, 4);
        const double origin[4] = {start[0], start[1], start[2], 0}, dir[4] = {w[0], w[1], w[2], 1.0};
        memcpy(A64_PTR(query + 0x40), origin, sizeof origin), memcpy(A64_PTR(query + 0x60), dir, sizeof dir);
        float inv[4];
        for (int i = 0; i < 3; i++) {
            const float d = (float)w[i];
            inv[i] = (fpclassify(d) == FP_ZERO || fpclassify(d) == FP_SUBNORMAL) ? 3.40282e38f : 1.0f / d;
        }
        inv[3] = (float)(full * k);
        memcpy(A64_PTR(query + 0x80), inv, sizeof inv);
        const uint64_t table = coll_vt + 0x10, early = 0x43effffe00000000ULL, none = 0xffff;
        memcpy(A64_PTR(coll), &table, 8), memcpy(A64_PTR(coll + 0x10), &early, 8);
        memcpy(A64_PTR(coll + 0x68), &none, 8), memcpy(A64_PTR(coll + 0x90), &none, 8);
        fairy_call(c, reset_at, frame, coll, 0, 0);
        fairy_call(c, cast_at, frame, world, query, coll);
        fairy_rays++;
        if (!recomp_load32(c, coll + 0xc)) return 0;
        double s;
        memcpy(&s, A64_PTR(coll + 0x20 + 0x28), sizeof s);
        if (!isfinite(s)) return 0;
        s = fmin(1.0, fmax(0.0, s));
        const double at = done + s * k;   /* (of the whole ray) */
        fairy_last_id = (uint32_t)recomp_load32(c, coll + 0x20 + 0x58);
        const int body = fairy_last_kind = fairy_body_kind(c, world, coll + 0x20, frame);
        if (body == 2 && s * k * full < 1e-3) {   /* (under the water: met at once from under it, so free until out of it) */
            fairy_in_water++;
            return 0;
        }
        if (pass < 12 && body == 1) {
            fairy_passed++;
            done = fmin(1.0, at + 0.02 / full);
            if (done >= 1.0) return 0;
            for (int i = 0; i < 3; i++) start[i] = from[i] + way[i] * done;
            continue;
        }
        float n[3];
        memcpy(n, A64_PTR(coll + 0x20), sizeof n);
        for (int i = 0; i < 3; i++) normal[i] = isfinite(n[i]) ? n[i] : 0;
        *share = at;
        fairy_hits++;
        return 1;
    }
    return 0;
}static int oot_fairy_view(Ctx *c, uint64_t view, uint64_t out) {
    int hos_oot_fairy_input(double in[4], int *up, int *fast);
    uint64_t oot_link_actor(void);
    int oot_link_pos(float xyz[3]);
    void oot_hide_link(uint64_t actor);
    static int flying;
    static double pos[3], yaw, pitch, cam_d;
    static int64_t last, began, probe_at;
    double in[4];
    int up = 0, fast = 0;
    if (!hos_oot_fairy_input(in, &up, &fast)) return fairy_flying = flying = 0;
    const uint64_t actor = oot_link_actor();
    const int64_t now = hos_now_ns();
    if (!flying) {
        float feet[3];
        double eye[3], target[3];
        memcpy(eye, A64_PTR(view + 96), sizeof eye), memcpy(target, A64_PTR(view + 120), sizeof target);
        yaw = atan2(eye[0] - target[0], eye[2] - target[2]), pitch = 0.25;
        if (!oot_link_pos(feet)) memcpy(feet, (float[3]){(float)target[0], (float)target[1], (float)target[2]}, sizeof feet);
        pos[0] = feet[0], pos[1] = feet[1] + 1.0, pos[2] = feet[2], flying = 1, last = began = now;
        cam_d = -1, fairy_rays = fairy_hits = fairy_passed = fairy_in_water = 0, probe_at = now;
        hos_log("netplay death: the fairy from %.2f %.2f %.2f", pos[0], pos[1], pos[2]);
        if (fairy_probe()) {
            const double down[3] = {pos[0], pos[1] - 5.0, pos[2]};
            double share = 1, n[3] = {0, 0, 0};
            if (fairy_ray(c, pos, down, &share, n)) {
                hos_log("netplay death: the fairy's ray down: a floor %.2f m below (normal %.2f %.2f %.2f, body %#x)", share * 5.0, n[0], n[1], n[2], fairy_last_id);
                const double floor_y = pos[1] - share * 5.0, under[3] = {pos[0], floor_y - 1.0, pos[2]}, over[3] = {pos[0], floor_y + 1.0, pos[2]};
                const int water = fairy_last_kind == 2;
                double s2 = 1, n2[3] = {0, 0, 0};
                if (fairy_ray(c, under, over, &s2, n2))
                    hos_log("netplay death: the fairy's ray up from 1 m under it: a hit %.2f m up (normal %.2f %.2f %.2f, body %#x)", s2 * 2.0, n2[0], n2[1], n2[2], fairy_last_id);
                else hos_log("netplay death: the fairy's ray up from 1 m under it: nothing");
                if (water) {   /* (a fairy 1 m under that water, moved 2 m up: out of it) */
                    double t[3] = {pos[0], floor_y - 1.0, pos[2]};
                    const double up2[3] = {0, 2.0, 0};
                    oot_fairy_move(fairy_ray, c, t, up2);
                    hos_log("netplay death: a fairy 1 m under that water, moved 2 m up, ends %.2f m above it", t[1] - floor_y);
                }
            } else hos_log("netplay death: the fairy's ray down: nothing within 5 m");
        }
    }
    const double dt = now - last > 0 && now - last < 100000000 ? (now - last) * 1e-9 : 0;
    last = now;
    const double dz = 0.15;
    const double rx = fabs(in[2]) > dz ? in[2] : 0, ry = fabs(in[3]) > dz ? in[3] : 0, lx = fabs(in[0]) > dz ? in[0] : 0,
                 ly = fabs(in[1]) > dz ? in[1] : 0;
    yaw -= 2.2 * dt * rx, pitch = fmax(-1.2, fmin(1.3, pitch - 1.5 * dt * ry));
    const double speed = (fast ? 14.0 : 3.0) * dt, sy = sin(yaw), cy = cos(yaw);
    {   /* (ahead: the way the camera looks, its height too; aside level; along what it meets: host/oot_fairy_move.h) */
        const double cp0 = cos(pitch), sp0 = sin(pitch);
        const double move[3] = {speed * (lx * cy - ly * cp0 * sy), speed * -ly * sp0, speed * (-lx * sy - ly * cp0 * cy)};
        oot_fairy_move(fairy_ray, c, pos, move);
        (void)up;
    }
    if (actor) oot_hide_link(actor);
    /* (a fairy's float: 10 cm up and down every 0.6 s, rising in a third of it and falling in the rest; the camera with it, never
       added to where it flies) */
    const double ph = fmod((now - began) * 1e-9 / 0.6, 1.0), PI_ = 3.14159265358979;
    const double bob = ph < 1.0 / 3 ? -0.10 * cos(PI_ * ph * 3) : 0.10 * cos(PI_ * (ph - 1.0 / 3) * 1.5);
    const double at[3] = {pos[0], pos[1] + bob, pos[2]};
    for (int i = 0; i < 3; i++) fairy_at[i] = (float)at[i];
    fairy_flying = 1;
    /* (the camera: behind the fairy along the yaw, raised by the pitch; brought in before a wall comes between them) */
    const double dist = 3.0, cp = cos(pitch), sp = sin(pitch);
    double eye[3] = {at[0] + dist * cp * sy, at[1] + dist * sp + 0.4, at[2] + dist * cp * cy};
    {   /* (its room measured from where the fairy flies, not its float: the float's 10 cm moved a grazing wall's hit up and down,
           and the camera with it, 12-17 lab fairy-q) */
        const double v[3] = {eye[0] - at[0], eye[1] - at[1], eye[2] - at[2]}, full = oot_fairy_len(v);
        const double eye_still[3] = {pos[0] + v[0], pos[1] + v[1], pos[2] + v[2]};
        cam_d = oot_fairy_camera_ease(cam_d, oot_fairy_camera_room(fairy_ray, c, pos, eye_still), dt);
        if (full > 1e-6)
            for (int i = 0; i < 3; i++) eye[i] = at[i] + v[i] / full * cam_d;
    }
    if (fairy_probe() && now - probe_at >= 1000000000LL)
        probe_at = now, hos_log("netplay death: the fairy at %.2f %.2f %.2f, the camera %.2f m back: %d rays, %d hits, %d passed through, "
                                "%d in water (sticks %.2f %.2f %.2f %.2f)", pos[0], pos[1], pos[2], cam_d, fairy_rays, fairy_hits, fairy_passed,
                                fairy_in_water, in[0], in[1], in[2], in[3]);
    const double fx = at[0] - eye[0], fy = at[1] - eye[1], fz = at[2] - eye[2];
    const double vyaw = atan2(-fx, -fz), vpitch = atan2(-fy, hypot(fx, fz));
    const double s1 = sin(vyaw), c1 = cos(vyaw), s2 = sin(vpitch), c2 = cos(vpitch);
    const double axes[3][3] = {{c1, 0, -s1}, {-s2 * s1, c2, -s2 * c1}, {c2 * s1, s2, c2 * c1}};
    for (int row = 0; row < 3; row++) {
        const double *axis = axes[row];
        const float values[4] = {(float)axis[0], (float)axis[1], (float)axis[2],
            (float)-(axis[0] * eye[0] + axis[1] * eye[1] + axis[2] * eye[2])};
        for (int col = 0; col < 4; col++) {
            uint32_t bits;
            memcpy(&bits, &values[col], sizeof bits);
            recomp_store32(c, out + (row * 4 + col) * 4, bits);
        }
    }
    return 1;
}

void hos_oot_free_view(Ctx *c, uint64_t view) {
#if defined(_WIN32) || defined(__linux__)   /* (the debug tools: host/posix has what they call) */
    int rx_option(int id, int otherwise);
    if (!view || recomp_load64(c, view) != 0x84c18a88ULL) return;

    // Camera zero supplies the gameplay view. The same matrix routine also serves other cameras.
    if (oot_gameplay_view(c) != view) return;

    static SRWLOCK lock = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&lock);
    const int enabled = rx_option(HOS_OPT_CHEAT_CAMERA, 0);
    if (!oot_fairy_view(c, view, view + 8)) oot_build_free_view(c, enabled ? view : 0, view + 8);
    for (int i = 0; i < 12; i++) {   /* (as it is now: hos_play_project) */
        const uint32_t bits = (uint32_t)recomp_load32(c, view + 8 + 4 * (uint64_t)i);
        memcpy(&play_view[i], &bits, 4);
    }
    play_view_at = hos_now_ns();
    ReleaseSRWLockExclusive(&lock);
#else
    (void)c;
    (void)view;
#endif
}

float hos_aspect_ratio = 0;   /* (the window's default shape: host/display.c) */
/* (Triforce, after NX2navi's game_aspect) The Insert menu's Ultrawide row (ultrawide= in the options file, of options_version
   version) as the picture's shape, width over height, 0 for the game's own 16:9: 0 the game's own, 1 a fixed 16:10, 2 a fixed
   21:9 (64:27), 3 a fixed 32:9 (gpu/vk/ultrawide_rows.h). The fixed ones are for a window, or for a screen of that shape; a
   screen of another shape shows the picture between black bars. A file from before options_version 6 whose row is 1 had the
   main monitor's shape (screen_w x screen_h), no longer a choice: the shape nearest it. A value past the row is its nearest
   end, as the menu reads it (gpu/vk/vk_menu.cpp) */
static float ultrawide_ratio(int row, int version, int screen_w, int screen_h) {
    return ultrawide_row_ratio(ultrawide_row_read(row, version, screen_w, screen_h));
}
/* (nx2/oot_wide.py) read by the widescreen patches in the game's code; 0: the game's own 16:9 */
volatile uint64_t hos_wide_out, hos_wide_scene;
/* (nx2/oot_native_resolution.py) mode 1's scene base scale 1.0 instead of 0.8: Resolution 100% (host/nn_vi.c keeps it current),
   HOS_SCENE_NATIVE=0/1 over it */
volatile int hos_native_scene;
volatile int hos_fix_res;   /* (nx2/oot_native_resolution.py's cached-scale refresh: HOS_FIX_RES=1; #849's fixed-scale patch does it by default) */
volatile float hos_wide_ratio, hos_wide_squeeze, hos_wide_margin;
volatile uint32_t hos_wide_keep_mask = 0xf;   /* (nx2/oot_wide.py KEEP_VTABLES: the screens that keep the whole picture, a bit each; MkwVkHost.wide_menus) */
/* (nx2/oot_occlusion.py) read by the game's code where it decides to make occlusion queries: 1, none (HOOKSHOT_OCCLUSION_OFF=1) */
volatile int hos_occlusion_off;
static void occlusion_switch(void) {
    const char *e = getenv("HOOKSHOT_OCCLUSION_OFF");
    hos_occlusion_off = e && e[0] == '1';
    if (hos_occlusion_off) hos_log("occlusion off: the game makes no occlusion queries (HOOKSHOT_OCCLUSION_OFF=1)");
}
/* (hookshot, issue 1241) The game needs about 10 GB of memory and swap together (the page file on Windows): on 8 GB of RAM
   and no swap it closed before the title with no word of why, and adding swap let it play. Below that, the log says so and
   a message says it once at boot; the game starts anyway. The text, or 0 when there is enough */
#define HOS_MEMORY_NEEDED_MB 10240ull
/* unified GPU memory: begin */
#if defined(__linux__) && !defined(_WIN32)
/* ((Triforce, 12-08) An AMD APU (a BC-250, a handheld) shares its RAM with the GPU: the BIOS keeps a part of it for the GPU (its
   "UMA frame buffer"), and Linux reports only the rest as RAM (a BC-250's player: 7.2 GiB of RAM with 8 GiB kept, the notice
   below at every start although the game ran). That part is memory the board has, so it counts toward the floor; a discrete
   card's own memory is not system memory and never counts. The kernel says which card is an APU through the amdgpu render
   node's device-info query (Mesa's is_apu: AMDGPU_IDS_FLAGS_FUSION), and how much it keeps through sysfs
   (mem_info_vram_total). Anything that can't be read counts for nothing: the warning stays. The query is written out here
   (its layout checked against libdrm's header by tests/test_low_memory_notice.py where it is there) so the build needs no
   libdrm */
#ifndef HOS_DRM_SYSFS
#define HOS_DRM_SYSFS "/sys/class/drm"
#define HOS_DRM_DEV "/dev/dri"
#define HOS_DRM_IOCTL ioctl
#endif
struct hos_amdgpu_info { uint64_t return_pointer; uint32_t return_size, query; uint32_t unused[4]; };   /* (drm_amdgpu_info) */
#define HOS_AMDGPU_INFO_REQUEST _IOW('d', 0x40 + 0x05, struct hos_amdgpu_info)   /* (DRM_IOCTL_AMDGPU_INFO) */
#define HOS_AMDGPU_DEV_INFO_QUERY 0x16   /* (AMDGPU_INFO_DEV_INFO) */
#define HOS_AMDGPU_FLAGS_AT 136          /* (where drm_amdgpu_info_device's ids_flags is) */
#define HOS_AMDGPU_FUSION 1ull           /* (AMDGPU_IDS_FLAGS_FUSION: an APU) */
static int amd_apu_node(const char *node) {
    char path[320];
    snprintf(path, sizeof path, HOS_DRM_DEV "/%s", node);
    const int fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0) return 0;
    unsigned char info[HOS_AMDGPU_FLAGS_AT + 8] = {0};   /* (the kernel copies what fits) */
    struct hos_amdgpu_info request = {.return_pointer = (uintptr_t)info, .return_size = sizeof info, .query = HOS_AMDGPU_DEV_INFO_QUERY};
    const int ok = HOS_DRM_IOCTL(fd, HOS_AMDGPU_INFO_REQUEST, &request) == 0;
    close(fd);
    uint64_t flags;
    memcpy(&flags, info + HOS_AMDGPU_FLAGS_AT, sizeof flags);
    return ok && (flags & HOS_AMDGPU_FUSION);
}
static unsigned long long drm_file_number(const char *node, const char *file, int base) {
    char path[400], text[64] = "";
    snprintf(path, sizeof path, HOS_DRM_SYSFS "/%s/device/%s", node, file);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    if (!fgets(text, sizeof text, f)) text[0] = 0;
    fclose(f);
    return strtoull(text, NULL, base);
}
/* (MB: the largest the APUs keep, 0 when there is none) */
static unsigned long long shared_gpu_mb(void) {
    DIR *dir = opendir(HOS_DRM_SYSFS);
    if (!dir) return 0;
    unsigned long long best = 0;
    for (const struct dirent *e; (e = readdir(dir));) {
        if (strncmp(e->d_name, "renderD", 7) || drm_file_number(e->d_name, "vendor", 16) != 0x1002) continue;
        const unsigned long long mb = drm_file_number(e->d_name, "mem_info_vram_total", 10) >> 20;
        if (mb > best && amd_apu_node(e->d_name)) best = mb;
    }
    closedir(dir);
    return best;
}
#endif
/* unified GPU memory: end */
static int memory_notice_text(unsigned long long ram_mb, unsigned long long swap_mb, char *out, size_t cap) {
    /* ((Triforce, 11-18) and no swap at all below 40 GB of memory: a player's PC of 32 GB with Windows' page file off
       crashed as every save loaded, 17 "commit ... failed (error 1455)" before it: the game's own memory and the
       renderer's reach about 21 GB there, and without a page file the other programs' share counts against the same
       limit. With the page file back on it played (#bug-tracker 11-18) */
    if (swap_mb == 0 && ram_mb < 40960ull) {
        snprintf(out, cap,
                 "This PC has %.1f GB of memory and no swap (the page file on Windows is turned off). Loading a save the game "
                 "uses about 21 GB, and without a page file Windows can run out and the game closes.\n\nOn Windows: search "
                 "\"Adjust the appearance and performance of Windows\", Advanced, Virtual memory: Change, tick \"Automatically "
                 "manage paging file size for all drives\", then restart the PC. It starts now anyway.",
                 ram_mb / 1024.0);
        return 1;
    }
#if defined(__linux__) && !defined(_WIN32)
    /* ((Triforce, 11-24, after Source A's) On Linux below that much physical RAM too, whatever the swap: swap can keep a
       small PC from running out without keeping it responsive. Not a promise that 10 GB is enough */
    if (ram_mb < HOS_MEMORY_NEEDED_MB) {
        snprintf(out, cap,
                 "This PC has %.1f GB of RAM and %.1f GB of swap. Triforce recommends 16 GB of RAM or more; the game alone can "
                 "use more than 13 GB.\n\nSwap can prevent an out-of-memory exit, but heavy swapping can make the game and the "
                 "desktop unresponsive. Close other programs before playing. More swap is not a replacement for RAM. The game "
                 "starts anyway.",
                 ram_mb / 1024.0, swap_mb / 1024.0);
        return 1;
    }
#endif
    if (ram_mb + swap_mb >= HOS_MEMORY_NEEDED_MB) return 0;
    snprintf(out, cap,
             "This PC has %.1f GB of memory and %.1f GB of swap (the page file on Windows). The game needs about %llu GB of the "
             "two together; with less it can close by itself while it loads.\n\nClose other programs, or add swap (on Windows: "
             "let it manage the page file's size), then start the game again. It starts now anyway.",
             ram_mb / 1024.0, swap_mb / 1024.0, HOS_MEMORY_NEEDED_MB / 1024);
    return 1;
}
#ifndef A64_MEM_ZERO
static void memory_notice(void) {
    unsigned long long ram = 0, swap = 0, gpu = 0;   /* (MB; (Triforce, 12-08) gpu: what an APU keeps for itself, counted with the RAM) */
#ifdef _WIN32
    MEMORYSTATUSEX m = {sizeof m};
    if (!GlobalMemoryStatusEx(&m)) return;
    ram = m.ullTotalPhys >> 20;
    swap = m.ullTotalPageFile > m.ullTotalPhys ? (m.ullTotalPageFile - m.ullTotalPhys) >> 20 : 0;   /* (the commit limit: RAM and page file) */
#elif defined(__linux__)
    struct sysinfo si;
    if (sysinfo(&si)) return;
    ram = ((unsigned long long)si.totalram * si.mem_unit) >> 20, swap = ((unsigned long long)si.totalswap * si.mem_unit) >> 20;
    gpu = shared_gpu_mb();
#else
    return;
#endif
#ifdef _WIN32
    /* ((Triforce, 11-26) the last session reached Windows' commit limit (mkw_glue.c hos_commit_limit_mark): said now, once,
       before play, with this PC's RAM and page file. Its marker is removed when said (a lab run, headless, leaves it) */
    {
        char mark[MAX_PATH];
        const DWORD len = hos_game_path_a(mark, MAX_PATH);
        char *slash = len ? strrchr(mark, '\\') : NULL;
        if (slash) {
            snprintf(slash + 1, (size_t)(mark + MAX_PATH - slash - 1), "triforce_commit_limit.txt");
            FILE *f = fopen(mark, "r");
            if (f) {
                fclose(f);
                hos_log("boot: the last session reached Windows' commit limit (%llu MB of memory, %llu MB of page file): said "
                        "once now (%s)", ram, swap, mark);
                if (!getenv("HOS_HEADLESS")) {
                    char said[900];
                    snprintf(said, sizeof said,
                             "The last time Triforce ran, Windows ran out of memory for it: this PC's RAM (%.1f GB) and page file "
                             "(%.1f GB) were full. That is what closed or froze the game.\n\nTo fix it, let Windows size the page "
                             "file: search \"Adjust the appearance and performance of Windows\", Advanced tab, Virtual memory: "
                             "Change, tick \"Automatically manage paging file size for all drives\", OK, then restart the PC. "
                             "Closing other programs while playing helps too.",
                             ram / 1024.0, swap / 1024.0);
                    MessageBoxA(NULL, said, "Triforce: out of memory last time", MB_OK | MB_ICONWARNING);
                    remove(mark);
                }
            }
        }
    }
#endif
    char text[768], counted[96] = "";
    if (gpu) snprintf(counted, sizeof counted, ", %llu MB the GPU keeps for itself (counted)", gpu);
    if (!memory_notice_text(ram + gpu, swap, text, sizeof text)) {
        hos_log("boot: %llu MB of memory, %llu MB of swap%s", ram, swap, counted);
        return;
    }
    if (swap == 0 && ram + gpu + swap >= HOS_MEMORY_NEEDED_MB)   /* ((Triforce, 11-18) memory_notice_text's no-swap case) */
        hos_log("boot: NO PAGE FILE: %llu MB of memory%s, 0 MB of swap: loading a save can run out of memory (error 1455)", ram, counted);
#if defined(__linux__) && !defined(_WIN32)
    else if (ram + gpu < HOS_MEMORY_NEEDED_MB) {   /* ((Triforce, 11-24) memory_notice_text's Linux case: physical RAM, whatever the swap */
        if (gpu) {   /* ((Triforce, 12-08) what was counted, in the message too */
            const size_t used = strlen(text);
            snprintf(text + used, sizeof text - used, "\n\nThat counts the %.1f GB the integrated GPU keeps for itself (the BIOS's "
                     "video memory setting) with the %.1f GB of RAM Linux reports.", gpu / 1024.0, ram / 1024.0);
        }
        hos_log("boot: LOW MEMORY: %llu MB of memory, %llu MB of swap%s; below %llu MB of physical RAM: heavy swapping can make the "
                "game and the desktop unresponsive (16 GB of RAM or more recommended)", ram, swap, counted, HOS_MEMORY_NEEDED_MB);
    }
#endif
    else
        hos_log("boot: LOW MEMORY: %llu MB of memory, %llu MB of swap, below the ~%llu MB the game needs", ram, swap, HOS_MEMORY_NEEDED_MB);
    if (getenv("HOS_HEADLESS")) return;
#ifndef _WIN32
    int hos_sdl_load(void);
    hos_sdl_load();   /* (host/posix MessageBoxA shows it through the SDL already loaded) */
#endif
    MessageBoxA(NULL, text, "Triforce", MB_OK | MB_ICONWARNING);
}
#endif
#ifdef _WIN32
/* (hookshot) On laptops with two GPUs, the drivers run a program on the dedicated one when it exports these (NVIDIA Optimus, AMD
   PowerXpress): without them a laptop could put the game on its integrated GPU, 5 fps (issue 176) */
__declspec(dllexport) unsigned long NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;

/* (hookshot) The game's paths are UTF-8 char strings through Windows' A functions and fopen: its manifest (nx2/win_manifest.py)
   makes the process's code page UTF-8, from Windows 10 1903 on. Before that, or with the manifest missing, those take the system's
   ANSI code page, and a folder name it cannot spell (Japanese on a Western Windows, an emoji) comes back as "?": nothing opens and
   the game closed with no window and no log. The exe's own path through GetModuleFileNameA must name the exe (a name past MAX_PATH
   bytes fails the same way); when it does not, a message says why (none for the builder's --prepare-shaders run: its log has it). */
static int narrow_paths_ok(int argc, char **argv) {
    char a[MAX_PATH];
    const DWORD n = GetModuleFileNameA(NULL, a, MAX_PATH);
    if (n && n < MAX_PATH && GetFileAttributesA(a) != INVALID_FILE_ATTRIBUTES) return 1;
    wchar_t w[MAX_PATH * 2] = L"";
    GetModuleFileNameW(NULL, w, MAX_PATH * 2);
    fprintf(stderr, "hookshot: this folder's path cannot be opened (code page %u, %s): move the game to a folder with a plain name\n",
            GetACP(), n >= MAX_PATH ? "too long" : "has characters the code page lacks");
    int quiet = getenv("HOS_HEADLESS") != NULL;
    for (int i = 1; i < argc; i++) quiet |= !strcmp(argv[i], "--prepare-shaders");
    if (!quiet) {
        wchar_t text[MAX_PATH * 2 + 640];
        _snwprintf(text, sizeof text / sizeof text[0],
                   L"Triforce can't open its files in this folder:\n\n%ls\n\n"
                   L"%ls\n\nMove the game folder somewhere with a shorter name of plain letters and digits (for example C:\\Games\\Triforce), "
                   L"or update Windows.",
                   w, GetACP() == CP_UTF8 ? L"The path is too long."
                                          : L"Its name has characters this Windows can only give the game from Windows 10 version 1903 on.");
        text[sizeof text / sizeof text[0] - 1] = 0;
        MessageBoxW(NULL, text, L"Triforce", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    }
    return 0;
}

/* ((Triforce) handoff §5) One game at a time for a game folder: host/hos_instance.h. Taken before the log is opened (a second
   copy's rotation moved the first's triforce_log.txt away and wrote over it) and after a restart's wait for the run before it.
   A copy that finds the folder held waits up to 5 s for one that is ending (a close and a new start at once; 20 s after the
   menu's Restart), then says which process holds it and ends: a message box, or for the builder's --prepare-shaders run and
   HOS_HEADLESS a line on stdout and stderr. 0: refused. HOS_SINGLE_INSTANCE=0: no lock */
static int instance_held = -1;   /* (for the log's line: 1 held, 0 not asked) */
static int one_game_per_folder(int argc, char **argv, int restart) {
    const char *e = getenv("HOS_SINGLE_INSTANCE");
    if (e && !strcmp(e, "0")) return instance_held = 0, 1;
    wchar_t folder[1100];
    DWORD n = hos_game_path_w(folder, 1100);
    if (!n || n >= 1100) return instance_held = 0, 1;
    hos_instance_folder_of(folder);   /* ((Triforce) "C:\" for a game at a drive's root, not drive C's working directory) */
    HosInstanceWho who;
    if (hos_instance_take(folder, restart ? 20000 : 5000, &who)) return instance_held = 1, 1;
    wchar_t text[2600];
    hos_instance_message(folder, &who, text, sizeof text / sizeof text[0]);
    int quiet = getenv("HOS_HEADLESS") != NULL;
    for (int i = 1; i < argc; i++) quiet |= !strcmp(argv[i], "--prepare-shaders");
    if (quiet) {
        printf("@@error Triforce is running from this game folder (process %lu): it prepares its shaders itself\n", (unsigned long)who.pid);
        fprintf(stderr, "triforce: this game folder is held by process %lu: not started\n", (unsigned long)who.pid);
        fflush(stdout);
    } else {
        MessageBoxW(NULL, text, L"Triforce", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
    }
    return 0;
}

int main(int argc, char **argv) {
#else
static int game_main(int argc, char **argv) {
#endif
#ifdef _WIN32
    {   /* ((Triforce) the crash window's helper of a run (host/hos_crash_dialog.c): first, so it starts nothing of the game */
        int hos_crash_helper_main(int argc, char **argv);
        const int helper = hos_crash_helper_main(argc, argv);
        if (helper >= 0) return helper;
    }
    if (!narrow_paths_ok(argc, argv)) return 1;
    load_hookshot_env();
    vr_start_switch();
#endif
    occlusion_switch();
    {   /* (the heap retry's test switches, read once the environment file is in: host/oot_heap_retry.c) */
        void hos_oot_heap_test_init(void);
        hos_oot_heap_test_init();
    }
    {
        const char *protect_hearts = getenv("HOS_OOT_PROTECT_HEARTS");
        hos_oot_protect_hearts = protect_hearts && !strcmp(protect_hearts, "1");
    }
    hos_bench_init();   /* ((Triforce, 11-19) benchmark mode, HOS_BENCHMARK: host/hos_bench.c */
    if (hos_bench_on()) hos_oot_protect_hearts = 1;
#ifdef _WIN32
    {   // (the whole process, not only the window's thread: the renderer asks the window's size from its own, and on a 4K screen at 150%
        // Windows answered such a thread 2560 x 1440: the picture was that size, in the corner of the window. Hookshot issues 15, 18, 20)
        typedef BOOL(WINAPI * SetAware)(void *);
        SetAware set = (SetAware)(void *)GetProcAddress(GetModuleHandleA("user32.dll"), "SetProcessDpiAwarenessContext");
        if (set && !getenv("HOS_DPI_UNAWARE")) set((void *)(intptr_t)-4);
    }
#endif
    {   // (started from its icon the game has nowhere to log to: triforce_log.txt beside it, last run only, for players to send in)
#ifdef _WIN32
        {   /* (started again by the Insert menu's Restart now (host/hos_relaunch.c): the run before still has its log open until
               it exits, so wait for it (up to 10 s) before the log moves to .1, or the move fails and its log is overwritten) */
            const char *of = getenv("HOS_RESTART_OF");
            const int restart = of && *of;
            if (restart) {
                HANDLE before = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)strtoul(of, NULL, 10));
                if (before) WaitForSingleObject(before, 10000), CloseHandle(before);
                SetEnvironmentVariableA("HOS_RESTART_OF", NULL);   /* (not passed on: a later restart sets its own) */
                _putenv("HOS_RESTART_OF=");
            }
            if (!one_game_per_folder(argc, argv, restart)) {   /* ((Triforce) before the log: host/hos_instance.h) */
                for (int i = 1; i < argc; i++)
                    if (!strcmp(argv[i], "--prepare-shaders")) return 3;   /* (as with no Vulkan: the game prepares at its start) */
                return 1;
            }
        }
#endif
#ifdef __linux__
        {
            void hos_relaunch_keep_env(void);   /* ((Triforce, 11-24) host/hos_relaunch.c: whether the game was given a stderr, for a restart */
            hos_relaunch_keep_env();
        }
#endif
        HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
        /* ((Triforce, 11-21, ticket "Linux: games started with the launcher's Play write no triforce_log.txt") HOS_LOG_FILE=1:
           the log file whatever stderr is. The launcher's Play on Linux gives the game pipes it reads and drops (so a full pipe
           never blocks it), and a pipe is a known stderr: the whole log went into it and no triforce_log.txt was written, so a
           session started from the launcher left nothing to send with a report, nor with an F8 capture) */
        const char *lf = getenv("HOS_LOG_FILE");
        const int log_file = lf && *lf && *lf != '0';
        void hos_crash_record_prepare(const char *log_path);   /* ((Triforce) host/mkw_glue.c, host/hos_crash_record.c */
        const DWORD err_kind = (!err || err == INVALID_HANDLE_VALUE) ? FILE_TYPE_UNKNOWN : GetFileType(err);
        /* ((Triforce, 11-24, after Source A's) Steam's Gaming mode hands the game its own log pipe on stderr (measured on a
           Steam Deck: fd 2 an anonymous FIFO shared with Steam, drained into Steam's console-linux.txt), which the player
           cannot see: a Gaming-mode session left no triforce_log.txt to send. Steam's pipe counts as nowhere to log to, as
           /dev/null does. It is told from a pipe the player chose by Steam's marker variables (SteamGameId / SteamAppId, set in
           everything Steam starts) and stdin, which Steam gives as /dev/null where a developer's terminal has a tty. A
           --prepare-shaders run is a builder's step, whose pipe the builder reads: never this) */
        int prepare_only = 0;
        for (int i = 1; i < argc; i++)
            if (!strcmp(argv[i], "--prepare-shaders")) prepare_only = 1;
        (void)prepare_only;
        if (log_file || err_kind == FILE_TYPE_UNKNOWN
#ifndef _WIN32
            || (!prepare_only && err_kind == FILE_TYPE_PIPE && (getenv("SteamGameId") || getenv("SteamAppId")) &&
                !isatty(STDIN_FILENO))
#endif
            ) {
            char path[MAX_PATH + 32];
            DWORD n = hos_game_path_a(path, MAX_PATH);
            while (n && path[n - 1] != 92 && path[n - 1] != 47) n--;
            /* ((Triforce) the local crash record: the run before's marker read (an unclean end recorded) before its log moves to
               .1, and this run's log named, as it will be opened below) */
            memcpy(path + n, "triforce_log.txt", 17);
            hos_crash_record_prepare(path);
            /* (the four runs before stay as triforce_log.1.txt (the last) to .4.txt: a player who started the game again after a
               crash sent in the new run's log, and the crash was gone) */
            char from[MAX_PATH + 32], to[MAX_PATH + 32];
            for (int k = 4; k >= 1; k--) {
                if (k == 1) memcpy(from + n, "triforce_log.txt", 17), memcpy(from, path, n);
                else memcpy(from, path, n), snprintf(from + n, 32, "triforce_log.%d.txt", k - 1);
                memcpy(to, path, n), snprintf(to + n, 32, "triforce_log.%d.txt", k);
                MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING);
            }
            {   /* ((Triforce) the run before's log without the player's user name: its own lines were written so, and what wrote
                   to stderr itself (the Vulkan loader, SDL) is redacted here when its crash window's helper did not
                   (host/log_redact.h; HOS_LOG_REDACT=0: not even read) */
                int hos_log_redact_file(const char *path, const char *run_id);
                hos_log_redact_file(to, NULL);
            }
            memcpy(path + n, "triforce_log.txt", 17);
            if (freopen(path, "w", stderr)) setvbuf(stderr, NULL, _IONBF, 0);
        } else hos_crash_record_prepare(NULL);   /* ((Triforce) a stderr given by whoever started the game: not the game's log */
    }
    hos_log("triforce %s", HOOKSHOT_VERSION);   /* (the log's first line: which build a report comes from) */
    env_note_log();   /* ((Triforce, 12-08) and what triforce_env.txt set, read before the log was open */
    {   /* ((Triforce) this run's id: its crash records carry it (host/hos_crash_record.c), and the window after a crash finds
           the run's own log by it (host/hos_crash_dialog.c) */
        const char *hos_report_run_id(void);
        void hos_crash_record_log_notes(void);
        hos_log("run_id: %s", hos_report_run_id());
        /* (the run's own boundary on disk before anything written straight to stderr: hos_log queues its lines, and a start
           that fails right after ("cannot reserve the guest window", an image that cannot be opened) writes its line direct,
           before the queued banner, where the crash window, which reads this run's lines from its banner on, missed it.
           One write at the start) */
        hos_log_flush();
        hos_crash_record_log_notes();
    }
    {   /* ((Triforce) the window after a crash: a helper that waits for this run to end (host/hos_crash_dialog.c), started
           before the guest, the renderer, the sound and the input; none for --prepare-shaders, HOS_HEADLESS,
           HOS_WINDOW_NOACTIVATE or HOS_CRASH_WATCH=0 */
        void hos_crash_watch_start(int argc, char **argv);
        hos_crash_watch_start(argc, argv);
    }
#ifdef __linux__
    if (driver_room_line[0]) hos_log("%s", driver_room_line);   /* ((Triforce, 11-22) the performance audit's PIPE-97: decided in main, before this log was open */
    if (driver_folder_line[0]) hos_log("%s", driver_folder_line);   /* ((Triforce, 11-22) the performance audit's PIPE-98: likewise */
#endif
#ifdef _WIN32
    if (instance_held >= 0)
        hos_log("instance: %s", instance_held ? "this game folder is this run's (a second copy started on it says so and ends)"
                                              : "no lock on this game folder (HOS_SINGLE_INSTANCE=0, or its path was not found)");
#endif
#ifdef _WIN32
    {   /* ((Triforce) every run, the shader preparation's too, as NX2navi's, and said in the log: it was the game's run alone,
           after its image was read, and the log never said whether Windows took it) */
        const int got = no_power_throttling();
        hos_log("power: %s", got == 2 ? "full speed and the 1 ms timer kept when the window is not in front"
                             : got == 1 ? "full speed kept when the window is not in front (no timer control here: Windows 10)"
                             : got == 0 ? "Windows' throttling of a window not in front stays as it is (refused, or no such call)"
                                        : "Windows' throttling of a window not in front left as it is (HOS_POWER_THROTTLING=1)");
    }
#endif
    {   /* ((Triforce) HOS_CONTROL=<socket>: the control bridge, host/control.c; nothing listens without it */
        void hos_control_start(const char *version);
        hos_control_start(HOOKSHOT_VERSION);
    }
    hos_sim_cpu_apply();   /* ((Triforce, 11-22, the performance audit's OS-49) HOS_SIM_CPU, a lab switch: before any thread */
    hos_prepare_args_env(argc, argv);   /* ((Triforce, 11-24) a supervised preparation's journal, skips and limit: prepare_args.h */
    const char *image = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--romfs") && i + 1 < argc) hos_romfs_dir = argv[++i];
        else if (!strcmp(argv[i], "--user") && i + 1 < argc) hos_user_dir = argv[++i];
        else if (!strcmp(argv[i], "--trace")) hos_trace = 1;
        else if (!strcmp(argv[i], "--prepare-shaders")) {   /* (hookshot) a build's last step: no game */
#ifdef _WIN32
            _putenv("HOOKSHOT_PREPARE_ONLY=1");
#else
            setenv("HOOKSHOT_PREPARE_ONLY", "1", 1);
#endif
            int rx_prepare_shaders(void);
            if (rx_prepare_shaders()) {
                printf("@@done shaders\n");
                return 0;
            }
            printf("@@error no usable Vulkan here: the game prepares its shaders at its first start\n");
            return 3;
        }
        else if (hos_prepare_arg_switch(argv[i]) && i + 1 < argc) i++;   /* ((Triforce, 11-24) taken above: no image */
        else if (!image) image = argv[i];
    }
#ifdef _WIN32
    {   /* (hookshot) the Discord status (discord_rpc.c), a game run only (a --prepare-shaders run returned above). Linux starts
           it in its own main, below; on Windows it was never started: no status and no "discord:" line in any log */
        void hos_discord_start(void);
        hos_discord_start();
    }
#endif
    static char beside_image[MAX_PATH], beside_romfs[MAX_PATH], beside_user[MAX_PATH];
    const int user_given = hos_user_dir != NULL;   /* (--user) */
    if (!image) {   /* (hookshot) started with nothing, as a game is: everything beside the executable (the builder's folder) */
        char dir[MAX_PATH];
        const DWORD len = hos_game_path_a(dir, MAX_PATH);
        char *slash = len ? strrchr(dir, SEP) : NULL;
        if (slash) {
            *slash = 0;
            SetCurrentDirectoryA(dir);
            snprintf(beside_image, MAX_PATH, "%s" SEP_S "image.bin", dir);
            snprintf(beside_romfs, MAX_PATH, "%s" SEP_S "romfs", dir);
            snprintf(beside_user, MAX_PATH, "%s" SEP_S "user", dir);
            if (GetFileAttributesA(beside_image) != INVALID_FILE_ATTRIBUTES) {
                image = beside_image;
                if (!hos_romfs_dir) hos_romfs_dir = beside_romfs;
#ifndef _WIN32
                if (!hos_user_dir) hos_user_dir = saves_dir(beside_user);
#else
                if (!hos_user_dir) hos_user_dir = beside_user;
#endif
                /* (a game folder from the builder: is a newer release out? host/hos_update.c. (Triforce, 11-24) After the
                   saves' place is known: on Linux the check keeps its "Skip this version" there) */
                hos_update_check();
                /* ((Triforce) the title's file select, host/save_files.c: the folder of the file last chosen; off, or a
                   folder named with --user: the one above) */
                if (!user_given) hos_user_dir = hos_save_files_start(dir, hos_user_dir);
            }
        }
    }
    if (!image) {
        fprintf(stderr, "usage: %s [image.bin] [--romfs <dir>] [--user <dir>] [--trace] [--prepare-shaders]\n",
                argv[0]);
        return 2;
    }
    if (getenv("HOS_TRACE")) hos_trace = 1;
    if (!hos_user_dir) hos_user_dir = "user";
    CreateDirectoryA(hos_user_dir, NULL);
    if (!reserve_guest()) {
        fprintf(stderr, "cannot reserve the guest window\n");
        return 1;
    }
    {   /* ((Triforce) HOS_CRASH_TEST: a crash on purpose, once the crash handlers are set up: host/hos_crash_dialog.c */
        void hos_crash_test_arm(void);
        hos_crash_test_arm();
    }
#ifdef A64_MEM_ZERO
    web_fs_init(NULL, hos_romfs_dir);
    /* (the whole file, no range: the server sends it brotli-compressed, 85 -> 26 MB) */
    const int got = web_fetch_all(image, A64_MEM + IMAGE_BASE, GUEST_SPACE - IMAGE_BASE);
    if (got < 0) {
        fprintf(stderr, "cannot fetch %s\n", image);
        return 1;
    }
    size_t n = (size_t)got;
#else
    FILE *f = fopen(image, "rb");
    if (!f) {
        fprintf(stderr, "cannot open %s\n", image);
        return 1;
    }
    /* exactly the file's size: a read into "the rest of the guest window" (~4 GB) made Windows commit physical memory
       for ~2 GB of it before the game ran (the whole heap was resident from the start, ~1.3 GB of it never used) */
    fseek(f, 0, SEEK_END);
    const long long file_size = _ftelli64(f);
    fseek(f, 0, SEEK_SET);
    if (file_size > 0) hos_commit(IMAGE_BASE, (uint64_t)file_size);
    /* (Triforce: the kernel writes guest memory here, before any renderer runs: the lazy write-back's rule all the same) */
    const int io = file_size > 0 ? hos_guest_io_begin(A64_MEM + IMAGE_BASE, (uint64_t)file_size) : 0;
    size_t n = file_size > 0 && (uint64_t)file_size <= GUEST_SPACE - IMAGE_BASE
                   ? fread(A64_MEM + IMAGE_BASE, 1, (size_t)file_size, f) : 0;
    hos_guest_io_end(io);
    fclose(f);
#endif
    if (IMAGE_BASE + n != hos_image_end) {
        fprintf(stderr, "%s: %zu bytes, the lifted code expects %#llx: lift and image do not match\n", image, n,
                (unsigned long long)(hos_image_end - IMAGE_BASE));
        return 1;
    }
    hos_mem_init(hos_image_end);
    {   /* (hookshot) Widescreen and ultrawide (nx2/oot_wide.py): HOS_ASPECT=<ratio> (2.3889 for 3440x1440), else the Output
           resolution's own shape when it is not 16:9 (5120 x 1440, 5120 x 2160, Screen or Custom: the picture is that size,
           host/nn_applet.c hos_output_ratio, gpu/vk/output_sizes.h), else the Insert menu's Ultrawide (off unless set: a fixed
           16:10, 21:9 or 32:9, ultrawide_ratio). The game's picture takes that shape at its own height (the
           world wider at the sides on an ultrawide screen; ((Triforce, 12-05) on a 16:10 or 4:3 one the whole 16:9 view and more
           above and below, host/oot_wide_lens.h, where it was narrower at the sides), its 16:9 cameras the picture's ratio. Wider
           than 16:9 the HUD, menus and movies keep the middle 16:9; narrower they fill the picture's width. Until now the one 16:9
           constant in the game's data was changed and the 16:9 picture stretched to the window. */
        const char *e = getenv("HOS_ASPECT");
        float want = e ? (float)atof(e) : 0.0f;
        int sized = 0;   /* (the shape is the Output resolution's own: the picture is its size) */
        if (!e) {
            float hos_output_ratio(void);
            want = hos_output_ratio();
            sized = want > 0.0f;
        }
        if (!e && !sized) {
            int row = 0, version = 0;
            char path[MAX_PATH];
            const DWORD len = hos_game_path_a(path, MAX_PATH);
            char *slash = len ? strrchr(path, SEP) : NULL;
            if (slash) {
                snprintf(slash + 1, (size_t)(path + MAX_PATH - slash - 1), "triforce_options.ini");
                FILE *o = fopen(path, "r");
                if (o) {
                    char line[80];
                    while (fgets(line, sizeof line, o)) {
                        if (!strncmp(line, "ultrawide=", 10)) row = atoi(line + 10);
                        if (!strncmp(line, "options_version=", 16)) version = atoi(line + 16);   /* ((Triforce) 1's old meaning before 6) */
                        /* (the game sizes its scene before the menu is up: Resolution 100% read here too) */
                        /* (resolution=1 no longer raises the scene: #849 makes a fixed Resolution reach the 3D; HOS_SCENE_NATIVE=1 below) */
                    }
                    fclose(o);
                }
            }
            want = ultrawide_ratio(row, version, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
        }
        if (getenv("HOS_SCENE_NATIVE")) hos_native_scene = atoi(getenv("HOS_SCENE_NATIVE")) != 0;
        if (getenv("HOS_FIX_RES")) hos_fix_res = atoi(getenv("HOS_FIX_RES")) != 0;
        if (hos_native_scene) hos_log("boot: HOS_SCENE_NATIVE=1: the scene's base scale 1.0 (the game's 0.8 otherwise)");
        extern volatile uint64_t hos_wide_out, hos_wide_scene;
        extern volatile float hos_wide_ratio, hos_wide_squeeze, hos_wide_margin;
        const double game = 16.0 / 9.0;
        /* (a screen narrower than 16:9 too, 16:10 to 5:4: the picture keeps the game's height and is narrower, the
           cameras take its ratio, and the HUD fills its width instead of a middle 16:9 wider than the screen. A 4:3 CRT
           at the 1440 output: picture 1920 x 1440, scene 1440 x 1080, HUD 100%. ((Triforce, 12-05) Its 16:9 cameras' angle
           is opened to keep the 16:9 view's width, so it shows more above and below, not less at the sides: host/oot_fov.c,
           host/oot_wide_lens.h) */
        uint32_t hos_output_size(int height);   /* (host/nn_applet.c: the Output resolution's height, 1440 as shipped) */
        unsigned ow = 0, oh = 0;
        /* (gpu/vk/output_sizes.h output_picture: whole multiples of 8 pixels. A shape of the row's or HOS_ASPECT's at most
           3840 x 2160's pixels, the shape kept: the game's render targets come from a pool sized for its picture
           (host/nn_applet.c hos_rt_pool_size), and a 32:9 screen at the 4K output made a 7680 x 2160 one. Its pool at the
           output's size ran out as Kokiri Forest loaded (a null pointer, issue 1031); a pool for the whole picture, 1.4 GB,
           failed the game's own reservation at boot. 5400 x 1520 there, more than the 5120 x 1440 screens it was seen on.
           A size's own shape: that size) */
        if (output_picture(hos_output_size(1), want, sized, &ow, &oh)) {
            const unsigned sh = oh * 3 / 4, sw = (unsigned)(ow * 0.75 / 8 + 0.5) * 8;   /* (the scene, 3/4 of the picture as shipped) */
            hos_wide_out = (uint64_t)oh << 32 | ow;
            hos_wide_scene = (uint64_t)sh << 32 | sw;
            hos_wide_ratio = (float)ow / (float)oh;
            hos_wide_squeeze = (float)fmin(1.0, game / ((double)ow / oh));   /* (a narrower screen: the whole width) */
            hos_wide_margin = (1.0f - hos_wide_squeeze) / 2.0f;
            hos_aspect_ratio = hos_wide_ratio;
            hos_log("boot: widescreen: picture %ux%u, scene %ux%u, camera ratio %.4f, HUD and movies in the middle %.1f%%", ow, oh, sw, sh,
                    (double)hos_wide_ratio, hos_wide_squeeze * 100.0);
            if ((double)hos_wide_ratio < game)   /* ((Triforce, 12-05) host/oot_wide_lens.h oot_wide_taller) */
                hos_log("boot: widescreen: narrower than 16:9: the 16:9 view's whole width, and %.1f%% more of its height above and below",
                        (game / (double)hos_wide_ratio - 1.0) * 100.0);
        } else if (want > 1.0f) {
            hos_log("boot: widescreen: a %.4f screen is 16:9: the game's own picture", (double)want);
        }
    }
    hos_log("boot: image %zu MB at %#llx, %llu MB of memory for the game", n >> 20, IMAGE_BASE,
            (unsigned long long)(hos_total_memory >> 20));
#ifndef A64_MEM_ZERO
    memory_notice();
#endif
#ifdef __linux__
    if (driver_env_note[0]) hos_log("%s", driver_env_note);   /* ((Triforce) driver_env_choose's line) */
#endif
    void hos_mods_init(const char *image_path);
    hos_mods_init(image);   /* mods.c: <exe folder>\mods (RomFS files) */

    Ctx *c = hos_boot_main_thread(hos_main_stack_size);
    uint64_t sp = c->x[31];
    void hos_prof_start(void);
    hos_prof_start();   /* HOS_PROFILE=<seconds> */
    void hos_code_warm_start(void);
    hos_code_warm_start();   /* ((Triforce) HOS_CODE_WARM=1: the game's code kept in memory under pressure, Linux: host/code_warm.c) */
    void hos_chain_start(void);
    hos_chain_start();  /* ((Triforce) HOS_CHAIN=<path>, hos_chain.c) */
#ifdef _WIN32
    timeBeginPeriod(1);   /* 1 ms timer resolution: the 60 Hz vsync and the game's frame pacing sleep in short steps */
    ws_floor();   /* ((Triforce) the game's memory kept in RAM under memory pressure: host/ws_floor.h) */
#endif
    void hos_startup_guard_start(void);   /* ((Triforce, 12-08) the title's guard: host/startup_guard.c, before the renderer */
    hos_startup_guard_start();
    void hos_display_start(void);
    hos_display_start();  /* the game's window; HOS_HEADLESS=1 for none */
    /* nn::init::Start's order (sdk+0xfa060), with rtld's three callbacks done here: f1 only marks rtld initialized,
       f2 is every module's DT_INIT, f3 the DT_FINIs (not needed: we never return from nnMain to unload). */
    call_guest(c, hos_entry_init_libc0, sp, "_init_libc0");
    c->x[0] = hos_thread_handle(hos_self());   /* the main thread's handle */
    c->x[1] = 0;                               /* program arguments: none (an unmapped address) */
    call_guest_args(c, hos_entry_nnosInitialize, sp, "nnosInitialize");
    void hos_thread_adopt_guest(HosThread *t);
    hos_thread_adopt_guest(hos_self());
    call_guest(c, hos_entry_init_libc1, sp, "_init_libc1");
    /* nninitInitializeSdkModule (sdk+0xfa000) only opens the SDK's service clients (sm:, diag, oe, aoc, err, fs,
       pctl) over IPC; the HLE stands in for every one of them, so it is not run. */
    call_guest(c, hos_entry_nninitStartup, sp, "nninitStartup");
    call_guest(c, hos_entry_init_libc2, sp, "_init_libc2");
    for (int i = 0; i < hos_module_count; i++) {
        char what[64];
        snprintf(what, sizeof what, "%s DT_INIT", hos_module_name[i]);
        call_guest(c, hos_module_init[i], sp, what);
    }
    call_guest(c, hos_entry_nnMain, sp, "nnMain");
    /* ((Triforce) the game is over: RenHDrum's backends stop and let go of the pads, host/rumble_renhdrum.c) */
    void hos_sdl_vibration_shutdown(void);
    hos_sdl_vibration_shutdown();
    hos_log("nnMain returned");
    void hos_pad_speaker_shutdown(void);   /* ((Triforce) host/pad_speaker.c: a DualSense's sound back to its jack) */
    hos_pad_speaker_shutdown();
    void hos_crash_clean_end(void);
    hos_crash_clean_end();   /* ((Triforce) a clean end: no unclean-end record (host/hos_crash_record.c) */
    return 0;
}

#ifndef _WIN32
/* (linux) The window belongs on the process's main thread (SDL), so the game runs on a thread of its own, with the
   stack the guest main thread's lifted code needs (the main thread has the system's 8 MB): host/posix/display_sdl.c */
static int game_argc;
static char **game_argv;
static DWORD WINAPI game_thread(void *p) {
    (void)p;
    void hos_stack_guarantee(void);   /* (hos_thread.c: room for a stack overflow's crash report) */
    hos_stack_guarantee();
    const UINT result = (UINT)game_main(game_argc, game_argv);
    void hos_crash_clean_end(void);
    hos_crash_clean_end();   /* ((Triforce) ExitProcess is quick_exit here, which runs no atexit: host/hos_crash_record.c */
    ExitProcess(result);
}
/* ((Triforce, 11-27) A PC whose NVIDIA shader cache did not keep the game's (triforce_nvidia_cache.own beside the game, left
   by the renderer's library check: gpu/vk/vk_draw.cpp nv_own_folder_mark_path): the driver's cache in a folder of the game's
   own, triforce_nvidia_cache, with 10 GB of room, set here before anything loads the driver. v0.8.4 set it in the renderer's
   create_instance, which Windows' driver still honoured but Linux's did not: SDL had loaded it with the window, and a
   player's RTX 5090 (Arch) rebuilt every shader at every start, the folder empty and ~/.cache/nvidia growing instead. A path
   the player set wins; the size too. Nothing is done without the marker */
#ifndef _WIN32
#include <dirent.h>
/* the files under dir, summed into *total (bytes); with drop, removed instead. Two levels of folders, as NVIDIA's are */
static void nv_cache_sum(const char *dir, unsigned long long *total, int drop) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    char p[4096];
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        struct stat st;
        if (lstat(p, &st)) continue;
        if (S_ISDIR(st.st_mode)) {
            nv_cache_sum(p, total, drop);
            if (drop) rmdir(p);
        } else if (S_ISREG(st.st_mode)) {
            if (drop) remove(p);
            else *total += (unsigned long long)st.st_size;
        }
    }
    closedir(d);
}
#endif
/* ((Triforce, 12-04) #bug-tracker "The shaders recompile a second time when I use the Steam shortcut" (RTX 3070, v0.8.5: its
   Steam start's log "__GL_SHADER_DISK_CACHE_PATH is set already ... kept: C:/Steam/steamapps/shadercache/3160448451/nvidiav1",
   its launcher start's "the shaders are prepared, but their driver's part was made for another driver or other settings: made
   again"). Steam's shader pre-caching points the drivers' caches of a non-Steam shortcut at a folder of its own; a start from the
   launcher or Triforce.exe uses the game's (or the driver's) folder. Two caches: each switch between the two starts found the
   pipeline cache made against the other one and built everything again. A folder in Steam's steamapps/shadercache is dropped
   here, before the driver loads, so every start uses the same one. HOS_KEEP_STEAM_SHADER_CACHE=1: Steam's kept, as before */
static int steam_shader_cache_path(const char *v) {
    if (!v) return 0;
    char low[1024];
    size_t n = 0;
    for (; v[n] && n + 1 < sizeof low; n++) {
        const char ch = v[n];
        low[n] = ch == 92 /* (a backslash) */ ? '/' : (ch >= 'A' && ch <= 'Z') ? (char)(ch - 'A' + 'a') : ch;
    }
    low[n] = 0;
    return strstr(low, "steamapps/shadercache/") != NULL;
}
/* ((Triforce, 12-08) Steam's names for NVIDIA's cache files: steamapp_... (steamapp_shader_cache0), any case; a read-only name
   may be a list (a;b), named by its start as Steam writes it */
static int steam_shader_cache_name(const char *v) {
    static const char prefix[] = "steamapp_";
    if (!v) return 0;
    for (size_t i = 0; i < sizeof prefix - 1; i++) {
        const char ch = v[i];
        if ((ch >= 'A' && ch <= 'Z' ? (char)(ch - 'A' + 'a') : ch) != prefix[i]) return 0;   /* (the end of v too) */
    }
    return 1;
}
static void steam_shader_cache_drop(void) {
    {   /* ((Triforce, 12-04) #bug-tracker "Crash when loading new area for the first time" (RTX 4070, v0.9.2, a Steam shortcut):
           "the fault's callers: VkLayer_steam_fossilize64.dll ..." seven times, and the crash beside it. Steam's Fossilize layer
           records every pipeline a game makes for Steam's shader pre-caching, useless for this game (tens of thousands of
           pipelines, recorded again at each change) and memory a short PC lacks. The layer's own disable variable, before the
           Vulkan loader reads the layers. HOS_KEEP_STEAM_FOSSILIZE=1: the layer as Steam sets it */
        const char *keep_f = getenv("HOS_KEEP_STEAM_FOSSILIZE");
        if (!(keep_f && strcmp(keep_f, "0"))) {
            const int steam = getenv("ENABLE_VK_LAYER_VALVE_steam_fossilize_1") != NULL || getenv("SteamAppId") != NULL ||
                              getenv("SteamGameId") != NULL;
#ifdef _WIN32
            _putenv_s("DISABLE_VK_LAYER_VALVE_steam_fossilize_1", "1");
            SetEnvironmentVariableA("DISABLE_VK_LAYER_VALVE_steam_fossilize_1", "1");
            _putenv_s("ENABLE_VK_LAYER_VALVE_steam_fossilize_1", "");
            SetEnvironmentVariableA("ENABLE_VK_LAYER_VALVE_steam_fossilize_1", NULL);
#else
            setenv("DISABLE_VK_LAYER_VALVE_steam_fossilize_1", "1", 1);
            unsetenv("ENABLE_VK_LAYER_VALVE_steam_fossilize_1");
#endif
            if (steam) hos_log("boot: started from Steam: its Fossilize layer (shader pre-caching's recorder) is off for this game "
                               "(HOS_KEEP_STEAM_FOSSILIZE=1: on)");
        }
    }
    const char *keep = getenv("HOS_KEEP_STEAM_SHADER_CACHE");
    if (keep && strcmp(keep, "0")) return;
    static const char *const names[] = {"__GL_SHADER_DISK_CACHE_PATH", "MESA_SHADER_CACHE_DIR", "MESA_GLSL_CACHE_DIR"};
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        const char *v = getenv(names[i]);
        if (!steam_shader_cache_path(v)) continue;
        hos_log("boot: %s=%.600s is Steam's shader pre-caching folder: dropped, so a start from Steam and one from the launcher "
                "use the same shader cache (HOS_KEEP_STEAM_SHADER_CACHE=1: kept)", names[i], v);
#ifdef _WIN32
        _putenv_s(names[i], "");
        SetEnvironmentVariableA(names[i], NULL);
#else
        unsetenv(names[i]);
#endif
    }
    /* ((Triforce, 12-08) and Steam's names for NVIDIA's cache files in it: with the folder dropped, Steam's app name alone still
       had NVIDIA's driver make a cold steamapp_shader_cache0.bin beside the warm file a start from the launcher uses (and the
       read-only names point it at Steam's), so the two starts still kept two caches. A name of the player's own (not
       steamapp_) is left */
    static const char *const app_names[] = {"__GL_SHADER_DISK_CACHE_APP_NAME", "__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME",
                                            "__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME_2"};
    for (size_t i = 0; i < sizeof app_names / sizeof app_names[0]; i++) {
        const char *v = getenv(app_names[i]);
        if (!steam_shader_cache_name(v)) continue;
        hos_log("boot: %s=%.200s is Steam's shader pre-caching name: dropped, so NVIDIA's driver keeps the one shader cache a "
                "start from the launcher uses (HOS_KEEP_STEAM_SHADER_CACHE=1: kept)", app_names[i], v);
#ifdef _WIN32
        _putenv_s(app_names[i], "");
        SetEnvironmentVariableA(app_names[i], NULL);
#else
        unsetenv(app_names[i]);
#endif
    }
}
static void nv_own_cache_folder(void) {
    char mark[MAX_PATH], dir[MAX_PATH + 32];
    const DWORD len = hos_game_path_a(mark, MAX_PATH);
    char *slash = len ? strrchr(mark, '\\') : NULL;
    if (!slash && len) slash = strrchr(mark, '/');
    if (!slash) return;
    const size_t at = (size_t)(slash + 1 - mark);
    memcpy(dir, mark, at);
    dir[at] = 0;
    snprintf(slash + 1, (size_t)(MAX_PATH - at), "triforce_nvidia_cache.own");
    FILE *f = fopen(mark, "rb");
    const char *own = getenv("HOS_NV_OWN_CACHE");
#ifdef _WIN32
    if (!f) return;
#else
    /* ((Triforce, 11-27) On Linux for every PC, marker or not: a second player's RTX 3070 (v0.8.3, a start whose check found
       the caches warm) still had 52 recorded pipelines compiled in play, 40 ms to 2.3 s each, the shared ~/.cache/nvidia
       having lost them. The variables touch NVIDIA's driver alone (Mesa reads its own). HOS_NV_OWN_CACHE=0: the shared
       folder, as before; on Windows the marker alone decides, as there the driver keeps what it is given unless its
       control-panel size is too small */
    if (!f && own && !strcmp(own, "0")) return;
#endif
    if (f) fclose(f);
    if (own && !strcmp(own, "0")) return;
    if (getenv("__GL_SHADER_DISK_CACHE_PATH")) return;
    snprintf(dir + at, sizeof dir - at, "triforce_nvidia_cache");
#ifdef _WIN32
    CreateDirectoryA(dir, NULL);
    _putenv_s("__GL_SHADER_DISK_CACHE_PATH", dir);
    SetEnvironmentVariableA("__GL_SHADER_DISK_CACHE_PATH", dir);
    if (!getenv("__GL_SHADER_DISK_CACHE_SIZE")) {
        _putenv_s("__GL_SHADER_DISK_CACHE_SIZE", "10737418240");
        SetEnvironmentVariableA("__GL_SHADER_DISK_CACHE_SIZE", "10737418240");
    }
#else
    mkdir(dir, 0700);
    setenv("__GL_SHADER_DISK_CACHE_PATH", dir, 0);
    setenv("__GL_SHADER_DISK_CACHE_SIZE", "10737418240", 0);
    /* ((Triforce, 11-27) and NVIDIA's cleanup pass left out in this folder alone: the same player's shared cache lost its
       entries between starts with 10 GiB of room (1.7 GB -> 405 MB -> 170 MB). The folder holds the game's shaders only;
       its size is kept here instead: past 12 GB (stale updates' shaders) it is emptied, and the next start makes them again */
    setenv("__GL_SHADER_DISK_CACHE_SKIP_CLEANUP", "1", 0);
    {
        unsigned long long total = 0;
        nv_cache_sum(dir, &total, 0);
        if (total > 12ull << 30) nv_cache_sum(dir, &total, 1);
    }
#endif
}
int main(int argc, char **argv) {
    {   /* ((Triforce) the crash window's helper of a run (host/hos_crash_dialog.c): first, so it starts nothing of the game */
        int hos_crash_helper_main(int argc, char **argv);
        const int helper = hos_crash_helper_main(argc, argv);
        if (helper >= 0) return helper;
    }
    int hos_display_init(void);
    void hos_display_loop(void);
    load_hookshot_env();
    vr_start_switch();
    steam_shader_cache_drop();   /* ((Triforce, 12-04) Steam's pre-caching folder out first: see above */
    nv_own_cache_folder();   /* ((Triforce, 11-27) before the driver loads: see above (and before driver_cache_folder makes it) */
#ifdef __linux__
    driver_env_choose();   /* ((Triforce) after the env file, which may set HOS_HALF_RATE_SHADING; before Vulkan, the builder's run too) */
    driver_cache_room();   /* ((Triforce, 11-22) the performance audit's PIPE-97: 10 GiB for the driver's shader cache, likewise */
    driver_cache_folder();   /* ((Triforce, 11-22) the performance audit's PIPE-98: the folder __GL_SHADER_DISK_CACHE_PATH names, made */
#endif
    game_argc = argc, game_argv = argv;
    int prepare_shaders = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--prepare-shaders")) prepare_shaders = 1;
        else if (!strcmp(argv[i], "--romfs") || !strcmp(argv[i], "--user") || hos_prepare_arg_switch(argv[i])) i++;
    }
    /* The builder's preparation worker needs Vulkan, but no SDL display. */
    const int window = prepare_shaders ? 0 : hos_display_init();
    if (window < 0) {
        hos_log_flush();
        return 1;
    }
    if (!prepare_shaders) {   /* (hookshot) the Discord status (discord_rpc.c): only a game run */
        void hos_discord_start(void);
        hos_discord_start();
    }
    HANDLE t = CreateThread(NULL, 64u << 20, game_thread, NULL, 0, NULL);
    if (!t) {
        fprintf(stderr, "cannot start the game's thread\n");
        return 1;
    }
    SetThreadDescription(t, L"Game");
    if (window) hos_display_loop();   /* (does not return: the window's events until the process ends) */
    WaitForSingleObject(t, INFINITE);
    return 0;
}
#endif
