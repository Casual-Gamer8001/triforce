/* ((Triforce) NetPlay's named enemies and bosses: the Enemy and Boss Settings pages' entries, each with its own HP, DMG and Speed
   rows, used while the page's Modifier Logic is Set Individual (Apply to all: the page's one set for every one of its kind). An entry is a group of the game's actors as a player sees one enemy (its
   placements' copies merged: _AlwaysRespawn, _Fixed, _Truth...; what looks or fights otherwise kept apart: Fire and Ice Keese,
   each Iron Knuckle, each Poe sister). A boss's entry takes its parts and minions too. Patterns: an actor's exact name, or a
   start ending in '*'; the picture book's (_Dictionary) are never one. Both sides read it: host/netplay_mobs.c (the actor of
   each enemy), gpu/vk/vk_menu.cpp (the rows). NP_TARGETS_VERSION changes with the table: a lobby's list of another is unread */
#ifndef NETPLAY_TARGETS_H
#define NETPLAY_TARGETS_H

#include <string.h>

#define NP_TARGETS_VERSION 2
enum { NP_TGT_ENEMY = 0, NP_TGT_BOSS = 1, NP_TGT_MINI = 2 };   /* (and each one's Modifier Logic bit: 1 << kind) */

/* X(id, kind, name, patterns) */
#define NP_TARGETS(X)                                                                                                       \
    X(ARMOS, NP_TGT_ENEMY, "Armos", "Enemy_Amos|Enemy_Amos_AlwaysRespawn")                                                \
    X(ANUBIS, NP_TGT_ENEMY, "Anubis", "Enemy_Anubis*")                                                                     \
    X(BABY_DODONGO, NP_TGT_ENEMY, "Baby Dodongo", "Enemy_BabyDodongo")                                                     \
    X(BARI, NP_TGT_ENEMY, "Bari", "Enemy_Bari")                                                                            \
    X(BEAMOS, NP_TGT_ENEMY, "Beamos", "Enemy_Beamos*")                                                                     \
    X(BIRI, NP_TGT_ENEMY, "Biri", "Enemy_Biri")                                                                            \
    X(BUBBLE_BLUE, NP_TGT_ENEMY, "Blue Bubble", "Enemy_Bubble_Blue")                                                       \
    X(BUBBLE_GREEN, NP_TGT_ENEMY, "Green Bubble", "Enemy_Bubble_Green*")                                                   \
    X(BUBBLE_RED, NP_TGT_ENEMY, "Red Bubble", "Enemy_Bubble_Red")                                                          \
    X(BUBBLE_WHITE, NP_TGT_ENEMY, "White Bubble", "Enemy_Bubble_White")                                                    \
    X(FLOOR_TILE, NP_TGT_ENEMY, "Flying Floor Tile", "Enemy_CrazyFloorTile")                                               \
    X(DEKU_BABA, NP_TGT_ENEMY, "Deku Baba", "Enemy_Dekubaba|Enemy_Dekubaba_DekuStickDrop")                                 \
    X(DEKU_BABA_WITHERED, NP_TGT_ENEMY, "Withered Deku Baba", "Enemy_Dekubaba_Withered*")                                 \
    X(DINOLFOS, NP_TGT_ENEMY, "Dinolfos", "Enemy_Dinolfos*")                                                               \
    X(DODONGO, NP_TGT_ENEMY, "Dodongo", "Enemy_Dodongo*")                                                                   \
    X(FLOORMASTER, NP_TGT_ENEMY, "Floormaster", "Enemy_Floormaster*")                                                      \
    X(FLYING_POT, NP_TGT_ENEMY, "Flying Pot", "Enemy_FlyingPot*")                                                          \
    X(FREEZARD, NP_TGT_ENEMY, "Freezard", "Enemy_Freezard*")                                                               \
    X(GIBDO, NP_TGT_ENEMY, "Gibdo", "Enemy_Gibdo")                                                                         \
    X(GOHMA_LARVA, NP_TGT_ENEMY, "Gohma Larva", "Enemy_Gohma_Larva|Enemy_Gohma_Egg")                                       \
    X(GUAY, NP_TGT_ENEMY, "Guay", "Enemy_Guay|Enemy_Guay_Fixed|Enemy_Guay_Flock|Enemy_FlockGuayManager")                                         \
    X(GUAY_BIG, NP_TGT_ENEMY, "Big Guay", "Enemy_Guay_Boss")                                                               \
    X(IRON_KNUCKLE_BLACK, NP_TGT_ENEMY, "Black Iron Knuckle", "Enemy_IronKnuckle_Black")                                   \
    X(IRON_KNUCKLE_SILVER, NP_TGT_ENEMY, "Silver Iron Knuckle", "Enemy_IronKnuckle_Silver")                                \
    X(IRON_KNUCKLE_WHITE, NP_TGT_ENEMY, "White Iron Knuckle", "Enemy_IronKnuckle_White")                                   \
    X(KEESE, NP_TGT_ENEMY, "Keese", "Enemy_Keese|Enemy_Keese_Truth")                                                       \
    X(KEESE_FIRE, NP_TGT_ENEMY, "Fire Keese", "Enemy_Keese_Fire")                                                          \
    X(KEESE_ICE, NP_TGT_ENEMY, "Ice Keese", "Enemy_Keese_Ice")                                                             \
    X(LEEVER, NP_TGT_ENEMY, "Leever", "Enemy_Leever|Enemy_Leever_Fixed")                                                   \
    X(LEEVER_BIG, NP_TGT_ENEMY, "Big Leever", "Enemy_Leever_Big")                                                          \
    X(LIKE_LIKE, NP_TGT_ENEMY, "Like Like", "Enemy_LikeLike")                                                              \
    X(LIZALFOS, NP_TGT_ENEMY, "Lizalfos", "Enemy_Lizalfos")                                                                \
    X(MOBLIN, NP_TGT_ENEMY, "Moblin", "Enemy_Moblin")                                                                      \
    X(MOBLIN_CLUB, NP_TGT_ENEMY, "Club Moblin", "Enemy_Moblin_Club|Enemy_MoblinClub_ShockWave")                            \
    X(OCTOROK, NP_TGT_ENEMY, "Octorok", "Enemy_Octorok")                                                                   \
    X(PEAHAT, NP_TGT_ENEMY, "Peahat", "Enemy_Peahat|Enemy_Peahat_AircraftCarrier")                                         \
    X(PEAHAT_LARVA, NP_TGT_ENEMY, "Peahat Larva", "Enemy_Peahat_Larva*")                                                   \
    X(POE, NP_TGT_ENEMY, "Poe", "Enemy_Poe|Enemy_Poe_Base|Enemy_Poe_Hyrule|Enemy_Poe_SistersBase")                        \
    X(POE_BIG, NP_TGT_ENEMY, "Big Poe", "Enemy_Poe_Big")                                                                   \
    X(POE_SHARP, NP_TGT_ENEMY, "Sharp", "Enemy_Poe_Sharp")                                                                 \
    X(POE_FLAT, NP_TGT_ENEMY, "Flat", "Enemy_Poe_Flat")                                                                    \
    X(POE_AMY, NP_TGT_ENEMY, "Amy", "Enemy_Poe_Amy")                                                                       \
    X(POE_BETH, NP_TGT_ENEMY, "Beth", "Enemy_Poe_Beth")                                                                    \
    X(POE_JOELLE, NP_TGT_ENEMY, "Joelle", "Enemy_Poe_Joelle")                                                              \
    X(REDEAD, NP_TGT_ENEMY, "ReDead", "Enemy_ReDead*")                                                                     \
    X(SCRUB_BUSINESS, NP_TGT_ENEMY, "Business Scrub", "Enemy_Scrub_Business*")                                             \
    X(SCRUB_DEKU, NP_TGT_ENEMY, "Deku Scrub", "Enemy_Scrub_Deku|Enemy_Scrub_Deku_Leaf")                                    \
    X(SCRUB_BROTHERS, NP_TGT_ENEMY, "Deku Scrub Brothers", "Enemy_Scrub_Deku_Brothers")                                   \
    X(SCRUB_MAD, NP_TGT_ENEMY, "Mad Scrub", "Enemy_Scrub_Mad*")                                                            \
    X(SCRUB_STAGE, NP_TGT_ENEMY, "Forest Stage Scrub", "Enemy_Scrub_ForestStage*")                                         \
    X(SHABOM, NP_TGT_ENEMY, "Shabom", "Enemy_Shabom|Enemy_Shabom_AlwaysRespawn")                                           \
    X(SHELL_BLADE, NP_TGT_ENEMY, "Shell Blade", "Enemy_ShellBlade")                                                        \
    X(SKULL_KID, NP_TGT_ENEMY, "Skull Kid", "Enemy_SkullKid")                                                              \
    X(SKULLTULA, NP_TGT_ENEMY, "Skulltula", "Enemy_Skulltula|Enemy_Skulltula_Truth")                                       \
    X(SKULLTULA_GOLD, NP_TGT_ENEMY, "Gold Skulltula", "Enemy_Skulltula_Gold")                                              \
    X(SKULLWALLTULA, NP_TGT_ENEMY, "Skullwalltula", "Enemy_Skullwalltula")                                                 \
    X(SPIKE, NP_TGT_ENEMY, "Spike", "Enemy_Spike")                                                                         \
    X(STALCHILD, NP_TGT_ENEMY, "Stalchild", "Enemy_Stalchild")                                                             \
    X(STALCHILD_BIG, NP_TGT_ENEMY, "Big Stalchild", "Enemy_Stalchild_Big")                                                 \
    X(STALFOS, NP_TGT_ENEMY, "Stalfos", "Enemy_Stalfos*")                                                                  \
    X(STINGER, NP_TGT_ENEMY, "Stinger", "Enemy_Stinger*")                                                                  \
    X(TAILPASARAN, NP_TGT_ENEMY, "Tailpasaran", "Enemy_Tailpasaran*")                                                       \
    X(TENTACLE, NP_TGT_ENEMY, "Parasitic Tentacle", "Enemy_Tentacle_*")                                                    \
    X(TEKTITE_BLUE, NP_TGT_ENEMY, "Blue Tektite", "Enemy_Tektite_Blue")                                                    \
    X(TEKTITE_RED, NP_TGT_ENEMY, "Red Tektite", "Enemy_Tektite_Red")                                                       \
    X(TORCH_SLUG, NP_TGT_ENEMY, "Torch Slug", "Enemy_TorchSlug")                                                           \
    X(FAKE_DOOR, NP_TGT_ENEMY, "Fake Door", "Enemy_TrickyDoor*")                                                           \
    X(WALLMASTER, NP_TGT_ENEMY, "Wallmaster", "Enemy_Wallmaster")                                                          \
    X(WOLFOS, NP_TGT_ENEMY, "Wolfos", "Enemy_Wolfos")                                                                      \
    X(WOLFOS_WHITE, NP_TGT_ENEMY, "White Wolfos", "Enemy_Wolfos_White")                                                    \
    X(GOHMA, NP_TGT_BOSS, "Queen Gohma", "Enemy_DungeonBoss_Gohma*")                                                       \
    X(KING_DODONGO, NP_TGT_BOSS, "King Dodongo", "Enemy_DungeonBoss_Dodongo*")                                             \
    X(BARINADE, NP_TGT_BOSS, "Barinade", "Enemy_DungeonBoss_Barinade*")                                                    \
    X(PHANTOM_GANON, NP_TGT_BOSS, "Phantom Ganon",                                                                         \
      "Enemy_DungeonBoss_PhantomGanon*|Enemy_GhostPicturePerformer_PhantomGanon*|Enemy_PhantomGanonHorse*")                \
    X(VOLVAGIA, NP_TGT_BOSS, "Volvagia", "Enemy_DungeonBoss_Volvagia*")                                                    \
    X(MORPHA, NP_TGT_BOSS, "Morpha", "Enemy_DungeonBoss_Morpha*")                                                          \
    X(BONGO_BONGO, NP_TGT_BOSS, "Bongo Bongo", "Enemy_DungeonBoss_BongoBongo*")                                            \
    X(TWINROVA, NP_TGT_BOSS, "Twinrova",                                                                                   \
      "Enemy_DungeonBoss_Twinrova*|Enemy_DungeonBoss_Kotake*|Enemy_DungeonBoss_Koume*|Enemy_KotakeKoumeBattleManager")     \
    X(GANONDORF, NP_TGT_BOSS, "Ganondorf", "Enemy_DungeonBoss_Ganondorf*")                                                 \
    X(GANON, NP_TGT_BOSS, "Ganon", "Enemy_DungeonBoss_Ganon|Enemy_DungeonBoss_Ganon_*")                                    \
    X(BIG_OCTO, NP_TGT_MINI, "Big Octo", "Enemy_MiddleBoss_BigOcto*|Enemy_Shabom_BigOctoChild")                            \
    X(DARK_LINK, NP_TGT_MINI, "Dark Link", "Enemy_MiddleBoss_DarkLink*")                                                   \
    X(FLARE_DANCER, NP_TGT_MINI, "Flare Dancer", "Enemy_MiddleBoss_FlareDancer*")                                          \
    X(MEG, NP_TGT_MINI, "Meg", "Enemy_MiddleBoss_Poe_Meg*")                                                                \
    X(LIZALFOS_MINI, NP_TGT_MINI, "Lizalfos Pair", "Enemy_MiddleBoss_Lizalfos*")                                           \
    X(DEAD_HAND, NP_TGT_MINI, "Dead Hand", "Enemy_DeadHand*")                                                              \
    X(GERUDO_THIEF, NP_TGT_MINI, "Gerudo Thieves", "Enemy_MiddleBoss_GerudoThief*")                                        \
    X(IRON_KNUCKLE_NABOORU, NP_TGT_MINI, "Nabooru Iron Knuckle", "Enemy_MiddleBoss_IronKnuckle_Nabooru*")

