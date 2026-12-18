/* ((Triforce) NetPlay, draft) The co-op client: one connection to a Triforce co-op server (its own repository, Triforce CoOp
   Server; the protocol is netplay_proto.h, the same file there). The overlay's NetPlay tab sets the server's address and port,
   the lobby's name and password and the player's name, and connects (MkwVkHost netplay, hos_netplay); a thread of its own
   makes the connection's keys (netplay_crypto.h: every frame after is sealed), says HELLO and JOIN with the proof of the
   lobby's password (never the password itself; CREATE gives a new lobby its verifier), then at the network tick (NP_TICK_HZ) sends Link's pose, and reads what the server relays: who is in
   the lobby, their poses, the lobby's save items. Nothing of theirs is shown in the game yet (the puppets come next).
   The enemies of our map (NP_EV_OBJ_*, host/netplay_mobs.c): the game's thread queues ours (HERE, samples, the reliable
   kinds) and takes the others' of the network's map; sent at the network tick within a byte rate of their own, the samples
   alone waiting (and the oldest dropped first) when there is no room.
   netplay.txt beside the game keeps the fields, the password too (the player's alone: 0600), and connected=1 from Connect
   until Disconnect: a start (a restart too) connects again by itself while it is set (hos_netplay_autoconnect) */
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET NpSock;
#define NP_BAD INVALID_SOCKET
#define np_poll WSAPoll
#define np_close closesocket
#define NP_BLOCKED() (WSAGetLastError() == WSAEWOULDBLOCK || WSAGetLastError() == WSAEINPROGRESS)
#endif
#include "hos_paths.h"   /* (hos_game_path_a, and windows.h) */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <sys/stat.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int NpSock;
#define NP_BAD (-1)
#define np_poll poll
#define np_close close
#define NP_BLOCKED() (errno == EINPROGRESS || errno == EAGAIN || errno == EWOULDBLOCK)
#endif

#include "../gpu/vk/vk_api.h"
#include "netplay_proto.h"
#include "netplay_crypto.h"
#include "oot_targets.h"
#include "oot_area_names.h"
int rx_option(int id, int otherwise);            /* rx_backend.c */
int hos_ini_option(const char *key, int otherwise);   /* host/nn_applet.c */
/* (host/netplay_rando.c: a randomizer lobby's seed, NP_SEED) */
void hos_np_rando_joined(void);
void hos_np_rando_rules(int rando);
void hos_np_rando_frame(const uint8_t *p, size_t n);
size_t hos_np_rando_next(uint8_t *out, size_t cap);
int hos_np_rando_save_ok(int rules_heard);
int hos_np_rando_status(int in_lobby, char *text, int cap);
int hos_np_rando_restart(char *text, int cap);
#define SK_TAG 0x82   /* (host/netplay_skel.c: NP_MOTION's tail, a skeleton's pose) */
size_t hos_netplay_skel_encode(uint8_t *out, size_t cap);

void hos_log(const char *fmt, ...);
int64_t hos_now_ns(void);
int oot_link_pose(float pos[3], float rot[9]);   /* host/oot_game.c */
int oot_childhood(void);                          /* host/radial_menu_game.c */
#define GEAR_KINDS 18
int hos_oot_discord_map(char *out, size_t cap);   /* (the map Link is in: the Discord status's) */
int hos_oot_discord_state(int *event, int *loading, int *child);
void hos_oot_netplay_watch(int on);   /* (that map read while we are in a lobby, the Discord status on or not) */

#define PASSWORD_CAP 64
static const int caps[HOS_NETPLAY_FIELDS] = {128, 8, NP_NAME + 1, PASSWORD_CAP, NP_NAME + 1, 32};
static char fields[HOS_NETPLAY_FIELDS][128];
static SRWLOCK lock = SRWLOCK_INIT;
static volatile LONG state, want, running, loaded;
/* ((Triforce) Host: the server inside the game (host/netplay_host.c) this connection joins, at 127.0.0.1; a notice for the
   NetPlay banner (its count, its text: HOS_NETPLAY_NOTICE) */
int hos_np_host_start(int port), hos_np_hosting(void), hos_np_host_address(char *out, size_t cap);
void hos_np_host_stop(void);
static volatile LONG hosting;
static volatile LONG notice_n, navi_n;
static char navi_line[96];   /* ((Triforce) Navi's balloon's NetPlay line (gpu/vk/vk_menu.cpp draw_navi_balloon) */
static char notice[160];
/* ((Triforce) Self Host: a session's server, lobby and password from its connect code (ours while hosting, or the Join code's),
   in place of the Global fields for this connection (under lock); our code; the name said again (NP_EV_NAME) */
#define SELF_HOST_PORT (NP_DEFAULT_PORT + 1)
#define SELF_HOST_LOBBY "Hosted"
static volatile LONG by_code, name_say, revive_to, reviving_say, cleared_say;
static char code_host[64], code_port[8], code_pass[16], my_code[24];
static void say_notice(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    AcquireSRWLockExclusive(&lock), vsnprintf(notice, sizeof notice, fmt, a), ReleaseSRWLockExclusive(&lock);
    va_end(a);
    InterlockedIncrement(&notice_n);
}
/* ((Triforce) Navi's balloon says it (a player down, one we saved) */
static void navi_say(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    AcquireSRWLockExclusive(&lock), vsnprintf(navi_line, sizeof navi_line, fmt, a), ReleaseSRWLockExclusive(&lock);
    va_end(a);
    InterlockedIncrement(&navi_n);
}
/* a connect code: the host's IPv4 address, port and lobby password (4 random bytes), 10 bytes in 16 letters and digits of a
   32 with no look-alikes, as XXXX-XXXX-XXXX-XXXX */
static const char code_abc[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
static void code_make(char out[24], const uint8_t b[10]) {
    int k = 0;
    for (int i = 0; i < 16; i++) {
        int v = 0;
        for (int j = 0; j < 5; j++) {
            const int bit = i * 5 + j;
            v = v << 1 | (b[bit / 8] >> (7 - bit % 8) & 1);
        }
        if (i && i % 4 == 0) out[k++] = '-';
        out[k++] = code_abc[v];
    }
    out[k] = 0;
}
static int code_read(const char *in, uint8_t b[10]) {
    memset(b, 0, 10);
    int n = 0;
    for (; *in; in++) {
        const char ch = *in >= 'a' && *in <= 'z' ? (char)(*in - 32) : *in;
        if (ch == '-' || ch == ' ') continue;
        const char *at = strchr(code_abc, ch);
        if (!at || n >= 16) return 0;
        const int v = (int)(at - code_abc);
        for (int j = 0; j < 5; j++) {
            const int bit = n * 5 + j;
            if (v >> (4 - j) & 1) b[bit / 8] |= (uint8_t)(0x80 >> (bit % 8));
        }
        n++;
    }
    return n == 16;
}
static char status[2048] = "Not connected.";   /* (in a lobby: its line, then each player's and where they are) */

typedef struct {
    int in;
    char name[NP_NAME + 1];
    float pos[3], rot[9];   /* (where they are, as their last motion said) */
    int age, appeared;      /* (their look, as their last appearance said) */
    char gear[GEAR_KINDS][64];   /* (what they wear, by the game's equip slot kind; "" nothing said) */
    uint8_t hands[NP_HANDS_MAX];   /* (what they hold: their appearance's NP_APPEAR_HANDS section; hands_n 0 none, a build without it) */
    char hero[NP_LOOK_ID_MAX];     /* (the character they play: NP_APPEAR_LOOK; "" Link) */
    NpColor colors[NP_LOOK_COLORS_MAX];   /* (and their colours of the age they play: NP_APPEAR_LOOK) */
    int ncolors;
    size_t hands_n;
    uint32_t appears;   /* (their appearances so far) */
    uint32_t poses;
    int64_t pose_at;   /* (when the last pose came, hos_now_ns) */
    uint8_t skel[2048];   /* (their skeleton's pose, as their last motion's tail: host/netplay_skel.c) */
    size_t skel_n;
    uint32_t skel_seq;
    char map[NP_MAP_NAME + 1];   /* (their map, as NP_WHERE says; where_known 0: none said yet, a build before) */
    int where_known, where_event;   /* (where_event: an event plays for them, NP_WHERE_EVENT) */
    float fairy[3];   /* ((Triforce) their fairy (NP_EV_FAIRY), when it last came; on 0 none */
    int fairy_on, fairy_charge;
    int64_t fairy_at, down_at;   /* (down_at: when they last said they are down, NP_FAIRY_DOWN: no fairy heals them) */
} Peer;
static Peer peers[NP_MAX_PLAYERS + 1];
static SRWLOCK peers_lock = SRWLOCK_INIT;   /* (the poses, read by the game's thread: hos_netplay_peer_pose) */
static char lobby_now[NP_NAME + 1];
static int my_id, ping_ms = -1;
/* ((Triforce) what other players found (the right side's popups: gpu/vk/vk_menu.cpp draw_found): netplay/item_names.txt
   (scripts/netplay/sync_list.py, from the player's game) names each told item in the game's 16 languages; language.txt picks
   one. An item another player's save sends that grows (an owned one got, a count up) is a line; the lobby's whole save when we
   join only tells where each stands */
#define FOUND_NAMES 160
#define FOUND_RING 16
static struct {
    uint32_t hash;
    char kind;
    char icon[40];   /* (its actor's name: UI/Tex/Icon/<icon>.bntx its picture) */
    char name[48];
    int32_t last;   /* (the lobby's value as last heard, -1 not yet) */
} found_names[FOUND_NAMES];
static int found_names_n = -1, found_session;
static volatile LONG found_n;
static char found_ring[FOUND_RING][100];
static void found_load(void) {
    static const char *const codes[16] = {"en-US", "en-GB", "fr-CA", "fr", "de", "it", "es", "es-419", "pt-BR", "nl", "pl", "ru", "ja",
                                          "ko", "zh-Hans", "zh-Hant"};
    char dir[MAX_PATH], path[MAX_PATH + 64], line[2048];
    found_names_n = 0;
    if (!hos_game_path_a(dir, sizeof dir)) return;
    char *b = strrchr(dir, '\\'), *f = strrchr(dir, '/'), *sep = b > f ? b : f;
    if (!sep) return;
    *sep = 0;
    int col = 0;
    snprintf(path, sizeof path, "%s/language.txt", dir);
    FILE *lf = fopen(path, "r");
    if (lf) {
        while (fgets(line, sizeof line, lf)) {
            line[strcspn(line, "\r\n")] = 0;
            if (!line[0] || line[0] == '#') continue;
            for (int k = 0; k < 16; k++)
                if (!strcmp(line, codes[k])) col = k;
            break;
        }
        fclose(lf);
    }
    snprintf(path, sizeof path, "%s/netplay/item_names.txt", dir);
    FILE *nf = fopen(path, "r");
    if (!nf) return;
    while (found_names_n < FOUND_NAMES && fgets(line, sizeof line, nf)) {
        line[strcspn(line, "\r\n")] = 0;
        char *field[19] = {0};
        int nfld = 0;
        for (char *p = line; p && nfld < 19;) {
            field[nfld++] = p;
            char *t = strchr(p, '\t');
            if (t) *t = 0, p = t + 1;
            else p = NULL;
        }
        if (nfld < 4) continue;
        const char *nm = nfld > 3 + col && field[3 + col][0] ? field[3 + col] : field[3];
        found_names[found_names_n].hash = (uint32_t)strtoul(field[0], NULL, 16), found_names[found_names_n].kind = field[1][0];
        snprintf(found_names[found_names_n].icon, sizeof found_names[0].icon, "%s", field[2]);
        snprintf(found_names[found_names_n].name, sizeof found_names[0].name, "%s", nm), found_names[found_names_n].last = -1;
        found_names_n++;
    }
    fclose(nf);
    hos_log("netplay: %d items' names for what others find (language %s)", found_names_n, codes[col]);
}
/* an NP_SAVE frame's items: from another player (sender), a line for each named item that grew; from the server, kept only */
static void found_say(char kind, const char *fmt, ...);
static char my_name[NP_NAME + 1];
static void found_frame(uint8_t sender, const uint8_t *p, size_t n, int session) {
    if (found_names_n < 0) found_load();
    if (!found_names_n) return;
    if (session != found_session) {
        found_session = session;
        for (int i = 0; i < found_names_n; i++) found_names[i].last = -1;
    }
    const int told = sender != NP_SERVER_ID && sender != my_id && sender >= 1 && sender <= NP_MAX_PLAYERS;
    for (size_t at = 0; at < n && np_sv_size(p[at]) && at + np_sv_size(p[at]) <= n; at += np_sv_size(p[at])) {
        if (p[at] != NP_SV_SET && p[at] != NP_SV_COUNT) continue;
        uint32_t h;
        int32_t v;
        memcpy(&h, p + at + 1, 4), memcpy(&v, p + at + 5, 4);
        for (int i = 0; i < found_names_n; i++) {
            if (found_names[i].hash != h) continue;
            const int32_t was = found_names[i].last < 0 ? 0 : found_names[i].last;
            if (told && v > was) {
                char who[NP_NAME + 1];
                AcquireSRWLockShared(&peers_lock), snprintf(who, sizeof who, "%s", peers[sender].name), ReleaseSRWLockShared(&peers_lock);
                const char *nm = found_names[i].name, *last = strrchr(nm, ' ');   /* (a medallion "Medallion", a stone its last word: its picture tells which) */
                if (!strncmp(found_names[i].icon, "Item_Medal_", 11) && last) nm = last + 1;
                else if (!strncmp(found_names[i].icon, "Item_Stone_", 11) && last) nm = last + 1;
                if (found_names[i].kind == 'q') found_say('q', "%s\t%s collected\t%s.", found_names[i].icon, who[0] ? who : "A player", nm);
                else found_say('i', "%s\t%s found the\t%s.", found_names[i].icon, who[0] ? who : "A player", nm);
            }
            found_names[i].last = v;
            break;
        }
    }
}
/* ((Triforce) a boss beaten (NP_EV_CLEARED: its target, the players in its map then): "Queen Gohma was defeated by A, B and C." */
static int beaten_boss(int t) { return oot_target_kind(t) == OOT_TGT_BOSS; }
static void beaten_say(int t, uint32_t who) {
    char names[NP_MAX_PLAYERS + 1][NP_NAME + 1];
    int n = 0;
    AcquireSRWLockShared(&peers_lock);
    for (int i = 1; i <= NP_MAX_PLAYERS; i++)
        if (who >> i & 1) {
            const char *nm = i == my_id ? my_name : peers[i].name;
            if (nm[0]) snprintf(names[n++], sizeof names[0], "%s", nm);
        }
    ReleaseSRWLockShared(&peers_lock);
    if (!n) return;
    char list[NP_MAX_PLAYERS * (NP_NAME + 2) + 8] = "";
    size_t at = 0;
    for (int i = 0; i < n; i++)
        at += (size_t)snprintf(list + at, sizeof list - at, "%s%s", i == 0 ? "" : i == n - 1 ? " and " : ", ", names[i]);
    found_say('d', "%s was defeated by %s.", oot_target_name(t), list);
}
static void found_say(char kind, const char *fmt, ...) {
    char line[99];
    va_list a;
    va_start(a, fmt);
    vsnprintf(line, sizeof line, fmt, a);
    va_end(a);
    AcquireSRWLockExclusive(&lock);
    const LONG k = found_n + 1;
    snprintf(found_ring[k % FOUND_RING], sizeof found_ring[0], "%c%s", kind, line);
    ReleaseSRWLockExclusive(&lock);
    InterlockedExchange(&found_n, k);
}
/* host/netplay_mobs.c: our game beat a boss (its target), told to the lobby */
void hos_netplay_say_cleared(int target) {
    if (beaten_boss(target)) InterlockedExchange(&cleared_say, target + 1);
}
static char my_name[NP_NAME + 1], my_map[NP_MAP_NAME + 1];
static int my_event;   /* (as our NP_SCENE said it) */   /* (ours, for the status: as we said HELLO, as our NP_SCENE said) */
static uint32_t audience;   /* (the players in our scene, bit 1 << id: none, no poses sent) */
static char gear_local[GEAR_KINDS][64];   /* (what our Link wears, by equip slot kind: hos_netplay_gear_local, under peers_lock) */
static uint8_t hands_local[NP_HANDS_MAX];   /* (and what he holds, as the appearance's section: hos_netplay_hands_local) */
static size_t hands_local_n;
static volatile LONG appear_dirty;   /* (either changed since the appearance was last looked at) */
static uint32_t chunks_in;

/* the save's shared items (NP_SV_*, host/netplay_save.c): ours queued by the game's thread and sent NP_SAVE_BATCH bytes a
   quarter second, the lobby's as they come for the game's thread to take; both for this join alone (save_session) */
#define SAVE_OUT (64 << 10)
#define SAVE_IN (512 << 10)
static SRWLOCK save_lock = SRWLOCK_INIT;
static uint8_t save_out[SAVE_OUT], save_in[SAVE_IN];
static size_t save_out_n, save_in_n;
static int save_session, save_lost;   /* (under save_lock: counts the joins; the lobby's items that found no room) */
static int save_ask, save_seeded, save_state, rules_have;   /* (under save_lock: ASK and SEEDED to send; STATE heard; NP_RULES heard) */
static NpRules rules_now;   /* (the lobby's) */
#define FLAG_RING 64
static NpFlagEvent flags_out[FLAG_RING], flags_in[FLAG_RING];   /* (one-offs: ours to send, others' to set; under save_lock) */
static unsigned flags_out_r, flags_out_w, flags_in_r, flags_in_w;
/* the enemies (NP_EV_OBJ_*, host/netplay_mobs.c), under objs_lock, this join's alone (objs_session: save_session's from its
   JOINED). Ours, each with its map: the HERE list (a whole list, the newest replacing the last), the bosses' GROUP (a whole
   list too, made with a HERE and sent right after it: HOS_NETPLAY_BOSSES=1), the samples (the newest of each enemy, in the
   order they began to wait) and STATE, REMOVE and DAMAGE as they come; sent at the network tick, and only while their map is
   the network's (scene_sent, variant_sent: another's dropped), within OBJ_RATE bytes a second and a burst of OBJ_BURST (the
   server closes a connection past 64000 a second, all it sends counted): the samples wait for room, a newer one of an enemy
   taking its older one's place and the oldest dropped first when the queue is full; HERE, GROUP and the others never wait.
   The others' events of the network's map alone (objs_in_scene, objs_in_variant: set before our scene goes, so what the
   server gives on our coming in is kept), an event a slot, for the game's thread to take */
#define OBJ_SAMPLES 512
#define OBJ_OUT 512
#define OBJ_IN_SLOTS 64
#define OBJ_RATE 24000.0    /* (bytes a second, steady: our motions and the save's batches take the rest of the server's) */
#define OBJ_BURST 48000.0
#define OBJ_FRAME 19        /* (a sealed frame's own bytes: length, type, MAC) */
#define OBJ_HERE_MOST ((NP_MAX_PAYLOAD - 3 - sizeof(NpObjs)) / sizeof(NpObj))
#define OBJ_GROUP_MOST ((NP_MAX_PAYLOAD - 3 - sizeof(NpObjs)) / sizeof(NpObjGroup))
typedef struct {
    uint32_t scene;
    uint8_t variant, kind;
    uint8_t e[sizeof(NpObj) + sizeof(NpObjHit)];   /* (an entry: the largest kind's room) */
} ObjOut;
static SRWLOCK objs_lock = SRWLOCK_INIT;
static int objs_session;
static struct {
    int due;
    uint32_t scene;
    uint8_t variant, status;
    size_t n;
    NpObj e[OBJ_HERE_MOST];
} objs_here;
static struct {
    int due;
    uint32_t scene;
    uint8_t variant;
    size_t n;
    NpObjGroup e[OBJ_GROUP_MOST];
} objs_group;
static ObjOut objs_samples[OBJ_SAMPLES], objs_out[OBJ_OUT];
static unsigned objs_samples_n, objs_out_r, objs_out_w, objs_lost;
static struct {
    uint8_t sender;
    uint16_t kind, count;
    uint8_t e[NP_MAX_PAYLOAD];
} objs_in[OBJ_IN_SLOTS];
static unsigned objs_in_r, objs_in_w;
static uint32_t objs_in_scene;
static uint8_t objs_in_variant;
/* the thrown things (NP_EV_SHOT, host/netplay_shots.c), under objs_lock, this join's alone: ours, each with its map, sent at
   the network tick as they came while their map is the network's (another's dropped); the others' of the network's map
   (objs_in_scene, objs_in_variant), an event a slot, for the game's thread to take */
#define SHOT_OUT 256
#define SHOT_IN_SLOTS 32
#define SHOT_EVENT_MOST 32
static struct {
    uint32_t scene;
    uint8_t variant;
    NpShot e;
} shots_out[SHOT_OUT];
static unsigned shots_out_r, shots_out_w;
static struct {
    uint8_t sender;
    uint16_t count;
    NpShot e[SHOT_EVENT_MOST];
} shots_in[SHOT_IN_SLOTS];
static unsigned shots_in_r, shots_in_w;
/* the map's breaks (NP_EV_BREAK, host/netplay_breaks.c), as the shots: ours waiting for the network tick, each with its map;
   the others' of the network's map, an event a slot */
#define BREAK_OUT 512
#define BREAK_IN_SLOTS 32
static struct {
    uint32_t scene;
    uint8_t variant;
    NpBreak e;
} breaks_out[BREAK_OUT];
static unsigned breaks_out_r, breaks_out_w;
static struct {
    uint8_t sender;
    uint16_t count;
    NpBreak e[NP_BREAKS_EVENT_MOST];
} breaks_in[BREAK_IN_SLOTS];
static unsigned breaks_in_r, breaks_in_w;
/* our Link's sounds (NP_EV_SOUND, host/netplay_sound.c), as the breaks: ours waiting for the network tick, each with its
   map; the others' of the network's map, an event a slot */
#define SOUND_OUT 256
#define SOUND_IN_SLOTS 64
static struct {
    uint32_t scene;
    uint8_t variant;
    NpSound e;
} sounds_out[SOUND_OUT];
static unsigned sounds_out_r, sounds_out_w;
static struct {
    uint8_t sender;
    uint16_t count;
    NpSound e[NP_SOUNDS_EVENT_MOST];
} sounds_in[SOUND_IN_SLOTS];
static unsigned sounds_in_r, sounds_in_w;
/* the enemies our game made on its own (NP_EV_SPAWN, host/netplay_spawns.c), as the sounds: ours waiting for the network tick,
   each with its map; the others' of the network's place (its scene, either age: each event's variant kept with it), an
   event a slot */
#define SPAWN_OUT 128
#define SPAWN_IN_SLOTS 32
static struct {
    uint32_t scene;
    uint8_t variant;
    NpSpawn e;
} spawns_out[SPAWN_OUT];
static unsigned spawns_out_r, spawns_out_w;
static struct {
    uint8_t sender, variant;
    uint16_t count;
    NpSpawn e[NP_SPAWNS_EVENT_MOST];
} spawns_in[SPAWN_IN_SLOTS];
static unsigned spawns_in_r, spawns_in_w;
/* a boss's verbs (NP_EV_BOSS_VERB, host/netplay_mobs.c, step 2 of the boss plan), as the spawns: ours waiting for the network's
   tick, each with its map, in order; the others' of our map, an event a slot */
#define VERB_OUT 256
#define VERB_IN_SLOTS 32
static struct {
    uint32_t scene;
    uint8_t variant;
    NpBossVerb e;
} verbs_out[VERB_OUT];
static unsigned verbs_out_r, verbs_out_w;
static struct {
    uint8_t sender;
    uint16_t count;
    NpBossVerb e[NP_BOSS_VERBS_EVENT_MOST];
} verbs_in[VERB_IN_SLOTS];
static unsigned verbs_in_r, verbs_in_w;
/* a boss's hatchlings (NP_EV_MINION_HATCH, host/netplay_mobs.c), as the verbs: ours waiting for the network's tick, the others' of our
   map, an event a slot */
#define HATCH_OUT 32
#define HATCH_IN_SLOTS 16
static struct {
    uint32_t scene;
    uint8_t variant;
    NpHatch e;
} hatch_out[HATCH_OUT];
static unsigned hatch_out_r, hatch_out_w;
static struct {
    uint8_t sender;
    uint16_t count;
    NpHatch e[NP_HATCH_EVENT_MOST];
} hatch_in[HATCH_IN_SLOTS];
static unsigned hatch_in_r, hatch_in_w;
/* the lobby's play (NP_EV_LOBBY_PLAY): ours as we made the lobby (the NetPlay tab's scaling rows), the lobby's as last heard; said every
   3 s by its maker, and by a player holding it once nothing was heard for 6 s (and half a second more each player id, so one
   speaks), so a player who joins after its maker left has it too. Under save_lock */
static NpLobbyPlay play_now;
/* ((Triforce) the lobby's named enemies and bosses (host/oot_targets.h): its host's Modifier Logic and each one's rows, under
   save_lock; ours as we would make them when we are its host (make_targets) */
static uint8_t tgt_logic, tgt_steps[OOT_TARGET_COUNT][3], tgt_modes[OOT_TARGET_COUNT][3], tgt_mini_steps[3], tgt_mini_modes[3];
static int tgt_have;
static int play_have, play_making, play_maker, play_host;   /* (play_host: the player id that said it as the lobby's host, 0 none known) */
static int64_t play_heard_at, play_said_at;

static void set_status(int st, const char *fmt, ...);
/* ((Triforce) a lost connection: joined by a connect code, the host's game is the server, so it closed or crashed (its banner);
   else the server's as said */
static void host_gone_or(const char *what) {
    if (InterlockedCompareExchange(&by_code, 0, 0) && !InterlockedCompareExchange(&hosting, 0, 0)) {
        set_status(HOS_NETPLAY_FAILED, "The host's game closed: the session has ended.");
        say_notice("The host's game closed or crashed: the session has ended.");
    } else set_status(HOS_NETPLAY_FAILED, "%s", what);
}
static void set_status(int st, const char *fmt, ...) {
    char line[sizeof status];
    va_list a;
    va_start(a, fmt);
    vsnprintf(line, sizeof line, fmt, a);
    va_end(a);
    AcquireSRWLockExclusive(&lock);
    const int same = !strcmp(line, status);
    snprintf(status, sizeof status, "%s", line);
    ReleaseSRWLockExclusive(&lock);
    const LONG was = InterlockedExchange(&state, st);
    if (was != st && !InterlockedCompareExchange(&hosting, 0, 0) && !InterlockedCompareExchange(&by_code, 0, 0)) {   /* (Global's: a banner) */
        if (st == HOS_NETPLAY_IN_LOBBY) {
            char lobby[64];
            AcquireSRWLockShared(&lock), snprintf(lobby, sizeof lobby, "%s", fields[HOS_NETPLAY_LOBBY]), ReleaseSRWLockShared(&lock);
            say_notice("Connected to lobby %s.", lobby);
        } else if (st == HOS_NETPLAY_FAILED) say_notice("%s %s", was == HOS_NETPLAY_IN_LOBBY ? "Disconnected:" : "Connection failed:", line);
        else if (st == HOS_NETPLAY_OFF && (was == HOS_NETPLAY_IN_LOBBY || was == HOS_NETPLAY_CONNECTING)) say_notice("You left the lobby.");
    }
    if (!same) {   /* (the log's line: a player each, apart) */
        for (char *q = line; *q; q++) if (*q == '\n') *q = '|';
        hos_log("netplay: %s", line);
    }
}

static void settings_path(char *out, size_t cap) {
    char root[MAX_PATH];
    hos_game_path_a(root, sizeof root);
    char *b = strrchr(root, '\\'), *f = strrchr(root, '/'), *slash = b > f ? b : f;
    if (slash) slash[1] = 0;
    snprintf(out, cap, "%snetplay.txt", slash ? root : "");
}

static const char *const keys[HOS_NETPLAY_FIELDS] = {"address", "port", "lobby", "password", "name", "join_code"};

static int auto_connect;   /* (netplay.txt's connected: Connect sets it, Disconnect clears it; under lock) */
/* the rules a lobby we make gets (netplay.txt: randomizer=0|1, sync_ammo, sync_bottles, sync_masks, sync_rupees, each 0|1;
   the NetPlay tab's to come), under lock */
static NpRules make_rules = {1, NP_LOBBY_VANILLA, 0};
static const struct { const char *key; uint16_t bit; } rule_keys[] = {
    {"sync_ammo", NP_SYNC_AMMO}, {"sync_bottles", NP_SYNC_BOTTLES}, {"sync_masks", NP_SYNC_MASKS}, {"sync_rupees", NP_SYNC_RUPEES}};

static void load(void) {   /* (under lock) */
    snprintf(fields[HOS_NETPLAY_ADDRESS], 128, "%s", HOS_NETPLAY_DEFAULT_ADDRESS);   /* (the official server) */
    snprintf(fields[HOS_NETPLAY_PORT], 8, "%d", NP_DEFAULT_PORT);
    snprintf(fields[HOS_NETPLAY_NAME], NP_NAME + 1, "Player");
    char path[MAX_PATH + 16], line[256];
    settings_path(path, sizeof path);
    FILE *f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        for (int i = 0; i < HOS_NETPLAY_FIELDS; i++)
            if (keys[i] && !strcmp(line, keys[i])) snprintf(fields[i], (size_t)caps[i], "%s", eq + 1);
        if (!strcmp(line, "connected")) auto_connect = atoi(eq + 1) == 1;
        if (!strcmp(line, "randomizer")) make_rules.type = atoi(eq + 1) == 1 ? NP_LOBBY_RANDOMIZER : NP_LOBBY_VANILLA;
        for (size_t i = 0; i < sizeof rule_keys / sizeof *rule_keys; i++)
            if (!strcmp(line, rule_keys[i].key))
                make_rules.sync = (uint16_t)(atoi(eq + 1) == 1 ? make_rules.sync | rule_keys[i].bit : make_rules.sync & ~rule_keys[i].bit);
    }
    fclose(f);
}

