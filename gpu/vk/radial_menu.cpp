// The radial menus (radial_menu.h): what each slot holds, read from the game data's names (oot_game_data.h), the slots fixed so
// an item is always in the same place. The item radial menu's values are the game's AssignableItem enum's, owned by their
// IsGet.<name> flags, the trade items while their stock is above 0, the bottles by the game data's
// PlayerStatus.AssignableItem.BottleInfo (IsValid, and what each holds for its icon and name); and the ocarinas and the worn
// gear (a mask, the Lens of Truth, boots) by their names. A slot may hold variants a tap on it steps through (first one, then
// the next: the bomb kinds, the adult's arrows), the last one kept for each slot.
#include <atomic>
#include <chrono>
#include <algorithm>
#include <cmath>
#include <mutex>
#include <stdio.h>
#include <string>
#include <string.h>

#include "oot_game_data.h"
#include "vk_internal.h"
#include "item_names.h"
#include "radial_menu.h"
#include "vk_xr.h"
#include "vk_api.h"
#include "renderer_guard.h"   // (the table's functions behind cxx_escape's Entry)

// the game data, read from the guest window inside the ranges the host told at its last pad read (radial_menu_game_state,
// oot_game_data.h): the game's heap and its program image, never anywhere else
static std::atomic<uint64_t> g_heap_lo{0}, g_heap_hi{0}, g_image_lo{0}, g_image_hi{0};
static OotDataMem mem() {
    static std::atomic<const uint8_t *> base{nullptr};
    const uint8_t *b = base.load(std::memory_order_relaxed);
    if (!b && mkwvk::host && mkwvk::host->guest_base) base.store(b = mkwvk::host->guest_base(), std::memory_order_relaxed);
    OotDataMem m;
    m.base = b;
    m.heap_lo = g_heap_lo.load(std::memory_order_relaxed), m.heap_hi = g_heap_hi.load(std::memory_order_relaxed);
    m.image_lo = g_image_lo.load(std::memory_order_relaxed), m.image_hi = g_image_hi.load(std::memory_order_relaxed);
    m.also = nullptr;   // (the game data alone: the heap and the image)
    return m;
}
void radial_menu_game_state(uint64_t heap_lo, uint64_t heap_hi, uint64_t image_lo, uint64_t image_hi, int link_updating) {
    (void)link_updating;
    g_heap_lo.store(heap_lo, std::memory_order_relaxed), g_heap_hi.store(heap_hi, std::memory_order_relaxed);
    g_image_lo.store(image_lo, std::memory_order_relaxed), g_image_hi.store(image_hi, std::memory_order_relaxed);
}
static int dbg_flag_get(const char *name, int *on) { const OotDataMem m = mem(); return oot_data_flag(&m, name, on); }
static int dbg_int_get(const char *name, int32_t *v) { const OotDataMem m = mem(); return oot_data_int(&m, name, v); }
static int dbg_enum_get(const char *name, uint32_t *value_hash) { const OotDataMem m = mem(); return oot_data_enum(&m, name, value_hash); }
static uint32_t dbg_name_hash(const char *name) { return oot_data_hash(name); }

#define ICON_DIR "UI/Tex/Icon/"
#define COMMON_BNTX "UI/Layout2Archive/Common.Product.100.Nin_Ounce_NVN2.bntx.zs"

// OWN_HELD: a mask, the one held as the Equipment page shows it (borrowed, as on the N64): its stock above 0, or its IsGet
// where the game data keeps no stock of it
typedef enum { OWN_GET, OWN_STOCK, OWN_BOTTLE, OWN_ARROW, OWN_HELD } Own;
typedef struct {
    const char *value;   // the AssignableItem value
    const char *name;    // its item's name: IsGet.<name>, PouchData.<name>.StockNum, the icon <name>
    Own own;             // OWN_ARROW: IsGet.<name> and the bow
    const char *label;   // shown under the radial menu when the game's own name is missing (item_names.cpp)
    const char *ammo;    // what counts it (PouchData.<ammo>.StockNum), NULL none
} Item;

static const Item kItems[] = {
    {"SlingShot", "Weapon_Range_SlingShot", OWN_GET, "Fairy Slingshot", "Item_DekuSeed"},
    {"Bow", "Weapon_Range_Bow", OWN_GET, "Fairy Bow", "Item_Arrow_Normal"},
    {"FireArrow", "Item_Arrow_Fire", OWN_ARROW, "Fire Arrow", "Item_Arrow_Normal"},
    {"IceArrow", "Item_Arrow_Ice", OWN_ARROW, "Ice Arrow", "Item_Arrow_Normal"},
    {"LightArrow", "Item_Arrow_Light", OWN_ARROW, "Light Arrow", "Item_Arrow_Normal"},
    {"Boomerang", "Item_Boomerang", OWN_GET, "Boomerang"},
    {"Hookshot", "Item_Hookshot", OWN_GET, "Hookshot"},
    {"Longshot", "Item_Longshot", OWN_GET, "Longshot"},
    {"DekuStick", "Item_DekuStick", OWN_GET, "Deku Stick", "Item_DekuStick"},
    {"Hammer", "Item_Hammer", OWN_GET, "Megaton Hammer"},
    {"DekuNut", "Item_DekuNut", OWN_GET, "Deku Nut", "Item_DekuNut"},
    {"Bomb", "Item_Bomb", OWN_GET, "Bombs", "Item_Bomb"},
    {"Bombchu", "Item_Bombchu", OWN_GET, "Bombchus", "Item_Bombchu"},
    {"DinFire", "Item_DinFire", OWN_GET, "Din's Fire"},
    {"FaroreWind", "Item_FaroreWind", OWN_GET, "Farore's Wind"},
    {"NayruLove", "Item_NayruLove", OWN_GET, "Nayru's Love"},
    {"MagicBean", "Item_MagicBean", OWN_GET, "Magic Beans", "Item_MagicBean"},
    {"ScrubBusinessSeed", "Item_ScrubBusinessSeed", OWN_STOCK, "Deku Seed", "Item_ScrubBusinessSeed"},
    {"BottleA", "A", OWN_BOTTLE, NULL}, {"BottleB", "B", OWN_BOTTLE, NULL}, {"BottleC", "C", OWN_BOTTLE, NULL},
    {"BottleD", "D", OWN_BOTTLE, NULL}, {"BottleE", "E", OWN_BOTTLE, NULL},
    {"WeirdEgg", "Item_WeirdEgg", OWN_STOCK, "Weird Egg"},
    {"AlarmCucco", "Item_AlarmCucco", OWN_STOCK, "Cucco"},
    {"ZeldaLetter", "Item_ZeldaLetter", OWN_STOCK, "Zelda's Letter"},
    {"PocketEgg", "Item_PocketEgg", OWN_STOCK, "Pocket Egg"},
    {"PocketCucco", "Item_PocketCucco", OWN_STOCK, "Pocket Cucco"},
    {"CojiroCucco", "Item_CojiroCucco", OWN_STOCK, "Cojiro"},
    {"OddMushroom", "Item_OddMushroom", OWN_STOCK, "Odd Mushroom"},
    {"OddPowder", "Item_OddPowder", OWN_STOCK, "Odd Potion"},
    {"PoacherSaw", "Item_PoacherSaw", OWN_STOCK, "Poacher's Saw"},
    {"BrokenSword", "Item_BrokenSword", OWN_STOCK, "Broken Goron's Sword"},
    {"Prescription", "Item_Prescription", OWN_STOCK, "Prescription"},
    {"EyeballFrog", "Item_EyeballFrog", OWN_STOCK, "Eyeball Frog"},
    {"EyeDrop", "Item_EyeDrop", OWN_STOCK, "Eye Drops"},
    {"ClaimCheck", "Item_ClaimCheck", OWN_STOCK, "Claim Check"},
    // (Triforce) used by their names: the ocarinas played (the game's D-pad left), the worn gear put on and off
    {"Item_Ocarina_Time", "Item_Ocarina_Time", OWN_GET, "Ocarina of Time"},
    {"Item_Ocarina_Fairy", "Item_Ocarina_Fairy", OWN_GET, "Fairy Ocarina"},
    {"Armor_GlassTruth", "Armor_GlassTruth", OWN_GET, "Lens of Truth"},
    {"Armor_Child_Mask_Keaton", "Armor_Child_Mask_Keaton", OWN_HELD, "Keaton Mask"},
    {"Armor_Child_Mask_Skull", "Armor_Child_Mask_Skull", OWN_HELD, "Skull Mask"},
    {"Armor_Child_Mask_Spooky", "Armor_Child_Mask_Spooky", OWN_HELD, "Spooky Mask"},
    {"Armor_Child_Mask_Bunny", "Armor_Child_Mask_Bunny", OWN_HELD, "Bunny Hood"},
    {"Armor_Child_Mask_Truth", "Armor_Child_Mask_Truth", OWN_HELD, "Mask of Truth"},
    {"Armor_Child_Mask_Goron", "Armor_Child_Mask_Goron", OWN_HELD, "Goron Mask"},
    {"Armor_Child_Mask_Zora", "Armor_Child_Mask_Zora", OWN_HELD, "Zora Mask"},
    {"Armor_Child_Mask_Gerudo", "Armor_Child_Mask_Gerudo", OWN_HELD, "Gerudo Mask"},
    {"Armor_Child_Mask_Amiibo0", "Armor_Child_Mask_Amiibo0", OWN_HELD, NULL},
    {"Armor_Child_Mask_Amiibo1", "Armor_Child_Mask_Amiibo1", OWN_HELD, NULL},
    {"Armor_Adult_HeavyBoot", "Armor_Adult_HeavyBoot", OWN_GET, "Iron Boots"},
    {"Armor_Adult_HoverBoot", "Armor_Adult_HoverBoot", OWN_GET, "Hover Boots"},
};

// A slot's variant: the values it may be, the first owned taken (Longshot before Hookshot, the latest trade item)
#define ALTS 12
typedef struct {
    const char *alt[ALTS];
} Var;
// A slot: its variants for each era (up to 4; a tap steps through the owned ones; each slot keeps the one chosen last),
// arrows: the variants drawn as a row of small icons under the first's, and other_age: with none of this age's owned, the
// other age's shown gray (as the Items page shows them), not usable
typedef struct {
    Var child[4], adult[4];
    int arrows, other_age;
} SlotDef;
#define ONE(v) {{{v}}}
#define ONE2(a, b) {{{a, b}}}
#define MASKS "Armor_Child_Mask_Truth", "Armor_Child_Mask_Gerudo", "Armor_Child_Mask_Zora", "Armor_Child_Mask_Goron", \
              "Armor_Child_Mask_Bunny", "Armor_Child_Mask_Spooky", "Armor_Child_Mask_Skull", "Armor_Child_Mask_Keaton", \
              "Armor_Child_Mask_Amiibo0", "Armor_Child_Mask_Amiibo1"
static const SlotDef kSlots[RADIAL_MENU_ITEM_SLOTS] = {
    {ONE2("Item_Ocarina_Time", "Item_Ocarina_Fairy"), ONE2("Item_Ocarina_Time", "Item_Ocarina_Fairy"), 0},
    {{{{MASKS}}, {{"Armor_GlassTruth"}}}, {{{MASKS}}, {{"Armor_GlassTruth"}}}, 0},   // (the mask: the latest owned)
    {{{{"DekuNut"}}, {{"ScrubBusinessSeed"}}}, {{{"DekuNut"}}, {{"ScrubBusinessSeed"}}}, 0},
    {{{{"DekuStick"}}, {{"Boomerang"}}}, {{{"Hammer"}}, {{"Longshot", "Hookshot"}}}, 0},
    {ONE("SlingShot"), {{{"Bow"}}, {{"FireArrow"}}, {{"IceArrow"}}, {{"LightArrow"}}}, 1},
    {{{{"Bomb"}}, {{"Bombchu"}}}, {{{"Bomb"}}, {{"Bombchu"}}}, 0},
    {ONE("BottleE"), ONE("BottleE"), 0},
    {ONE("BottleD"), ONE("BottleD"), 0},
    {ONE("BottleC"), ONE("BottleC"), 0},
    {ONE("BottleB"), ONE("BottleB"), 0},
    {ONE("BottleA"), ONE("BottleA"), 0},
    {ONE("NayruLove"), ONE("NayruLove"), 0},
    {ONE("FaroreWind"), ONE("FaroreWind"), 0},
    {ONE("DinFire"), ONE("DinFire"), 0},
    {{{{"ZeldaLetter", "AlarmCucco", "WeirdEgg"}}},
     {{{"ClaimCheck", "EyeDrop", "EyeballFrog", "Prescription", "BrokenSword", "PoacherSaw", "OddPowder", "OddMushroom",
         "CojiroCucco", "PocketCucco", "PocketEgg"}}},
     0, 1},
    {ONE("MagicBean"), {{{"Armor_Adult_HeavyBoot"}}, {{"Armor_Adult_HoverBoot"}}}, 0},   // (the beans a child's alone)
};
static std::atomic<int> g_mem[RADIAL_MENU_ITEM_SLOTS];   // each slot's variant chosen last (its index in its list)

// A bottle's contents (its BottleItem enum's values), their icons and names
static const char *const kBottle[][3] = {
    {"Empty", "Item_Bottle", "Empty Bottle"},
    {"RedPotion", "Item_Bottle_RedPotion", "Red Potion"},
    {"GreenPotion", "Item_Bottle_GreenPotion", "Green Potion"},
    {"BluePotion", "Item_Bottle_BluePotion", "Blue Potion"},
    {"BlueFire", "Item_Bottle_BlueFire", "Blue Fire"},
    {"Fish", "Item_Bottle_Fish", "Fish"},
    {"Letter", "Item_Bottle_Letter", "Ruto's Letter"},
    {"BigPoe", "Item_Bottle_BigPoe", "Big Poe"},
    {"Poe", "Item_Bottle_Poe", "Poe"},
    {"Bug", "Item_Bottle_Bug", "Bug"},
    {"Fairy", "Item_Bottle_Fairy", "Fairy"},
    {"MaxMilk", "Item_Bottle_Milk", "Lon Lon Milk"},
    {"HalfMilk", "Item_Bottle_HalfMilk", "Lon Lon Milk (half)"},
};
static const char *const kArrowIcon[4] = {"Item_Arrow_Normal", "Item_Arrow_Fire", "Item_Arrow_Ice", "Item_Arrow_Light"};

