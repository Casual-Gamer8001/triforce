/* ((Triforce) NetPlay: the NetPlay tab's Teleport to, on the game's thread (host/netplay_puppet.c calls hos_netplay_tp_frame
   each frame once the map has been steady a second).

   - Asked (the menu's _TP_GO, hos_netplay_tp_take): not while an event plays here or for that player (NP_WHERE_EVENT), nor while
     they are on the title or in a load.
   - In our place (np_place: either age's map of it): Link put 1.2 m to that player's right, as Mark / Return put him, from their
     last pose (fresh within a second; waited for up to 5 s).
   - Elsewhere: the map change to their place, our age's map of it (a place both ages have: theirs is the other age's; the
     _Alternative of an adult's with it), through the debug teleport's own request (hos_oot_netplay_teleport: its way in the
     debug menu's destinations, else the game's own entrances'). A map with no way in is refused: the fights' rooms (a boss's,
     a mini boss's), the ending. Once there, put beside them at their first pose, or told they have gone on after 20 s.
   Each step's line is the row's (hos_netplay_tp_say). */
#include "hos.h"
#include "netplay_proto.h"
#include <stdio.h>
#include <string.h>

int hos_netplay_tp_take(void);   /* host/netplay.c */
void hos_netplay_tp_say(const char *fmt, ...);
int hos_netplay_peer_where(int id, char *map, size_t cap, int *event, char *name, size_t ncap);
int hos_netplay_peer_pose(int id, float pos[3], float rot[9], int *age, int64_t *at);
int hos_oot_netplay_teleport(Ctx *c, const char *banc, const char **why);   /* host/hos_main.c */
int hos_oot_netplay_put_link(Ctx *c, const float pos[3]);
int hos_oot_area_name(const char *map, char *out, size_t cap);   /* host/oot_area_names.c */

#define POSE_FRESH 1000000000LL
#define NEAR_WAIT 5000000000LL
#define ARRIVE_WAIT 20000000000LL

static struct {
    int id, travelling;   /* (the player asked for; travelling: the map change to their place sent) */
    char place[96], name[NP_NAME + 1];
    int64_t since;
} tp;

static const char *area(const char *map, char *out, size_t cap) {
    if (!hos_oot_area_name(map, out, cap)) snprintf(out, cap, "%s", map);
    return out;
}

/* Link 1.2 m to the player's right, from their pose: 1 put */
static int put_beside(Ctx *c, int64_t now, int64_t newer_than) {
    float pos[3], rot[9];
    int age;
    int64_t at;
    if (!hos_netplay_peer_pose(tp.id, pos, rot, &age, &at) || now - at > POSE_FRESH || at <= newer_than) return 0;
    const float to[3] = {pos[0] + 1.2f * rot[0], pos[1], pos[2] + 1.2f * rot[6]};   /* (their right: the rotation's first column) */
    if (!hos_oot_netplay_put_link(c, to)) return 0;
    hos_netplay_tp_say("Teleported to %s.", tp.name);
    tp.id = 0;
    return 1;
}

void hos_netplay_tp_frame(Ctx *c, int event, const char *map_now, int child) {
    const int64_t now = hos_now_ns();
    char here[96], there[96], their_map[NP_MAP_NAME + 1], shown[96];
    np_place(map_now, here, sizeof here);
    const int asked = hos_netplay_tp_take();
    if (asked) {
        int their_event = 0;
        tp.id = 0, tp.travelling = 0;
        if (!hos_netplay_peer_where(asked, their_map, sizeof their_map, &their_event, tp.name, sizeof tp.name)) {
            hos_netplay_tp_say("Not known where %s is yet.", tp.name[0] ? tp.name : "that player");
            return;
        }
        if (event) return hos_netplay_tp_say("Not during a cutscene: try again after it.");
        if (their_event) return hos_netplay_tp_say("%s is in a cutscene: try again after it.", tp.name);
        if (!their_map[0]) return hos_netplay_tp_say("%s is loading: try again in a moment.", tp.name);
        const unsigned variant = np_place(their_map, there, sizeof there);
        tp.id = asked, tp.since = now;
        snprintf(tp.place, sizeof tp.place, "%s", there);
        if (!strcmp(there, here)) return hos_netplay_tp_say("Going to %s...", tp.name);
        char want[NP_MAP_NAME + 16];   /* (our age's map of their place) */
        if (variant & (NP_VARIANT_CHILD | NP_VARIANT_ADULT))
            snprintf(want, sizeof want, "%s_%s%s", there, child ? "Child" : "Adult", !child && (variant & NP_VARIANT_ALTERNATIVE) ? "_Alternative" : "");
        else snprintf(want, sizeof want, "%s", their_map);
        const char *why = "";
        const int sent = hos_oot_netplay_teleport(c, want, &why);
        if (sent == 1) {
            tp.travelling = 1;
            hos_netplay_tp_say("Going to %s in %s...", tp.name, area(their_map, shown, sizeof shown));
        } else {
            tp.id = 0;
            if (sent < 0) hos_netplay_tp_say("Cannot teleport into %s (a boss's or a fight's room): try again once %s leaves it.",
                                             area(their_map, shown, sizeof shown), tp.name);
            else hos_netplay_tp_say("Not now: %s.", why);
        }
        return;
    }
    if (!tp.id) return;
    if (event) return;   /* (an arrival's event plays: wait for it) */
    if (strcmp(tp.place, here)) {   /* (not there yet: the map change under way, or it never came) */
        if (now - tp.since > ARRIVE_WAIT + 10000000000LL) hos_netplay_tp_say("The map change did not happen: try again."), tp.id = 0;
        return;
    }
    if (put_beside(c, now, tp.travelling ? tp.since : 0)) return;
    if (now - tp.since > (tp.travelling ? ARRIVE_WAIT + 10000000000LL : NEAR_WAIT)) {
        hos_netplay_tp_say(tp.travelling ? "Arrived, but %s has gone on: try again." : "%s is not in sight: try again.", tp.name);
        tp.id = 0;
    }
}