static void save(void) {   /* (under lock) */
    char path[MAX_PATH + 16];
    settings_path(path, sizeof path);
#ifdef _WIN32
    FILE *f = fopen(path, "w");
#else
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
    if (!f && fd >= 0) close(fd);
    if (f) fchmod(fd, 0600);   /* (a netplay.txt from before: its own mode kept by O_CREAT) */
#endif
    if (!f) return;
    for (int i = 0; i < HOS_NETPLAY_FIELDS; i++)
        if (keys[i]) fprintf(f, "%s=%s\n", keys[i], fields[i]);
    fprintf(f, "connected=%d\n", auto_connect);
    fprintf(f, "randomizer=%d\n", make_rules.type == NP_LOBBY_RANDOMIZER);
    for (size_t i = 0; i < sizeof rule_keys / sizeof *rule_keys; i++) fprintf(f, "%s=%d\n", rule_keys[i].key, (make_rules.sync & rule_keys[i].bit) != 0);
    fclose(f);
}

/* ---- the connection's thread ---- */
typedef struct {
    NpSock fd;
    NpSession ses;
    uint8_t in[2 + NP_SEALED_MAX];
    size_t in_n;
    uint8_t join[NP_NAME + 32], verifier[32];   /* (JOIN's lobby and proof; the verifier for CREATE) */
} Conn;
static Conn conn;

static int send_all(NpSock fd, const uint8_t *p, size_t n) {
    while (n) {
        const long w = (long)send(fd, (const char *)p, (int)n, 0);
        if (w > 0) {
            p += w, n -= (size_t)w;
            continue;
        }
        if (w < 0 && NP_BLOCKED()) {
            struct pollfd pf = {fd, POLLOUT, 0};
            if (np_poll(&pf, 1, 1000) <= 0) return 0;
            continue;
        }
        return 0;
    }
    return 1;
}

static int send_frame(NpSock fd, uint8_t type, const void *p, size_t n) {   /* (sealed) */
    uint8_t buf[2 + NP_SEALED_MAX];
    if (n > NP_MAX_PAYLOAD) return 0;
    return send_all(fd, buf, np_seal(&conn.ses.tx, buf, type, p, n, NULL, 0));
}

/* the keys: NP_KEY each way in the clear, then the session. 0: refused (status said) or the connection lost */
static int key_exchange(NpSock fd, const char *where) {
    uint8_t secret[32], pub[32], hello[NP_HEADER + 2 + 32];
    if (!np_keypair(secret, pub)) {
        set_status(HOS_NETPLAY_FAILED, "No secure random numbers for the connection's keys.");
        return 0;
    }
    hello[0] = 34, hello[1] = 0, hello[2] = NP_KEY, hello[3] = NP_PROTO_VERSION & 0xff, hello[4] = NP_PROTO_VERSION >> 8;
    memcpy(hello + 5, pub, 32);
    int ok = send_all(fd, hello, sizeof hello);
    uint8_t got[NP_HEADER + 160];
    size_t n = 0, want = NP_HEADER;
    for (int waited = 0; ok && n < want && waited < 5000;) {   /* (a frame in the clear: NP_KEY, or NP_ERROR for the version) */
        struct pollfd pf = {fd, POLLIN, 0};
        if (np_poll(&pf, 1, 100) <= 0) {
            waited += 100;
            continue;
        }
        const long r = (long)recv(fd, (char *)got + n, (int)(want - n), 0);
        if (r <= 0) ok = 0;
        else n += (size_t)r;
        if (n >= NP_HEADER) want = NP_HEADER + (got[0] | (size_t)got[1] << 8);
        if (want > sizeof got) ok = 0;
    }
    if (ok && n == want && got[2] == NP_ERROR && n > NP_HEADER + 1) {
        set_status(HOS_NETPLAY_FAILED, "The server refused: %.*s.", (int)(n - NP_HEADER - 1), (const char *)got + NP_HEADER + 1);
        ok = 0;
    } else if (!ok || n != want || got[2] != NP_KEY || n != NP_HEADER + 32 || !np_session(&conn.ses, secret, pub, got + NP_HEADER, 1)) {
        set_status(HOS_NETPLAY_FAILED, "%s did not answer as a Triforce co-op server.", where);
        ok = 0;
    }
    crypto_wipe(secret, sizeof secret);
    return ok;
}

int hos_np_rando_lobby_seed(char *out, size_t cap);   /* host/netplay_rando.c */
static const char *where_of(const char *map, int known, char *out, size_t cap) {   /* (a player's place, in English) */
    if (!known) snprintf(out, cap, "?");
    else if (!map[0]) snprintf(out, cap, "Loading");
    else if (!hos_oot_area_name(map, out, cap)) snprintf(out, cap, "%s", map);
    return out;
}
/* the status in a lobby: its name, the round trip and what it plays; then each player, ourselves among them, and where they are */
static void lobby_line(void) {
    char text[sizeof status], where[96];
    AcquireSRWLockShared(&save_lock);
    const int rando = rules_have && rules_now.type == NP_LOBBY_RANDOMIZER, host = play_maker ? my_id : play_host;
    ReleaseSRWLockShared(&save_lock);
    char seed[NP_NAME + 1] = "";
    if (rando && !hos_np_rando_lobby_seed(seed, sizeof seed)) snprintf(seed, sizeof seed, "none yet");
    int k = snprintf(text, sizeof text, "In lobby %s", lobby_now);
    if (ping_ms >= 0) k += snprintf(text + k, sizeof text - (size_t)k, " (%d ms)", ping_ms);
    if (InterlockedCompareExchange(&hosting, 0, 0)) {   /* (how the others join us) */
        AcquireSRWLockShared(&lock);
        k += snprintf(text + k, sizeof text - (size_t)k, " : Hosting, code %s", my_code);
        ReleaseSRWLockShared(&lock);
    }
    k += rando ? snprintf(text + k, sizeof text - (size_t)k, " : Randomizer Seed %s", seed) : snprintf(text + k, sizeof text - (size_t)k, " : Vanilla");
    for (int i = 1; i <= NP_MAX_PLAYERS && k < (int)sizeof text - 1; i++) {
        const char *const host_mark = i == host ? " (host)" : "";
        if (i == my_id) k += snprintf(text + k, sizeof text - (size_t)k, "\n%s%s->%s", my_name, host_mark, where_of(my_map, 1, where, sizeof where));
        else if (peers[i].in)
            k += snprintf(text + k, sizeof text - (size_t)k, "\n%s%s->%s%s", peers[i].name, host_mark,
                          where_of(peers[i].map, peers[i].where_known, where, sizeof where), peers[i].where_event ? " (cutscene)" : "");
    }
    set_status(HOS_NETPLAY_IN_LOBBY, "%s", text);
}

/* an enemies' event's kind and head into m, its count entries (already at m's entries) after them: the event's size */
static size_t objs_head(uint8_t *m, unsigned kind, uint32_t scene, uint8_t variant, uint8_t status, size_t count) {
    NpObjs h;
    memset(&h, 0, sizeof h);
    h.scene = scene, h.variant = variant, h.version = 1, h.count = (uint16_t)count, h.status = status;
    m[0] = (uint8_t)kind, m[1] = (uint8_t)(kind >> 8), memcpy(m + 2, &h, sizeof h);
    return 2 + sizeof h + count * np_obj_entry(kind);
}

/* the lobby's play from the NetPlay tab's Settings rows as they are now (the sliders' hundredths (0 to 1000 by 5) in twentieths) */
/* each named one's rows (Modifier Logic is gone: every one sent, the logic byte all kinds; its own values taken while its Use Override
   is On, OOT_TGT_OVERRIDE, its kind's else: host/netplay_mobs.c): the event's payload (its size) */
static size_t make_targets(uint8_t *out, size_t cap, uint8_t *logic, uint8_t steps[][3], uint8_t modes[][3], uint8_t ms[3], uint8_t mm[3]) {
    const int le = 1, lb = 1, lm = 1;
    NpTargetsHead h;
    memset(&h, 0, sizeof h), h.version = OOT_TARGETS_VERSION, h.logic = (uint8_t)(le | lb << 1 | lm << 2);
    static const char *const mini_keys[6] = {"np_mini_hp", "np_mini_hp_mode", "np_mini_dmg", "np_mini_dmg_mode", "np_mini_speed", "np_mini_speed_mode"};
    for (int r = 0; r < 3; r++) {   /* (the mini-bosses' one set) */
        const int v = rx_option(HOS_OPT_NP_MINI_SET + r * 2, hos_ini_option(mini_keys[r * 2], 0)),
                  m = rx_option(HOS_OPT_NP_MINI_SET + r * 2 + 1, hos_ini_option(mini_keys[r * 2 + 1], 1));
        h.mini_steps[r] = ms[r] = (uint8_t)(v <= 0 ? 0 : v >= 1000 ? NP_PLAY_STEPS_MOST : (v + 2) / 5);
        mm[r] = (uint8_t)(m >= 0 && m <= 2 ? m : 1), h.mini_modes |= (uint8_t)(mm[r] << (2 * r));
    }
    size_t n = sizeof h;
    for (int t = 0; t < OOT_TARGET_COUNT; t++) {
        const uint8_t on = rx_option(HOS_OPT_NP_TARGET_ON_BASE + t, 0) == 1 ? OOT_TGT_OVERRIDE : 0;
        NpTarget e = {(uint8_t)t, {0, 0, 0}, on};
        for (int r = 0; r < 3; r++) {
            const int v = rx_option(HOS_OPT_NP_TARGET_BASE + t * 6 + r * 2, 0), m = rx_option(HOS_OPT_NP_TARGET_BASE + t * 6 + r * 2 + 1, 1);
            e.steps[r] = (uint8_t)(v <= 0 ? 0 : v >= 1000 ? NP_PLAY_STEPS_MOST : (v + 2) / 5);
            e.modes |= (uint8_t)((m >= 0 && m <= 2 ? m : 1) << (2 * r));
            steps[t][r] = e.steps[r], modes[t][r] = (uint8_t)((m >= 0 && m <= 2 ? m : 1) | on);
        }
        const int wanted = h.logic >> oot_target_kind(t) & 1;
        if (wanted && n + sizeof e <= cap) memcpy(out + n, &e, sizeof e), n += sizeof e, h.count++;
    }
    *logic = h.logic;
    memcpy(out, &h, sizeof h);
    return n;
}
static NpLobbyPlay make_play(void) {
    static const struct { unsigned id; const char *key; } rows[6] = {{HOS_OPT_NP_SCALING, "np_enemy_hp_scale"},
        {HOS_OPT_NP_ENEMY_DAMAGE, "np_enemy_damage_scale"}, {HOS_OPT_NP_ENEMY_SPEED, "np_enemy_speed_scale"},
        {HOS_OPT_NP_BOSS_HP, "np_boss_hp_scale"}, {HOS_OPT_NP_BOSS_DAMAGE, "np_boss_damage_scale"}, {HOS_OPT_NP_BOSS_SPEED, "np_boss_speed_scale"}};
    NpLobbyPlay mine;
    memset(&mine, 0, sizeof mine), mine.version = 5;
    for (int k = 0; k < 6; k++) {
        const int v = rx_option(rows[k].id, hos_ini_option(rows[k].key, 0));
        mine.scaling[k] = (uint8_t)(v <= 0 ? 0 : v >= 1000 ? NP_PLAY_STEPS_MOST : (v + 2) / 5);
    }
    static const struct { unsigned id; const char *key; } mode_rows[6] = {{HOS_OPT_NP_ENEMY_SCALE_MODE, "np_enemy_scale_mode"},
        {HOS_OPT_NP_ENEMY_DMG_MODE, "np_enemy_damage_mode"}, {HOS_OPT_NP_ENEMY_SPEED_MODE, "np_enemy_speed_mode"},
        {HOS_OPT_NP_BOSS_SCALE_MODE, "np_boss_scale_mode"}, {HOS_OPT_NP_BOSS_DMG_MODE, "np_boss_damage_mode"},
        {HOS_OPT_NP_BOSS_SPEED_MODE, "np_boss_speed_mode"}};
    for (int k = 0; k < 6; k++) {   /* (each row's own Scale row) */
        const int m = rx_option(mode_rows[k].id, hos_ini_option(mode_rows[k].key, NP_PLAY_MODE_ADD_PER_PLAYER));
        np_set_row_mode(&mine, k, (unsigned)(m >= 0 && m <= 2 ? m : NP_PLAY_MODE_ADD_PER_PLAYER));
    }
    mine.modes = (uint8_t)(np_row_mode(&mine, 0) | np_row_mode(&mine, 3) << 2);   /* (a version 3 reader's two) */
    {   /* (the Revival Settings page's) */
        const int b = rx_option(HOS_OPT_NP_BLEEDOUT, hos_ini_option("np_bleedout", NP_BLEEDOUT_NONE)),
                  r = rx_option(HOS_OPT_NP_FAIRY_RECHARGE, hos_ini_option("np_fairy_recharge", NP_FAIRY_RECHARGE_DEFAULT)),
                  h = rx_option(HOS_OPT_NP_FAIRY_HEAL, hos_ini_option("np_fairy_heal", NP_FAIRY_HEAL_DEFAULT));
        mine.bleedout = (int16_t)(b < -1 ? -1 : b > 2000 ? 2000 : b);
        mine.fairy_recharge = (uint16_t)(r < 5 ? 5 : r > 600 ? 600 : r);
        mine.fairy_heal = (uint8_t)(h < 1 ? 1 : h > 80 ? 80 : h);
    }
    if (rx_option(HOS_OPT_NP_FRIENDLY_FIRE, hos_ini_option("np_friendly_fire", 0)) == 1) mine.modes |= NP_PLAY_FRIENDLY_FIRE;
    return mine;
}