static int flag(const char *name) {
    int on = 0;
    return dbg_flag_get(name, &on) && on;
}

static const Item *item_of(const char *value) {
    for (size_t i = 0; i < sizeof kItems / sizeof *kItems; i++)
        if (!strcmp(kItems[i].value, value)) return &kItems[i];
    return NULL;
}

// it owned now; *icon and *label its icon's name and its name (a bottle's by what it holds)
static int owned(const Item *it, const char **icon, const char **label) {
    char key[128];
    *icon = it->name, *label = it->label;
    switch (it->own) {
    case OWN_GET:
        snprintf(key, sizeof key, "IsGet.%s", it->name);
        return flag(key);
    case OWN_ARROW:
        snprintf(key, sizeof key, "IsGet.%s", it->name);
        return flag(key) && flag("IsGet.Weapon_Range_Bow");
    case OWN_STOCK: {
        int32_t n = 0;
        snprintf(key, sizeof key, "PouchData.%s.StockNum", it->name);
        return dbg_int_get(key, &n) && n > 0;
    }
    case OWN_HELD: {
        int32_t n = 0;
        snprintf(key, sizeof key, "PouchData.%s.StockNum", it->name);
        if (dbg_int_get(key, &n)) return n > 0;
        snprintf(key, sizeof key, "IsGet.%s", it->name);
        return flag(key);
    }
    case OWN_BOTTLE: {
        snprintf(key, sizeof key, "PlayerStatus.AssignableItem.BottleInfo.Bottle%s.IsValid", it->name);
        if (!flag(key)) return 0;
        snprintf(key, sizeof key, "PlayerStatus.AssignableItem.BottleInfo.Bottle%s.BottleItem", it->name);
        uint32_t held = 0;
        *icon = kBottle[0][1], *label = kBottle[0][2];
        if (dbg_enum_get(key, &held))
            for (size_t i = 0; i < sizeof kBottle / sizeof *kBottle; i++)
                if (dbg_name_hash(kBottle[i][0]) == held) *icon = kBottle[i][1], *label = kBottle[i][2];
        return 1;
    }
    }
    return 0;
}

int radial_menu_child(void) {
    int child = 1;
    dbg_flag_get("Sequence_IsChildhood", &child);
    return child;
}

static void icon_file(RadialMenuTex *out, const char *name) {
    snprintf(out->file, sizeof out->file, ICON_DIR "%s.bntx.zs", name);
    snprintf(out->tex, sizeof out->tex, "%s", name);
    out->gray = 0;
}

// A variant's value owned now (the first of its alternatives), its icon and name; NULL when none is owned
static const char *variant(const Var *v, const char **icon, const char **label) {
    for (int i = 0; i < ALTS && v->alt[i]; i++) {
        const Item *it = item_of(v->alt[i]);
        if (it && owned(it, icon, label)) return it->value;
    }
    return NULL;
}

// How many of a counted item can be carried: the largest of its bags owned (the game's RSDB/PouchActorInfo,
// AfterExpansionMaxNum of each bag, the bags the item's MaxNumGameData shares; the smallest without one), or its
// FixedMaxNum; -1 unknown
static int max_of(const char *ammo) {
    static const struct { const char *ammo, *bag; int n[3]; } bags[] = {
        {"Item_Bomb", "BombBag", {20, 30, 40}},        {"Item_Bombchu", "BombBag", {20, 30, 40}},
        {"Item_Arrow_Normal", "Quiver", {30, 40, 50}}, {"Item_DekuSeed", "BulletBag", {30, 40, 50}},
        {"Item_DekuNut", "NutBag", {20, 30, 40}},      {"Item_DekuStick", "StickBag", {10, 20, 30}},
    };
    static const char *const sizes[3] = {"Small", "Medium", "Large"};
    if (!strcmp(ammo, "Item_MagicBean")) return 10;
    for (size_t i = 0; i < sizeof bags / sizeof *bags; i++) {
        if (strcmp(bags[i].ammo, ammo)) continue;
        char key[128];
        for (int s = 2; s > 0; s--) {
            snprintf(key, sizeof key, "IsGet.Item_%s_%s", bags[i].bag, sizes[s]);
            if (flag(key)) return bags[i].n[s];
        }
        return bags[i].n[0];
    }
    return -1;
}

// A value's ammunition or stock now (-1 for an item that has none) and *max how many can be carried
static int count_of(const char *value, int *max) {
    const Item *it = value ? item_of(value) : NULL;
    char key[128];
    int32_t n = 0;
    *max = -1;
    if (!it || !it->ammo) return -1;
    snprintf(key, sizeof key, "PouchData.%s.StockNum", it->ammo);
    if (!dbg_int_get(key, &n)) return -1;
    *max = max_of(it->ammo);
    return n;
}

// The item slot now: its variants owned (their indices in the list, *n of them) and the one in use (an index of those)
static const Var *slot_vars(int slot, int *count) {
    const Var *vars = radial_menu_child() ? kSlots[slot].child : kSlots[slot].adult;
    *count = 0;
    while (*count < 4 && vars[*count].alt[0]) (*count)++;
    return vars;
}
static int slot_current(int slot, const Var *vars, int count, int owned_idx[4], int *n_owned) {
    const char *icon, *label;
    *n_owned = 0;
    for (int i = 0; i < count; i++)
        if (variant(&vars[i], &icon, &label)) owned_idx[(*n_owned)++] = i;
    if (!*n_owned) return -1;
    const int want = g_mem[slot].load();
    for (int k = 0; k < *n_owned; k++)
        if (owned_idx[k] == want) return k;
    return 0;
}

int radial_menu_slots(int kind) { return kind == RADIAL_MENU_GEAR ? RADIAL_MENU_GEAR_SLOTS : RADIAL_MENU_ITEM_SLOTS; }

// The gear radial menu, clockwise from the top: the swords, the tunics, the shields (three thirds, a third's edge at the top).
// A slot shows the first of its gear owned (none: empty), gray when Link's age cannot wear it
static const struct {
    const char *alt[3], *label;
    bool child, adult;
} kGearSlots[RADIAL_MENU_GEAR_SLOTS] = {
    {{"Weapon_Sword_Kokiri"}, "Kokiri Sword", true, false},
    {{"Weapon_Sword_Master"}, "Master Sword", false, true},
    {{"Weapon_Sword_Biggoron", "Weapon_Sword_Giant", "Weapon_Sword_BrokenGiant"}, "Biggoron's Sword", false, true},
    {{"Armor_Adult_Zora"}, "Zora Tunic", false, true},
    {{"Armor_Adult_Goron"}, "Goron Tunic", false, true},
    {{"Armor_Adult_Normal"}, "Kokiri Tunic", false, true},
    {{"Weapon_Shield_Mirror"}, "Mirror Shield", false, true},
    {{"Weapon_Shield_Hylian"}, "Hylian Shield", true, true},
    {{"Weapon_Shield_Deku"}, "Deku Shield", true, false},
};
// the gear of the slot owned (NULL none), *wearable at Link's age
static const char *gear_slot_owned(int slot, int *wearable) {
    if (slot < 0 || slot >= RADIAL_MENU_GEAR_SLOTS) return NULL;
    char key[128];
    for (int i = 0; i < 3 && kGearSlots[slot].alt[i]; i++) {
        snprintf(key, sizeof key, "IsGet.%s", kGearSlots[slot].alt[i]);
        if (!flag(key)) continue;
        *wearable = radial_menu_child() ? kGearSlots[slot].child : kGearSlots[slot].adult;
        return kGearSlots[slot].alt[i];
    }
    return NULL;
}

static int gear_slot(int slot, RadialMenuSlot *out) {
    int wearable = 0;
    const char *gear = gear_slot_owned(slot, &wearable);
    if (!gear) return 0;
    icon_file(&out->main, gear);
    out->main.gray = !wearable;
    out->now = out->main;
    out->label = item_name_text(gear, kGearSlots[slot].label);
    return 1;
}

int radial_menu_slot(int kind, int slot, RadialMenuSlot *out) {
    memset(out, 0, sizeof *out);
    out->mini_selected = -1, out->count = out->max = -1;
    for (int i = 0; i < 4; i++) out->mini_count[i] = out->mini_max[i] = -1;
    if (kind == RADIAL_MENU_GEAR) return gear_slot(slot, out);
    if (slot < 0 || slot >= RADIAL_MENU_ITEM_SLOTS) return 0;
    int count, owned_idx[4], n_owned;
    const Var *vars = slot_vars(slot, &count);
    const int cur = slot_current(slot, vars, count, owned_idx, &n_owned);
    const char *icon, *label;
    if (cur < 0) {
        if (!kSlots[slot].other_age) return 0;
        const Var *other = radial_menu_child() ? kSlots[slot].adult : kSlots[slot].child;
        for (int i = 0; i < 4 && other[i].alt[0]; i++)
            if (variant(&other[i], &icon, &label)) {
                out->label = item_name_text(icon, label);
                icon_file(&out->main, icon), icon_file(&out->now, icon);
                out->main.gray = out->now.gray = 1;
                return 1;
            }
        return 0;
    }
    const char *value = variant(&vars[owned_idx[cur]], &icon, &label);
    out->label = item_name_text(icon, label);   // (an item's icon is named as the item is)
    out->count = count_of(value, &out->max);   // (the arrows share one count, the bow's)
    icon_file(&out->now, owned_idx[cur] == 0 || !kSlots[slot].arrows ? icon : kArrowIcon[owned_idx[cur] & 3]);
    if (kSlots[slot].arrows && !radial_menu_child()) {   // the bow, its arrows under it, the one in use framed
        icon_file(&out->main, "Weapon_Range_Bow");
        for (int k = 0; k < n_owned; k++) {
            icon_file(&out->mini[out->minis], kArrowIcon[owned_idx[k] & 3]);
            if (k == cur) out->mini_selected = out->minis;
            out->minis++;
        }
        return 1;
    }
    icon_file(&out->main, icon);
    for (int k = 0; k < n_owned && out->minis < 3; k++) {   // the others a tap swaps to
        const char *other = k != cur ? variant(&vars[owned_idx[k]], &icon, &label) : NULL;
        if (other) {
            out->mini_count[out->minis] = count_of(other, &out->mini_max[out->minis]);
            icon_file(&out->mini[out->minis++], icon);
        }
    }
    return 1;
}

int radial_menu_usable(int kind, int slot) {
    RadialMenuSlot s;
    return radial_menu_slot(kind, slot, &s) && !s.now.gray;
}

int radial_menu_can_swap(int kind, int slot) {
    if (kind != RADIAL_MENU_ITEMS || slot < 0 || slot >= RADIAL_MENU_ITEM_SLOTS) return 0;
    int count, owned_idx[4], n_owned;
    const Var *vars = slot_vars(slot, &count);
    return slot_current(slot, vars, count, owned_idx, &n_owned) >= 0 && n_owned >= 2;
}

int radial_menu_tap(int kind, int slot, int dir) {
    if (kind != RADIAL_MENU_ITEMS || slot < 0 || slot >= RADIAL_MENU_ITEM_SLOTS) return 0;
    int count, owned_idx[4], n_owned;
    const Var *vars = slot_vars(slot, &count);
    const int cur = slot_current(slot, vars, count, owned_idx, &n_owned);
    if (cur < 0 || n_owned < 2) return 0;
    const int next = (cur + (dir < 0 ? n_owned - 1 : 1)) % n_owned;
    g_mem[slot].store(owned_idx[next]);
    return next > cur ? 1 : 2;
}

static const char *n64_equip(int cell);   // ((Triforce) the N64 item menu's, below)
static const char *n64_gear_equip(int cell);
const char *radial_menu_equip(int slot) {
    if (slot >= 200) return n64_gear_equip(slot - 200);   // ((Triforce) the N64 item menu's Equipment page's cells, 200 on)
    if (slot >= 100) return n64_equip(slot - 100);   // ((Triforce) the N64 item menu's cells, 100 on)
    if (slot < 0 || slot >= RADIAL_MENU_ITEM_SLOTS) return NULL;
    int count, owned_idx[4], n_owned;
    const Var *vars = slot_vars(slot, &count);
    const int cur = slot_current(slot, vars, count, owned_idx, &n_owned);
    const char *icon, *label;
    return cur < 0 ? NULL : variant(&vars[owned_idx[cur]], &icon, &label);
}

void radial_menu_nav_sound(int sound);
void radial_menu_swapped(int kind, int slot, int cw);

RadialMenuCtl::Out RadialMenuCtl::step(int held, bool allowed, const float sticks[2][2], uint64_t, int swap) {
    Out o;
    if (open && !(held & (1 << (open - 1)))) {   // its button let go: the slot held toward used
        if (slot >= 0 && radial_menu_usable(open, slot)) o.used_kind = open, o.used_slot = slot;
        o.closed = true, open = 0;
    }
    if (!open && held && allowed) open = held & 1 ? RADIAL_MENU_GEAR : RADIAL_MENU_ITEMS;
    const int was = slot;
    slot = -1;
    if (!open) return o;
    const int n = radial_menu_slots(open);
    const float sx = sticks[open - 1][0], sy = sticks[open - 1][1];
    if (sx * sx + sy * sy > 0.25f) {
        float a = std::atan2(sx, sy);   // 0 up, clockwise
        if (a < 0) a += 2.0f * 3.14159265f;
        // (the item radial menu's first slot centred at the top; the gear's first starts there: a third's edge at the top)
        slot = (int)std::floor(a / (2.0f * 3.14159265f / n) + (open == RADIAL_MENU_GEAR ? 0.0f : 0.5f)) % n;
    }
    if (const int step = swap && slot >= 0 ? radial_menu_tap(open, slot, swap) : 0) radial_menu_nav_sound(4), radial_menu_swapped(open, slot, step == 1);
    else if (slot >= 0 && slot != was) radial_menu_nav_sound(3);
    return o;
}

