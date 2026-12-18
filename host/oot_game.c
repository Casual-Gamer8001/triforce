/* (Triforce) The game as the gameplay features read it (oot_game.h). Reads: the game data through oot_game_data.h (the heap and
   the image alone), any other address only where it is committed (oot_game_rd); writes only into memory committed read-write
   (oot_game_poke) */
#include "oot_game.h"

#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "hos.h"
#include "../gpu/vk/oot_game_data.h"

#define OOT_DATA_SPACE (1ULL << 39)
/* (the heap and the image a plain copy (oot_game_data.h's ranges); anywhere else only a committed, readable region's, asked of
   VirtualQuery: the address regions, a stale pointer) */
int oot_game_rd(uint64_t a, void *out, size_t n) {
    const OotDataMem m = oot_data_host_mem();
    if (oot_data_rd(&m, a, out, n)) return 1;
    if (!a || !n || a >= OOT_DATA_SPACE || n > OOT_DATA_SPACE - a) return 0;
    MEMORY_BASIC_INFORMATION mi;
    for (uint64_t at = a; at < a + n;) {
        if (!VirtualQuery(GP(at), &mi, sizeof mi) || mi.State != MEM_COMMIT || (mi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) || !mi.Protect)
            return 0;
        at = (uint64_t)((const uint8_t *)mi.BaseAddress - (const uint8_t *)GP(0)) + mi.RegionSize;
    }
    memcpy(out, GP(a), n);
    return 1;
}
uint64_t oot_game_ptr(uint64_t a) {
    uint64_t p = 0;
    return oot_game_rd(a, &p, 8) ? p : 0;
}

int oot_game_rw(uint64_t a, size_t n) {
    /* (the game's heap is committed read-write whole (host/hos_mem.c): no VirtualQuery there, which costs milliseconds a call in
       this address space; first person's poke runs every frame) */
    if (a >= HOS_HEAP_BASE && a - HOS_HEAP_BASE < hos_heap_size && n <= hos_heap_size - (a - HOS_HEAP_BASE)) return 1;
    MEMORY_BASIC_INFORMATION mi;
    if (!a || a >= OOT_DATA_SPACE || n > OOT_DATA_SPACE - a || !VirtualQuery(GP(a), &mi, sizeof mi) || mi.State != MEM_COMMIT ||
        !(mi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) || (mi.Protect & PAGE_GUARD))
        return 0;
    return (const uint8_t *)GP(a) + n <= (const uint8_t *)mi.BaseAddress + mi.RegionSize;
}
int oot_game_poke(uint64_t a, const void *from, size_t n) {
    if (!oot_game_rw(a, n)) return 0;
    memcpy(GP(a), from, n);
    HOS_WRITTEN(GP(a), n);
    return 1;
}

/* (the game's own pointer to him; at a start from a file it is filled only after its first event: the fallback's meanwhile) */
static uint64_t (*volatile link_find)(void);
void oot_link_fallback(uint64_t (*find)(void)) { link_find = find; }
uint64_t oot_link_actor(void) {
    const OotDataMem m = oot_data_host_mem();
    const uint64_t a = oot_data_player(&m);
    uint64_t (*find)(void) = link_find;
    return a ? a : find ? find() : 0;
}
uint64_t oot_link_component(int n) {
    const uint64_t actor = oot_link_actor(), components = actor ? oot_game_ptr(actor + 0x270) : 0;
    return components ? oot_game_ptr(components + (uint64_t)n * 8) : 0;
}
uint64_t oot_link_c107(void) { return oot_link_component(107); }
int oot_link_pos(float xyz[3]) {
    const uint64_t a = oot_link_actor();
    return a && oot_game_rd(a + 0x31c, xyz, 12) && xyz[0] == xyz[0] && xyz[1] == xyz[1] && xyz[2] == xyz[2];
}
void oot_link_state_at(char out[48], uint32_t at) {
    out[0] = 0;
    const uint64_t c107 = oot_link_c107();
    if (!c107 || !oot_game_rd(c107 + at, out, 47)) out[0] = 0;
    out[47] = 0;
}

int oot_game_childhood(void) {
    const OotDataMem m = oot_data_host_mem();
    int child = 1;
    oot_data_flag(&m, "Sequence_IsChildhood", &child);
    return child;
}
/* (a Bool of the game data by its name: 1 set, 0 not, -1 none of that name, or no save's data yet) */
int oot_game_flag(const char *name) {
    const OotDataMem m = oot_data_host_mem();
    int on = 0;
    return name && oot_data_flag(&m, name, &on) ? on != 0 : -1;
}
/* (its three pause steps' flags) */
int oot_game_paused(void) {
    const OotDataMem m = oot_data_host_mem();
    return oot_data_paused(&m);
}
/* (the event manager's singleton (main+0x4c7e090) holds the manager, whose +104 is the event running) */
uint64_t oot_game_event(void) {
    const uint64_t singleton = oot_game_ptr(OOT_DATA_MAIN + 0x4c7e090), events = singleton ? oot_game_ptr(singleton) : 0;
    return events ? oot_game_ptr(events + 104) : 0;
}
/* ("Dm_SY_BancChangeGo", "Npc_Hylia_Talon_Child_D_T"...: the event's +0x14) */
void oot_game_event_name(uint64_t event, char out[64]) {
    out[0] = 0;
    if (!event || !oot_game_rd(event + 0x14, out, 63)) out[0] = 0;
    out[63] = 0;
}
int oot_game_free_play(void) {
    if (oot_game_paused() || oot_game_event()) return 0;
    char st[48];
    oot_link_state_at(st, 0x244);
    return st[0] && strncmp(st, "Demo", 4) && strncmp(st, "Evt", 3);
}
/* Link shows an item (a quest item: EvtShowItemSuccess, EvtShowItemFailure, and putting it back, EvtGet, in the ShowItem
   event) */
int oot_game_showing_item(void) {
    char state[48];
    oot_link_state_at(state, 0x244);
    if (!strncmp(state, "EvtShowItem", 11)) return 1;
    if (!strcmp(state, "EvtGet")) {
        char name[64];
        oot_game_event_name(oot_game_event(), name);
        return !strcmp(name, "ShowItem");
    }
    return 0;
}
int oot_link_pose(float pos[3], float rot[9]) {   /* (host/netplay.c: his place, his rotation by rows) */
    const uint64_t a = oot_link_actor();
    if (!a || !oot_game_rd(a + 0x31c, pos, 12) || !oot_game_rd(a + 0x328, rot, 36)) return 0;
    for (int i = 0; i < 9; i++)
        if (rot[i] != rot[i] || (i < 3 && pos[i] != pos[i])) return 0;
    return 1;
}
int oot_status_text(const char *flag, char out[64]) {   /* (host/netplay.c: a String64 flag) */
    out[0] = 0;
    const OotDataMem m = oot_data_host_mem();
    return oot_data_text(&m, flag, out);
}