static int on_frame(uint8_t type, const uint8_t *p, size_t n) {   /* 0: the connection ends */
    switch (type) {
    case NP_WELCOME: return 1;
    case NP_JOINED: {
        if (n < NP_NAME + 2) return 0;
        AcquireSRWLockExclusive(&peers_lock), memset(peers, 0, sizeof peers), ReleaseSRWLockExclusive(&peers_lock);
        AcquireSRWLockExclusive(&save_lock), save_out_n = save_in_n = 0, save_session++, save_lost = 0;
        save_ask = save_seeded = save_state = rules_have = 0;
        play_maker = play_making, play_making = 0, play_have = play_maker, play_heard_at = play_said_at = 0, play_host = 0;   /* (ours when we made it) */
        tgt_have = 0;   /* (the named enemies: the new lobby's host's, when they come) */
        flags_out_r = flags_out_w, flags_in_r = flags_in_w;
        const int joined = save_session;
        ReleaseSRWLockExclusive(&save_lock);
        AcquireSRWLockExclusive(&objs_lock);   /* (the enemies' of the last join: none of them is this one's) */
        objs_session = joined, objs_here.due = 0, objs_samples_n = 0, objs_out_r = objs_out_w, objs_in_r = objs_in_w, objs_lost = 0;
        objs_group.due = 0;
        shots_out_r = shots_out_w, shots_in_r = shots_in_w, breaks_out_r = breaks_out_w, breaks_in_r = breaks_in_w;
        sounds_out_r = sounds_out_w, sounds_in_r = sounds_in_w;
        spawns_out_r = spawns_out_w, spawns_in_r = spawns_in_w;
        verbs_out_r = verbs_out_w, verbs_in_r = verbs_in_w;
        hatch_out_r = hatch_out_w, hatch_in_r = hatch_in_w;
        ReleaseSRWLockExclusive(&objs_lock);
        hos_np_rando_joined();   /* (the lobby's seed: this join's, told after its rules) */
        memcpy(lobby_now, p, NP_NAME), lobby_now[NP_NAME] = 0;
        my_id = p[NP_NAME];
        const int count = p[NP_NAME + 1];
        if (n < (size_t)(NP_NAME + 2 + count * (1 + NP_NAME))) return 0;
        for (int k = 0; k < count; k++) {
            const uint8_t *e = p + NP_NAME + 2 + k * (1 + NP_NAME);
            if (e[0] && e[0] <= NP_MAX_PLAYERS) peers[e[0]].in = 1, memcpy(peers[e[0]].name, e + 1, NP_NAME);
        }
        lobby_line();
        return 1;
    }
    case NP_PEER_IN:
        if (n == 1 + NP_NAME && p[0] && p[0] <= NP_MAX_PLAYERS) {
            memset(&peers[p[0]], 0, sizeof peers[p[0]]);
            peers[p[0]].in = 1, memcpy(peers[p[0]].name, p + 1, NP_NAME);
            hos_log("netplay: %s joined", peers[p[0]].name);
            if (strcmp(my_name, fields[HOS_NETPLAY_NAME])) InterlockedExchange(&name_say, 1);   /* (our name since: theirs to know) */
            lobby_line();
        }
        return 1;
    case NP_WHERE:   /* (where a player is: the status's) */
        if ((n == 1 + NP_MAP_NAME || n == 2 + NP_MAP_NAME) && p[0] && p[0] <= NP_MAX_PLAYERS) {
            memcpy(peers[p[0]].map, p + 1, NP_MAP_NAME), peers[p[0]].map[NP_MAP_NAME] = 0, peers[p[0]].where_known = 1;
            peers[p[0]].where_event = n == 2 + NP_MAP_NAME && (p[1 + NP_MAP_NAME] & NP_WHERE_EVENT);
            for (char *q = peers[p[0]].map; *q; q++) if ((unsigned char)*q < 0x20 || (unsigned char)*q > 0x7e) *q = '?';
            lobby_line();
        }
        return 1;
    case NP_PEER_OUT:
        if (n == 1 && p[0] && p[0] <= NP_MAX_PLAYERS && peers[p[0]].in) {
            hos_log("netplay: %s left (%u poses had come)", peers[p[0]].name, peers[p[0]].poses);
            peers[p[0]].in = 0;
            AcquireSRWLockExclusive(&save_lock);
            if (play_host == p[0]) play_host = 0;   /* (the host gone: none named, its settings kept by those holding them) */
            ReleaseSRWLockExclusive(&save_lock);
            lobby_line();
        }
        return 1;
    case NP_ERROR: {
        char text[160];
        const size_t t = n > 1 ? (n - 1 < sizeof text - 1 ? n - 1 : sizeof text - 1) : 0;
        memcpy(text, p + 1, t), text[t] = 0;
        if (n >= 1 && p[0] == NP_ERR_ENDED) {
            set_status(HOS_NETPLAY_FAILED, "The host ended the session.");
            AcquireSRWLockExclusive(&lock), snprintf(notice, sizeof notice, "The host ended the session."), ReleaseSRWLockExclusive(&lock);
            InterlockedIncrement(&notice_n);
            hos_log("netplay: the host ended the session");
            return 0;
        }
        set_status(HOS_NETPLAY_FAILED, "The server refused: %s.", t ? text : "no reason given");
        return 0;
    }
    case NP_PONG:
        if (n == 4) {
            const uint32_t sent = (uint32_t)(p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24);
            ping_ms = (int)((uint32_t)(hos_now_ns() / 1000000) - sent);
            lobby_line();
        }
        return 1;
    case NP_APPEAR:
        if (n >= 1 + sizeof(NpAppear) && p[0] && p[0] <= NP_MAX_PLAYERS && peers[p[0]].in) {
            AcquireSRWLockExclusive(&peers_lock);
            Peer *e = &peers[p[0]];
            e->age = p[2] ? 1 : 0, e->appeared = 1, e->appears++;
            memset(e->gear, 0, sizeof e->gear), e->hands_n = 0, e->hero[0] = 0, e->ncolors = 0;
            size_t at = 1 + sizeof(NpAppear);
            for (int k = 0; k < p[4] && at + 3 <= n; k++) {   /* (its sections: kind, length, data) */
                const uint8_t kind = p[at];
                const size_t len = (size_t)(p[at + 1] | p[at + 2] << 8);
                at += 3;
                if (at + len > n) break;
                if (kind == NP_APPEAR_GEAR && len >= 1) {
                    size_t g = at + 1;
                    for (int j = 0; j < p[at] && g + 2 <= at + len; j++) {
                        const uint8_t slot = p[g], l = p[g + 1];
                        g += 2;
                        if (g + l > at + len) break;
                        if (slot < GEAR_KINDS && l < 64) memcpy(e->gear[slot], p + g, l), e->gear[slot][l] = 0;
                        g += l;
                    }
                }
                if (kind == NP_APPEAR_HANDS && len >= 1 && len <= NP_HANDS_MAX) memcpy(e->hands, p + at, len), e->hands_n = len;
                if (kind == NP_APPEAR_LOOK && len >= 1 && p[at] < NP_LOOK_ID_MAX && 1 + (size_t)p[at] <= len) {
                    memcpy(e->hero, p + at + 1, p[at]), e->hero[p[at]] = 0;
                    size_t c = at + 1 + p[at];   /* (the colours after it) */
                    const int count = c < at + len ? p[c++] : 0;
                    for (int j = 0; j < count && e->ncolors < NP_LOOK_COLORS_MAX && c < at + len; j++) {
                        const size_t pl = p[c];
                        if (pl == 0 || pl >= NP_LOOK_PART_MAX || c + 1 + pl + 3 > at + len) break;
                        NpColor *col = &e->colors[e->ncolors++];
                        memcpy(col->part, p + c + 1, pl), col->part[pl] = 0, memcpy(col->rgb, p + c + 1 + pl, 3);
                        c += 1 + pl + 3;
                    }
                    for (char *h = e->hero; *h; h++) if (!((*h >= 'a' && *h <= 'z') || (*h >= '0' && *h <= '9') || *h == '_')) { e->hero[0] = 0; break; }
                }
                at += len;
            }
            ReleaseSRWLockExclusive(&peers_lock);
        }
        return 1;
    case NP_MOTION:
        if (n >= 1 + sizeof(NpMotion) && p[0] && p[0] <= NP_MAX_PLAYERS && peers[p[0]].in) {
            NpMotion m;
            memcpy(&m, p + 1, sizeof m);
            AcquireSRWLockExclusive(&peers_lock);
            Peer *e = &peers[p[0]];
            memcpy(e->pos, m.pos, sizeof e->pos), np_rows_of(m.rot, e->rot);
            e->poses++, e->pose_at = hos_now_ns();
            const uint8_t *tail = p + 1 + sizeof m;
            const size_t tn = n - 1 - sizeof m;
            int good = 1;
            if (tn) good = tail[0] == SK_TAG && tn <= sizeof e->skel;
            if (tn && good) memcpy(e->skel, tail, tn), e->skel_n = tn, e->skel_seq++;
            ReleaseSRWLockExclusive(&peers_lock);
            static int said;
            if (!good && said++ < 5) hos_log("netplay: a pose from %s did not read", e->name);
        }
        return 1;
    case NP_CREATE_ASK: {   /* (no such lobby yet: made, with the password's verifier and our rules) */
        uint8_t create[NP_NAME + 32 + sizeof(NpRules)];
        AcquireSRWLockShared(&lock);
        NpRules r = make_rules;
        ReleaseSRWLockShared(&lock);
        r.sync = (uint16_t)(r.sync & ~(NP_RULE_FRIENDLY_FIRE | NP_RULE_SCALING));   /* (the Settings rows: gpu/vk/vk_menu.cpp) */
        if (rx_option(HOS_OPT_NP_FRIENDLY_FIRE, hos_ini_option("np_friendly_fire", 0)) == 1) r.sync |= NP_RULE_FRIENDLY_FIRE;
        {   /* (the old 2-bit rule: Enemy HP's setting rounded, at most 3) */
            const int hp = (rx_option(HOS_OPT_NP_SCALING, hos_ini_option("np_enemy_hp_scale", 0)) + 50) / 100;
            r.sync |= (uint16_t)((hp < 3 ? hp : 3) << NP_RULE_SCALING_SHIFT);
        }
        memcpy(create, conn.join, NP_NAME), memcpy(create + NP_NAME, conn.verifier, 32), memcpy(create + NP_NAME + 32, &r, sizeof r);
        {   /* (the lobby's play we make it with, said by us once in it) */
            const NpLobbyPlay mine = make_play();
            AcquireSRWLockExclusive(&save_lock), play_now = mine, play_making = 1, ReleaseSRWLockExclusive(&save_lock);
        }
        set_status(HOS_NETPLAY_CONNECTING, "Making lobby '%.*s'...", NP_NAME, (const char *)conn.join);
        return send_frame(conn.fd, NP_CREATE, create, sizeof create);
    }
    case NP_RULES:
        if (n == sizeof(NpRules)) {
            AcquireSRWLockExclusive(&save_lock), memcpy(&rules_now, p, sizeof rules_now), rules_have = 1, ReleaseSRWLockExclusive(&save_lock);
            hos_log("netplay: the lobby's rules: %s; it shares the ammo %s, the bottles' contents %s, the masks %s, the rupees %s",
                    rules_now.type == NP_LOBBY_RANDOMIZER ? "a randomizer's" : "vanilla", rules_now.sync & NP_SYNC_AMMO ? "yes" : "no",
                    rules_now.sync & NP_SYNC_BOTTLES ? "yes" : "no", rules_now.sync & NP_SYNC_MASKS ? "yes" : "no",
                    rules_now.sync & NP_SYNC_RUPEES ? "yes" : "no");
            hos_log("netplay: the lobby's play: friendly fire %s, enemy scaling %s", rules_now.sync & NP_RULE_FRIENDLY_FIRE ? "on" : "off",
                    (const char *[]){"the game's own", "1x a player", "2x a player", "3x a player"}[(rules_now.sync & NP_RULE_SCALING) >> NP_RULE_SCALING_SHIFT]);
            hos_np_rando_rules(rules_now.type == NP_LOBBY_RANDOMIZER);   /* (ours read: the lobby says its seed next) */
            lobby_line();
        }
        return 1;
    case NP_SEED:   /* (a randomizer lobby's seed: host/netplay_rando.c) */
        hos_np_rando_frame(p, n);
        lobby_line();
        return 1;
    case NP_SAVE_STATE:
        if (n == 1) AcquireSRWLockExclusive(&save_lock), save_state = p[0], ReleaseSRWLockExclusive(&save_lock);
        return 1;
    case NP_AUDIENCE:
        if (n == 4) audience = (uint32_t)(p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24), lobby_line();
        return 1;
    case NP_EVENT:
        if ((n == 3 + sizeof(NpLobbyPlay) || n == 3 + NP_LOBBY_PLAY_V4 || n == 3 + NP_LOBBY_PLAY_V3) && (p[1] | p[2] << 8) == NP_EV_LOBBY_PLAY) {   /* (the lobby's play: its maker's, or kept by another) */
            NpLobbyPlay lp;
            memset(&lp, 0, sizeof lp), memcpy(&lp, p + 3, n - 3);
            int changed = 0;
            AcquireSRWLockExclusive(&save_lock);
            const int known = n == 3 + sizeof lp ? lp.version == 5 : n == 3 + NP_LOBBY_PLAY_V4 ? lp.version == 4 : lp.version >= 1 && lp.version <= 3;
            const int host_was = play_host;
            if (known && lp.version >= 3 && (lp.modes & NP_PLAY_FROM_HOST)) play_host = p[0];
            const int host_new = play_host != host_was;
            if (known && !play_maker) {   /* (kept as version 5: twentieths, a mode a row, the revival rows; an older build's as its rule had them) */
                for (int k = 0; k < 6; k++) {
                    const unsigned v = lp.scaling[k];
                    lp.scaling[k] = (uint8_t)(lp.version == 1 ? (v <= 3 ? 20 * v : 0) : lp.version == 2 ? (v <= 100 ? 2 * v : 0) : v <= NP_PLAY_STEPS_MOST ? v : 0);
                }
                const unsigned me = lp.modes & 3u, mb = (lp.modes >> 2) & 3u;
                for (int k = 0; k < 6; k++) {
                    const unsigned m = lp.version >= 4 ? np_row_mode(&lp, k) : lp.version == 3 ? (k < 3 ? me : mb)
                                     : lp.version == 2 ? NP_PLAY_MODE_TIMES_PLAYER : NP_PLAY_MODE_ADD_PER_PLAYER;   /* (version 1's 1x: 100% x P) */
                    np_set_row_mode(&lp, k, m <= 2 ? m : NP_PLAY_MODE_ADD_PER_PLAYER);
                }
                lp.modes &= NP_PLAY_FRIENDLY_FIRE;
                if (lp.version < 5) lp.bleedout = NP_BLEEDOUT_NONE, lp.fairy_recharge = NP_FAIRY_RECHARGE_DEFAULT, lp.fairy_heal = NP_FAIRY_HEAL_DEFAULT;
                lp.bleedout = lp.bleedout < -1 ? -1 : lp.bleedout > 2000 ? 2000 : lp.bleedout;
                lp.fairy_recharge = lp.fairy_recharge < 5 ? 5 : lp.fairy_recharge > 600 ? 600 : lp.fairy_recharge;
                lp.fairy_heal = lp.fairy_heal < 1 ? 1 : lp.fairy_heal > 80 ? 80 : lp.fairy_heal;
                lp.version = 5;
                changed = !play_have || memcmp(&play_now, &lp, sizeof lp);
                play_now = lp, play_have = 1;
            }
            if (known) play_heard_at = hos_now_ns();
            ReleaseSRWLockExclusive(&save_lock);
            if (host_new) lobby_line();
            if (changed) {
                static const char *const mode[4] = {"Static", "Add Per Player", "Times Player", "?"};
                static const char *const row[6] = {"enemy HP", "enemy damage", "enemy speed", "boss HP", "boss damage", "boss speed"};
                char line[400];
                int k = snprintf(line, sizeof line, "netplay: the lobby's scaling (player %u's):", (unsigned)p[0]);
                for (int r = 0; r < 6 && k < (int)sizeof line; r++)
                    k += snprintf(line + k, sizeof line - (size_t)k, "%s %s %u.%02u (%s)", r ? "," : "", row[r], lp.scaling[r] / 20u,
                                  lp.scaling[r] % 20u * 5u, mode[np_row_mode(&lp, r)]);
                hos_log("%s; 0: the game's own", line);
            }
        } else if (n >= 3 + sizeof(NpTargetsHead) && (p[1] | p[2] << 8) == NP_EV_LOBBY_TARGETS) {   /* (the host's named enemies) */
            NpTargetsHead h;
            memcpy(&h, p + 3, sizeof h);
            if (h.version == OOT_TARGETS_VERSION && n == 3 + sizeof h + (size_t)h.count * sizeof(NpTarget)) {
                AcquireSRWLockExclusive(&save_lock);
                if (!play_maker) {
                    tgt_logic = h.logic & 7;
                    for (int r = 0; r < 3; r++) {
                        const unsigned m = (h.mini_modes >> (2 * r)) & 3u;
                        tgt_mini_steps[r] = h.mini_steps[r] <= NP_PLAY_STEPS_MOST ? h.mini_steps[r] : 0, tgt_mini_modes[r] = (uint8_t)(m <= 2 ? m : 1);
                    }
                    for (int t = 0; t < OOT_TARGET_COUNT; t++)
                        for (int r = 0; r < 3; r++) tgt_steps[t][r] = 0, tgt_modes[t][r] = NP_PLAY_MODE_ADD_PER_PLAYER;
                    for (unsigned i = 0; i < h.count; i++) {
                        NpTarget e;
                        memcpy(&e, p + 3 + sizeof h + i * sizeof e, sizeof e);
                        if (e.target >= OOT_TARGET_COUNT) continue;
                        for (int r = 0; r < 3; r++) {
                            const unsigned m = (e.modes >> (2 * r)) & 3u;
                            tgt_steps[e.target][r] = e.steps[r] <= NP_PLAY_STEPS_MOST ? e.steps[r] : 0;
                            tgt_modes[e.target][r] = (uint8_t)((m <= 2 ? m : 1) | (e.modes & OOT_TGT_OVERRIDE));
                        }
                    }
                    tgt_have = 1;
                }
                ReleaseSRWLockExclusive(&save_lock);
            }
        } else if (n == 3 + sizeof(NpFairyHeal) && (p[1] | p[2] << 8) == NP_EV_FAIRY_HEAL && p[0] && p[0] <= NP_MAX_PLAYERS) {   /* (a fairy's heal) */
            NpFairyHeal fh;
            memcpy(&fh, p + 3, sizeof fh);
            int hos_oot_death_state(void);
            if (fh.target == my_id && fh.quarters && !hos_oot_death_state()) {   /* (the game's own recovery hearts on our Link; a fairy heals, never revives: not while we are down) */
                void hos_netplay_give_hearts(int n);
                const int hearts = (fh.quarters + 2) / 4 > 0 ? (fh.quarters + 2) / 4 : 1;
                hos_netplay_give_hearts(hearts);
                hos_log("netplay: %s's fairy heals us: %d recovery heart(s)", peers[p[0]].name, hearts);
                say_notice("%s's fairy healed you (+%d heart%s).", peers[p[0]].name, hearts, hearts == 1 ? "" : "s");
            }
        } else if (n == 8 && (p[1] | p[2] << 8) == NP_EV_CLEARED && p[0] && p[0] <= NP_MAX_PLAYERS) {   /* (a boss beaten by them) */
            const uint32_t who = (uint32_t)(p[4] | p[5] << 8 | p[6] << 16 | (uint32_t)p[7] << 24) | 1u << p[0];
            if (beaten_boss(p[3])) beaten_say(p[3], who), hos_log("netplay: %s beat %s", peers[p[0]].name, oot_target_name(p[3]));
        } else if (n == 3 && (p[1] | p[2] << 8) == NP_EV_REVIVING && p[0] && p[0] <= NP_MAX_PLAYERS) {   /* (their fairy revive: shown on their puppet) */
            void hos_netplay_revival_fairy(int id);
            hos_netplay_revival_fairy(p[0]);
            hos_log("netplay: %s is revived by a fairy", peers[p[0]].name);
        } else if (n == 3 + sizeof(NpRevive) && (p[1] | p[2] << 8) == NP_EV_REVIVE && p[0] && p[0] <= NP_MAX_PLAYERS) {   /* (a fairy given us) */
            NpRevive rv;
            memcpy(&rv, p + 3, sizeof rv);
            int hos_oot_death_state(void);
            if (rv.target == my_id && hos_oot_death_state() == 1) {
                void hos_oot_death_revive(void);
                hos_oot_death_revive();
                hos_log("netplay: %s gave us a fairy: revived", peers[p[0]].name);
                say_notice("%s revived you with a fairy!", peers[p[0]].name);
            }
        } else if (n == 3 + sizeof(NpFairy) && (p[1] | p[2] << 8) == NP_EV_FAIRY && p[0] && p[0] <= NP_MAX_PLAYERS) {   /* (a player's fairy) */
            NpFairy f;
            memcpy(&f, p + 3, sizeof f);
            AcquireSRWLockExclusive(&peers_lock);
            Peer *e = &peers[p[0]];
            char fell[NP_NAME + 1] = "";
            if (!f.on && (f.spare[0] & NP_FAIRY_DOWN)) {   /* (down, not a fairy) */
                if (hos_now_ns() - e->down_at > 3000000000LL) snprintf(fell, sizeof fell, "%s", e->name);
                e->down_at = hos_now_ns();
            } else {
                if (f.on && !e->fairy_on) hos_log("netplay: %s is a fairy", e->name);
                memcpy(e->fairy, f.pos, sizeof e->fairy), e->fairy_on = f.on, e->fairy_charge = f.charge, e->fairy_at = hos_now_ns(), e->down_at = 0;
            }
            ReleaseSRWLockExclusive(&peers_lock);
            if (fell[0]) navi_say("%s is down!", fell);
        } else if (n == 3 + NP_NAME && (p[1] | p[2] << 8) == NP_EV_NAME && p[0] && p[0] <= NP_MAX_PLAYERS) {   /* (a player's new name) */
            char nm[NP_NAME + 1];
            memcpy(nm, p + 3, NP_NAME), nm[NP_NAME] = 0;
            int good = nm[0] != 0;
            for (const char *q = nm; *q; q++) good &= (unsigned char)*q >= 0x20 && (unsigned char)*q < 0x7f;
            if (good && strcmp(peers[p[0]].name, nm)) {
                hos_log("netplay: %s is now %s", peers[p[0]].name, nm);
                memcpy(peers[p[0]].name, nm, NP_NAME + 1);
                lobby_line();
            }
        } else if (n == 3 + sizeof(NpFlagEvent) && (p[1] | p[2] << 8) == NP_EV_FLAG) {   /* (another's one-off, in our scene) */
            AcquireSRWLockExclusive(&save_lock);
            if (flags_in_w - flags_in_r < FLAG_RING) memcpy(&flags_in[flags_in_w++ % FLAG_RING], p + 3, sizeof(NpFlagEvent));
            ReleaseSRWLockExclusive(&save_lock);
        } else if (n >= 3 + sizeof(NpObjs) && np_obj_entry((unsigned)(p[1] | p[2] << 8))) {   /* (the enemies': kept when of our map) */
            const unsigned kind = (unsigned)(p[1] | p[2] << 8);
            NpObjs h;
            memcpy(&h, p + 3, sizeof h);
            /* (whole events alone; HERE and GROUP are the server's alone: an old server relays the others' to us) */
            if (h.version != 1 || !h.count || n != 3 + sizeof h + (size_t)h.count * np_obj_entry(kind) || kind == NP_EV_OBJ_HERE ||
                kind == NP_EV_OBJ_GROUP)
                return 1;
            AcquireSRWLockExclusive(&objs_lock);
            if (h.scene && h.scene == objs_in_scene && h.variant == objs_in_variant) {
                if (objs_in_w - objs_in_r < OBJ_IN_SLOTS) {
                    const unsigned at = objs_in_w++ % OBJ_IN_SLOTS;
                    objs_in[at].sender = p[0], objs_in[at].kind = (uint16_t)kind, objs_in[at].count = h.count;
                    memcpy(objs_in[at].e, p + 3 + sizeof h, (size_t)h.count * np_obj_entry(kind));
                } else objs_lost++;
            }
            ReleaseSRWLockExclusive(&objs_lock);
        } else if (n >= 3 + sizeof(NpObjs) && (p[1] | p[2] << 8) == NP_EV_SHOT) {   /* (thrown things: kept when of our map) */
            NpObjs h;
            memcpy(&h, p + 3, sizeof h);
            if (h.version != 1 || !h.count || h.count > SHOT_EVENT_MOST || n != 3 + sizeof h + (size_t)h.count * sizeof(NpShot)) return 1;
            AcquireSRWLockExclusive(&objs_lock);
            if (h.scene && h.scene == objs_in_scene && h.variant == objs_in_variant) {
                if (shots_in_w - shots_in_r < SHOT_IN_SLOTS) {
                    const unsigned at = shots_in_w++ % SHOT_IN_SLOTS;
                    shots_in[at].sender = p[0], shots_in[at].count = h.count;
                    memcpy(shots_in[at].e, p + 3 + sizeof h, (size_t)h.count * sizeof(NpShot));
                } else objs_lost++;
            }
            ReleaseSRWLockExclusive(&objs_lock);
        } else if (n >= 3 + sizeof(NpObjs) && (p[1] | p[2] << 8) == NP_EV_BREAK) {   /* (a map's breaks: kept when of our map) */
            NpObjs h;
            memcpy(&h, p + 3, sizeof h);
            if (h.version != 1 || !h.count || h.count > NP_BREAKS_EVENT_MOST || n != 3 + sizeof h + (size_t)h.count * sizeof(NpBreak)) return 1;
            AcquireSRWLockExclusive(&objs_lock);
            if (h.scene && h.scene == objs_in_scene && h.variant == objs_in_variant) {
                if (breaks_in_w - breaks_in_r < BREAK_IN_SLOTS) {
                    const unsigned at = breaks_in_w++ % BREAK_IN_SLOTS;
                    breaks_in[at].sender = p[0], breaks_in[at].count = h.count;
                    memcpy(breaks_in[at].e, p + 3 + sizeof h, (size_t)h.count * sizeof(NpBreak));
                } else objs_lost++;
            }
            ReleaseSRWLockExclusive(&objs_lock);
        } else if (n >= 3 + sizeof(NpObjs) && (p[1] | p[2] << 8) == NP_EV_SOUND) {   /* (a player's sounds: kept when of our map) */
            NpObjs h;
            memcpy(&h, p + 3, sizeof h);
            if (h.version != 1 || !h.count || h.count > NP_SOUNDS_EVENT_MOST || n != 3 + sizeof h + (size_t)h.count * sizeof(NpSound)) return 1;
            AcquireSRWLockExclusive(&objs_lock);
            if (h.scene && h.scene == objs_in_scene && h.variant == objs_in_variant) {
                if (sounds_in_w - sounds_in_r < SOUND_IN_SLOTS) {
                    const unsigned at = sounds_in_w++ % SOUND_IN_SLOTS;
                    sounds_in[at].sender = p[0], sounds_in[at].count = h.count;
                    memcpy(sounds_in[at].e, p + 3 + sizeof h, (size_t)h.count * sizeof(NpSound));
                } else objs_lost++;
            }
            ReleaseSRWLockExclusive(&objs_lock);
        } else if (n >= 3 + sizeof(NpObjs) && (p[1] | p[2] << 8) == NP_EV_SPAWN) {   /* (another's spawns: kept when of our place, either age) */
            NpObjs h;
            memcpy(&h, p + 3, sizeof h);
            if (h.version != 1 || !h.count || h.count > NP_SPAWNS_EVENT_MOST || n != 3 + sizeof h + (size_t)h.count * sizeof(NpSpawn)) return 1;
            AcquireSRWLockExclusive(&objs_lock);
            if (h.scene && h.scene == objs_in_scene) {
                if (spawns_in_w - spawns_in_r < SPAWN_IN_SLOTS) {
                    const unsigned at = spawns_in_w++ % SPAWN_IN_SLOTS;
                    spawns_in[at].sender = p[0], spawns_in[at].variant = h.variant, spawns_in[at].count = h.count;
                    memcpy(spawns_in[at].e, p + 3 + sizeof h, (size_t)h.count * sizeof(NpSpawn));
                } else objs_lost++;
            }
            ReleaseSRWLockExclusive(&objs_lock);
        } else if (n >= 3 + sizeof(NpObjs) && (p[1] | p[2] << 8) == NP_EV_BOSS_VERB) {   /* (a boss's owner's verbs: kept when of our map) */
            NpObjs h;
            memcpy(&h, p + 3, sizeof h);
            if (h.version != 1 || !h.count || h.count > NP_BOSS_VERBS_EVENT_MOST || n != 3 + sizeof h + (size_t)h.count * sizeof(NpBossVerb))
                return 1;
            AcquireSRWLockExclusive(&objs_lock);
            if (h.scene && h.scene == objs_in_scene && h.variant == objs_in_variant) {
                if (verbs_in_w - verbs_in_r < VERB_IN_SLOTS) {
                    const unsigned at = verbs_in_w++ % VERB_IN_SLOTS;
                    verbs_in[at].sender = p[0], verbs_in[at].count = h.count;
                    memcpy(verbs_in[at].e, p + 3 + sizeof h, (size_t)h.count * sizeof(NpBossVerb));
                } else objs_lost++;
            }
            ReleaseSRWLockExclusive(&objs_lock);
        } else if (n >= 3 + sizeof(NpObjs) && (p[1] | p[2] << 8) == NP_EV_MINION_HATCH) {   /* (a boss's hatchlings: kept when of our map) */
            NpObjs h;
            memcpy(&h, p + 3, sizeof h);
            if (h.version != 1 || !h.count || h.count > NP_HATCH_EVENT_MOST || n != 3 + sizeof h + (size_t)h.count * sizeof(NpHatch)) return 1;
            AcquireSRWLockExclusive(&objs_lock);
            if (h.scene && h.scene == objs_in_scene && h.variant == objs_in_variant) {
                if (hatch_in_w - hatch_in_r < HATCH_IN_SLOTS) {
                    const unsigned at = hatch_in_w++ % HATCH_IN_SLOTS;
                    hatch_in[at].sender = p[0], hatch_in[at].count = h.count;
                    memcpy(hatch_in[at].e, p + 3 + sizeof h, (size_t)h.count * sizeof(NpHatch));
                } else objs_lost++;
            }
            ReleaseSRWLockExclusive(&objs_lock);
        }
        return 1;
    case NP_SAVE:   /* (the lobby's items new to us, whole items only) */
        if (n >= 2) {
            size_t at = 1;
            while (at < n && np_sv_size(p[at]) && at + np_sv_size(p[at]) <= n) at += np_sv_size(p[at]);
            chunks_in++;
            AcquireSRWLockExclusive(&save_lock);
            if (save_in_n + at - 1 <= SAVE_IN) memcpy(save_in + save_in_n, p + 1, at - 1), save_in_n += at - 1;
            else save_lost += 1;
            const int sess = save_session;
            ReleaseSRWLockExclusive(&save_lock);
            found_frame(p[0], p + 1, at - 1, sess);
        }
        return 1;
    default: return 1;
    }
}