// ---- the D-pad's gear: the Equipment page's, put on as its PlayerStatus member (host/radial_menu_game.c)

namespace {
struct Gear {
    const char *name, *member;
    bool child, adult;
};
const Gear kGear[] = {
    {"Weapon_Sword_Kokiri", "EquipWeapon", true, false},     {"Weapon_Sword_Master", "EquipWeapon", false, true},
    {"Weapon_Sword_Giant", "EquipWeapon", false, true},      {"Weapon_Sword_BrokenGiant", "EquipWeapon", false, true},
    {"Weapon_Sword_Biggoron", "EquipWeapon", false, true},   {"Weapon_Shield_Deku", "EquipShield", true, false},
    {"Weapon_Shield_Hylian", "EquipShield", true, true},     {"Weapon_Shield_Mirror", "EquipShield", false, true},
    {"Armor_Adult_Normal", "EquipArmor", false, true},       {"Armor_Adult_Goron", "EquipArmor", false, true},
    {"Armor_Adult_Zora", "EquipArmor", false, true},         {"Armor_Adult_HeavyBoot", "EquipBoot", false, true},
    {"Armor_Adult_HoverBoot", "EquipBoot", false, true},     {"Armor_GlassTruth", "EquipHeadArmor", true, true},
    {"Armor_Child_Mask_Keaton", "EquipHeadArmor", true, true}, {"Armor_Child_Mask_Skull", "EquipHeadArmor", true, true},
    {"Armor_Child_Mask_Spooky", "EquipHeadArmor", true, true}, {"Armor_Child_Mask_Bunny", "EquipHeadArmor", true, true},
    {"Armor_Child_Mask_Goron", "EquipHeadArmor", true, true},  {"Armor_Child_Mask_Zora", "EquipHeadArmor", true, true},
    {"Armor_Child_Mask_Gerudo", "EquipHeadArmor", true, true}, {"Armor_Child_Mask_Truth", "EquipHeadArmor", true, true},
    {"Armor_Child_Mask_Amiibo0", "EquipHeadArmor", true, true}, {"Armor_Child_Mask_Amiibo1", "EquipHeadArmor", true, true},
    {"Item_AgonyStone", "IsActiveAgonyStone", true, true},   // (not a member to put a name in: switched, host/radial_menu_game.c agony_switch)
};
constexpr int kGearBase = 100, kGearN = (int)(sizeof kGear / sizeof *kGear);
// (owned, and Link's age can wear it)
const Gear *gear_usable(int stored) {
    if (stored < kGearBase || stored >= kGearBase + kGearN) return nullptr;
    const Gear *g = &kGear[stored - kGearBase];
    const Item *it = item_of(g->name);   // (a mask: the one held, OWN_HELD)
    const char *icon, *label;
    if (it ? !owned(it, &icon, &label) : !flag((std::string("IsGet.") + g->name).c_str())) return nullptr;
    return (radial_menu_child() ? g->child : g->adult) ? g : nullptr;
}
}   // namespace

// ---- the D-pad's items' store (radial_menu.h): each direction keeps an item by its key, the first of its variant's values
// (the Hookshot's and the Longshot's "Longshot", the ocarinas' "Item_Ocarina_Time", the masks' the first mask: the one held
// is used), or a gear's name; so an item is on one direction alone however it was put there (a radial menu, a page)

namespace {
int gear_index(const char *name) {
    for (int i = 0; name && i < kGearN; i++)
        if (!strcmp(kGear[i].name, name)) return i;
    return -1;
}
// (a variant of either age that has the value: its key)
const char *var_key(const char *value) {
    for (int age = 0; age < 2; age++)
        for (int slot = 0; slot < RADIAL_MENU_ITEM_SLOTS; slot++) {
            const Var *vars = age == 0 ? kSlots[slot].child : kSlots[slot].adult;
            for (int v = 0; v < 4 && vars[v].alt[0]; v++)
                for (int k = 0; k < ALTS && vars[v].alt[k]; k++)
                    if (!strcmp(vars[v].alt[k], value)) return vars[v].alt[0];
        }
    return nullptr;
}
// (a variant of Link's age now has the value)
bool in_age(const char *value) {
    const bool child = radial_menu_child() != 0;
    for (int slot = 0; slot < RADIAL_MENU_ITEM_SLOTS; slot++) {
        const Var *vars = child ? kSlots[slot].child : kSlots[slot].adult;
        for (int v = 0; v < 4 && vars[v].alt[0]; v++)
            for (int k = 0; k < ALTS && vars[v].alt[k]; k++)
                if (!strcmp(vars[v].alt[k], value)) return true;
    }
    return false;
}
const char *key_of(const char *value) {
    if (!value || !*value) return nullptr;
    if (const char *k = var_key(value)) return k;
    return gear_index(value) >= 0 ? kGear[gear_index(value)].name : nullptr;
}
// (the bow and its arrows: one of them on the D-pad, as the bow fires one kind at a time)
bool arrow_key(const char *k) {
    return k && (!strcmp(k, "Bow") || !strcmp(k, "FireArrow") || !strcmp(k, "IceArrow") || !strcmp(k, "LightArrow"));
}
// (each age its own four: [0] the child's, [1] the adult's. With no file yet the adult's down holds the bombs, as the N64's
// C-down did)
// ((Triforce) each save its own D-pad and C buttons: one file in its save slot's folder (save:/slot_NN/Saved_Button_Assignments.txt,
// the folder from the host: radial_menu_save_dir), written at each save of it, read when it is loaded. A slot with no such file, a
// new game, and before any save is loaded: all empty, nothing on any button. g_save_slot: the save played now (-1 none yet)
std::atomic<int> g_save_slot{-1};
std::mutex g_dpad_mu, g_cbtn_mu;   // (both taken together, in that order: buttons_load, the puts, buttons_save_to)
std::string g_dpad_sets[2][2][4];  // (each age its own: [.][0] the child's, [.][1] the adult's; [1] DPad2, the Steam Frame's)
std::atomic<int> g_dpad_set{0};    // ((Triforce VR) the set used: 1 DPad2 (radial_menu_dpad_set_swap), with the Frame's alone
int dpad_set_now() { return g_dpad_set.load() && vk_xr_head_active() && vk_xr_pad_buttons() ? 1 : 0; }
std::string g_cbtn[2][3];          // ((Triforce) the R Stick Mode's C buttons, directions 4, 5, 6 (C-left, C-right, C-down))
int g_buttons_for = -2;            // (the save slot they were read for; -2 none yet)
int dpad_age() { return radial_menu_child() ? 0 : 1; }
std::mutex g_dirs_mu;
std::string g_dir_next, g_slot_dir[100];
std::string buttons_file(int slot) {
    std::lock_guard<std::mutex> lk(g_dirs_mu);
    return slot >= 0 && slot < 100 && !g_slot_dir[slot].empty() ? g_slot_dir[slot] + "/Saved_Button_Assignments.txt" : std::string();
}
// (the file: the D-pad's eight, the child's four then the adult's, then the C buttons' six, the child's three then the adult's,
// then DPad2's eight as the D-pad's; "-" an empty one)
void buttons_load() {
    std::scoped_lock lk(g_dpad_mu, g_cbtn_mu);
    const int slot = g_save_slot.load();
    if (g_buttons_for == slot) return;
    g_buttons_for = slot;
    for (auto &set : g_dpad_sets)
        for (auto &age : set)
            for (auto &k : age) k.clear();
    for (auto &age : g_cbtn)
        for (auto &k : age) k.clear();
    const std::string path = buttons_file(slot);
    FILE *f = path.empty() ? nullptr : fopen(path.c_str(), "rb");
    if (!f) return;
    char line[128];
    for (int n = 0; n < 22 && fgets(line, sizeof line, f); n++) {
        line[strcspn(line, "\r\n")] = 0;
        const char *k = key_of(line);   // (a key no item has: none)
        (n < 8 ? g_dpad_sets[0][n / 4][n % 4] : n < 14 ? g_cbtn[(n - 8) / 3][(n - 8) % 3] : g_dpad_sets[1][(n - 14) / 4][(n - 14) % 4]) = k ? k : "";
    }
    fclose(f);
}
void dpad_load() { buttons_load(); }
void cbtn_load() { buttons_load(); }
void buttons_save_to(int slot) {   // (written whole beside it and put in its place; the caller holds g_dpad_mu and g_cbtn_mu)
    const std::string path = buttons_file(slot);
    if (path.empty()) return;
    const std::string fresh = path + ".new";
    FILE *f = fopen(fresh.c_str(), "wb");
    if (!f) return;
    bool ok = true;
    const auto line = [&](const std::string &k) { ok = fprintf(f, "%s\n", k.empty() ? "-" : k.c_str()) > 0 && ok; };
    for (int n = 0; n < 8; n++) line(g_dpad_sets[0][n / 4][n % 4]);
    for (int n = 0; n < 6; n++) line(g_cbtn[n / 3][n % 3]);
    for (int n = 0; n < 8; n++) line(g_dpad_sets[1][n / 4][n % 4]);
    if (fclose(f) == 0 && ok) {
        remove(path.c_str());
        if (rename(fresh.c_str(), path.c_str()) == 0) return;
    }
    remove(fresh.c_str());
}
void buttons_save() { buttons_save_to(g_save_slot.load()); }
bool cbtn_put(int c, const char *key) {
    if (!menu_rstick_c()) return false;
    cbtn_load();
    const int age = radial_menu_child() ? 0 : 1;
    std::scoped_lock lk(g_dpad_mu, g_cbtn_mu);
    std::string *set = g_cbtn[age];
    for (int d = 0; key && d < 3; d++)
        if (d != c && (set[d] == key || (arrow_key(key) && arrow_key(set[d].c_str())))) set[d] = set[c];
    set[c] = key ? key : "";
    buttons_save();
    return true;
}
// (an item on one direction of Link's age's alone: put where another direction had it, the two swap (what this one held goes
// there); NULL empties the direction. None with the Assignable D-Pad off, nor on up with Navi there. 4..6 the C buttons')
bool dpad_put(int dir, const char *key) {
    // ((Triforce) the D-pad's and the C buttons' directions as one set, those turned on: an item put where another direction had
    // it, D-pad or C, the two swap)
    const int mode = radial_menu_dpad_mode();
    const bool c_on = menu_rstick_c() != 0;
    const auto open_dir = [&](int d) { return d >= 4 ? c_on : mode && !(mode == 1 && d == 0); };
    if (dir < 0 || dir > 6 || !open_dir(dir)) return false;
    dpad_load(), cbtn_load();
    const int age = dpad_age();
    std::scoped_lock lk(g_dpad_mu, g_cbtn_mu);
    const auto at = [&](int d) -> std::string & { return d >= 4 ? g_cbtn[age][d - 4] : g_dpad_sets[dpad_set_now()][age][d]; };
    const std::string was = at(dir);
    for (int d = 0; key && d < 7; d++)
        if (d != dir && open_dir(d) && (at(d) == key || (arrow_key(key) && arrow_key(at(d).c_str())))) at(d) = was;
    at(dir) = key ? key : "";
    buttons_save();
    return true;
}
std::string dpad_key(int dir) {
    if (dir >= 4) {
        cbtn_load();
        std::lock_guard<std::mutex> lk(g_cbtn_mu);
        return g_cbtn[radial_menu_child() ? 0 : 1][dir - 4];
    }
    dpad_load();
    const int age = dpad_age();
    std::lock_guard<std::mutex> lk(g_dpad_mu);
    return g_dpad_sets[dpad_set_now()][age][dir];
}
// (the N64's bag glitches kept possible: the bombs and bombchus with a bomb bag, the bow and its arrows with a quiver, are the
// D-pad's to use without the item itself got; the game decides what then happens)
bool bag_held(const std::string &k) {
    const char *bag = k == "Bomb" || k == "Bombchu" ? "BombBag" : arrow_key(k.c_str()) ? "Quiver" : nullptr;
    if (!bag) return false;
    for (const char *size : {"Small", "Medium", "Large"})
        if (flag((std::string("IsGet.Item_") + bag + "_" + size).c_str())) return true;
    return false;
}
// (the direction's item: 1 owned and Link's age's (*value the variant owned best), 2 not owned, or the other age's: shown gray,
// by the owned one's icon or else the item's own, and used all the same (*value that variant, or the item's own: the N64's
// glitches that put such an item on a button kept possible); 0 none or no item's key)
int dpad_item(int dir, const char **value, const char **icon, const char **label) {
    const std::string k = dpad_key(dir);
    *value = nullptr;
    if (k.empty()) return 0;
    const bool child = radial_menu_child() != 0;
    const Item *any = nullptr;
    for (int pass = 0; pass < 2; pass++)
        for (int slot = 0; slot < RADIAL_MENU_ITEM_SLOTS; slot++) {
            const Var *vars = (pass == 0) == child ? kSlots[slot].child : kSlots[slot].adult;
            for (int v = 0; v < 4 && vars[v].alt[0]; v++) {
                if (k != vars[v].alt[0]) continue;
                if (const char *owned_value = variant(&vars[v], icon, label)) return *value = owned_value, pass == 0 ? 1 : 2;
                if (pass == 0 && bag_held(k))
                    if (const Item *it = item_of(vars[v].alt[0])) return *value = it->value, *icon = it->name, *label = it->label, 1;
                if (!any) any = item_of(vars[v].alt[0]);
            }
        }
    if (!any) return 0;
    *icon = any->own == OWN_BOTTLE ? kBottle[0][1] : any->name, *label = any->label, *value = any->value;
    return 2;
}
constexpr int kDpadBit[4] = {13, 14, 15, 12};   // (the game's pad: Up, Right, Down, Left)

// ---- ((Triforce) the N64 item menu (the Item menu overlay row's N64): the N64's Select Item page, its grid of six by four, each
// cell one item (variants a ZL/ZR step goes through, the one chosen last kept), owned items of the other age gray; the last cell
// the age's quest item, as the item radial menu's)
struct N64Cell {
    Var child[2], adult[2];
};
#define N1(v) {{{{v}}}, {{{v}}}}
const N64Cell kN64[RADIAL_MENU_N64_CELLS] = {
    N1("DekuStick"), {{{{"DekuNut"}}, {{"ScrubBusinessSeed"}}}, {{{"DekuNut"}}, {{"ScrubBusinessSeed"}}}}, N1("Bomb"), N1("Bow"),
    N1("FireArrow"), N1("DinFire"),
    N1("SlingShot"), {{{{"Item_Ocarina_Time", "Item_Ocarina_Fairy"}}}, {{{"Item_Ocarina_Time", "Item_Ocarina_Fairy"}}}},
    N1("Bombchu"), {{{{"Longshot", "Hookshot"}}}, {{{"Longshot", "Hookshot"}}}}, N1("IceArrow"), N1("FaroreWind"),
    N1("Boomerang"), N1("Armor_GlassTruth"), N1("MagicBean"), N1("Hammer"), N1("LightArrow"), N1("NayruLove"),
    N1("BottleA"), N1("BottleB"), N1("BottleC"), N1("BottleD"), N1("BottleE"),
    {{{{"ZeldaLetter", "AlarmCucco", "WeirdEgg"}}, {{MASKS}}},   // (the age's quest item, the mask held its other)
     {{{"ClaimCheck", "EyeDrop", "EyeballFrog", "Prescription", "BrokenSword", "PoacherSaw", "OddPowder", "OddMushroom",
        "CojiroCucco", "PocketCucco", "PocketEgg"}}, {{MASKS}}}},
};
#undef N1
constexpr int kN64Quest = RADIAL_MENU_N64_CELLS - 1;
std::atomic<int> g_n64mem[RADIAL_MENU_N64_CELLS];
// (the cell's variants for an age, *n of them; the owned ones' indices and the one in use, -1 none owned)
int n64_current(int cell, bool child, int owned_idx[2], int *n_owned) {
    const Var *v = child ? kN64[cell].child : kN64[cell].adult;
    const char *icon, *label;
    *n_owned = 0;
    for (int i = 0; i < 2 && v[i].alt[0]; i++)
        if (variant(&v[i], &icon, &label)) owned_idx[(*n_owned)++] = i;
    if (!*n_owned) return -1;
    const int want = g_n64mem[cell].load();
    for (int k = 0; k < *n_owned; k++)
        if (owned_idx[k] == want) return k;
    return 0;
}
// (the cell's value owned now and its icon and name; *gray: the other age's, not usable now. NULL nothing owned)
const char *n64_value(int cell, const char **icon, const char **label, int *gray) {
    if (cell < 0 || cell >= RADIAL_MENU_N64_CELLS) return nullptr;
    const bool child = radial_menu_child() != 0;
    int idx[2], n;
    int cur = n64_current(cell, child, idx, &n);
    *gray = 0;
    if (cur >= 0) {
        const char *v = variant(&(child ? kN64[cell].child : kN64[cell].adult)[idx[cur]], icon, label);
        if (cell != kN64Quest && !in_age(v)) *gray = 1;
        return v;
    }
    if (cell != kN64Quest) return nullptr;
    cur = n64_current(cell, !child, idx, &n);   // (the other age's quest item, gray)
    if (cur < 0) return nullptr;
    *gray = 1;
    return variant(&(child ? kN64[cell].adult : kN64[cell].child)[idx[cur]], icon, label);
}
}   // namespace