#define NP_TGT_ENUM(id, kind, name, pats) NP_TGT_##id,
enum { NP_TARGETS(NP_TGT_ENUM) NP_TARGET_COUNT };
#undef NP_TGT_ENUM

/* the rows of each: HP, DMG, Speed (NP_PLAY_* order within its kind), each a modifier and its scale */
enum { NP_TGT_HP = 0, NP_TGT_DMG = 1, NP_TGT_SPEED = 2, NP_TGT_ROWS = 3 };
#define NP_TGT_OVERRIDE 0x40   /* (an NpTarget's modes byte: its Use Override, its own modifiers used, its kind's else) */

static inline int np_target_kind(int t) {
#define NP_TGT_KIND(id, kind, name, pats) kind,
    static const unsigned char k[] = {NP_TARGETS(NP_TGT_KIND)};
#undef NP_TGT_KIND
    return t >= 0 && t < NP_TARGET_COUNT ? k[t] : -1;
}
static inline const char *np_target_name(int t) {
#define NP_TGT_NAME(id, kind, name, pats) name,
    static const char *const n[] = {NP_TARGETS(NP_TGT_NAME)};
#undef NP_TGT_NAME
    return t >= 0 && t < NP_TARGET_COUNT ? n[t] : "";
}
/* (its key in the options file: the table's id) */
static inline const char *np_target_slug(int t) {
#define NP_TGT_SLUG(id, kind, name, pats) #id,
    static const char *const n[] = {NP_TARGETS(NP_TGT_SLUG)};
#undef NP_TGT_SLUG
    return t >= 0 && t < NP_TARGET_COUNT ? n[t] : "";
}
static inline const char *np_target_patterns(int t) {
#define NP_TGT_PATS(id, kind, name, pats) pats,
    static const char *const p[] = {NP_TARGETS(NP_TGT_PATS)};
#undef NP_TGT_PATS
    return t >= 0 && t < NP_TARGET_COUNT ? p[t] : "";
}
/* the entry an actor's name is one of, -1 none */
static inline int np_target_of(const char *actor) {
    const size_t al = strlen(actor);
    if (al >= 11 && !strcmp(actor + al - 11, "_Dictionary")) return -1;
    for (int t = 0; t < NP_TARGET_COUNT; t++)
        for (const char *p = np_target_patterns(t); *p;) {
            const char *bar = strchr(p, '|');
            const size_t n = bar ? (size_t)(bar - p) : strlen(p);
            if (n && p[n - 1] == '*' ? !strncmp(actor, p, n - 1) : n == al && !strncmp(actor, p, n)) return t;
            p += n + (bar ? 1 : 0);
        }
    return -1;
}

#endif