static NpSock dial(const char *host, const char *port) {
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC, hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &res) || !res) return NP_BAD;
    NpSock fd = NP_BAD;
    for (struct addrinfo *a = res; a && fd == NP_BAD && InterlockedCompareExchange(&want, 1, 1); a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd == NP_BAD) continue;
#ifdef _WIN32
        u_long nb = 1;
        ioctlsocket(fd, FIONBIO, &nb);
#else
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
#endif
        int ok = !connect(fd, a->ai_addr, (int)a->ai_addrlen);
        if (!ok && NP_BLOCKED()) {
            struct pollfd pf = {fd, POLLOUT, 0};
            for (int waited = 0; waited < 5000 && !ok && InterlockedCompareExchange(&want, 1, 1); waited += 100) {
                if (np_poll(&pf, 1, 100) > 0) {
                    int err = 0;
                    socklen_t el = sizeof err;
                    getsockopt(fd, SOL_SOCKET, SO_ERROR, (char *)&err, &el);
                    ok = !err;
                    break;
                }
            }
        }
        if (!ok) np_close(fd), fd = NP_BAD;
    }
    freeaddrinfo(res);
    if (fd != NP_BAD) {
        const int on = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&on, sizeof on);
    }
    return fd;
}

int hos_netplay_lobby_revival(int *bleedout, int *recharge, int *heal);
static DWORD WINAPI net_main(void *arg) {
    (void)arg;
    char host[128], port[8], lobby[NP_NAME + 1], pass[PASSWORD_CAP], name[NP_NAME + 1];
    AcquireSRWLockShared(&lock);
    if (InterlockedCompareExchange(&by_code, 0, 0)) {   /* (Self Host: ours, or the Join code's) */
        snprintf(host, sizeof host, "%s", InterlockedCompareExchange(&hosting, 0, 0) ? "127.0.0.1" : code_host);
        snprintf(port, sizeof port, "%s", code_port);
        snprintf(lobby, sizeof lobby, "%s", SELF_HOST_LOBBY), snprintf(pass, sizeof pass, "%s", code_pass);
    } else {
        snprintf(host, sizeof host, "%s", fields[HOS_NETPLAY_ADDRESS]), snprintf(port, sizeof port, "%s", fields[HOS_NETPLAY_PORT]);
        snprintf(lobby, sizeof lobby, "%s", fields[HOS_NETPLAY_LOBBY]), snprintf(pass, sizeof pass, "%s", fields[HOS_NETPLAY_PASSWORD]);
    }
    snprintf(name, sizeof name, "%s", fields[HOS_NETPLAY_NAME]);
    ReleaseSRWLockShared(&lock);
    my_id = 0, ping_ms = -1, chunks_in = 0, lobby_now[0] = 0, audience = 0, my_map[0] = 0, my_event = 0;
    uint32_t scene_sent = 0;
    int scene_told = 0;
    int appear_told = 0;
    static uint8_t appear_sent[NP_APPEAR_MAX];   /* (the appearance last sent: a new one only when it differs) */
    size_t appear_len = 0;
    int64_t appear_at = 0;   /* (appear_at: when the last went) */
    AcquireSRWLockExclusive(&peers_lock), memset(peers, 0, sizeof peers), ReleaseSRWLockExclusive(&peers_lock);
    memset(&conn, 0, sizeof conn);
    char where[160];
    snprintf(where, sizeof where, "%s:%s", host, port);
    set_status(HOS_NETPLAY_CONNECTING, "Connecting to %s...", where);
    /* (the lobby's verifier from its password, and this thread's copy of the password wiped after) */
    const int verified = np_verifier(conn.verifier, lobby, pass);
    crypto_wipe(pass, sizeof pass);
    conn.fd = verified ? dial(host, port) : NP_BAD;
    if (conn.fd == NP_BAD) {
        if (!verified) set_status(HOS_NETPLAY_FAILED, "Not enough memory to check the lobby's password.");
        else if (InterlockedCompareExchange(&want, 1, 1)) set_status(HOS_NETPLAY_FAILED, "Could not reach %s.", where);
        else set_status(HOS_NETPLAY_OFF, "Not connected.");
        crypto_wipe(&conn, sizeof conn);
        InterlockedExchange(&running, 0);
        return 0;
    }
    int alive = key_exchange(conn.fd, where);
    if (alive) {
        uint8_t hello[NP_NAME] = {0};
        memcpy(hello, name, strlen(name));
        snprintf(my_name, sizeof my_name, "%s", name);
        memset(conn.join, 0, sizeof conn.join);
        memcpy(conn.join, lobby, strlen(lobby));
        np_proof(conn.join + NP_NAME, conn.verifier, conn.ses.transcript);
        alive = send_frame(conn.fd, NP_HELLO, hello, sizeof hello) && send_frame(conn.fd, NP_JOIN, conn.join, sizeof conn.join);
        if (alive) set_status(HOS_NETPLAY_CONNECTING, "Joining lobby '%s' on %s...", lobby, where);
    }
    int64_t next_tick = hos_now_ns(), next_ping = next_tick + 1000000000LL;
    uint32_t tick = 0;
    int64_t next_save = next_tick, next_appear = next_tick, next_objs = next_tick, objs_at = next_tick;
    double objs_tokens = OBJ_BURST;   /* (the enemies' events' bytes that may go now: OBJ_RATE a second, OBJ_BURST at most) */
    unsigned variant_sent = 0;   /* (our map's variant of the scene's place, np_place) */
    while (alive && InterlockedCompareExchange(&want, 1, 1)) {
        struct pollfd pf = {conn.fd, POLLIN, 0};
        const int r = np_poll(&pf, 1, 20);
        if (r > 0 && (pf.revents & (POLLIN | POLLHUP | POLLERR))) {
            const long got = (long)recv(conn.fd, (char *)conn.in + conn.in_n, (int)(sizeof conn.in - conn.in_n), 0);
            if (got <= 0 && !(got < 0 && NP_BLOCKED())) {
                if (InterlockedCompareExchange(&state, 0, 0) != HOS_NETPLAY_FAILED) host_gone_or("The server closed the connection.");
                break;
            }
            if (got > 0) conn.in_n += (size_t)got;
            size_t at = 0;
            while (alive && conn.in_n - at >= 2) {
                const size_t n = conn.in[at] | (size_t)conn.in[at + 1] << 8;
                if (n > NP_SEALED_MAX) {
                    set_status(HOS_NETPLAY_FAILED, "The server sent a frame too large.");
                    alive = 0;
                    break;
                }
                if (conn.in_n - at < 2 + n) break;
                uint8_t type, *payload;
                size_t size;
                if (!np_open(&conn.ses.rx, conn.in + at, conn.in + at + 2, n, &type, &payload, &size)) {
                    set_status(HOS_NETPLAY_FAILED, "A frame from the server did not check out (changed on the way?): disconnected.");
                    alive = 0;
                    break;
                }
                alive = on_frame(type, payload, size);
                at += 2 + n;
            }
            memmove(conn.in, conn.in + at, conn.in_n - at);
            conn.in_n -= at;
        }
        const int64_t now = hos_now_ns();
        if (alive && my_id && now >= next_tick) {   /* (the network tick: our scene when it changed; Link's pose while anyone shares it) */
            next_tick += 1000000000LL / NP_TICK_HZ;
            if (next_tick < now) next_tick = now;
            hos_oot_netplay_watch(1);   /* (the map read for us, as for a Discord status that names it: in a lobby, always) */
            char map[96] = "", place[96] = "";
            int event = 0, loading = 0, child = 1;
            unsigned variant = 0;
            const int known = hos_oot_discord_map(map, sizeof map) && hos_oot_discord_state(&event, &loading, &child) && !loading;
            if (known && map[0]) variant = np_place(map, place, sizeof place);   /* (a place's maps for either age: one scene) */
            const uint32_t sc = place[0] ? np_scene_id(place) : 0;
            AcquireSRWLockExclusive(&objs_lock);   /* (the enemies' events kept from now on are this map's: before our scene goes) */
            if (objs_in_scene != sc || objs_in_variant != variant) {
                objs_in_scene = sc, objs_in_variant = (uint8_t)variant, objs_in_r = objs_in_w, shots_in_r = shots_in_w, breaks_in_r = breaks_in_w;
                sounds_in_r = sounds_in_w;
                spawns_in_r = spawns_in_w;
                verbs_in_r = verbs_in_w;
                hatch_in_r = hatch_in_w;
            }
            ReleaseSRWLockExclusive(&objs_lock);
            variant_sent = variant;
            const char *map_now = sc ? map : "";
            const int event_now = known && event;
            if (!scene_told || sc != scene_sent || strncmp(map_now, my_map, NP_MAP_NAME) || event_now != my_event) {
                uint8_t m[5 + NP_MAP_NAME] = {(uint8_t)sc, (uint8_t)(sc >> 8), (uint8_t)(sc >> 16), (uint8_t)(sc >> 24)};
                const size_t ml = strlen(map_now);
                memcpy(m + 4, map_now, ml < NP_MAP_NAME ? ml : NP_MAP_NAME);
                m[4 + NP_MAP_NAME] = event_now ? NP_WHERE_EVENT : 0;
                alive = send_frame(conn.fd, NP_SCENE, m, sizeof m);
                snprintf(my_map, sizeof my_map, "%s", map_now), my_event = event_now;
                if (InterlockedCompareExchange(&state, 0, 0) == HOS_NETPLAY_IN_LOBBY) lobby_line();
                scene_sent = sc, scene_told = 1;
                if (sc) hos_log("netplay: our scene: %s (the map %s)", place, map);
                else hos_log("netplay: our scene: none (the title or a load)");
            }
            /* (how we look: our age, gear and hands; when it changed, and once on joining. Looked at 4 times a second, as the save
               is, and at once when the game's thread has read a change of ours (hos_netplay_gear_local, hos_netplay_hands_local) if
               none went in the last quarter second: never more than 4 a second, and a sword drawn not a quarter second later still) */
            if (alive && sc && (now >= next_appear || (InterlockedCompareExchange(&appear_dirty, 0, 0) && now - appear_at >= 250000000LL))) {
                InterlockedExchange(&appear_dirty, 0);
                next_appear = now + 250000000LL;
                uint8_t ap[NP_APPEAR_MAX];
                size_t len = sizeof(NpAppear), sec = len;
                ap[len] = NP_APPEAR_GEAR, len += 3, ap[len++] = 0;
                char gear[GEAR_KINDS][64];
                uint8_t hands[NP_HANDS_MAX];
                AcquireSRWLockShared(&peers_lock);
                memcpy(gear, gear_local, sizeof gear);
                const size_t hn = hands_local_n;
                memcpy(hands, hands_local, hn);
                ReleaseSRWLockShared(&peers_lock);
                for (int k = 0; k < GEAR_KINDS; k++) {
                    const size_t l = strnlen(gear[k], 63);
                    if (!l) continue;
                    ap[len++] = (uint8_t)k, ap[len++] = (uint8_t)l;
                    memcpy(ap + len, gear[k], l), len += l;
                    ap[sec + 3]++;
                }
                const size_t body = len - sec - 3;
                ap[sec + 1] = (uint8_t)body, ap[sec + 2] = (uint8_t)(body >> 8);
                const int with_hands = hn && len + 3 + hn <= sizeof ap;
                if (with_hands) {
                    ap[len++] = NP_APPEAR_HANDS, ap[len++] = (uint8_t)hn, ap[len++] = (uint8_t)(hn >> 8);
                    memcpy(ap + len, hands, hn), len += hn;
                }
                const char *hos_netplay_char_local(void);   /* (host/netplay_chars.c: the character we play, "" Link) */
                int hos_netplay_colors_local(int child, NpColor *out, int cap);   /* (and our colours of an age) */
                const char *hero = hos_netplay_char_local();
                NpColor cols[NP_LOOK_COLORS_MAX];
                const int ncols = hos_netplay_colors_local(oot_childhood() ? 1 : 0, cols, NP_LOOK_COLORS_MAX);
                const size_t hl = strlen(hero);
                size_t look = 1 + hl + (ncols ? 1 : 0);
                for (int k = 0; k < ncols; k++) look += 1 + strlen(cols[k].part) + 3;
                const int with_look = (hl || ncols) && hl < NP_LOOK_ID_MAX && len + 3 + look <= sizeof ap;
                if (with_look) {
                    ap[len++] = NP_APPEAR_LOOK, ap[len++] = (uint8_t)look, ap[len++] = (uint8_t)(look >> 8);
                    ap[len++] = (uint8_t)hl, memcpy(ap + len, hero, hl), len += hl;
                    if (ncols) {
                        ap[len++] = (uint8_t)ncols;
                        for (int k = 0; k < ncols; k++) {
                            const size_t pl = strlen(cols[k].part);
                            ap[len++] = (uint8_t)pl, memcpy(ap + len, cols[k].part, pl), len += pl;
                            memcpy(ap + len, cols[k].rgb, 3), len += 3;
                        }
                    }
                }
                const NpAppear a = {1, (uint8_t)(oot_childhood() ? 1 : 0), (uint8_t)(with_look && hl ? 1 : 0), (uint8_t)(1 + with_hands + with_look)};
                memcpy(ap, &a, sizeof a);
                if (!appear_told || len != appear_len || memcmp(ap, appear_sent, len)) {
                    alive = send_frame(conn.fd, NP_APPEAR, ap, len);
                    memcpy(appear_sent, ap, len), appear_len = len, appear_told = 1, appear_at = now;
                }
            }
            NpMotion m;
            float rows[9];
            int hos_oot_death_state(void);
            if (alive && audience && sc && hos_oot_death_state() != 2 && oot_link_pose(m.pos, rows)) {   /* (where we are, and the skeleton's pose; none while our fairy flies) */
                uint8_t buf[NP_MAX_PAYLOAD];
                np_quat_of(rows, m.rot), m.tick = tick++;
                memcpy(buf, &m, sizeof m);
                size_t len = sizeof m;
                len += hos_netplay_skel_encode(buf + len, sizeof buf - len);   /* (the whole pose) */
                alive = send_frame(conn.fd, NP_MOTION, buf, len);
            }
        }
        for (;;) {   /* (our one-offs, as they come) */
            NpFlagEvent e;
            AcquireSRWLockExclusive(&save_lock);
            const int has = flags_out_r != flags_out_w;
            if (has) e = flags_out[flags_out_r++ % FLAG_RING];
            ReleaseSRWLockExclusive(&save_lock);
            if (!has || !alive || !my_id) break;
            uint8_t m[2 + sizeof e] = {NP_EV_FLAG & 0xff, NP_EV_FLAG >> 8};
            memcpy(m + 2, &e, sizeof e);
            alive = send_frame(conn.fd, NP_EVENT, m, sizeof m);
        }
        if (alive && my_id && now >= next_save) {   /* (the save: 4 times a second, the next NP_SAVE_BATCH bytes of our items) */
            next_save = now + 250000000LL;
            uint8_t m[NP_SAVE_BATCH];
            size_t mn = 0;
            AcquireSRWLockExclusive(&save_lock);
            while (mn < save_out_n && mn + np_sv_size(save_out[mn]) <= sizeof m) mn += np_sv_size(save_out[mn]);
            memcpy(m, save_out, mn), memmove(save_out, save_out + mn, save_out_n - mn), save_out_n -= mn;
            /* ((Triforce) a randomizer lobby: its save asked for once our seed is its own, host/netplay_rando.c) */
            const int ask = save_ask && hos_np_rando_save_ok(rules_have), seeded = save_seeded && !save_out_n;   /* (SEEDED after every item of the seed) */
            if (ask) save_ask = 0;
            if (seeded) save_seeded = 0;
            ReleaseSRWLockExclusive(&save_lock);
            if (mn) alive = send_frame(conn.fd, NP_SAVE, m, mn);
            if (alive && ask) alive = send_frame(conn.fd, NP_SAVE_ASK, NULL, 0);
            if (alive && seeded) alive = send_frame(conn.fd, NP_SAVE_SEEDED, NULL, 0), hos_log("netplay: our save seeded the lobby's");
        }
        if (alive && my_id) {   /* ((Triforce) a randomizer lobby's seed: a part of ours, or an ask for the lobby's next: one a network tick) */
            static int64_t next_seed;
            if (now >= next_seed) {
                next_seed = now + 1000000000LL / NP_TICK_HZ;
                uint8_t m[sizeof(NpSeedHead) + NP_SEED_PART_MOST];
                const size_t sn = hos_np_rando_next(m, sizeof m);
                if (sn) alive = send_frame(conn.fd, NP_SEED, m, sn);
            }
        }
        {   /* ((Triforce) our fairy (Rebirth): 15 a second while it flies, its end once */
            static int64_t fairy_said;
            static int fairy_was;
            int hos_oot_fairy_pos(float out[3]);
            NpFairy f;
            memset(&f, 0, sizeof f);
            const int on = hos_oot_fairy_pos(f.pos);
            int hos_oot_fairy_charge(void);
            f.charge = (uint8_t)hos_oot_fairy_charge();
            if (alive && my_id && on && f.charge == 255) {   /* (whole: a touch of a standing player heals them) */
                int b = -1, r = 30, h = 12;
                hos_netplay_lobby_revival(&b, &r, &h);
                int target = 0;
                char who[NP_NAME + 1] = "";
                AcquireSRWLockShared(&peers_lock);
                for (int i = 1; i <= NP_MAX_PLAYERS && !target; i++) {
                    const Peer *e = &peers[i];
                    if (!e->in || e->fairy_on || !(audience >> i & 1) || now - e->pose_at > 1000000000LL || now - e->down_at < 1500000000LL) continue;
                    const float dx = f.pos[0] - e->pos[0], dy = f.pos[1] - (e->pos[1] + 0.9f), dz = f.pos[2] - e->pos[2];
                    if (dx * dx + dy * dy + dz * dz < 1.2f * 1.2f) target = i, memcpy(who, e->name, sizeof who);
                }
                ReleaseSRWLockShared(&peers_lock);
                if (target) {
                    void hos_oot_fairy_spent(void);
                    const NpFairyHeal fh = {(uint8_t)target, (uint8_t)h, {0, 0}};
                    uint8_t m[2 + sizeof fh] = {(uint8_t)NP_EV_FAIRY_HEAL, (uint8_t)(NP_EV_FAIRY_HEAL >> 8)};
                    memcpy(m + 2, &fh, sizeof fh);
                    alive = send_frame(conn.fd, NP_EVENT, m, sizeof m);
                    hos_oot_fairy_spent(), f.charge = 0;
                    hos_log("netplay: our fairy healed %s (%d quarter hearts)", who, h);
                    say_notice("Your fairy healed %s.", who);
                }
            }
            int hos_oot_death_state(void);
            static int64_t down_said;   /* (down, not a fairy: said twice a second, so no fairy spends its charge on us) */
            if (alive && my_id && !on && hos_oot_death_state() == 1 && now - down_said >= 500000000LL) {
                NpFairy d;
                memset(&d, 0, sizeof d), d.spare[0] = NP_FAIRY_DOWN;
                uint8_t m[2 + sizeof d] = {(uint8_t)NP_EV_FAIRY, (uint8_t)(NP_EV_FAIRY >> 8)};
                memcpy(m + 2, &d, sizeof d);
                alive = send_frame(conn.fd, NP_EVENT, m, sizeof m), down_said = now;
            }
            if (alive && my_id && ((on && now - fairy_said >= 66000000LL) || (!on && fairy_was))) {
                f.on = (uint8_t)on;
                uint8_t m[2 + sizeof f] = {(uint8_t)NP_EV_FAIRY, (uint8_t)(NP_EV_FAIRY >> 8)};
                memcpy(m + 2, &f, sizeof f);
                alive = send_frame(conn.fd, NP_EVENT, m, sizeof m);
                fairy_said = now, fairy_was = on;
            }
        }
        {   /* ((Triforce) our bottled fairy given to a fallen player (hos_netplay_give_fairy)) */
            const LONG to = InterlockedExchange(&revive_to, 0);
            if (alive && my_id && to > 0 && to <= NP_MAX_PLAYERS) {
                const NpRevive rv = {(uint8_t)to, {0, 0, 0}};
                uint8_t m[2 + sizeof rv] = {(uint8_t)NP_EV_REVIVE, (uint8_t)(NP_EV_REVIVE >> 8)};
                memcpy(m + 2, &rv, sizeof rv);
                alive = send_frame(conn.fd, NP_EVENT, m, sizeof m);
                hos_log("netplay: our fairy given to %s", peers[to].name);
                navi_say("Wow! You saved %s!", peers[to].name);
            }
        }
        {   /* ((Triforce) a boss we beat: its dungeon's clearing told */
            const LONG t = InterlockedExchange(&cleared_say, 0);
            if (alive && my_id && t > 0) {   /* (with the players in its map: ours and theirs; shown here too) */
                const uint32_t who = audience | 1u << my_id;
                const uint8_t m[7] = {(uint8_t)NP_EV_CLEARED, (uint8_t)(NP_EV_CLEARED >> 8), (uint8_t)(t - 1), (uint8_t)who, (uint8_t)(who >> 8),
                                      (uint8_t)(who >> 16), (uint8_t)(who >> 24)};
                alive = send_frame(conn.fd, NP_EVENT, m, sizeof m);
                beaten_say((int)t - 1, who);
                hos_log("netplay: we beat %s: told", oot_target_name((int)t - 1));
            }
        }
        if (alive && my_id && InterlockedExchange(&reviving_say, 0)) {   /* ((Triforce) our fairy revive begun: the others show it) */
            const uint8_t m[2] = {(uint8_t)NP_EV_REVIVING, (uint8_t)(NP_EV_REVIVING >> 8)};
            alive = send_frame(conn.fd, NP_EVENT, m, sizeof m);
        }
        if (alive && my_id && InterlockedExchange(&name_say, 0)) {   /* (our name, changed in the lobby, or someone new to tell) */
            char nm[NP_NAME + 1];
            AcquireSRWLockShared(&lock), snprintf(nm, sizeof nm, "%s", fields[HOS_NETPLAY_NAME]), ReleaseSRWLockShared(&lock);
            if (nm[0]) {
                uint8_t m[2 + NP_NAME] = {(uint8_t)NP_EV_NAME, (uint8_t)(NP_EV_NAME >> 8)};
                memcpy(m + 2, nm, strlen(nm));
                alive = send_frame(conn.fd, NP_EVENT, m, sizeof m);
                if (strcmp(my_name, nm)) hos_log("netplay: our name is now %s", nm), snprintf(my_name, sizeof my_name, "%s", nm), lobby_line();
            }
        }
        if (alive && my_id) {   /* (the lobby's play: said by its maker every 3 s; by one holding it after 6 s of nothing heard) */
            static int64_t looked_at;   /* (the host's rows looked at four times a second: a change said at once, live) */
            const int look = now - looked_at >= 250000000LL;
            const NpLobbyPlay rows_now = look ? make_play() : play_now;
            if (look) looked_at = now;
            AcquireSRWLockExclusive(&save_lock);
            int moved = 0;
            if (look && play_maker && play_have && memcmp(&rows_now, &play_now, sizeof rows_now)) play_now = rows_now, play_said_at = 0, moved = 1;
            const int64_t quiet = 6000000000LL + 500000000LL * (int64_t)my_id;
            const int say_it = play_have && now - play_said_at >= (moved ? 0 : 3000000000LL) && (play_maker || now - play_heard_at >= quiet);
            NpLobbyPlay lp = play_now;
            if (play_maker) lp.modes |= NP_PLAY_FROM_HOST;
            if (say_it) play_said_at = now, play_heard_at = play_maker ? play_heard_at : now;
            ReleaseSRWLockExclusive(&save_lock);
            if (moved)
                hos_log("netplay: the lobby's settings changed by us, its host: said to the others now");
            if (say_it) {
                uint8_t m[2 + sizeof lp] = {(uint8_t)NP_EV_LOBBY_PLAY, (uint8_t)(NP_EV_LOBBY_PLAY >> 8)};
                memcpy(m + 2, &lp, sizeof lp);
                alive = send_frame(conn.fd, NP_EVENT, m, sizeof m);
            }
            {   /* ((Triforce) its named enemies and bosses: the host's, with its play, and at once when they change */
                static uint8_t said[2 + sizeof(NpTargetsHead) + OOT_TARGET_COUNT * sizeof(NpTarget)];
                static size_t said_n;
                static int64_t tgt_looked;
                if (alive && play_maker && (say_it || now - tgt_looked >= 250000000LL)) {
                    tgt_looked = now;
                    uint8_t m[sizeof said], logic, st[OOT_TARGET_COUNT][3], md[OOT_TARGET_COUNT][3], ms[3], mm[3];
                    m[0] = (uint8_t)NP_EV_LOBBY_TARGETS, m[1] = (uint8_t)(NP_EV_LOBBY_TARGETS >> 8);
                    const size_t n = 2 + make_targets(m + 2, sizeof m - 2, &logic, st, md, ms, mm);
                    AcquireSRWLockExclusive(&save_lock);
                    tgt_logic = logic, memcpy(tgt_steps, st, sizeof st), memcpy(tgt_modes, md, sizeof md), tgt_have = 1;
                    memcpy(tgt_mini_steps, ms, 3), memcpy(tgt_mini_modes, mm, 3);
                    ReleaseSRWLockExclusive(&save_lock);
                    if (say_it || n != said_n || memcmp(m, said, n)) {
                        alive = send_frame(conn.fd, NP_EVENT, m, n);
                        memcpy(said, m, n), said_n = n;
                    }
                }
            }
        }
        if (alive && my_id && scene_sent && now >= next_objs) {   /* (the enemies' events of our map: a network tick's) */
            next_objs = now + 1000000000LL / NP_TICK_HZ;
            objs_tokens += (double)(now - objs_at) * (OBJ_RATE / 1e9), objs_at = now;
            if (objs_tokens > OBJ_BURST) objs_tokens = OBJ_BURST;
            static uint8_t m[NP_MAX_PAYLOAD];
            uint8_t *const entries = m + 2 + sizeof(NpObjs);
            /* (STATE, REMOVE, DAMAGE first: all of them, in their order, a run of one kind an event. A death said before the
               HERE that no longer lists it, or the server would hand the enemy on first and take the death as a late one) */
            while (alive) {
                unsigned kind = 0;
                size_t k = 0;
                AcquireSRWLockExclusive(&objs_lock);
                while (objs_out_r != objs_out_w) {
                    const ObjOut *q = &objs_out[objs_out_r % OBJ_OUT];
                    if (q->scene != scene_sent || q->variant != variant_sent) {   /* (another map's: its time is past) */
                        if (k) break;
                        objs_out_r++;
                        continue;
                    }
                    if (k && (q->kind != kind || k == NP_OBJS_MOST(kind))) break;
                    kind = q->kind;
                    memcpy(entries + k * np_obj_entry(kind), q->e, np_obj_entry(kind)), k++, objs_out_r++;
                }
                ReleaseSRWLockExclusive(&objs_lock);
                if (!k) break;
                const size_t len = objs_head(m, kind, scene_sent, (uint8_t)variant_sent, 0, k);
                alive = send_frame(conn.fd, NP_EVENT, m, len), objs_tokens -= (double)(len + OBJ_FRAME);
            }
            while (alive) {   /* (the thrown things: all of them, as they came, SHOT_EVENT_MOST an event) */
                size_t k = 0;
                AcquireSRWLockExclusive(&objs_lock);
                while (shots_out_r != shots_out_w && k < SHOT_EVENT_MOST) {
                    const unsigned at = shots_out_r++ % SHOT_OUT;
                    if (shots_out[at].scene == scene_sent && shots_out[at].variant == variant_sent)   /* (another map's: its time is past) */
                        memcpy(entries + k * sizeof(NpShot), &shots_out[at].e, sizeof(NpShot)), k++;
                }
                ReleaseSRWLockExclusive(&objs_lock);
                if (!k) break;
                NpObjs h;
                memset(&h, 0, sizeof h);
                h.scene = scene_sent, h.variant = (uint8_t)variant_sent, h.version = 1, h.count = (uint16_t)k;
                m[0] = (uint8_t)NP_EV_SHOT, m[1] = (uint8_t)(NP_EV_SHOT >> 8), memcpy(m + 2, &h, sizeof h);
                const size_t len = 2 + sizeof h + k * sizeof(NpShot);
                alive = send_frame(conn.fd, NP_EVENT, m, len), objs_tokens -= (double)(len + OBJ_FRAME);
            }
            while (alive) {   /* (the map's breaks: all of them, as they came, NP_BREAKS_EVENT_MOST an event) */
                size_t k = 0;
                AcquireSRWLockExclusive(&objs_lock);
                while (breaks_out_r != breaks_out_w && k < NP_BREAKS_EVENT_MOST) {
                    const unsigned at = breaks_out_r++ % BREAK_OUT;
                    if (breaks_out[at].scene == scene_sent && breaks_out[at].variant == variant_sent)   /* (another map's: its time is past) */
                        memcpy(entries + k * sizeof(NpBreak), &breaks_out[at].e, sizeof(NpBreak)), k++;
                }
                ReleaseSRWLockExclusive(&objs_lock);
                if (!k) break;
                NpObjs h;
                memset(&h, 0, sizeof h);
                h.scene = scene_sent, h.variant = (uint8_t)variant_sent, h.version = 1, h.count = (uint16_t)k;
                m[0] = (uint8_t)NP_EV_BREAK, m[1] = (uint8_t)(NP_EV_BREAK >> 8), memcpy(m + 2, &h, sizeof h);
                const size_t len = 2 + sizeof h + k * sizeof(NpBreak);
                alive = send_frame(conn.fd, NP_EVENT, m, len), objs_tokens -= (double)(len + OBJ_FRAME);
            }
            while (alive) {   /* (our Link's sounds: as they came, NP_SOUNDS_EVENT_MOST an event) */
                size_t k = 0;
                AcquireSRWLockExclusive(&objs_lock);
                while (sounds_out_r != sounds_out_w && k < NP_SOUNDS_EVENT_MOST) {
                    const unsigned at = sounds_out_r++ % SOUND_OUT;
                    if (sounds_out[at].scene == scene_sent && sounds_out[at].variant == variant_sent)   /* (another map's: its time is past) */
                        memcpy(entries + k * sizeof(NpSound), &sounds_out[at].e, sizeof(NpSound)), k++;
                }
                ReleaseSRWLockExclusive(&objs_lock);
                if (!k) break;
                NpObjs h;
                memset(&h, 0, sizeof h);
                h.scene = scene_sent, h.variant = (uint8_t)variant_sent, h.version = 1, h.count = (uint16_t)k;
                m[0] = (uint8_t)NP_EV_SOUND, m[1] = (uint8_t)(NP_EV_SOUND >> 8), memcpy(m + 2, &h, sizeof h);
                const size_t len = 2 + sizeof h + k * sizeof(NpSound);
                alive = send_frame(conn.fd, NP_EVENT, m, len), objs_tokens -= (double)(len + OBJ_FRAME);
            }
            while (alive) {   /* (the enemies our game made on its own: as they came, NP_SPAWNS_EVENT_MOST an event) */
                size_t k = 0;
                AcquireSRWLockExclusive(&objs_lock);
                while (spawns_out_r != spawns_out_w && k < NP_SPAWNS_EVENT_MOST) {
                    const unsigned at = spawns_out_r++ % SPAWN_OUT;
                    if (spawns_out[at].scene == scene_sent && spawns_out[at].variant == variant_sent)   /* (another map's: its time is past) */
                        memcpy(entries + k * sizeof(NpSpawn), &spawns_out[at].e, sizeof(NpSpawn)), k++;
                }
                ReleaseSRWLockExclusive(&objs_lock);
                if (!k) break;
                NpObjs h;
                memset(&h, 0, sizeof h);
                h.scene = scene_sent, h.variant = (uint8_t)variant_sent, h.version = 1, h.count = (uint16_t)k;
                m[0] = (uint8_t)NP_EV_SPAWN, m[1] = (uint8_t)(NP_EV_SPAWN >> 8), memcpy(m + 2, &h, sizeof h);
                const size_t len = 2 + sizeof h + k * sizeof(NpSpawn);
                alive = send_frame(conn.fd, NP_EVENT, m, len), objs_tokens -= (double)(len + OBJ_FRAME);
            }
            while (alive) {   /* (a boss's verbs, ours: each once, in order, NP_BOSS_VERBS_EVENT_MOST an event) */
                size_t k = 0;
                AcquireSRWLockExclusive(&objs_lock);
                while (verbs_out_r != verbs_out_w && k < NP_BOSS_VERBS_EVENT_MOST) {
                    const unsigned at = verbs_out_r++ % VERB_OUT;
                    if (verbs_out[at].scene == scene_sent && verbs_out[at].variant == variant_sent)   /* (another map's: its time is past) */
                        memcpy(entries + k * sizeof(NpBossVerb), &verbs_out[at].e, sizeof(NpBossVerb)), k++;
                }
                ReleaseSRWLockExclusive(&objs_lock);
                if (!k) break;
                NpObjs h;
                memset(&h, 0, sizeof h);
                h.scene = scene_sent, h.variant = (uint8_t)variant_sent, h.version = 1, h.count = (uint16_t)k;
                m[0] = (uint8_t)NP_EV_BOSS_VERB, m[1] = (uint8_t)(NP_EV_BOSS_VERB >> 8), memcpy(m + 2, &h, sizeof h);
                const size_t len = 2 + sizeof h + k * sizeof(NpBossVerb);
                alive = send_frame(conn.fd, NP_EVENT, m, len), objs_tokens -= (double)(len + OBJ_FRAME);
            }
            while (alive) {   /* (a boss's hatchlings, ours: each once, NP_HATCH_EVENT_MOST an event) */
                size_t k = 0;
                AcquireSRWLockExclusive(&objs_lock);
                while (hatch_out_r != hatch_out_w && k < NP_HATCH_EVENT_MOST) {
                    const unsigned at = hatch_out_r++ % HATCH_OUT;
                    if (hatch_out[at].scene == scene_sent && hatch_out[at].variant == variant_sent)   /* (another map's: its time is past) */
                        memcpy(entries + k * sizeof(NpHatch), &hatch_out[at].e, sizeof(NpHatch)), k++;
                }
                ReleaseSRWLockExclusive(&objs_lock);
                if (!k) break;
                NpObjs h;
                memset(&h, 0, sizeof h);
                h.scene = scene_sent, h.variant = (uint8_t)variant_sent, h.version = 1, h.count = (uint16_t)k;
                m[0] = (uint8_t)NP_EV_MINION_HATCH, m[1] = (uint8_t)(NP_EV_MINION_HATCH >> 8), memcpy(m + 2, &h, sizeof h);
                const size_t len = 2 + sizeof h + k * sizeof(NpHatch);
                alive = send_frame(conn.fd, NP_EVENT, m, len), objs_tokens -= (double)(len + OBJ_FRAME);
            }
            AcquireSRWLockExclusive(&objs_lock);   /* (HERE: the newest list, once its map is the network's; before the samples) */
            const int here = objs_here.due && objs_here.scene == scene_sent && objs_here.variant == variant_sent;
            const size_t hn = here ? objs_here.n : 0;
            const uint8_t status_now = objs_here.status;
            if (here) memcpy(entries, objs_here.e, hn * sizeof(NpObj)), objs_here.due = 0;
            static NpObjGroup groups[OBJ_GROUP_MOST];   /* (GROUP, taken with it: never before the HERE listing its members) */
            const size_t gn = objs_group.due && objs_group.scene == scene_sent && objs_group.variant == variant_sent ? objs_group.n : 0;
            if (gn) memcpy(groups, objs_group.e, gn * sizeof *groups), objs_group.due = 0;
            ReleaseSRWLockExclusive(&objs_lock);
            if (alive && here) {
                const size_t len = objs_head(m, NP_EV_OBJ_HERE, scene_sent, (uint8_t)variant_sent, status_now, hn);
                alive = send_frame(conn.fd, NP_EVENT, m, len), objs_tokens -= (double)(len + OBJ_FRAME);
            }
            if (alive && gn) {
                memcpy(entries, groups, gn * sizeof *groups);
                const size_t len = objs_head(m, NP_EV_OBJ_GROUP, scene_sent, (uint8_t)variant_sent, 0, gn);
                alive = send_frame(conn.fd, NP_EVENT, m, len), objs_tokens -= (double)(len + OBJ_FRAME);
            }
            const size_t es = sizeof(NpObj) + sizeof(NpObjPose), head = 2 + sizeof(NpObjs) + OBJ_FRAME;
            size_t fit = objs_tokens > (double)(head + es) ? (size_t)((objs_tokens - (double)head) / (double)es) : 0, k = 0;
            if (fit > NP_OBJS_MOST(NP_EV_OBJ_SAMPLE)) fit = NP_OBJS_MOST(NP_EV_OBJ_SAMPLE);
            AcquireSRWLockExclusive(&objs_lock);   /* (the samples: the oldest waiting first, as many as there is room for) */
            unsigned w = 0;
            for (unsigned i = 0; i < objs_samples_n; i++) {
                const ObjOut *q = &objs_samples[i];
                if (q->scene != scene_sent || q->variant != variant_sent) continue;
                if (k < fit) memcpy(entries + k * es, q->e, es), k++;
                else objs_samples[w++] = *q;
            }
            objs_samples_n = w;
            ReleaseSRWLockExclusive(&objs_lock);
            if (alive && k) {
                const size_t len = objs_head(m, NP_EV_OBJ_SAMPLE, scene_sent, (uint8_t)variant_sent, 0, k);
                alive = send_frame(conn.fd, NP_EVENT, m, len), objs_tokens -= (double)(len + OBJ_FRAME);
            }
        }
        if (alive && now >= next_ping) {
            next_ping = now + 2000000000LL;
            const uint32_t ms = (uint32_t)(now / 1000000);
            const uint8_t p[4] = {(uint8_t)ms, (uint8_t)(ms >> 8), (uint8_t)(ms >> 16), (uint8_t)(ms >> 24)};
            alive = send_frame(conn.fd, NP_PING, p, 4);
        }
    }
    hos_oot_netplay_watch(0);
    if (!InterlockedCompareExchange(&want, 1, 1)) {
        send_frame(conn.fd, NP_LEAVE, NULL, 0);
        set_status(HOS_NETPLAY_OFF, "Not connected.");
    } else if (InterlockedCompareExchange(&state, 0, 0) != HOS_NETPLAY_FAILED) host_gone_or("The connection was lost.");
    np_close(conn.fd);
    crypto_wipe(&conn, sizeof conn);
    if (InterlockedExchange(&hosting, 0)) {   /* (our session's end: its server, everyone else told) */
        hos_np_host_stop();
        hos_log("netplay: hosting ended");
        if (InterlockedCompareExchange(&state, 0, 0) == HOS_NETPLAY_OFF) set_status(HOS_NETPLAY_OFF, "Not connected (session ended).");
        say_notice("Your session has ended.");
    }
    InterlockedExchange(&by_code, 0);
    InterlockedExchange(&want, 0);
    InterlockedExchange(&running, 0);
    return 0;
}