void radial_menu_dpad_set_swap(void) {
    if (!vk_xr_head_active() || !vk_xr_pad_buttons()) return;
    const int now = g_dpad_set.load() ^ 1;
    g_dpad_set.store(now);
    mkwvk::logf("radial: DPad%d", now + 1);
}

int radial_menu_n64_cell(int cell, RadialMenuSlot *out) {
    memset(out, 0, sizeof *out);
    out->mini_selected = -1, out->count = out->max = -1;
    for (int i = 0; i < 4; i++) out->mini_count[i] = out->mini_max[i] = -1;
    const char *icon, *label;
    int gray;
    const char *value = n64_value(cell, &icon, &label, &gray);
    if (!value) return 0;
    out->label = item_name_text(icon, label);
    {   // ((Triforce) the magic it costs after its name, as the N64's: "Din's Fire (MP4)"
        static const struct { const char *icon; int mp; } kMp[] = {{"Item_Arrow_Fire", 1}, {"Item_Arrow_Ice", 1}, {"Item_Arrow_Light", 2},
                                                                   {"Item_DinFire", 4},    {"Item_FaroreWind", 4}, {"Item_NayruLove", 8}};
        static char text[RADIAL_MENU_N64_CELLS][96];
        for (const auto &m : kMp)
            if (!strcmp(icon, m.icon)) snprintf(text[cell], sizeof text[cell], "%s (MP%d)", out->label, m.mp), out->label = text[cell];
    }
    const Item *it = item_of(value);
    if (!(it && it->own == OWN_ARROW)) out->count = count_of(value, &out->max);   // (the arrows' count is the bow's alone; a gray one's too)
    icon_file(&out->main, icon), icon_file(&out->now, icon);
    out->main.gray = out->now.gray = gray;
    int idx[2], n;   // (the other variant a swap goes to, small in the cell's corner)
    const bool child = radial_menu_child() != 0;
    const int cur = gray ? -1 : n64_current(cell, child, idx, &n);
    for (int k = 0; cur >= 0 && k < n && out->minis < 1; k++)
        if (k != cur && variant(&(child ? kN64[cell].child : kN64[cell].adult)[idx[k]], &icon, &label)) icon_file(&out->mini[out->minis++], icon);
    return 1;
}
int radial_menu_on_zr(const char *value) {
    uint32_t h = 0;
    return value && dbg_enum_get(radial_menu_child() ? "PlayerStatus.AssignableItem.Child" : "PlayerStatus.AssignableItem.Adult", &h) &&
           h == dbg_name_hash(value);
}
int radial_menu_n64_can_swap(int cell) {
    if (cell < 0 || cell >= RADIAL_MENU_N64_CELLS) return 0;
    int idx[2], n;
    return n64_current(cell, radial_menu_child() != 0, idx, &n) >= 0 && n >= 2;
}
static int n64_tap(int cell, int dir) {
    int idx[2], n;
    const int cur = n64_current(cell, radial_menu_child() != 0, idx, &n);
    if (cur < 0 || n < 2) return 0;
    const int next = (cur + (dir < 0 ? n - 1 : 1)) % n;
    g_n64mem[cell].store(idx[next]);
    return next > cur ? 1 : 2;
}
// (the cell's value usable now, NULL none)
static const char *n64_equip(int cell) {
    const char *icon, *label;
    int gray;
    const char *v = n64_value(cell, &icon, &label, &gray);
    return v && !gray ? v : nullptr;
}

// ---- ((Triforce) the N64 item menu's Equipment page: the swords, the shields, the tunics and the boots in rows of three, the
// one worn framed; the upgrades shown in a column beside them
namespace {
struct N64Gear {
    const char *alt[3], *label, *member;
    bool child, adult, always;   // (always: owned from the start, the Kokiri tunic and boots)
};
constexpr int kN64Agony = RADIAL_MENU_N64_GEAR, kN64GearAll = RADIAL_MENU_N64_GEAR + 1;   // (the Stone of Agony: Quest Status's, past the grid)
const N64Gear kN64Gear[kN64GearAll] = {
    {{"Weapon_Sword_Kokiri"}, "Kokiri Sword", "EquipWeapon", true, false, false},
    {{"Weapon_Sword_Master"}, "Master Sword", "EquipWeapon", false, true, false},
    {{"Weapon_Sword_Biggoron", "Weapon_Sword_Giant", "Weapon_Sword_BrokenGiant"}, "Biggoron's Sword", "EquipWeapon", false, true, false},
    {{"Weapon_Shield_Deku"}, "Deku Shield", "EquipShield", true, false, false},
    {{"Weapon_Shield_Hylian"}, "Hylian Shield", "EquipShield", true, true, false},
    {{"Weapon_Shield_Mirror"}, "Mirror Shield", "EquipShield", false, true, false},
    {{"Armor_Adult_Normal"}, "Kokiri Tunic", "EquipArmor", true, true, true},
    {{"Armor_Adult_Goron"}, "Goron Tunic", "EquipArmor", false, true, false},
    {{"Armor_Adult_Zora"}, "Zora Tunic", "EquipArmor", false, true, false},
    // ((Triforce) the Kokiri Boots: no icon of the game's (vk_menu.cpp n64_image draws the Hover Boots' top over the Iron Boots'
    // bottom); worn while neither other pair is, put on by taking the worn pair off
    {{"Armor_Kokiri_Boot_N64"}, "Kokiri Boots", "EquipBoot", true, true, true},
    {{"Armor_Adult_HeavyBoot"}, "Iron Boots", "EquipBoot", false, true, false},
    {{"Armor_Adult_HoverBoot"}, "Hover Boots", "EquipBoot", false, true, false},
    {{"Item_AgonyStone"}, "Stone of Agony", "IsActiveAgonyStone", true, true, false},   // (switched on and off: host/radial_menu_game.c agony_switch)
};
constexpr uint32_t kWornBoot = 0xa6719419u;   // (the boots' worn flag, host/radial_menu_game.c WORN_BOOT)
// (the Stone of Agony (the Echo Gem in some of the game's text) switched on: got (PlayerStatus.IsEquipAgonyStone, set when it
// is got) and on (PlayerStatus.IsActiveAgonyStone, what the game's own Equipment page switches), as the game reads it for Link
// (f_80a98d40: IsEquipAgonyStone, then IsActiveAgonyStone)
bool agony_on() {
    uint8_t got = 0, on = 0;
    const OotDataMem m = mem();
    const uint64_t g = oot_data_entry(&m, 0, 0x18, 0x58bda396u), a = oot_data_entry(&m, 0, 0x18, 0x71426924u);
    return g && a && oot_data_rd(&m, g + 0x16, &got, 1) && oot_data_rd(&m, a + 0x16, &on, 1) && (got & 1) && (on & 1);
}
bool boots_worn() {
    const OotDataMem m = mem();
    const uint64_t e = oot_data_entry(&m, 0, 0x18, kWornBoot);
    uint8_t b = 0;
    return e && oot_data_rd(&m, e + 0x16, &b, 1) && (b & 1);
}
// (the cell's gear owned, its icon; *wearable at Link's age; NULL none owned)
const char *n64_gear_owned(int cell, int *wearable) {
    const N64Gear &g = kN64Gear[cell];
    *wearable = radial_menu_child() ? g.child : g.adult;
    for (int i = 0; i < 3 && g.alt[i]; i++)
        if (g.always || flag((std::string("IsGet.") + g.alt[i]).c_str())) return g.alt[i];
    return nullptr;
}
bool n64_gear_worn(int cell);
bool n64_gear_worn(int cell) {
    const N64Gear &g = kN64Gear[cell];
    if (cell == kN64Agony) return agony_on();
    if (cell == 9) return !n64_gear_worn(10) && !n64_gear_worn(11);   // (the Kokiri Boots: neither other pair on)
    if (cell == 6 && radial_menu_child())
        return true;   // (the child's tunic, his alone)
    char key[48], now[64] = "";
    snprintf(key, sizeof key, "PlayerStatus.%s", g.member);
    const OotDataMem m = mem();
    if (!oot_data_text(&m, key, now)) return false;
    for (int i = 0; i < 3 && g.alt[i]; i++)
        if (!strcmp(now, g.alt[i])) return strcmp(g.member, "EquipBoot") || boots_worn();
    return false;
}
// (the upgrades' column: the bags and the strength each age's largest got; the other age's gray when this age has none yet)
const char *const kUpBullet[] = {"Item_BulletBag_Large", "Item_BulletBag_Medium", "Item_BulletBag_Small", nullptr};
const char *const kUpQuiver[] = {"Item_Quiver_Large", "Item_Quiver_Medium", "Item_Quiver_Small", nullptr};
const char *const kUpBomb[] = {"Item_BombBag_Large", "Item_BombBag_Medium", "Item_BombBag_Small", nullptr};
const char *const kUpChildStr[] = {"Armor_Child_Gauntlet_Goron", nullptr};
const char *const kUpAdultStr[] = {"Armor_Adult_Gauntlet_Gold", "Armor_Adult_Gauntlet_Silver", nullptr};
const char *const kUpScale[] = {"Item_Scale_Gold", "Item_Scale_Silver", nullptr};
const char *first_got(const char *const *list) {
    for (int i = 0; list[i]; i++)
        if (flag((std::string("IsGet.") + list[i]).c_str())) return list[i];
    return nullptr;
}
}   // namespace

