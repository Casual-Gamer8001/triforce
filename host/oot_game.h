/* (Triforce) The game as the gameplay features read it (oot_game.c): Link, his components and states, the game paused or in an
   event, and the game's memory read and written safely */
#ifndef OOT_GAME_H
#define OOT_GAME_H
#include <stddef.h>
#include <stdint.h>

int oot_game_rd(uint64_t a, void *out, size_t n);
uint64_t oot_game_ptr(uint64_t a);
int oot_game_rw(uint64_t a, size_t n);   /* (n bytes at a committed read-write) */
int oot_game_poke(uint64_t a, const void *from, size_t n);

uint64_t oot_link_actor(void);
void oot_link_fallback(uint64_t (*find)(void));   /* (Link found another way while the game's own pointer is not filled yet) */
uint64_t oot_link_c107(void);   /* (his component 107: his states, his action masks) */
uint64_t oot_link_component(int n);
int oot_link_pos(float xyz[3]);
int oot_link_pose(float pos[3], float rot[9]);   /* (his place, his rotation by rows) */
int oot_status_text(const char *flag, char out[64]);   /* (a String64 flag's text) */
void oot_link_state_at(char out[48], uint32_t at);   /* (component 107's name at +at: 0x244 his state, 0x34c his upper body's) */

int oot_game_paused(void);
int oot_game_childhood(void);
int oot_game_flag(const char *name);   /* (a game data Bool by name: 1 set, 0 not, -1 none of that name or no save yet) */
uint64_t oot_game_event(void);   /* (the event playing, 0 none) */
void oot_game_event_name(uint64_t event, char out[64]);
int oot_game_free_play(void);   /* (not paused, no event, Link not in a scripted state) */
int oot_game_showing_item(void);   /* (Link holds up a quest item) */

#endif