/* ((Triforce) Host: the server started in the game on the tab's port, then joined as Connect would; a second press stops both */
static void start(void);
static void auto_connect_set(int on);
static uint8_t host_code[10];   /* (our connect code's bytes: its address made the internet's by host/netplay_upnp.c) */
void hos_np_upnp_open(int port, const char *lan_ip);
static void host_toggle(void) {
    if (InterlockedCompareExchange(&running, 1, 1)) {
        if (InterlockedCompareExchange(&hosting, 0, 0)) InterlockedExchange(&want, 0);
        return;
    }
    if (hos_np_hosting()) hos_np_host_stop();
    if (!hos_np_host_start(SELF_HOST_PORT)) {
        set_status(HOS_NETPLAY_FAILED, "Could not host on port %d: another server or game may be using it.", SELF_HOST_PORT);
        say_notice("Could not host: port %d is in use by another server or game.", SELF_HOST_PORT);
        return;
    }
    /* (the code: this PC's address on its network, the port, a fresh password) */
    uint8_t b[10] = {0}, secret[4];
    char ip[64] = "";
    struct in_addr a4;
    if (!hos_np_host_address(ip, sizeof ip) || inet_pton(AF_INET, ip, &a4) != 1 || !np_random(secret, sizeof secret)) {
        hos_np_host_stop();
        set_status(HOS_NETPLAY_FAILED, "Could not host: no network address found.");
        say_notice("Could not host: no network address found.");
        return;
    }
    memcpy(b, &a4, 4), b[4] = (uint8_t)(SELF_HOST_PORT >> 8), b[5] = (uint8_t)SELF_HOST_PORT, memcpy(b + 6, secret, 4);
    memcpy(host_code, b, sizeof host_code);
    AcquireSRWLockExclusive(&lock);
    code_make(my_code, b);
    snprintf(code_port, sizeof code_port, "%d", SELF_HOST_PORT);
    snprintf(code_pass, sizeof code_pass, "%02x%02x%02x%02x", secret[0], secret[1], secret[2], secret[3]);
    ReleaseSRWLockExclusive(&lock);
    hos_log("netplay: hosting on port %d (%s)", SELF_HOST_PORT, ip);
    InterlockedExchange(&hosting, 1), InterlockedExchange(&by_code, 1);
    auto_connect_set(0);
    start();
    if (!InterlockedCompareExchange(&running, 1, 1)) {
        InterlockedExchange(&hosting, 0), InterlockedExchange(&by_code, 0), hos_np_host_stop();
        return;
    }
    say_notice("Hosting. Your connect code: %s (opening your router...)", my_code);
    hos_np_upnp_open(SELF_HOST_PORT, ip);
}
/* ((Triforce) host/netplay_upnp.c: the router's forward of our port, and our internet address: the code made of it (else the
   network's, as it was) */