int radial_menu_n64_gear(int cell, RadialMenuSlot *out, int *worn) {   // (cell 12: the Stone of Agony, Quest Status's)
    memset(out, 0, sizeof *out);
    out->mini_selected = -1, out->count = out->max = -1;
    *worn = 0;
    if (cell < 0 || cell >= kN64GearAll) return 0;
    int wearable;
    const char *name = n64_gear_owned(cell, &wearable);
    if (!name) return 0;
    out->label = item_name_text(name, kN64Gear[cell].label);
    icon_file(&out->main, name), icon_file(&out->now, name);
    out->main.gray = out->now.gray = !wearable;
    *worn = n64_gear_worn(cell);
    return 1;
}
static int n64_upgrade(int i, RadialMenuTex *out, const char **label) {
    memset(out, 0, sizeof *out);
    if (label) *label = nullptr;
    const bool child = radial_menu_child() != 0;
    const char *got = nullptr;
    int gray = 0;
    switch (i) {
    case 0:
        got = child ? first_got(kUpBullet) : first_got(kUpQuiver);
        if (!got && !child && (got = first_got(kUpBullet))) gray = 1;
        break;
    case 1: got = first_got(kUpBomb); break;
    case 2:
        got = child ? first_got(kUpChildStr) : first_got(kUpAdultStr);
        if (!got && !child && (got = first_got(kUpChildStr))) gray = 1;
        break;
    case 3: got = first_got(kUpScale); break;
    }
    if (!got) return 0;
    icon_file(out, got);
    out->gray = gray;
    static const char *const fallback[] = {"Bullet Bag", "Bomb Bag", "Strength", "Scale"};
    if (label) {   // (the bags with what they hold, as the N64's: "Biggest Quiver (Holds 50)")
        *label = item_name_text(got, i == 0 && !child && strstr(got, "Quiver") ? "Quiver" : fallback[i]);
        const int size = strstr(got, "_Large") ? 2 : strstr(got, "_Medium") ? 1 : 0;
        const int holds = i == 1 ? 20 + 10 * size : i == 0 ? 30 + 10 * size : 0;
        static char text[2][96];
        if (holds && i < 2) snprintf(text[i], sizeof text[i], "%s (Holds %d)", *label, holds), *label = text[i];
    }
    return 1;
}
int radial_menu_n64_upgrade(int i, RadialMenuTex *out) { return n64_upgrade(i, out, nullptr); }

// ((Triforce) Quest Status, laid out as the N64's (its page's places scaled to ours): kind 0 an item got (IsGet), 1 the Stone of
// Agony, 2 the Gold Skulltulas (their count, shown from one), 3 the heart pieces (always); tex: a texture of the game's Common UI
// archive in place of the item's icon (the file select's medallions and stones, the songbook's symbols)
namespace {
struct N64Quest {
    const char *name, *label, *tex;
    float x, y, w, h;
    int kind;
};
const N64Quest kN64QuestCells[RADIAL_MENU_N64_QUEST] = {
    {"Item_AgonyStone", "Stone of Agony", nullptr, 57, 83, 56, 56, 1},
    {"Item_Token_Gerudo", "Gerudo's Card", nullptr, 122, 83, 56, 56, 0},
    {"Item_Token_Gold", "Gold Skulltula Token", nullptr, 89, 150, 127, 52, 2},
    {"Obj_Heart_Piece", "Piece of Heart", "CollectHeartBase_00", 246, 109, 110, 100, 3},
    {"Item_Melody_ZeldaLullaby", "Zelda's Lullaby", "OcarinaMelodyIcon_00", 53, 230, 44, 52, 0},
    {"Item_Melody_EponaSong", "Epona's Song", "OcarinaMelodyIcon_01", 103, 230, 44, 52, 0},
    {"Item_Melody_SariaSong", "Saria's Song", "OcarinaMelodyIcon_02", 154, 230, 44, 52, 0},
    {"Item_Melody_SunSong", "Sun's Song", "OcarinaMelodyIcon_03", 204, 230, 44, 52, 0},
    {"Item_Melody_TimeSong", "Song of Time", "OcarinaMelodyIcon_04", 255, 230, 44, 52, 0},
    {"Item_Melody_StormSong", "Song of Storms", "OcarinaMelodyIcon_05", 305, 230, 44, 52, 0},
    {"Item_Melody_ForestMinuet", "Minuet of Forest", "OcarinaMelodyIcon_07", 53, 290, 44, 52, 0},
    {"Item_Melody_FireBolero", "Bolero of Fire", "OcarinaMelodyIcon_08", 103, 290, 44, 52, 0},
    {"Item_Melody_WaterSerenade", "Serenade of Water", "OcarinaMelodyIcon_09", 154, 290, 44, 52, 0},
    {"Item_Melody_SpiritRequiem", "Requiem of Spirit", "OcarinaMelodyIcon_10", 204, 290, 44, 52, 0},
    {"Item_Melody_ShadowNocturne", "Nocturne of Shadow", "OcarinaMelodyIcon_11", 255, 290, 44, 52, 0},
    {"Item_Melody_LightPrelude", "Prelude of Light", "OcarinaMelodyIcon_12", 305, 290, 44, 52, 0},
    {"Item_Medal_Light", "Light Medallion", "DataFileImportantIcon_03", 490, 84, 60, 60, 0},
    {"Item_Medal_Forest", "Forest Medallion", "DataFileImportantIcon_04", 568, 129, 60, 60, 0},
    {"Item_Medal_Fire", "Fire Medallion", "DataFileImportantIcon_05", 568, 219, 60, 60, 0},
    {"Item_Medal_Water", "Water Medallion", "DataFileImportantIcon_06", 490, 264, 60, 60, 0},
    {"Item_Medal_Spirit", "Spirit Medallion", "DataFileImportantIcon_07", 412, 219, 60, 60, 0},
    {"Item_Medal_Shadow", "Shadow Medallion", "DataFileImportantIcon_08", 412, 129, 60, 60, 0},
    {"Item_Stone_Forest", "Kokiri's Emerald", "DataFileImportantIcon_00", 428, 360, 56, 56, 0},
    {"Item_Stone_Fire", "Goron's Ruby", "DataFileImportantIcon_01", 490, 360, 56, 56, 0},
    {"Item_Stone_Water", "Zora's Sapphire", "DataFileImportantIcon_02", 552, 360, 56, 56, 0},
};
void common_tex(RadialMenuTex *out, const char *tex) {
    snprintf(out->file, sizeof out->file, "UI/Layout2Archive/Common.Product.100.Nin_Ounce_NVN2.bntx.zs");
    snprintf(out->tex, sizeof out->tex, "%s", tex);
    out->gray = 0;
}
}   // namespace
int radial_menu_n64_quest(int i, RadialMenuSlot *out, float rect[4], int *on) {
    memset(out, 0, sizeof *out);
    out->mini_selected = -1, out->count = out->max = -1;
    *on = 0;
    if (i < 0 || i >= RADIAL_MENU_N64_QUEST) return 0;
    const N64Quest &q = kN64QuestCells[i];
    rect[0] = q.x, rect[1] = q.y, rect[2] = q.w, rect[3] = q.h;
    char key[96];
    if (q.kind == 0 || q.kind == 1) {
        snprintf(key, sizeof key, "IsGet.%s", q.name);
        if (!flag(key)) return 0;
        if (q.kind == 1) *on = agony_on();
    } else if (q.kind == 2) {
        int32_t n = 0;
        snprintf(key, sizeof key, "PouchData.%s.StockNum", q.name);
        if (!dbg_int_get(key, &n) || n <= 0) return 0;
        out->count = n, out->max = 100;
    } else {   // (the heart pieces toward the next container: the lit heart, cut to that many quarters on the page)
        int32_t n = 0;
        snprintf(key, sizeof key, "PouchData.%s.StockNum", q.name);
        out->count = dbg_int_get(key, &n) ? n % 4 : 0;
    }
    if (q.tex && q.kind != 3) common_tex(&out->main, q.tex);
    else if (q.kind == 3) common_tex(&out->main, "CollectHeartBase_00");
    else icon_file(&out->main, q.name);
    out->now = out->main;
    out->label = item_name_text(q.name, q.label);
    return 1;
}
// ((Triforce) a song's or medallion's place not got yet: its symbol, for the page's silhouette (the medallions gray)
int radial_menu_n64_quest_ghost(int i, RadialMenuTex *out) {
    memset(out, 0, sizeof *out);
    if (i < 4 || i > 21) return 0;
    common_tex(out, kN64QuestCells[i].tex);
    out->gray = i >= 16;
    return 1;
}
// ((Triforce) the Map page's field (vk_menu.cpp draw_n64_map): the stick's pushes in it (its way + 1), the way it came in from a
// tab (1 the left, 2 the right), and its leaving to a tab, the renderer's (1 the left, 2 the right)
std::atomic<int> g_map_move{0}, g_map_enter{0}, g_map_exit{0};
int radial_menu_n64_map_move_take(void) { return g_map_move.exchange(0, std::memory_order_relaxed); }
int radial_menu_n64_map_enter_take(void) { return g_map_enter.exchange(0, std::memory_order_relaxed); }
void radial_menu_n64_map_exit(int side) { g_map_exit.store(side, std::memory_order_relaxed); }
void radial_menu_n64_staff(RadialMenuTex *out) { common_tex(out, "OcarinaGlowScore_00"); }
const char *radial_menu_n64_upgrade_label(int i) {
    RadialMenuTex t;
    const char *label;
    return n64_upgrade(i, &t, &label) ? label : nullptr;
}
// (the gear cell's value to put on: the gear (boots worn: taken off; the Stone of Agony: switched on or off); NULL none)
static const char *n64_gear_equip(int cell) {
    if (cell < 0 || cell >= kN64GearAll) return nullptr;
    int wearable;
    const char *name = n64_gear_owned(cell, &wearable);
    if (!name || !wearable) return nullptr;
    if (cell == 9) {   // ((Triforce) the Kokiri Boots: the pair worn taken off; none worn, nothing
        for (int b = 10; b <= 11; b++)
            if (n64_gear_worn(b)) return n64_gear_owned(b, &wearable);
        return nullptr;
    }
    if (cell == 6 && radial_menu_child()) return nullptr;   // (the child's tunic: nothing to change)
    return name;   // (boots worn: taken off, as the game's page does)
}

// ---- the radial menus' state: the gamepad's (radial_menu_pad, the game's pad thread) and another input's (radial_menu_external)