void hos_np_upnp_done(int ok, const char *public_ip, const char *why) {
    if (!InterlockedCompareExchange(&hosting, 0, 0)) return;
    struct in_addr a4;
    if (ok && inet_pton(AF_INET, public_ip, &a4) == 1) {
        memcpy(host_code, &a4, 4);
        AcquireSRWLockExclusive(&lock);
        code_make(my_code, host_code);
        ReleaseSRWLockExclusive(&lock);
        hos_log("netplay: hosting open to the internet");
        say_notice("Open to the internet. Your connect code: %s", my_code);
    } else {
        hos_log("netplay: hosting on our network only: %s", why ? why : "?");
        say_notice("Only players on your network can join: %s.", why ? why : "the router could not be opened");
    }
}
/* ((Triforce) Self Host's Join: the session of the Join code field's code */
static void join_code(void) {
    if (InterlockedCompareExchange(&running, 1, 1)) return;
    uint8_t b[10];
    AcquireSRWLockShared(&lock);
    const int good = code_read(fields[HOS_NETPLAY_JOIN], b);
    ReleaseSRWLockShared(&lock);
    if (!good) {
        set_status(HOS_NETPLAY_FAILED, "That connect code is not right: 16 letters and digits, as XXXX-XXXX-XXXX-XXXX.");
        say_notice("That connect code is not right.");
        return;
    }
    AcquireSRWLockExclusive(&lock);
    inet_ntop(AF_INET, b, code_host, sizeof code_host);
    snprintf(code_port, sizeof code_port, "%d", b[4] << 8 | b[5]);
    snprintf(code_pass, sizeof code_pass, "%02x%02x%02x%02x", b[6], b[7], b[8], b[9]);
    ReleaseSRWLockExclusive(&lock);
    InterlockedExchange(&by_code, 1);
    auto_connect_set(0);
    start();
    if (!InterlockedCompareExchange(&running, 1, 1)) InterlockedExchange(&by_code, 0);
}

static void start(void) {
#ifdef _WIN32
    static int wsa;
    if (!wsa) {
        WSADATA d;
        if (WSAStartup(MAKEWORD(2, 2), &d)) {
            set_status(HOS_NETPLAY_FAILED, "The network could not be started.");
            return;
        }
        wsa = 1;
    }
#endif
    for (int i = 0; i < 50 && InterlockedCompareExchange(&running, 1, 1); i++) Sleep(10);   /* (the last one ending) */
    if (InterlockedCompareExchange(&running, 1, 1)) return;
    AcquireSRWLockShared(&lock);
    const int ready = (InterlockedCompareExchange(&by_code, 0, 0) || (fields[HOS_NETPLAY_ADDRESS][0] && atoi(fields[HOS_NETPLAY_PORT]) > 0 &&
                      fields[HOS_NETPLAY_LOBBY][0])) && fields[HOS_NETPLAY_NAME][0];
    ReleaseSRWLockShared(&lock);
    if (!ready) {
        set_status(HOS_NETPLAY_FAILED, "Fill in the server's address and port, a lobby name and your name first.");
        return;
    }
    InterlockedExchange(&want, 1);
    InterlockedExchange(&running, 1);
    HANDLE t = CreateThread(NULL, 0, net_main, NULL, 0, NULL);
    if (t) CloseHandle(t);
    else InterlockedExchange(&running, 0), InterlockedExchange(&want, 0), set_status(HOS_NETPLAY_FAILED, "No thread for the connection.");
}

/* host/netplay_save.c, the game's thread: this join's number, 0 in no lobby (what was told or heard is of one join); our
   items queued for the lobby (1; 0 another join's, or no room: told again later); the lobby's items taken (bytes, whole
   items; the count of items that found no room since the last take in *lost) */
int hos_netplay_save_session(void) {
    if (InterlockedCompareExchange(&state, 0, 0) != HOS_NETPLAY_IN_LOBBY) return 0;
    AcquireSRWLockShared(&save_lock);
    const int s = save_session;
    ReleaseSRWLockShared(&save_lock);
    return s;
}
int hos_netplay_save_out(int session, const uint8_t *items, size_t n) {
    AcquireSRWLockExclusive(&save_lock);
    const int ok = session == save_session && save_out_n + n <= SAVE_OUT;
    if (ok) memcpy(save_out + save_out_n, items, n), save_out_n += n;
    ReleaseSRWLockExclusive(&save_lock);
    return ok;
}
/* the lobby's rules (1), 0 not heard; ASK for the lobby's save (ours loaded); SEEDED once our seed's items are sent; STATE
   heard (NP_SAVE_SEED, NP_SAVE_ALL; 0 none yet) */
int hos_netplay_save_rules(int session, NpRules *out) {
    AcquireSRWLockShared(&save_lock);
    const int has = session == save_session && rules_have;
    if (has) *out = rules_now;
    ReleaseSRWLockShared(&save_lock);
    return has;
}
void hos_netplay_save_ask(int session) {
    AcquireSRWLockExclusive(&save_lock);
    if (session == save_session) save_ask = 1;
    ReleaseSRWLockExclusive(&save_lock);
}
void hos_netplay_save_seeded(int session) {
    AcquireSRWLockExclusive(&save_lock);
    if (session == save_session) save_seeded = 1;
    ReleaseSRWLockExclusive(&save_lock);
}
int hos_netplay_save_state(int session) {
    AcquireSRWLockShared(&save_lock);
    const int st = session == save_session ? save_state : 0;
    ReleaseSRWLockShared(&save_lock);
    return st;
}
size_t hos_netplay_save_in(int session, uint8_t *out, size_t cap, int *lost) {
    AcquireSRWLockExclusive(&save_lock);
    size_t n = 0;
    if (session == save_session) {
        while (n < save_in_n && n + np_sv_size(save_in[n]) <= cap) n += np_sv_size(save_in[n]);
        memcpy(out, save_in, n), memmove(save_in, save_in + n, save_in_n - n), save_in_n -= n;
        *lost = save_lost, save_lost = 0;
    }
    ReleaseSRWLockExclusive(&save_lock);
    return n;
}
void hos_netplay_flag_out(const NpFlagEvent *e) {   /* (dropped while we are in no lobby) */
    if (InterlockedCompareExchange(&state, 0, 0) != HOS_NETPLAY_IN_LOBBY) return;
    AcquireSRWLockExclusive(&save_lock);
    if (flags_out_w - flags_out_r < FLAG_RING) flags_out[flags_out_w++ % FLAG_RING] = *e;
    ReleaseSRWLockExclusive(&save_lock);
}
int hos_netplay_flag_in(NpFlagEvent *e) {
    AcquireSRWLockExclusive(&save_lock);
    const int has = flags_in_r != flags_in_w;
    if (has) *e = flags_in[flags_in_r++ % FLAG_RING];
    ReleaseSRWLockExclusive(&save_lock);
    return has;
}
/* host/netplay_mobs.c, the game's thread, each for one join (session: hos_netplay_save_session's; another join's are dropped):
   our id (0 in no lobby); our HERE, a whole list replacing the last; our GROUP, made with that HERE and the same (sent right
   after it); our events of another kind (a SAMPLE the newest of its enemy, in the place its older one waited; STATE, REMOVE,
   DAMAGE in order) (1; 0 not taken: no room, another join); the others' next event of our map (its sender, kind and entries:
   its count; 0 none, or the network's map is another) */
int hos_netplay_objs_self(void) { return InterlockedCompareExchange(&state, 0, 0) == HOS_NETPLAY_IN_LOBBY ? my_id : 0; }
int hos_netplay_objs_here(int session, uint32_t scene, unsigned variant, uint8_t status, const NpObj *e, size_t n) {
    if (n > OBJ_HERE_MOST) n = OBJ_HERE_MOST;
    AcquireSRWLockExclusive(&objs_lock);
    const int ok = session && session == objs_session;
    if (ok) objs_here.due = 1, objs_here.scene = scene, objs_here.variant = (uint8_t)variant, objs_here.status = status, objs_here.n = n,
            memcpy(objs_here.e, e, n * sizeof *e);
    ReleaseSRWLockExclusive(&objs_lock);
    return ok;
}
int hos_netplay_objs_group(int session, uint32_t scene, unsigned variant, const NpObjGroup *e, size_t n) {
    if (n > OBJ_GROUP_MOST) n = OBJ_GROUP_MOST;
    AcquireSRWLockExclusive(&objs_lock);
    const int ok = session && session == objs_session && n;
    if (ok) objs_group.due = 1, objs_group.scene = scene, objs_group.variant = (uint8_t)variant, objs_group.n = n,
            memcpy(objs_group.e, e, n * sizeof *e);
    ReleaseSRWLockExclusive(&objs_lock);
    return ok;
}
int hos_netplay_objs_out(int session, unsigned kind, uint32_t scene, unsigned variant, const void *entries, size_t n) {
    const size_t es = np_obj_entry(kind);
    if (!es || es > sizeof(((ObjOut *)0)->e) || kind == NP_EV_OBJ_HERE || kind == NP_EV_OBJ_GROUP) return 0;
    AcquireSRWLockExclusive(&objs_lock);
    int ok = session && session == objs_session;
    for (size_t k = 0; ok && k < n; k++) {
        const uint8_t *e = (const uint8_t *)entries + k * es;
        ObjOut *q = NULL;
        if (kind == NP_EV_OBJ_SAMPLE) {   /* (the newest of an enemy takes its older one's place; full, the oldest goes) */
            for (unsigned i = 0; i < objs_samples_n && !q; i++)
                if (objs_samples[i].scene == scene && objs_samples[i].variant == variant && !memcmp(objs_samples[i].e, e, 10)) q = &objs_samples[i];   /* (key, kind, maker) */
            if (!q && objs_samples_n == OBJ_SAMPLES) memmove(objs_samples, objs_samples + 1, (OBJ_SAMPLES - 1) * sizeof *objs_samples), objs_samples_n--;
            if (!q) q = &objs_samples[objs_samples_n++];
        } else if (objs_out_w - objs_out_r < OBJ_OUT) q = &objs_out[objs_out_w++ % OBJ_OUT];
        else ok = 0, objs_lost++;
        if (q) q->scene = scene, q->variant = (uint8_t)variant, q->kind = (uint8_t)kind, memcpy(q->e, e, es);
    }
    ReleaseSRWLockExclusive(&objs_lock);
    return ok;
}
size_t hos_netplay_objs_in(int session, uint32_t scene, unsigned variant, uint8_t *sender, unsigned *kind, void *entries, size_t cap) {
    size_t n = 0;
    AcquireSRWLockExclusive(&objs_lock);
    if (session && session == objs_session && scene && scene == objs_in_scene && variant == objs_in_variant && objs_in_r != objs_in_w) {
        const unsigned at = objs_in_r++ % OBJ_IN_SLOTS;
        const size_t bytes = (size_t)objs_in[at].count * np_obj_entry(objs_in[at].kind);
        if (bytes <= cap) *sender = objs_in[at].sender, *kind = objs_in[at].kind, memcpy(entries, objs_in[at].e, bytes), n = objs_in[at].count;
    }
    ReleaseSRWLockExclusive(&objs_lock);
    return n;
}
/* (the enemies' events that found no room since the join: the probe's) */
unsigned hos_netplay_objs_lost(void) {
    AcquireSRWLockShared(&objs_lock);
    const unsigned n = objs_lost;
    ReleaseSRWLockShared(&objs_lock);
    return n;
}
/* host/netplay_shots.c, the game's thread, each for one join (session: hos_netplay_save_session's; another join's are
   dropped): our thrown things' entries for the network's tick, in order (1; 0 not all taken: another join, no room); the
   others' next event of our map (its sender and entries: its count; 0 none, or the network's map is another) */
int hos_netplay_shots_out(int session, uint32_t scene, unsigned variant, const NpShot *e, size_t n) {
    AcquireSRWLockExclusive(&objs_lock);
    int ok = session && session == objs_session;
    for (size_t k = 0; ok && k < n; k++) {
        if (shots_out_w - shots_out_r >= SHOT_OUT) {
            ok = 0, objs_lost++;
            break;
        }
        const unsigned at = shots_out_w++ % SHOT_OUT;
        shots_out[at].scene = scene, shots_out[at].variant = (uint8_t)variant, shots_out[at].e = e[k];
    }
    ReleaseSRWLockExclusive(&objs_lock);
    return ok;
}
size_t hos_netplay_shots_in(int session, uint32_t scene, unsigned variant, uint8_t *sender, NpShot *out, size_t cap) {
    size_t n = 0;
    AcquireSRWLockExclusive(&objs_lock);
    if (session && session == objs_session && scene && scene == objs_in_scene && variant == objs_in_variant && shots_in_r != shots_in_w) {
        const unsigned at = shots_in_r++ % SHOT_IN_SLOTS;
        if (shots_in[at].count <= cap) *sender = shots_in[at].sender, memcpy(out, shots_in[at].e, shots_in[at].count * sizeof *out), n = shots_in[at].count;
    }
    ReleaseSRWLockExclusive(&objs_lock);
    return n;
}
/* host/netplay_breaks.c, the game's thread, as the shots': our breaks for the network's tick, in order (1; 0 not all taken);
   the others' next event of our map (its sender and keys: its count; 0 none) */
int hos_netplay_breaks_out(int session, uint32_t scene, unsigned variant, const NpBreak *e, size_t n) {
    AcquireSRWLockExclusive(&objs_lock);
    int ok = session && session == objs_session;
    for (size_t k = 0; ok && k < n; k++) {
        if (breaks_out_w - breaks_out_r >= BREAK_OUT) {
            ok = 0, objs_lost++;
            break;
        }
        const unsigned at = breaks_out_w++ % BREAK_OUT;
        breaks_out[at].scene = scene, breaks_out[at].variant = (uint8_t)variant, breaks_out[at].e = e[k];
    }
    ReleaseSRWLockExclusive(&objs_lock);
    return ok;
}
size_t hos_netplay_breaks_in(int session, uint32_t scene, unsigned variant, uint8_t *sender, NpBreak *out, size_t cap) {
    size_t n = 0;
    AcquireSRWLockExclusive(&objs_lock);
    if (session && session == objs_session && scene && scene == objs_in_scene && variant == objs_in_variant && breaks_in_r != breaks_in_w) {
        const unsigned at = breaks_in_r++ % BREAK_IN_SLOTS;
        if (breaks_in[at].count <= cap) *sender = breaks_in[at].sender, memcpy(out, breaks_in[at].e, breaks_in[at].count * sizeof *out), n = breaks_in[at].count;
    }
    ReleaseSRWLockExclusive(&objs_lock);
    return n;
}
/* host/netplay_sound.c, the game's thread, as the breaks': our Link's sounds for the network's tick, in order (1; 0 not all
   taken); the others' next event of our map (its sender and sounds: its count; 0 none) */
int hos_netplay_sounds_out(int session, uint32_t scene, unsigned variant, const NpSound *e, size_t n) {
    AcquireSRWLockExclusive(&objs_lock);
    int ok = session && session == objs_session;
    for (size_t k = 0; ok && k < n; k++) {
        if (sounds_out_w - sounds_out_r >= SOUND_OUT) {
            ok = 0, objs_lost++;
            break;
        }
        const unsigned at = sounds_out_w++ % SOUND_OUT;
        sounds_out[at].scene = scene, sounds_out[at].variant = (uint8_t)variant, sounds_out[at].e = e[k];
    }
    ReleaseSRWLockExclusive(&objs_lock);
    return ok;
}
size_t hos_netplay_sounds_in(int session, uint32_t scene, unsigned variant, uint8_t *sender, NpSound *out, size_t cap) {
    size_t n = 0;
    AcquireSRWLockExclusive(&objs_lock);
    if (session && session == objs_session && scene && scene == objs_in_scene && variant == objs_in_variant && sounds_in_r != sounds_in_w) {
        const unsigned at = sounds_in_r++ % SOUND_IN_SLOTS;
        if (sounds_in[at].count <= cap) *sender = sounds_in[at].sender, memcpy(out, sounds_in[at].e, sounds_in[at].count * sizeof *out), n = sounds_in[at].count;
    }
    ReleaseSRWLockExclusive(&objs_lock);
    return n;
}
/* host/netplay_spawns.c, the game's thread, as the sounds': the enemies our game made for the network's tick, in order (1; 0
   not all taken); the others' next event of our place, either age (its sender, its map's variant and entries: its count; 0
   none) */
int hos_netplay_spawns_out(int session, uint32_t scene, unsigned variant, const NpSpawn *e, size_t n) {
    AcquireSRWLockExclusive(&objs_lock);
    int ok = session && session == objs_session;
    for (size_t k = 0; ok && k < n; k++) {
        if (spawns_out_w - spawns_out_r >= SPAWN_OUT) {
            ok = 0, objs_lost++;
            break;
        }
        const unsigned at = spawns_out_w++ % SPAWN_OUT;
        spawns_out[at].scene = scene, spawns_out[at].variant = (uint8_t)variant, spawns_out[at].e = e[k];
    }
    ReleaseSRWLockExclusive(&objs_lock);
    return ok;
}
size_t hos_netplay_spawns_in(int session, uint32_t scene, uint8_t *sender, uint8_t *variant, NpSpawn *out, size_t cap) {
    size_t n = 0;
    AcquireSRWLockExclusive(&objs_lock);
    if (session && session == objs_session && scene && scene == objs_in_scene && spawns_in_r != spawns_in_w) {
        const unsigned at = spawns_in_r++ % SPAWN_IN_SLOTS;
        if (spawns_in[at].count <= cap)
            *sender = spawns_in[at].sender, *variant = spawns_in[at].variant, memcpy(out, spawns_in[at].e, spawns_in[at].count * sizeof *out),
            n = spawns_in[at].count;
    }
    ReleaseSRWLockExclusive(&objs_lock);
    return n;
}
/* the lobby's play now (1; 0 none yet: the game's own everywhere): its six scaling rows, NP_PLAY_*, in twentieths, and the enemy
   each row's mode (NP_PLAY_MODE_*) (host/netplay_mobs.c) */
/* ((Triforce) another player standing in our map (not down, not a fairy): host/oot_death.c's boss room lock */
int hos_netplay_other_standing(void) {
    if (InterlockedCompareExchange(&state, 0, 0) != HOS_NETPLAY_IN_LOBBY) return 0;
    const int64_t t = hos_now_ns();
    int any = 0;
    AcquireSRWLockShared(&peers_lock);
    for (int i = 1; i <= NP_MAX_PLAYERS && !any; i++) {
        const Peer *e = &peers[i];
        any = e->in && (audience >> i & 1) && !(e->fairy_on && t - e->fairy_at < 1000000000LL) && t - e->down_at >= 1500000000LL &&
              t - e->pose_at < 1000000000LL;
    }
    ReleaseSRWLockShared(&peers_lock);
    return any;
}
/* ((Triforce) a fallen player (down, not a fairy) whose body is by ours (host/oot_death.c: a bottled fairy used goes to them):
   their id, 0 none */
int hos_netplay_fallen_near(const float at[3]) {
    if (InterlockedCompareExchange(&state, 0, 0) != HOS_NETPLAY_IN_LOBBY) return 0;
    const int64_t t = hos_now_ns();
    int best = 0;
    float bd = 3.0f * 3.0f;
    AcquireSRWLockShared(&peers_lock);
    for (int i = 1; i <= NP_MAX_PLAYERS; i++) {
        const Peer *e = &peers[i];
        if (!e->in || !(audience >> i & 1) || e->fairy_on || t - e->down_at >= 1500000000LL) continue;
        const float dx = at[0] - e->pos[0], dy = at[1] - e->pos[1], dz = at[2] - e->pos[2];
        const float d = dx * dx + dz * dz;
        if (d < bd && dy * dy < 2.0f * 2.0f) bd = d, best = i;
    }
    ReleaseSRWLockShared(&peers_lock);
    return best;
}
void hos_netplay_give_fairy(int to) { InterlockedExchange(&revive_to, to); }
void hos_netplay_say_reviving(void) { InterlockedExchange(&reviving_say, 1); }
/* ((Triforce) a player down, not a fairy (a fairy given revives them): 1 */
int hos_netplay_peer_fallen(int id) {
    if (id < 1 || id > NP_MAX_PLAYERS || InterlockedCompareExchange(&state, 0, 0) != HOS_NETPLAY_IN_LOBBY) return 0;
    AcquireSRWLockShared(&peers_lock);
    const Peer *e = &peers[id];
    const int f = e->in && !e->fairy_on && hos_now_ns() - e->down_at < 1500000000LL;
    ReleaseSRWLockShared(&peers_lock);
    return f;
}
/* ((Triforce) the lobby's revival rows (host/oot_death.c): its host's, or ours as we would make it; 0 in no lobby */
int hos_netplay_lobby_revival(int *bleedout, int *recharge, int *heal) {
    if (InterlockedCompareExchange(&state, 0, 0) != HOS_NETPLAY_IN_LOBBY) return 0;
    AcquireSRWLockShared(&save_lock);
    const int have = play_have;
    const NpLobbyPlay lp = play_now;
    ReleaseSRWLockShared(&save_lock);
    const NpLobbyPlay mine = have ? lp : make_play();
    *bleedout = mine.bleedout, *recharge = mine.fairy_recharge, *heal = mine.fairy_heal;
    return 1;
}
/* ((Triforce) the lobby's named enemies and bosses (host/netplay_mobs.c): its Modifier Logic (bit 0 enemies, 1 bosses: Set
   Individual) and each one's HP, DMG and Speed steps and modes; 0 none (not in a lobby, none heard) */
int hos_netplay_lobby_targets(uint8_t *logic, uint8_t steps[][3], uint8_t modes[][3], uint8_t mini_steps[3], uint8_t mini_modes[3]) {
    AcquireSRWLockShared(&save_lock);
    const int have = tgt_have && InterlockedCompareExchange(&state, 0, 0) == HOS_NETPLAY_IN_LOBBY;
    if (have) *logic = tgt_logic, memcpy(steps, tgt_steps, sizeof tgt_steps), memcpy(modes, tgt_modes, sizeof tgt_modes),
              memcpy(mini_steps, tgt_mini_steps, 3), memcpy(mini_modes, tgt_mini_modes, 3);
    ReleaseSRWLockShared(&save_lock);
    return have;
}
int hos_netplay_lobby_play(uint8_t out[6], uint8_t modes[6]) {
    AcquireSRWLockShared(&save_lock);
    const int have = play_have && InterlockedCompareExchange(&state, 0, 0) == HOS_NETPLAY_IN_LOBBY;
    if (have) {
        memcpy(out, play_now.scaling, 6);
        for (int k = 0; k < 6; k++) modes[k] = (uint8_t)np_row_mode(&play_now, k);
    }
    ReleaseSRWLockShared(&save_lock);
    return have;
}
/* host/netplay_mobs.c, the game's thread, as the spawns': a boss's verbs our game set and asked, for the network's tick, in order
   (1; 0 not all taken); the others' next event of our map (its sender and entries: its count; 0 none) */
int hos_netplay_boss_verbs_out(int session, uint32_t scene, unsigned variant, const NpBossVerb *e, size_t n) {
    AcquireSRWLockExclusive(&objs_lock);
    int ok = session && session == objs_session;
    for (size_t k = 0; ok && k < n; k++) {
        if (verbs_out_w - verbs_out_r >= VERB_OUT) {
            ok = 0, objs_lost++;
            break;
        }
        const unsigned at = verbs_out_w++ % VERB_OUT;
        verbs_out[at].scene = scene, verbs_out[at].variant = (uint8_t)variant, verbs_out[at].e = e[k];
    }
    ReleaseSRWLockExclusive(&objs_lock);
    return ok;
}
size_t hos_netplay_boss_verbs_in(int session, uint32_t scene, uint8_t *sender, NpBossVerb *out, size_t cap) {
    size_t n = 0;
    AcquireSRWLockExclusive(&objs_lock);
    if (session && session == objs_session && scene && scene == objs_in_scene && verbs_in_r != verbs_in_w) {
        const unsigned at = verbs_in_r++ % VERB_IN_SLOTS;
        if (verbs_in[at].count <= cap)
            *sender = verbs_in[at].sender, memcpy(out, verbs_in[at].e, verbs_in[at].count * sizeof *out), n = verbs_in[at].count;
    }
    ReleaseSRWLockExclusive(&objs_lock);
    return n;
}
/* host/netplay_mobs.c, the game's thread, as the verbs: a boss's hatchling our game made, for the network's tick (1; 0 not taken);
   the others' next event of our map (its sender and entries: its count; 0 none) */
int hos_netplay_hatch_out(int session, uint32_t scene, unsigned variant, const NpHatch *e) {
    AcquireSRWLockExclusive(&objs_lock);
    int ok = session && session == objs_session;
    if (ok && hatch_out_w - hatch_out_r >= HATCH_OUT) ok = 0, objs_lost++;
    if (ok) {
        const unsigned at = hatch_out_w++ % HATCH_OUT;
        hatch_out[at].scene = scene, hatch_out[at].variant = (uint8_t)variant, hatch_out[at].e = *e;
    }
    ReleaseSRWLockExclusive(&objs_lock);
    return ok;
}
size_t hos_netplay_hatch_in(int session, uint32_t scene, uint8_t *sender, NpHatch *out, size_t cap) {
    size_t n = 0;
    AcquireSRWLockExclusive(&objs_lock);
    if (session && session == objs_session && scene && scene == objs_in_scene && hatch_in_r != hatch_in_w) {
        const unsigned at = hatch_in_r++ % HATCH_IN_SLOTS;
        if (hatch_in[at].count <= cap)
            *sender = hatch_in[at].sender, memcpy(out, hatch_in[at].e, hatch_in[at].count * sizeof *out), n = hatch_in[at].count;
    }
    ReleaseSRWLockExclusive(&objs_lock);
    return n;
}
/* (the players in our scene now, bit 1 << id, ours too as the server says it; 0 in no lobby: host/netplay_breaks.c, to give a
   newcomer the map's breaks) */
uint32_t hos_netplay_audience(void) { return InterlockedCompareExchange(&state, 0, 0) == HOS_NETPLAY_IN_LOBBY ? __atomic_load_n(&audience, __ATOMIC_RELAXED) : 0; }