namespace {
uint64_t radial_now_ns() {
    return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
struct Menus {
    std::mutex mu;
    RadialMenuCtl pad;
    int ext_open = 0, ext_slot = -1;
    uint64_t ext_at = 0;   // (when the other input last said: one gone quiet a quarter second is taken as closed)
    int used_kind = 0, used_slot = -1;
    bool allowed = false;
    uint64_t closed_at = 0;
    uint64_t dpad_was = 0;   // (the D-pad held at the last read while a radial menu was open)
    bool zl_was = false, zr_was = false;
    // ((Triforce) the N64 item menu: open, its cursor's cell (kept between opens), the stick's direction held and its next repeat
    int n64_open = 0, n64_cell = 0, n64_dir = -1, n64_flick = -1, radial_flick = -1, n64_page = 0, n64_gcell = 0;   // (page 1 the Equipment's, its cursor n64_gcell)
    bool n64_a_was = false, n64_b_was = false, n64_l_was = false, n64_r_was = false, n64_st_was = false;   // (each at the last read)
    uint64_t n64_eat = 0;      // (the buttons that shut it, kept from the game until let go)
    int n64_by = 0;            // (the shoulder it was opened with, 1 L, 2 R: held for the game while it is open, its bar paused)
    uint64_t n64_pending = 0;  // (a shoulder's tap, until the game's bar opens for it)
    uint64_t n64_next = 0;
    uint64_t n64_turned_at = 0;   // ((Triforce) the last turn of the box: no other till its turning (0.35 s, vk_menu.cpp draw_n64_box) is done
    bool n64_shut_wait = false;   // ((Triforce) shut over the pause menu: not again until the pause menu has gone
    uint64_t n64_tap_next = 0;    // (the next L or R tap that turns the game's page to ours)
    int n64_tab[2] = {-1, -1};    // (Quest Status's and the Map's cursors: -1 the left tab, -2 the right)
    bool n64_back = false;        // ((Triforce) flipped to the game's System page by B: kept while its Options screen is over the pause menu
    int64_t n64_back_start = 0;   // (Start's press it was flipped under: a new one opens the front again)
    bool n64_leaving = false;     // (shut, still drawn: its fade out once play is back (radial_menu_n64_leaving)
    int64_t n64_leave_at = 0;
    uint64_t n64_open_at = 0;     // ((Triforce) its open: A, B and Start not taken till its fade in is done
    bool n64_st_block = false;    // ((Triforce) a Start while it shuts: kept from the game till let go, not a new open
    uint64_t n64_start_at = 0;    // ((Triforce) the Start in play that opens it, till the game's pause menu comes (1 s at most)
};
Menus &menus() {
    static Menus w;
    return w;
}
// the game's pad: L 6, R 7 (kept the game's while a radial menu is open: its sequence's item bar stays open, paused)
constexpr int kL = 6, kR = 7, kZL = 8, kZR = 9, kPlus = 10;
std::atomic<int> g_n64_pause{0};   // ((Triforce) the N64 menu open over the game's pause menu
std::atomic<int> g_n64_closing{0};   // (shut over it, the pause menu not gone yet)
std::atomic<int64_t> g_n64_closed_ns{0};   // (when that pause menu went: the backdrop held 0.1 s more, its last frames)
std::atomic<int> g_menu_page{-1};   // (the game's pause menu's page: radial_menu_menu_page)
std::atomic<int64_t> g_start_ns{0};   // (radial_menu_start_ns)
std::atomic<int> g_menu_system{0};   // ((Triforce) the game's pause menu on its System page
std::atomic<int64_t> g_n64_back_ns{0};   // (radial_menu_n64_back_ns)
std::atomic<int> g_n64_left_back{0};   // (shut while flipped to its back: the back not drawn again as it leaves)
std::atomic<int64_t> g_n64_sys_ns{0};    // (the game's System page reached after B's flip began: radial_menu_n64_sys_ns)
std::atomic<int64_t> g_n64_fade_out_ns{0};   // ((Triforce) shut and play back: the menu and its backdrop fading out (radial_menu_n64_fade_out_ns)
constexpr int64_t kN64FlipNs = RADIAL_MENU_N64_FLIP_MS * 1000000LL;
constexpr int64_t kN64SettleNs = RADIAL_MENU_N64_SETTLE_MS * 1000000LL;   // (System reached: its tabs' scroll let end first)
constexpr int64_t kN64FadeNs = RADIAL_MENU_N64_FADE_MS * 1000000LL;
static int64_t steady_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// the last put's flight to its direction (radial_menu_dpad_fly): from the item radial menu's slot, or from a point of the
// pause menu's layout
struct Fly {
    int dir = -1, radial_kind = 0, radial_slot = -1;
    bool from_layout = false;
    float x = 0, y = 0;
    uint64_t at = 0;
};
std::mutex g_fly_mu;
Fly g_fly;
std::atomic<int> g_put_sound{0};   // (a put not sounded yet, 1, or a refused one, 2: radial_menu_take_put_sound)
std::atomic<int> g_nav_sound{0};   // (a slot picked, 3, or its variants stepped, 4)
constexpr uint64_t kFlyNs = 350000000ull;
// (a refused put's shake of its radial menu slot, as the pause menu shakes an item it cannot equip)
std::atomic<int> g_shake_kind{0}, g_shake_slot{-1};
std::atomic<uint64_t> g_shake_at{0};
constexpr uint64_t kShakeNs = 300000000ull;
std::atomic<int> g_swap_kind{0}, g_swap_slot{-1}, g_swap_cw{0};
std::atomic<uint64_t> g_swap_at{0};
constexpr uint64_t kSwapNs = 260000000ull;
void put_refused(int radial_kind, int radial_slot) {
    g_put_sound.store(2, std::memory_order_release);
    if (radial_kind && radial_slot >= 0)
        g_shake_slot.store(radial_slot), g_shake_kind.store(radial_kind), g_shake_at.store(radial_now_ns());
}
void fly_start(int dir, int radial_kind, int radial_slot, bool from_layout, float x, float y) {
    g_put_sound.store(1, std::memory_order_release);
    std::lock_guard<std::mutex> lk(g_fly_mu);
    g_fly.dir = dir, g_fly.radial_kind = radial_kind, g_fly.radial_slot = radial_slot, g_fly.from_layout = from_layout;
    g_fly.x = x, g_fly.y = y;
    g_fly.at = radial_now_ns();
}
}   // namespace

void radial_menu_swapped(int kind, int slot, int cw) {
    g_swap_cw.store(cw), g_swap_slot.store(slot), g_swap_kind.store(kind), g_swap_at.store(radial_now_ns());
}
int radial_menu_swap_anim(int kind, int slot, float *t, uint64_t *id, int *cw) {
    if (g_swap_kind.load() != kind || g_swap_slot.load() != slot) return 0;
    const uint64_t at = g_swap_at.load(), now = radial_now_ns();
    if (!at || now - at >= kSwapNs) return 0;
    *t = (float)(now - at) / (float)kSwapNs, *id = at, *cw = g_swap_cw.load();
    return 1;
}
int radial_menu_take_put_sound(void) {
    const int put = g_put_sound.exchange(0, std::memory_order_acq_rel);
    return put ? put : g_nav_sound.exchange(0, std::memory_order_acq_rel);
}
void radial_menu_nav_sound(int sound) { g_nav_sound.store(sound, std::memory_order_release); }

int radial_menu_shake(int kind, int slot, float *t) {
    if (g_shake_kind.load() != kind || g_shake_slot.load() != slot) return 0;
    const uint64_t at = g_shake_at.load(), now = radial_now_ns();
    if (!at || now - at >= kShakeNs) return 0;
    *t = (float)(now - at) / (float)kShakeNs;
    return 1;
}

int radial_menu_dpad_fly(int *dir, int *radial_kind, int *radial_slot, int *from_layout, float *x, float *y, float *t) {
    std::lock_guard<std::mutex> lk(g_fly_mu);
    const uint64_t now = radial_now_ns();
    if (g_fly.dir < 0 || now - g_fly.at >= kFlyNs) return 0;
    *dir = g_fly.dir, *radial_kind = g_fly.radial_kind, *radial_slot = g_fly.radial_slot, *from_layout = g_fly.from_layout;
    *x = g_fly.x, *y = g_fly.y;
    *t = (float)(now - g_fly.at) / (float)kFlyNs;
    return 1;
}

static std::atomic<int> g_hands{0};
int radial_menu_hands(void) { return g_hands.load(std::memory_order_relaxed); }
static bool in_play();
int radial_menu_pad(uint64_t *buttons, int32_t left[2], int32_t right[2], int want) {
    g_hands.store((want & RADIAL_MENU_HANDS) != 0, std::memory_order_relaxed);
    const bool pause = want & RADIAL_MENU_PAUSE;
    want &= ~(RADIAL_MENU_HANDS | RADIAL_MENU_PAUSE);
    Menus &w = menus();
    const uint64_t now = radial_now_ns();
    std::lock_guard<std::mutex> lk(w.mu);
    w.allowed = want != 0;
    const int overlay = menu_item_overlay();
    const bool n64_on = menu_n64_menu();   // ((Triforce) Menu 1998: the N64 menu on Start, the row's on L and R beside it
    if ((w.ext_open && now - w.ext_at < 250000000ull) || (overlay != 1 && !n64_on)) {   // (another input's radial menu open, or the row neither: the gamepad's stays shut)
        if (w.pad.open || w.n64_open) w.closed_at = now;
        w.pad.reset(), w.n64_open = 0, w.n64_leaving = false;
        g_n64_fade_out_ns.store(0), g_n64_closing.store(0), g_n64_left_back.store(0);
        return 0;
    }
    if (n64_on) {   // ((Triforce) the N64 item menu: open over the game's pause menu (Start), shut with it (B or Start: the
                          // game's pause menu closed by a Start of ours); L and R step a cell's variants, back and on; the stick moves
                          // the cursor a cell, again after 0.35 s held, then every 0.12 s; A uses the cell and shuts both (an empty or
                          // gray one: nothing); ZL goes to the Equipment page, ZR back, the game's page turned to match (its L and R)
                          // so it draws what the page takes from it; a D-pad press puts its item on that direction. The game has no
                          // other input meanwhile
        const bool a = *buttons & 1, b = *buttons >> 1 & 1, l = *buttons >> kL & 1, r = *buttons >> kR & 1, st = *buttons >> kPlus & 1;
        const bool a_press = a && !w.n64_a_was, b_press = b && !w.n64_b_was, l_press = l && !w.n64_l_was, r_press = r && !w.n64_r_was;
        const bool st_press = st && !w.n64_st_was;
        w.n64_a_was = a, w.n64_b_was = b, w.n64_l_was = l, w.n64_r_was = r, w.n64_st_was = st;
        // ((Triforce) Start pressed while it shuts (the game's pause menu going, or its fade out): no new open till it is gone;
        // or again while it opens, before the game's pause menu has come: not a shut of it
        const bool opening = !pause && w.n64_start_at && now - w.n64_start_at < 1000000000ull;
        const bool shutting = (pause && w.n64_shut_wait) || (!pause && w.n64_leaving) || opening;
        if (st_press && shutting) w.n64_st_block = true;
        if (!st) w.n64_st_block = false;
        if (w.n64_st_block) *buttons &= ~(1ull << kPlus);
        if (st_press && !w.n64_open && !w.n64_st_block && in_play())   // (not on the title or its menus: no save's play behind them to hold)
            w.n64_start_at = now, g_start_ns.store(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
        if (!pause) {
            if (w.n64_open) w.closed_at = now;
            w.n64_open = 0, w.n64_shut_wait = false;   // (n64_back kept: the Options screen over the pause menu, chosen on its back)
            if (w.n64_leaving) {   // (play back, or 3 s on without it: the fade out; then gone)
                const int64_t t = steady_ns(), out = g_n64_fade_out_ns.load();
                if (!out && (in_play() || t - w.n64_leave_at > 3000000000LL)) g_n64_fade_out_ns.store(t);
                else if (out && t - out >= kN64FadeNs) w.n64_leaving = false, g_n64_fade_out_ns.store(0), g_n64_closing.store(0), g_n64_left_back.store(0);
            } else {
                g_n64_fade_out_ns.store(0);
                if (g_n64_closing.exchange(0))
                    g_n64_closed_ns.store(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
            }
            g_n64_pause.store(0);
            goto radial;   // (in play: L and R the Item menu overlay row's)
        }
        w.pad.reset();   // (a radial menu open as the pause menu came: shut)
        const auto shut = [&](bool sound = true) {   // (the game's pause menu closed with it: its Start, this read alone)
            w.n64_open = 0, w.closed_at = now, w.n64_shut_wait = true;
            g_n64_left_back.store(w.n64_back);
            w.n64_back = false, g_n64_back_ns.store(0), g_n64_fade_out_ns.store(0);
            w.n64_leaving = true, w.n64_leave_at = steady_ns();
            g_n64_pause.store(0), g_n64_closing.store(1);
            if (sound) radial_menu_nav_sound(8);
            *buttons = 1ull << kPlus;
            left[0] = left[1] = right[0] = right[1] = 0;
        };
        if (!w.n64_open) {
            w.dpad_was = 0, w.n64_flick = -1;
            if (w.n64_shut_wait) return 0;
            w.n64_open = 1, w.n64_dir = -1, w.n64_tap_next = now + 150000000ull, w.n64_open_at = now, w.n64_start_at = 0;
            w.n64_leaving = false, g_n64_fade_out_ns.store(0), g_n64_closing.store(0), g_n64_left_back.store(0);
            g_n64_pause.store(1);
            if (w.n64_back && g_start_ns.load() == w.n64_back_start) {   // (back from the Options: on the back still, unflipped)
                *buttons = 0;
                left[0] = left[1] = right[0] = right[1] = 0;
                return 1;
            }
            w.n64_back = false, g_n64_back_ns.store(0);
            radial_menu_nav_sound(7);
            *buttons = 0;
            left[0] = left[1] = right[0] = right[1] = 0;
            return 1;
        }
        if (now - w.n64_open_at < (uint64_t)kN64FadeNs && (a_press || b_press || st_press)) {   // ((Triforce) still opening: not shut or flipped
            *buttons = 0;
            left[0] = left[1] = right[0] = right[1] = 0;
            return 1;
        }
        if (b_press && !w.n64_back) {   // ((Triforce) B: the box flips over to its back, the game's System page (Save, Load, the Options...)
            w.n64_back = true, w.n64_back_start = g_start_ns.load(), w.n64_tap_next = now;
            g_n64_sys_ns.store(0), g_n64_back_ns.store(steady_ns());
            radial_menu_nav_sound(6);
            *buttons = 0;
            left[0] = left[1] = right[0] = right[1] = 0;
            return 1;
        }
        if (b_press || st_press) {   // (the game's pause shut now; the pages fade and slide away once play is back)
            shut();
            return 0;
        }
        if (w.n64_back) {   // (the game's page stepped on to System; there, flipped, the game's own input but B, Start and the shoulders)
            const bool sys = g_menu_system.load() != 0;
            const int raw = g_menu_page.load();
            uint64_t tap = 0;
            if (!sys && raw > 0 && now >= w.n64_tap_next) tap = 1ull << kR, w.n64_tap_next = now + 200000000ull;
            if (sys && !g_n64_sys_ns.load()) g_n64_sys_ns.store(steady_ns());
            const int64_t turned = std::max(g_n64_back_ns.load() + kN64FlipNs / 2, g_n64_sys_ns.load() + kN64SettleNs);
            if (!sys || steady_ns() - turned < kN64FlipNs / 2) {
                *buttons = tap;
                left[0] = left[1] = right[0] = right[1] = 0;
                return 1;
            }
            *buttons &= ~(1ull << 1 | 1ull << kL | 1ull << kR | 1ull << kZL | 1ull << kZR | 1ull << kPlus);
            return 1;
        }
        // (the pages about the box, as the N64's: Select Item 0, Equipment 1 on its left, Quest Status 2, the Map 3, and round; ZL
        // turns to the page on the left, ZR to the right. A page's cursor: its cell (Select Item's six by four, Equipment's three
        // by four; Quest Status and the Map none yet), or -1 its left tab (ZL), -2 its right (ZR). A cell's value
        // (radial_menu_equip) and what is used: the item cell, 100 + the gear cell)
        const int page = w.n64_page;
        const bool gear = page == 1, cells = page <= 1, quest = page == 2;
        const auto cur_of = [&](int p) -> int & { return p == 0 ? w.n64_cell : p == 1 ? w.n64_gcell : w.n64_tab[p - 2]; };
        int &cur = cur_of(page);
        const int cols = gear ? RADIAL_MENU_N64_GEAR_COLS : RADIAL_MENU_N64_COLS, rows = RADIAL_MENU_N64_ROWS;
        const auto value_of = [&](int cell) {
            if (quest) return cell == 0 ? n64_gear_equip(kN64Agony) : nullptr;   // (Quest Status: its Stone of Agony, switched)
            return cell < 0 || !cells ? nullptr : gear ? n64_gear_equip(cell) : n64_equip(cell);
        };
        const int used_slot = quest ? 100 + kN64Agony : gear ? 100 + cur : cur;
        // (the page turned, onto the tab of the new page's edge it came in by; the sound of the way it turned)
        const auto turn = [&](bool to_left) {
            if (w.n64_turned_at && now - w.n64_turned_at < 380000000ull) return;   // (still turning: the press dropped)
            w.n64_turned_at = now;
            w.n64_page = to_left ? (page + 1) % 4 : (page + 3) % 4;
            cur_of(w.n64_page) = to_left ? -2 : -1;
            radial_menu_nav_sound(to_left ? 5 : 6);
        };
        if (a_press && value_of(cur) && (gear || quest)) {   // (A on the Equipment page: the gear put on, the menu kept open)
            w.used_kind = RADIAL_MENU_N64, w.used_slot = used_slot;
            g_put_sound.store(1, std::memory_order_release);   // (the equip sound, as a put on the D-pad)
            *buttons &= ~1ull;
        } else if (a_press && value_of(cur)) {   // (A: the cell used: an item put on ZR, an ocarina, a mask, the Lens of Truth or
                                                 // boots used; the menu shut)
            w.used_kind = RADIAL_MENU_N64, w.used_slot = used_slot;
            shut();
            return 0;
        }
        // (the left stick moves the cursor; with the R Stick Mode's C buttons a flick of the right puts the item on C-left, C-right
        // or C-down)
        const bool cmode = menu_rstick_c() != 0;
        const float lx = left[0] / 32767.0f, ly = left[1] / 32767.0f, rx = right[0] / 32767.0f, ry = right[1] / 32767.0f;
        const int puttable = gear ? 20 : RADIAL_MENU_N64_CELLS;   // ((Triforce) the Equipment page's upgrades (20 on) go nowhere; every item cell does
        if (cmode && cur >= 0 && cur < puttable && cells) {
            const int flick = rx < -0.6f ? 4 : rx > 0.6f ? 5 : ry < -0.6f ? 6 : rx * rx + ry * ry < 0.16f ? -1 : w.n64_flick;
            if (flick >= 4 && flick != w.n64_flick) {
                const char *value = value_of(cur);
                if (!key_of(value)) put_refused(RADIAL_MENU_N64, used_slot);
                else if (dpad_put(flick, key_of(value))) fly_start(flick, RADIAL_MENU_N64, used_slot, false, 0, 0);
            }
            w.n64_flick = flick;
        }
        const float sx = lx, sy = ly;   // (the left stick alone moves the cursor, whatever the right stick is)
        int dir = -1;   // (0 up, 1 right, 2 down, 3 left: the stronger axis past half)
        if (sx * sx + sy * sy > 0.25f) dir = std::fabs(sx) > std::fabs(sy) ? (sx > 0 ? 1 : 3) : (sy > 0 ? 0 : 2);
        // ((Triforce) as the N64's: on a tab, any push toward the field goes into it (from the left tab its first filled cell from
        // the left, from the right tab from the right; a page with no cells: its other tab) and away turns the page
        if (cur < 0 && sx * sx + sy * sy > 0.25f && std::fabs(sx) > 0.35f) dir = sx > 0 ? 1 : 3;
        bool turned = false;
        if (page == 3 && cur >= 0)   // ((Triforce) the Map's field left past its edge: that side's tab
            if (const int side = g_map_exit.exchange(0, std::memory_order_relaxed)) cur = side == 1 ? -1 : -2;
        if (dir < 0) w.n64_dir = -1;
        else if (dir != w.n64_dir || now >= w.n64_next) {
            w.n64_next = now + (dir != w.n64_dir ? 350000000ull : 120000000ull), w.n64_dir = dir;
            const auto filled = [&](int cell) {   // (a cell with something owned in it)
                if (gear) {
                    int wearable;
                    return n64_gear_owned(cell, &wearable) != nullptr;
                }
                const char *icon, *label;
                int gray;
                return n64_value(cell, &icon, &label, &gray) != nullptr;
            };
            // ((Triforce) the Equipment page's upgrades, the column left of its gear: 20 + their row, the cursor's as a cell's)
            RadialMenuTex up_tex;
            const auto up_shown = [&](int row) { return gear && row >= 0 && row < 4 && radial_menu_n64_upgrade(row, &up_tex); };
            const auto up_near = [&](int row) {   // (the shown upgrade nearest row, -1 none)
                for (int dr = 0; dr < 4; dr++) {
                    if (up_shown(row - dr)) return 20 + row - dr;
                    if (up_shown(row + dr)) return 20 + row + dr;
                }
                return -1;
            };
            if (page == 3) {   // ((Triforce) the Map: from a tab into its field (the renderer moves in it, and out to a tab past its edge)
                if (cur >= 0) g_map_move.store(dir + 1, std::memory_order_relaxed), radial_menu_nav_sound(3);
                else if ((cur == -1 && dir == 1) || (cur == -2 && dir == 3))
                    g_map_enter.store(cur == -1 ? 1 : 2, std::memory_order_relaxed), g_map_exit.store(0, std::memory_order_relaxed), cur = 0,
                    radial_menu_nav_sound(3);
                else if (dir == 1 || dir == 3) turn(dir == 3), turned = true, w.n64_next = now + 350000000ull;
            } else if (gear && cur >= 20) {   // (on an upgrade: up and down its column, right into the gear's row, left its tab)
                const int row = cur - 20;
                if (dir == 0 || dir == 2) {
                    for (int r = row + (dir == 2 ? 1 : -1); r >= 0 && r < 4; r += dir == 2 ? 1 : -1)
                        if (up_shown(r)) {
                            cur = 20 + r, radial_menu_nav_sound(3);
                            break;
                        }
                } else if (dir == 3) cur = -1, radial_menu_nav_sound(3);
                else {
                    int found = -1;
                    for (int k = 0; k < cols && found < 0; k++)
                        if (filled(row * cols + k)) found = row * cols + k;
                    for (int r = 0; r < rows && found < 0; r++)
                        for (int k = 0; k < cols && found < 0; k++)
                            if (filled(r * cols + k)) found = r * cols + k;
                    if (found >= 0) cur = found, radial_menu_nav_sound(3);
                }
            } else if (gear && cur >= 0 && dir == 3 && cur % cols == 0 && up_near(cur / cols) >= 0) {   // (left of the gear's first column)
                cur = up_near(cur / cols), radial_menu_nav_sound(3);
            } else if (gear && cur == -1 && dir == 1 && up_near(0) >= 0) {   // (from the left tab: the upgrades first)
                cur = up_near(0), radial_menu_nav_sound(3);
            } else if (quest && !(cur == -1 && dir == 3) && !(cur == -2 && dir == 1)) {
                // ((Triforce) Quest Status: the nearest shown cell the stick's way, a step aside costing twice one ahead; its tabs at
                // the page's edges, its other tab when none)
                const auto at = [&](int c, float *x, float *y) {
                    if (c < 0) return *x = c == -1 ? 0.0f : 660.0f, *y = 210.0f, true;
                    RadialMenuSlot q;
                    float r[4];
                    int on;
                    if (!radial_menu_n64_quest(c, &q, r, &on)) return false;
                    return *x = r[0], *y = r[1], true;
                };
                float px = 0, py = 0, wx, wy;
                at(cur, &px, &py);
                // (down from the Spirit or Fire Medallion: the Water Medallion, not the stones below it)
                if (dir == 2 && (cur == 18 || cur == 20) && at(19, &wx, &wy)) cur = 19, radial_menu_nav_sound(3);
                else {
                const float dx = dir == 1 ? 1.0f : dir == 3 ? -1.0f : 0.0f, dy = dir == 2 ? 1.0f : dir == 0 ? -1.0f : 0.0f;
                int best = 0;
                float cost = 1e9f;
                for (int c = -2; c < RADIAL_MENU_N64_QUEST; c++) {
                    float x, y;
                    if (c == cur || !at(c, &x, &y)) continue;
                    const float ahead = (x - px) * dx + (y - py) * dy, aside = std::fabs((x - px) * dy - (y - py) * dx);
                    if (ahead <= 1.0f) continue;
                    if (ahead + 2 * aside < cost) cost = ahead + 2 * aside, best = c;
                }
                if (cost < 1e9f) cur = best, radial_menu_nav_sound(3);
                }
            } else if (cur < 0 && ((cur == -1 && dir == 1) || (cur == -2 && dir == 3))) {
                const bool from_left = cur == -1;
                if (!cells) cur = from_left ? -2 : -1, radial_menu_nav_sound(3);
                for (int r = 0; cells && r < rows && cur < 0; r++)
                    for (int k = 0; k < cols && cur < 0; k++) {
                        const int cell = r * cols + (from_left ? k : cols - 1 - k);
                        if (filled(cell)) cur = cell, radial_menu_nav_sound(3);
                    }
                if (cells && cur < 0) cur = from_left ? -2 : -1, radial_menu_nav_sound(3);   // (none filled: its other tab, as a page with no cells)
            } else if (cur < 0 && (dir == 1 || dir == 3)) {
                // (the push still held is not a new one on the new page: it waits as a held one does)
                turn(dir == 3), turned = true;
                w.n64_next = now + 350000000ull;
            } else if (cur >= 0 && !quest) {
                // (the next filled cell, empty ones passed over: left and right along the row, then the rows below, then the
                // rows above, each from the column next over that way; up and down along the column, then once the column
                // next over (up: to the left, down: to the right). None: left or right, the tab that way)
                const int col = cur % cols, row = cur / cols;
                int found = -1;
                if (dir == 1 || dir == 3) {
                    const int st = dir == 1 ? 1 : -1;
                    const auto scan_row = [&](int r) {
                        for (int c = col + st; found < 0 && c >= 0 && c < cols; c += st)
                            if (filled(r * cols + c)) found = r * cols + c;
                    };
                    scan_row(row);
                    for (int r = row + 1; found < 0 && r < rows; r++) scan_row(r);
                    for (int r = row - 1; found < 0 && r >= 0; r--) scan_row(r);
                } else {
                    const int st = dir == 2 ? 1 : -1;
                    const auto scan_col = [&](int c) {
                        for (int r = row + st; found < 0 && c >= 0 && c < cols && r >= 0 && r < rows; r += st)
                            if (filled(r * cols + c)) found = r * cols + c;
                    };
                    scan_col(col);
                    if (found < 0) scan_col(dir == 0 ? col - 1 : col + 1);
                }
                if (found >= 0) cur = found, radial_menu_nav_sound(3);
                else if (dir == 3) cur = -1, radial_menu_nav_sound(3);
                else if (dir == 1) cur = -2, radial_menu_nav_sound(3);
            }
        }
        if (!turned && page == 0 && cur >= 0 && (l_press || r_press))   // (L and R: the items' cell's variants stepped back and on, turned as the radial menu's)
            if (const int st = n64_tap(cur, r_press ? 1 : -1)) radial_menu_nav_sound(4), radial_menu_swapped(RADIAL_MENU_N64, cur, st == 1);
        // ((Triforce) ZL turns the box to the page on the left, ZR to the right: the game's tab sounds)
        const bool zl = *buttons >> kZL & 1, zr = *buttons >> kZR & 1;
        if (!turned && zl && !w.zl_was) turn(true), turned = true, w.n64_dir = -1;
        else if (!turned && zr && !w.zr_was) turn(false), turned = true, w.n64_dir = -1;
        w.zl_was = zl, w.zr_was = zr;
        const uint64_t dpad = *buttons & (0xfull << 12), pressed = dpad & ~w.dpad_was;
        w.dpad_was = dpad;
        for (int d = 0; d < 4 && !turned && cur >= 0 && cur < puttable && cells; d++) {
            if (!(pressed >> kDpadBit[d] & 1)) continue;
            const char *value = value_of(cur);
            if (!key_of(value)) put_refused(RADIAL_MENU_N64, used_slot);
            else if (dpad_put(d, key_of(value))) fly_start(d, RADIAL_MENU_N64, used_slot, false, 0, 0);
        }
        // (the game's page kept on Equipment, a tap of its L or R at a time (Collection 0, Equipment 1, Items 2 from the left):
        // its figure drawn for ours whichever page is in front)
        uint64_t tap = 0;
        {
            const bool sys = g_menu_system.load() != 0;   // ((Triforce) left on System (B's flip, an earlier pause): its L taps back
            const int raw = g_menu_page.load(), at = sys ? 3 : raw == 3 ? 0 : raw;
            if ((raw > 0 || sys) && at != 1 && now >= w.n64_tap_next) tap = 1ull << (at > 1 ? kL : kR), w.n64_tap_next = now + 200000000ull;
        }
        *buttons = tap;
        left[0] = left[1] = right[0] = right[1] = 0;
        return 1;
    }
radial:
    if (overlay != 1) return 0;
    w.n64_open = 0, w.n64_pending = 0;
    const int held = want == RADIAL_MENU_GEAR ? 1 : want == RADIAL_MENU_ITEMS ? 2 : 0;
    // (the left stick picks for both, as the N64 item menu's cursor: the right stick stays free for the R Stick Mode's C buttons,
    // whose flick puts what it points at on C-left, C-right or C-down, below)
    const float lx = left[0] / 32767.0f, ly = left[1] / 32767.0f, sticks[2][2] = {{lx, ly}, {lx, ly}};
    // (ZR steps the picked slot's variants on, ZL back)
    const bool zl = *buttons >> kZL & 1, zr = *buttons >> kZR & 1;
    const int swap = !w.pad.open ? 0 : zr && !w.zr_was ? 1 : zl && !w.zl_was ? -1 : 0;
    w.zl_was = zl, w.zr_was = zr;
    const RadialMenuCtl::Out o = w.pad.step(held, w.allowed, sticks, now, swap);
    if (o.closed) w.closed_at = now;
    if (o.used_kind) w.used_kind = o.used_kind, w.used_slot = o.used_slot;
    if (!w.pad.open) {
        w.dpad_was = 0;
        return 0;
    }
    if (menu_rstick_c()) {   // (the C buttons: a flick of the right stick puts the item the left points at on C-left, C-right or C-down)
        const float rx = right[0] / 32767.0f, ry = right[1] / 32767.0f;
        const int flick = rx < -0.6f ? 4 : rx > 0.6f ? 5 : ry < -0.6f ? 6 : rx * rx + ry * ry < 0.16f ? -1 : w.radial_flick;
        const int open = w.pad.open, slot = w.pad.slot;
        if (flick >= 4 && flick != w.radial_flick && slot >= 0) {
            const char *member, *value = nullptr;
            if (radial_menu_usable(open, slot))
                value = open == RADIAL_MENU_GEAR ? radial_menu_gear_equip(slot, &member) : radial_menu_equip(slot);
            if (!key_of(value)) put_refused(open, slot);
            else if (dpad_put(flick, key_of(value))) fly_start(flick, open, slot, false, 0, 0);
        }
        w.radial_flick = flick;
    }
    {   // (a D-pad press while a radial menu is open: the item the stick points at put on that direction (the variant shown,
        // the gear's as its gear); the stick at no slot does nothing; a slot with nothing usable (empty, gray) is refused)
        const uint64_t dpad = *buttons & (0xfull << 12), pressed = dpad & ~w.dpad_was;
        w.dpad_was = dpad;
        for (int d = 0; d < 4; d++) {
            if (!(pressed >> kDpadBit[d] & 1)) continue;
            const int open = w.pad.open, slot = w.pad.slot;
            const char *member, *value = nullptr;
            if (slot >= 0 && radial_menu_usable(open, slot))
                value = open == RADIAL_MENU_GEAR ? radial_menu_gear_equip(slot, &member) : radial_menu_equip(slot);
            if (slot < 0) continue;   // (the stick at no slot: nothing; a direction is never emptied, as the N64's C buttons)
            if (!key_of(value)) put_refused(open, slot);
            else if (dpad_put(d, key_of(value))) fly_start(d, open, slot, false, 0, 0);
        }
    }
    // (while open the game gets its L or R alone, which keeps its own item bar open and the game paused: no stick, D-pad or
    // other button, so the bar behind stays on the item equipped and its release changes nothing; the slot picked is
    // equipped after it)
    *buttons &= 1ull << kL | 1ull << kR;
    left[0] = left[1] = right[0] = right[1] = 0;
    return 1;
}

int radial_menu_used(int *kind, int *slot) {
    Menus &w = menus();
    std::lock_guard<std::mutex> lk(w.mu);
    if (!w.used_kind) return 0;
    *kind = w.used_kind, *slot = w.used_slot, w.used_kind = 0;
    return 1;
}

int radial_menu_open(int *slot) {
    Menus &w = menus();
    std::lock_guard<std::mutex> lk(w.mu);
    if (w.ext_open && radial_now_ns() - w.ext_at < 250000000ull) return *slot = w.ext_slot, w.ext_open;
    // (the page times 100 and its cursor: a cell, or 98 the left tab (ZL), 99 the right (ZR); Select Item 0, Equipment 100,
    // Quest Status 200, the Map 300)
    if (w.n64_open) {
        const int p = w.n64_page, c = p == 0 ? w.n64_cell : p == 1 ? w.n64_gcell : w.n64_tab[p - 2];
        return *slot = p * 100 + (c == -1 ? 98 : c == -2 ? 99 : c), RADIAL_MENU_N64;
    }
    *slot = w.pad.slot;
    return w.pad.open;
}

int radial_menu_n64_leaving(int *slot) {
    Menus &w = menus();
    std::lock_guard<std::mutex> lk(w.mu);
    if (!w.n64_leaving) return 0;
    const int p = w.n64_page, c = p == 0 ? w.n64_cell : p == 1 ? w.n64_gcell : w.n64_tab[p - 2];
    return *slot = p * 100 + (c == -1 ? 98 : c == -2 ? 99 : c), RADIAL_MENU_N64;
}
int radial_menu_n64_swap_button(void) {
    Menus &w = menus();
    std::lock_guard<std::mutex> lk(w.mu);
    return w.n64_open ? 3 : 0;
}
int radial_menu_allowed(void) {
    Menus &w = menus();
    std::lock_guard<std::mutex> lk(w.mu);
    return w.allowed;
}

uint64_t radial_menu_closed_at(void) {
    Menus &w = menus();
    std::lock_guard<std::mutex> lk(w.mu);
    return w.closed_at;
}

void radial_menu_external(int open, int slot) {
    Menus &w = menus();
    std::lock_guard<std::mutex> lk(w.mu);
    if (w.ext_open && !open) w.closed_at = radial_now_ns();
    w.ext_open = open, w.ext_slot = open ? slot : -1, w.ext_at = radial_now_ns();
}

void radial_menu_external_used(int kind, int slot) {
    Menus &w = menus();
    std::lock_guard<std::mutex> lk(w.mu);
    w.used_kind = kind, w.used_slot = slot;
}

// ---- the D-pad's items (radial_menu.h)

const char *radial_menu_dpad_equip(int dir) {
    if (dir < 0 || dir > 6) return NULL;   // (4..6 the C buttons')
    const char *value, *icon, *label;
    return dpad_item(dir, &value, &icon, &label) ? value : NULL;   // (not owned or the other age's too)
}

const char *radial_menu_dpad_gear(int dir, const char **member) {
    if (dir < 0 || dir > 6) return NULL;
    const Gear *g = gear_usable(kGearBase + gear_index(dpad_key(dir).c_str()));
    if (!g) return NULL;
    if (member) *member = g->member;
    return g->name;
}

int radial_menu_dpad_icon(int dir, RadialMenuTex *out, int *count, int *max) {
    *count = *max = -1;
    if (dir < 0 || dir > 6) return 0;   // (4..6 the C buttons')
    const char *value, *icon, *label;
    if (const int got = dpad_item(dir, &value, &icon, &label)) {
        icon_file(out, icon);
        out->gray = got == 2;
        if (got == 1) *count = count_of(value, max);
        return 1;
    }
    const int gi = gear_index(dpad_key(dir).c_str());
    if (gi < 0) return 0;
    icon_file(out, kGear[gi].name);
    out->gray = !gear_usable(kGearBase + gi);   // (not owned, or not Link's age's)
    return 1;
}

namespace mkwvk {
extern std::atomic<int64_t> world_drawn_at;   // (vk_draw.cpp: the last present that drew the world)
extern int64_t presents_now;                  // (vk_replay.cpp)
}

// (in play: Link there, the world drawn (not a loading screen or a movie), no pause, no event (a cutscene, a conversation))
static bool in_play() {
    const OotDataMem m = mem();
    if (!m.base || !oot_data_player(&m)) return false;
    if (mkwvk::presents_now - mkwvk::world_drawn_at.load(std::memory_order_relaxed) > 3) return false;
    int on = 0;
    for (const char *f : {"Sequence_IsPause", "Sequence_IsPreGamePause", "Sequence_IsPostGamePause"})
        if (dbg_flag_get(f, &on) && on) return false;
    // (an event running: the event manager's singleton, main+0x4c7e090, its manager's +104)
    return !oot_data_event(&m);
}

int radial_menu_dpad_hud(void) {
    return radial_menu_dpad_mode() && radial_menu_hud_play();   // (else the game's own D-pad)
}

int radial_menu_hud_play(void) {
    // (shown once play has gone on 0.5 s: not over a loading screen's end or a cutscene's)
    // (a radial menu's pause, to the game running again after it, is play's: the 2 s are not waited again)
    static uint64_t play_since;
    static bool radial_pause;
    const uint64_t now = radial_now_ns();
    int slot;
    if (radial_menu_open(&slot)) radial_pause = true;
    if (!in_play()) {
        if (!radial_pause) play_since = 0;
        return 0;
    }
    radial_pause = false;
    if (!play_since) play_since = now;
    return now - play_since >= 500000000ull;
}

void radial_menu_menu_page(int page) { g_menu_system.store(page == 4), g_menu_page.store(page == 4 ? -1 : page); }
int64_t radial_menu_n64_back_ns(void) { return g_n64_back_ns.load(); }
int64_t radial_menu_n64_sys_ns(void) { return g_n64_sys_ns.load(); }
int radial_menu_n64_left_back(void) { return g_n64_left_back.load(); }
int radial_menu_in_play(void) { return in_play(); }
int64_t radial_menu_n64_fade_out_ns(void) { return g_n64_fade_out_ns.load(); }
int radial_menu_n64_back_grab(void) { return g_n64_back_ns.load() && g_menu_system.load() && g_n64_pause.load(); }
int radial_menu_menu_page_now(void) { return radial_menu_dpad_mode() || menu_rstick_c() ? g_menu_page.load() : -1; }
int radial_menu_menu_page_raw(void) { return g_menu_page.load(); }
int radial_menu_n64_over_pause(void) { return g_n64_pause.load(); }
int radial_menu_n64_backdrop(void) {
    if (g_n64_pause.load() || g_n64_closing.load()) return 1;
    // (from Start's press, before the pause menu's first frame shows: at most 0.4 s, Start opening none in a cutscene)
    const int64_t start = g_start_ns.load(), now =
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (now - g_n64_closed_ns.load() < 100000000LL) return 1;
    return menu_n64_menu() && start && now - start < 400000000LL;
}
int64_t radial_menu_start_ns(void) { return g_start_ns.load(); }

// ((Triforce) the game opened save slot N's progress (host/nn_fs.c): read, a save loaded: its own D-pad and C buttons from now
// on; written, a save made: those in play kept as that slot's
void radial_menu_save_dir(const char *dir) {
    std::lock_guard<std::mutex> lk(g_dirs_mu);
    g_dir_next = dir ? dir : "";
}
void radial_menu_save_slot(int slot, int writing) {
    if (slot < 0 || slot > 99) return;
    {
        std::lock_guard<std::mutex> lk(g_dirs_mu);
        if (!g_dir_next.empty()) g_slot_dir[slot] = g_dir_next, g_dir_next.clear();
    }
    if (writing) {   // (the buttons now in play are this save's: written into its folder, and this slot the one played from here)
        buttons_load();
        std::scoped_lock lk(g_dpad_mu, g_cbtn_mu);
        buttons_save_to(slot);
        g_save_slot.store(slot), g_buttons_for = slot;
        return;
    }
    g_save_slot.store(slot);
}

int radial_menu_dpad_put_item(int dir, const char *item, int from_layout, float x, float y) {
    if (dir < 0 || dir > 6 || !item) return 0;   // (4..6 the C buttons')
    // (the page's item's name: a gear's, an item's (its value then), a bottle's place; Link's age's alone, and owned, as its
    // radial menu would show it, the other age's refused)
    const char *value = nullptr, *icon, *label;
    const int gi = gear_index(item);
    if (gi >= 0 && !item_of(item)) {
        if (gear_usable(kGearBase + gi)) value = kGear[gi].name;
    } else {
        const Item *it = nullptr;
        for (size_t i = 0; i < sizeof kItems / sizeof *kItems && !it; i++)
            if (!strcmp(kItems[i].name, item) || !strcmp(kItems[i].value, item)) it = &kItems[i];
        if (it && owned(it, &icon, &label) && in_age(it->value) && (gi < 0 || gear_usable(kGearBase + gi)))
            value = it->value;
    }
    const char *key = key_of(value);
    if (!key) return put_refused(0, -1), 0;
    if (!dpad_put(dir, key)) return 0;
    fly_start(dir, 0, -1, from_layout != 0, x, y);
    return 1;
}

namespace {
std::atomic<int> g_navi_advice{0};
std::atomic<float> g_hud_moves[4] = {0.0f, 0.0f, 0.0f, 0.0f};
}
// ((Triforce) Navi has something to say, as the game's own HUD would show her (host/radial_menu_game.c, at each pad read)
void radial_menu_navi_advice(int on) { g_navi_advice.store(on != 0, std::memory_order_relaxed); }
int radial_menu_navi_advice_now(void) { return g_navi_advice.load(std::memory_order_relaxed); }
void radial_menu_hud_moves(float dx, float dy, float rx, float ry) {
    const float v[4] = {dx, dy, rx, ry};
    for (int i = 0; i < 4; i++) g_hud_moves[i].store(std::isfinite(v[i]) ? v[i] : 0.0f, std::memory_order_relaxed);
}
void radial_menu_hud_moves_now(float out[4]) {
    for (int i = 0; i < 4; i++) out[i] = g_hud_moves[i].load(std::memory_order_relaxed);
}

const char *radial_menu_gear_member(const char *name) {
    const int i = gear_index(name);
    return i < 0 ? NULL : kGear[i].member;
}

const char *radial_menu_gear_equip(int slot, const char **member) {
    int wearable = 0;
    const char *gear = gear_slot_owned(slot, &wearable);
    if (!gear || !wearable) return NULL;
    if (member) *member = radial_menu_gear_member(gear);
    return gear;
}

// the game's side's table (vk_api.h MkwVkRadialMenu), each function behind cxx_escape's Entry (renderer_guard.h): a C++ exception
// out of one is said with its name and stops the game, not let into the host's C
const MkwVkRadialMenu *radial_menu_table(void) {
    static MkwVkRadialMenu t = {radial_menu_pad,  radial_menu_used,  radial_menu_equip,
                                radial_menu_open, menu_item_overlay, radial_menu_dpad_equip,
                                radial_menu_menu_page, radial_menu_dpad_put_item, radial_menu_dpad_gear,
                                radial_menu_dpad_mode, radial_menu_gear_member, radial_menu_gear_equip, radial_menu_navi_advice,
                                radial_menu_save_slot, radial_menu_hud_moves, radial_menu_game_state, radial_menu_n64_over_pause,
                                radial_menu_save_dir};
    static std::once_flag guarded;
    std::call_once(guarded, [] { mkwvk::guard_radial_menu(t); });
    return &t;
}