void hos_netplay_gear_local(const char g[][64], int kinds) {   /* (host/netplay_puppet.c: what our Link wears now) */
    if (kinds > GEAR_KINDS) return;
    char now[GEAR_KINDS][64] = {{0}};
    memcpy(now, g, sizeof now[0] * (size_t)kinds);
    AcquireSRWLockExclusive(&peers_lock);
    if (memcmp(gear_local, now, sizeof now)) memcpy(gear_local, now, sizeof now), InterlockedExchange(&appear_dirty, 1);
    ReleaseSRWLockExclusive(&peers_lock);
}
void hos_netplay_hands_local(const uint8_t *body, size_t n) {   /* (host/netplay_puppet.c: what he holds now, the section's body) */
    if (n > NP_HANDS_MAX) return;
    AcquireSRWLockExclusive(&peers_lock);
    if (n != hands_local_n || memcmp(hands_local, body, n)) memcpy(hands_local, body, n), hands_local_n = n, InterlockedExchange(&appear_dirty, 1);
    ReleaseSRWLockExclusive(&peers_lock);
}
int hos_netplay_peer_gear(int id, char out[][64], int kinds) {   /* (what a player wears, by equip slot kind) */
    if (id < 1 || id > NP_MAX_PLAYERS || kinds > GEAR_KINDS) return 0;
    AcquireSRWLockShared(&peers_lock);
    const int has = peers[id].in && peers[id].appeared;
    if (has) memcpy(out, peers[id].gear, sizeof(peers[id].gear[0]) * (size_t)kinds);
    ReleaseSRWLockShared(&peers_lock);
    return has;
}
/* a player's colours of the age they play (NP_APPEAR_LOOK), how many */
int hos_netplay_peer_colors(int id, NpColor *out, int cap) {
    if (id < 1 || id > NP_MAX_PLAYERS) return 0;
    AcquireSRWLockShared(&peers_lock);
    const int n = peers[id].in && peers[id].appeared ? (peers[id].ncolors < cap ? peers[id].ncolors : cap) : 0;
    memcpy(out, peers[id].colors, sizeof *out * (size_t)n);
    ReleaseSRWLockShared(&peers_lock);
    return n;
}
/* a player's name, "" not known */
void hos_netplay_peer_name(int id, char *out, size_t cap) {
    out[0] = 0;
    if (id < 1 || id > NP_MAX_PLAYERS || !cap) return;
    AcquireSRWLockShared(&peers_lock);
    if (peers[id].in) snprintf(out, cap, "%s", peers[id].name);
    ReleaseSRWLockShared(&peers_lock);
}
/* the character a player plays (their appearance's NP_APPEAR_LOOK), "" Link or not known */
void hos_netplay_peer_hero(int id, char *out, size_t cap) {
    out[0] = 0;
    if (id < 1 || id > NP_MAX_PLAYERS || !cap) return;
    AcquireSRWLockShared(&peers_lock);
    if (peers[id].in && peers[id].appeared) snprintf(out, cap, "%s", peers[id].hero);
    ReleaseSRWLockShared(&peers_lock);
}
/* what a player holds, their last appearance's NP_APPEAR_HANDS section (its length; 0 none: their build sends none), and that
   appearance's count (seq: a new one each time one comes) */
size_t hos_netplay_peer_hands(int id, uint8_t *out, size_t cap, uint32_t *seq) {
    if (id < 1 || id > NP_MAX_PLAYERS) return 0;
    AcquireSRWLockShared(&peers_lock);
    const Peer *e = &peers[id];
    const size_t n = e->in && e->appeared && e->hands_n <= cap ? e->hands_n : 0;
    memcpy(out, e->hands, n), *seq = e->appears;
    ReleaseSRWLockShared(&peers_lock);
    return n;
}
size_t hos_netplay_peer_skel(int id, uint8_t *out, size_t cap, uint32_t *seq) {
    if (id < 1 || id > NP_MAX_PLAYERS) return 0;
    AcquireSRWLockShared(&peers_lock);
    size_t n = peers[id].in && peers[id].skel_n <= cap ? peers[id].skel_n : 0;
    if (n) memcpy(out, peers[id].skel, n), *seq = peers[id].skel_seq;
    ReleaseSRWLockShared(&peers_lock);
    return n;
}

/* host/netplay_puppet.c, the game's thread: a player's newest place, their age, and when the place came (1); 0 none yet (no
   motion, or no appearance: a puppet waits for both) */
/* ((Triforce) the NetPlay tab's Teleport to, host/netplay_tp.c) where a player is: their map ("" the title or a load) and
   whether an event plays for them; 0 none said (not in the lobby, a build before) */
int hos_netplay_peer_where(int id, char *map, size_t cap, int *event, char *name, size_t ncap) {
    if (id < 1 || id > NP_MAX_PLAYERS || id == my_id || InterlockedCompareExchange(&state, 0, 0) != HOS_NETPLAY_IN_LOBBY) return 0;
    AcquireSRWLockShared(&peers_lock);
    const Peer *e = &peers[id];
    const int has = e->in && e->where_known;
    if (e->in && name && ncap) snprintf(name, ncap, "%s", e->name);
    if (has) snprintf(map, cap, "%s", e->map), *event = e->where_event;
    ReleaseSRWLockShared(&peers_lock);
    return has;
}
static volatile LONG tp_want;   /* (the player the menu asked to go to, for the game's thread; 0 none) */
static char tp_line[160];       /* (what the last ask came to: the row's line; under lock) */
int hos_netplay_tp_take(void) { return (int)InterlockedExchange(&tp_want, 0); }
void hos_netplay_tp_say(const char *fmt, ...) {
    char t[sizeof tp_line];
    va_list a;
    va_start(a, fmt);
    vsnprintf(t, sizeof t, fmt, a);
    va_end(a);
    AcquireSRWLockExclusive(&lock), snprintf(tp_line, sizeof tp_line, "%s", t), ReleaseSRWLockExclusive(&lock);
    hos_log("netplay: teleport: %s", t);
}
/* the Teleport to row's player: from id, the next one in the lobby that way (dir 1 on, -1 back, 0 that one if still in), 0 none */
static int tp_pick(int id, int dir, char *name, size_t cap) {
    if (InterlockedCompareExchange(&state, 0, 0) != HOS_NETPLAY_IN_LOBBY) return 0;
    AcquireSRWLockShared(&peers_lock);
    int got = 0;
    for (int k = dir ? 1 : 0; k <= NP_MAX_PLAYERS && !got; k++) {
        const int i = ((id - 1 + (dir < 0 ? -k : k)) % NP_MAX_PLAYERS + NP_MAX_PLAYERS) % NP_MAX_PLAYERS + 1;
        if (i != my_id && peers[i].in) got = i;
    }
    if (got && name && cap) snprintf(name, cap, "%s", peers[got].name);
    ReleaseSRWLockShared(&peers_lock);
    return got;
}

int hos_netplay_peer_pose(int id, float pos[3], float rot[9], int *age, int64_t *at) {
    if (id < 1 || id > NP_MAX_PLAYERS) return 0;
    AcquireSRWLockShared(&peers_lock);
    const Peer *e = &peers[id];
    const int has = e->in && e->poses && e->appeared && InterlockedCompareExchange(&state, 0, 0) == HOS_NETPLAY_IN_LOBBY;
    if (has) memcpy(pos, e->pos, 12), memcpy(rot, e->rot, 36), *age = e->age, *at = e->pose_at;
    ReleaseSRWLockShared(&peers_lock);
    return has;
}

/* the Map page's other players (host/oot_map.c hos_oot_map_others): each one whose map is known, with their place when it is ours
   and they were seen there in the last 5 s */
static int map_others(char *text, int capacity) {
    int hos_oot_area_name(const char *map, char *out, size_t cap);
    if (InterlockedCompareExchange(&state, 0, 0) != HOS_NETPLAY_IN_LOBBY) return 0;
    char here[96] = "", ours[96] = "";
    if (hos_oot_discord_map(here, sizeof here) && here[0]) np_place(here, ours, sizeof ours);
    const int64_t now = hos_now_ns();
    int n = 0, at = 0;
    AcquireSRWLockShared(&peers_lock);
    for (int id = 1; id <= NP_MAX_PLAYERS; id++) {
        const Peer *e = &peers[id];
        if (id == my_id || !e->in || !e->where_known || !e->map[0]) continue;
        char name[NP_NAME + 1], area[96] = "", theirs[96] = "", pose[96] = "", line[400];
        snprintf(name, sizeof name, "%s", e->name[0] ? e->name : "Player");
        for (char *p = name; *p; p++) if ((unsigned char)*p < 32) *p = ' ';
        if (!hos_oot_area_name(e->map, area, sizeof area)) snprintf(area, sizeof area, "%s", e->map);
        np_place(e->map, theirs, sizeof theirs);
        if (ours[0] && !strcmp(ours, theirs) && e->poses && e->appeared && now - e->pose_at < 5000000000LL)
            snprintf(pose, sizeof pose, "%.3f %.3f %.3f %.4f %.4f", e->pos[0], e->pos[1], e->pos[2], e->rot[2], e->rot[8]);
        const int len = snprintf(line, sizeof line, "%d\t%s\t%s\t%s\t%s\n", id, name, e->map, area, pose);
        if (len <= 0 || len >= (int)sizeof line || at + len >= capacity) continue;
        memcpy(text + at, line, (size_t)len + 1), at += len, n++;
    }
    ReleaseSRWLockShared(&peers_lock);
    return n;
}

static void ensure_loaded(void) {
    if (!InterlockedCompareExchange(&loaded, 1, 1)) {
        AcquireSRWLockExclusive(&lock);
        if (!loaded) load(), InterlockedExchange(&loaded, 1);
        ReleaseSRWLockExclusive(&lock);
    }
}

static void auto_connect_set(int on) {
    AcquireSRWLockExclusive(&lock);
    if (auto_connect != on) auto_connect = on, save();
    ReleaseSRWLockExclusive(&lock);
}

/* host/netplay_puppet.c, the game's thread, each frame: once, at the start, connected again when the player left it connected */
void hos_netplay_autoconnect(void) {
    extern int (*hos_oot_map_others)(char *text, int capacity);   /* (host/oot_map.c) */
    hos_oot_map_others = map_others;
    static int done;
    if (done) return;
    done = 1;
    ensure_loaded();
    AcquireSRWLockShared(&lock);
    const int on = auto_connect;
    ReleaseSRWLockShared(&lock);
    if (!on) return;
    hos_log("netplay: connecting by itself, as it was left connected (Disconnect stops that)");
    start();
}

/* MkwVkHost netplay: the NetPlay tab's fields, its Connect, and the line under it; the state (HOS_NETPLAY_*) */
int hos_netplay(int op, int field, char *text, int capacity) {
    ensure_loaded();
    const int valid = op != HOS_NETPLAY_TP_PICK && op != HOS_NETPLAY_TP_GO && field >= 0 && field < HOS_NETPLAY_FIELDS;
    switch (op) {
    case HOS_NETPLAY_GET:
        if (valid && text && capacity > 0) {
            AcquireSRWLockShared(&lock);
            snprintf(text, (size_t)capacity, "%s", fields[field]);
            ReleaseSRWLockShared(&lock);
        }
        break;
    case HOS_NETPLAY_SET:
        if (valid && text) {
            AcquireSRWLockExclusive(&lock);
            const int moved = (field == HOS_NETPLAY_ADDRESS || field == HOS_NETPLAY_PORT) && strncmp(fields[field], text, (size_t)caps[field] - 1);
            snprintf(fields[field], (size_t)caps[field], "%s", text);
            if (keys[field]) save();
            ReleaseSRWLockExclusive(&lock);
            if (field == HOS_NETPLAY_NAME) InterlockedExchange(&name_say, 1);   /* (in a lobby: said to the others) */
            if (moved && InterlockedCompareExchange(&state, 0, 0) != HOS_NETPLAY_OFF) {   /* (another server: off the one we were on) */
                hos_log("netplay: the server's %s changed: disconnected", field == HOS_NETPLAY_PORT ? "port" : "address");
                auto_connect_set(0);
                if (InterlockedCompareExchange(&running, 1, 1)) InterlockedExchange(&want, 0);
                else set_status(HOS_NETPLAY_OFF, "Not connected.");
            }
        }
        break;
    case HOS_NETPLAY_CONNECT: auto_connect_set(1), start(); break;
    case HOS_NETPLAY_HOST: host_toggle(); break;
    case HOS_NETPLAY_JOIN_CODE: join_code(); break;
    case HOS_NETPLAY_CODE:
        if (text && capacity > 0) AcquireSRWLockShared(&lock), snprintf(text, (size_t)capacity, "%s", InterlockedCompareExchange(&hosting, 0, 0) ? my_code : ""), ReleaseSRWLockShared(&lock);
        return InterlockedCompareExchange(&hosting, 0, 0) != 0;
    case HOS_NETPLAY_HOSTING: return InterlockedCompareExchange(&hosting, 0, 0) != 0;
    case HOS_NETPLAY_TARGETS: {   /* (another host's named enemies: the logic byte, then each one's steps and modes) */
        AcquireSRWLockShared(&save_lock);
        const int r = tgt_have && !play_maker && InterlockedCompareExchange(&state, 0, 0) == HOS_NETPLAY_IN_LOBBY &&
                      text && capacity >= 1 + OOT_TARGET_COUNT * 6 + 6;
        if (r) {
            text[0] = (char)tgt_logic;
            for (int k = 0; k < 3; k++)   /* (the mini-bosses' one set, after the named ones) */
                text[1 + OOT_TARGET_COUNT * 6 + k] = (char)tgt_mini_steps[k], text[1 + OOT_TARGET_COUNT * 6 + 3 + k] = (char)tgt_mini_modes[k];
            for (int t = 0; t < OOT_TARGET_COUNT; t++)
                for (int k = 0; k < 3; k++) text[1 + t * 6 + k] = (char)tgt_steps[t][k], text[1 + t * 6 + 3 + k] = (char)tgt_modes[t][k];
        }
        ReleaseSRWLockShared(&save_lock);
        return r;
    }
    case HOS_NETPLAY_CHARGE: {
        int hos_oot_fairy_charge(void);
        return hos_oot_fairy_charge();
    }
    case HOS_NETPLAY_FAIRIES: {   /* (the others' fairies in our map, on the picture: 20 bytes each, x y size hue charge as floats) */
        int hos_play_project(const float p[3], float out[3]);
        int count = 0;
        if (!text || InterlockedCompareExchange(&state, 0, 0) != HOS_NETPLAY_IN_LOBBY) return 0;
        const int64_t t = hos_now_ns();
        AcquireSRWLockShared(&peers_lock);
        for (int i = 1; i <= NP_MAX_PLAYERS && (count + 1) * 20 <= capacity; i++) {
            const Peer *e = &peers[i];
            float sp[3];
            if (!e->in || !e->fairy_on || t - e->fairy_at > 1000000000LL || !(audience >> i & 1) || !hos_play_project(e->fairy, sp)) continue;
            const float size = fminf(2.0f, 3.0f / fmaxf(sp[2], 0.5f)), hue = (float)i / NP_MAX_PLAYERS;
            const float charge = e->fairy_charge / 255.0f;
            memcpy(text + count * 20, sp, 8), memcpy(text + count * 20 + 8, &size, 4), memcpy(text + count * 20 + 12, &hue, 4);
            memcpy(text + count * 20 + 16, &charge, 4);
            count++;
        }
        ReleaseSRWLockShared(&peers_lock);
        return count;
    }
    case HOS_NETPLAY_BLEED: {
        int hos_oot_bleed_ms(void);
        return hos_oot_bleed_ms();
    }
    case HOS_NETPLAY_DOWN: {
        int hos_oot_death_down(void);
        return hos_oot_death_down();
    }
    case HOS_NETPLAY_FOUND: {
        const LONG total = InterlockedCompareExchange(&found_n, 0, 0);
        if (field <= 0) return (int)total;
        if (field > total || total - field >= FOUND_RING || !text || capacity <= 0) return 0;
        AcquireSRWLockShared(&lock), snprintf(text, (size_t)capacity, "%s", found_ring[field % FOUND_RING]), ReleaseSRWLockShared(&lock);
        return 1;
    }
    case HOS_NETPLAY_NAVI_AT: {
        int hos_oot_navi_pos(float out[3]), hos_play_project(const float p[3], float out[3]);
        float p[3] = {0, 0, 0}, sp[3] = {0, 0, 0};
        int oot_link_pos(float xyz[3]);
        int found = text && capacity >= 8 && hos_oot_navi_pos(p);
        if (!found && text && capacity >= 8 && oot_link_pos(p)) p[1] += 1.5f, found = 2;   /* (not out as an actor: where she would be, over Link's head) */
        const int seen = found && hos_play_project(p, sp);
        static int64_t said;
        if (hos_now_ns() - said > 2000000000LL)   /* (while the balloon shows: what was found, every 2 s) */
            said = hos_now_ns(), hos_log("netplay: navi balloon: Navi %s at %.2f %.2f %.2f, on the picture %s %.3f %.3f", found == 1 ? "found" : found ? "not out: over Link" : "not found", p[0], p[1],
                                         p[2], seen ? "at" : "not", sp[0], sp[1]);
        if (!seen) return 0;
        memcpy(text, sp, 8);
        return 1;
    }
    case HOS_NETPLAY_NAVI:
        if (text && capacity > 0) AcquireSRWLockShared(&lock), snprintf(text, (size_t)capacity, "%s", navi_line), ReleaseSRWLockShared(&lock);
        return (int)InterlockedCompareExchange(&navi_n, 0, 0);
    case HOS_NETPLAY_NOTICE:   /* (its count, the text with it) */
        if (text && capacity > 0) AcquireSRWLockShared(&lock), snprintf(text, (size_t)capacity, "%s", notice), ReleaseSRWLockShared(&lock);
        return (int)InterlockedCompareExchange(&notice_n, 0, 0);
    case HOS_NETPLAY_DISCONNECT:
        auto_connect_set(0);
        if (InterlockedCompareExchange(&running, 1, 1)) InterlockedExchange(&want, 0);
        else set_status(HOS_NETPLAY_OFF, "Not connected.");
        break;
    case HOS_NETPLAY_STATUS:
        if (text && capacity > 0) {
            AcquireSRWLockShared(&lock);
            snprintf(text, (size_t)capacity, "%s", status);
            ReleaseSRWLockShared(&lock);
        }
        break;
    case HOS_NETPLAY_SEED:   /* ((Triforce) the Lobby's seed row: host/netplay_rando.c; its own state answered) */
        return hos_np_rando_status(InterlockedCompareExchange(&state, 0, 0) == HOS_NETPLAY_IN_LOBBY, text, capacity);
    case HOS_NETPLAY_SEED_GET: return hos_np_rando_restart(text, capacity);
    case HOS_NETPLAY_TP_PICK:   /* (field: the player now, and the way, (dir + 1) << 8) */
        return tp_pick(field & 0xff, ((field >> 8) & 3) - 1, text, capacity > 0 ? (size_t)capacity : 0);
    case HOS_NETPLAY_TP_GO:
        if (field >= 1 && field <= NP_MAX_PLAYERS) InterlockedExchange(&tp_want, field), hos_netplay_tp_say("asked for");
        break;
    case HOS_NETPLAY_TP_LINE:
        if (text && capacity > 0) AcquireSRWLockShared(&lock), snprintf(text, (size_t)capacity, "%s", tp_line), ReleaseSRWLockShared(&lock);
        break;
    case HOS_NETPLAY_PLAY: {   /* (the lobby's settings for the NetPlay tab: ours as its host, or another's shown in our rows) */
        AcquireSRWLockShared(&save_lock);
        const int in = InterlockedCompareExchange(&state, 0, 0) == HOS_NETPLAY_IN_LOBBY;
        const int r = !in || (!play_maker && !play_have) ? -1 : play_maker ? 0 : 1;
        if (r == 1 && text && capacity >= 18)
            memcpy(text, play_now.scaling, 6), text[12] = (char)((play_now.modes & NP_PLAY_FRIENDLY_FIRE) != 0);
            for (int k = 0; k < 6; k++) text[6 + k] = (char)np_row_mode(&play_now, k);
            memcpy(text + 13, &play_now.bleedout, 2), memcpy(text + 15, &play_now.fairy_recharge, 2), text[17] = (char)play_now.fairy_heal;
        ReleaseSRWLockShared(&save_lock);
        return r;
    }
    default: break;
    }
    return (int)InterlockedCompareExchange(&state, 0, 0);
}
