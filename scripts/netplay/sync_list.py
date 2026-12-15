"""NetPlay's shared world flags: the game data a lobby shares, listed at build time from this game's own
GameData/GameDataList: python sync_list.py <out> --romfs <romfs>

Shared: the Bools saved in progress.sav (SaveFileIndex 0) that live past a scene and a minigame (ResetTypeValue without bits
1 and 2), and the Bool64bitKeys of things opened for good (ResetTypeValue 24: chests and the like; 88 and 280 come back, 25
goes with the scene). Not shared, as the player's own: PlayerStatus' members (age, what he wears) and the flags named in
PERSONAL (Navi's hints, the menus' first-time guides) and PER_PLAYER (where one player is in a dungeon or a boss fight, or the
side he came into a map from), but
each bottle's owned flag and the Stone of Agony's got
(progress_in_status). IsGet's (what has been had once) are progress.
The flags the game lowers again itself (lowered_flags.txt) keep their place with a class: 1 once (a one-off, sent to the
same map), 2 own (never shared), 3 down (progress that goes down: the lowering shared); 0 is shared progress. Its start
flags (on in every save past the intro) gate the down flags.
Quest steps: the saved Enums whose first value is NotReady (a quest's chain, its RawValues in the order it goes), but the
minigames' (Step_MiniGame_*, Step_Minigame_*: their names' hashes) and any with a state of being played (PLAYING): one
player's "playing" is not another's. Each is shared as its step's place in that order, the furthest of the lobby's taken:
as bits after the flags', n - 1 for an Enum of n values, the first k set for step k.
Values (VALUES, by class): the pouch's items (PouchData.<item>.StockNum: owned, 0 or 1; the bottles' too, BottleA to E, their
contents apart; the trade sequences' apart), counts shared as the lobby's sum (Gold Skulltula tokens, heart pieces, the hearts' and magic's most), and
what a lobby's rules share or not: the ammo, the masks, the rupees, the bottles' contents (Enums of Empty...).
Output <out>/netplay/sync.bin, little-endian: "TFSY", u32 version, u32 bools, u32 keys, the bools' name hashes (u32,
ascending), the keys (u64, ascending), a u8 class for each (the bools', then the keys'), u32 starts and their places in the
list (u32 each), u32 Enums and each Enum's u32 name hash, u32 n and its n values' hashes (u32, in order), u32 values and
each value's u32 name hash, u8 type (0 Int, 1 Enum), u8 class (VALUE_*), u16 0. host/netplay_save.c reads it."""
import argparse
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path[:0] = [HERE, os.path.join(ROOT, "scripts", "add_anims"), os.path.join(ROOT, "nx2"), os.path.join(ROOT, "scripts", "vr_text")]
import add_anims  # noqa: E402
import byml  # noqa: E402
import ctrlguide  # noqa: E402

LIST = "GameData/GameDataList.Product.110.byml.zs"
VERSION = 5
CLASSES = {"once": 1, "own": 2, "down": 3, "start": 4}
OWN_STRUCTS = ("PlayerStatus",)
VALUE_OWNED, VALUE_COUNT, VALUE_AMMO, VALUE_MASK, VALUE_RUPEES, VALUE_BOTTLE, VALUE_TRADE, VALUE_MOST = 1, 2, 3, 4, 5, 6, 7, 8
# (the trade sequences' items, each giving way to the next: owned as the others are in a vanilla lobby, the player's own in a
# randomizer's)
TRADE = ("Item_WeirdEgg", "Item_AlarmCucco", "Item_ZeldaLetter", "Item_PocketEgg", "Item_PocketCucco", "Item_CojiroCucco",
         "Item_OddMushroom", "Item_OddPowder", "Item_PoacherSaw", "Item_BrokenSword", "Item_Prescription", "Item_EyeballFrog",
         "Item_EyeDrop", "Item_ClaimCheck", "Weapon_Sword_Giant", "Weapon_Sword_BrokenGiant")
AMMO = ("Item_Arrow_Normal", "Item_Bomb", "Item_Bombchu", "Item_DekuNut", "Item_DekuSeed", "Item_DekuStick", "Item_MagicBean",
        "Item_ScrubBusinessSeed")
COUNTS = ("Obj_Heart_Piece",)
MOSTS = ("Item_Token_Gold",)   # (counts that only ever grow: a drop is the game's own reload, never told)
STATUS_COUNTS = ("MaxLife", "MPMax")
# (the most each kind of ammo and the wallet hold: a struct of these members, the bags' and wallets' MaxNumGameData (RSDB
# PouchActorInfo), raised to the bag's AfterExpansionMaxNum when it is got; grown only)
MAX_NUMS = ("Arrow", "Bomb", "DekuNut", "DekuSeed", "DekuStick", "Rupee")
BOTTLES = ("BottleA", "BottleB", "BottleC", "BottleD", "BottleE")
PERSONAL = (
    "Navi_Ban", "Sequence_IsChildhood", "Sequence_IsChildEnteringDreamWorld", "Sequence_IsDisablePouchSyncEquipment",
    "Sequence_IsNoPlayShieldHylianNaviHintEvent", "UI_IsFinishChallengeMenuOpenEvent", "UI_IsNeedOpenPlusMenuBootActionGuide",
    "UI_IsNeedOpenPlusMenuEquipActionGuide", "UI_IsNeedOpenPlusMenuHeadActionGuide", "UI_IsNeedOpenPlusMenuItemActionGuide",
    "UI_IsNeedOpenShortCutActionGuide", "NaviChat_Cancel_HorseRaceClear", "NaviChat_Gerudo_2214_Talked", "NaviChat_Serious_Time",
    "NaviHelp_SageOfForest_Step02_1", "NaviHelp_SageOfForest_Step02_2", "NaviHint_Disp_FieldHint_01",
    "NaviHint_Field_ShieldGuide_Now", "NaviHint_Shield_Hylian_PlayedEventFlow", "NaviRepeat_Minigame_DampeRace_End",
)
# (the first-time hints of each enemy and boss: NaviHint_<kind>_<name>_FirstTime_HasRead)
MINIGAMES = ("Step_MiniGame_", "Step_Minigame_")
PLAYING = {"Playing", "PlayingSecond", "Retry", "Dropout", "Wait", "WaitingReset", "Captured", "GetReady"}
# (the minigames' Enums by name; their hashes are matched by trying the names the game's text and flags use)
MINIGAME_NAMES = ("BombchuBowling", "DampeRace", "DiggingHole", "Diving", "Fishing", "FrogTenors", "GambleRace", "HitTarget",
                  "HorseRace", "CatchCucco", "FindOutCucco", "HorsebackArchery", "SkullKidSession")
LIST_ROMFS = []
HINTS = {
    "DungeonBoss": "Dodongo Ganon",
    "Enemy": "Amos Anubis BabyDodongo Bari Barinade Beamos BigOcto Biri BongoBongo Bubble_Blue Bubble_Green_Big Bubble_Green "
             "Bubble_Red Bubble_White CrazyFloorTile DarkLink DeadHand DekubabaWithered Dekubaba Dinolfos Dodongo "
             "Dodongo_SpawnBabyDodongo DungeonBoss_PhantomGanon FireKeese FlareDancer_FireBody FlareDancer Floormaster "
             "Floormaster_Little FlyingPot Freezard GerudoThief Gibdo GohmaEgg GohmaLarva Gohma Guay_Boss Guay Guay_Flock "
             "IronKnuckle_Nabooru IronKnuckle_Silver Keese Keese_Ice Kotake Koume Leever_Big Leever LikeLike Lizalfos "
             "MiddleBoss_Poe_Meg Moblin_Club Moblin Morpha Octorok Peahat_AircraftCarrier Peahat Peahat_Larva Poe_Amy Poe_Beth "
             "Poe Poe_Flat Poe_Hyrule Poe_Joelle Poe_Sharp ReDead ScrubBrothers ScrubDeku Scrub_Business Scrub_Mad Shabom "
             "ShellBlade SkullKid Skulltula Skullwalltula Spike Stalchild_Big Stalchild Stalfos Stinger Stinger_UnderWater "
             "Tailpasaran Tektite_Blue Tektite_Red Tentacle_Red TorchSlug Twinrova Volvagia Wallmaster Wolfos Wolfos_White",
}
HINTS_MORE = ("NaviHint_DungeonBoss_Ganon_SecondHalfBattle_EvilEye_HasRead", "NaviHint_DungeonBoss_Ganon_SecondHalfBattle_Finish_HasRead",
              "NaviHint_DungeonBoss_Ganon_SecondHalfBattle_FirstTime_HasRead",
              "NaviHint_DungeonBoss_Ganon_SecondHalfBattle_Invincible_HasRead",
              "NaviHint_Enemy_ScrubBrothers_FirstTime_HasRead_02", "NaviHint_Enemy_ScrubBrothers_FirstTime_HasRead_03")
# (flags that say where ONE player is, or what ONE player's try did, not what the lobby has done: each player's own, found by
# Squadala's co-op mod for this game (github.com/daurosk/oot-remake-multiplayer, lichii/hook/coop_dungeon.cpp, GPL-3.0). The
# boss rooms' (its issue 148): shared, they shut the boss door on a player still outside it, and its player test had both
# players locked out of the Deku Tree's. One player's failed or reset try (issue 149): shared, it reached another in the middle
# of their own. Where this player's Link stands: each set true and false by its room graph's areas and read by that player's
# own events (its sweep of the room graphs). The Water Temple's Dark Link rooms, hidden and shown as one player passes. The
# Shadow Temple's lift that crushed one player, which sinks or resets the boat ride. The boss beaten, the heart container and a
# boss door's lock opened stay shared. Each name here is in this game's GameDataList: tests/test_netplay_sync_own.py)
PER_PLAYER = (
    # (the boss rooms)
    "InsideTheDekuTree_BossArea_ShutIn", "InsideTheDekuTree_BossArea_ChangeENVForBoss", "ShadowTemple_Level_StartBossBattle",
    "InsideGanonCastle_IsEnterBossRoom", "DodongoCavern_BossGroundChange", "FireTemple_BossGroundChange",
    # (a failed or reset try)
    "InsideTheDekuTree_RoomK_Failure", "FireTemple_Room08_SwitchWasReset", "FireTemple_Room10_SwitchWasReset",
    "FireTemple_Room13_SwitchWasReset", "InsideGanonCastle_Dungeon_Room08_CandleWasReset",
    # (where this player's Link, or this player's Ruto, is)
    "ForestTemple_IsLeftOfTimeBLock", "ForestTemple_IsInFallingCeilingRoom", "ForestTemple_Room08_ClimbIvy_Near",
    "BottomOfTheWell_Level_Room_09_NearRock", "DodongoCavern_Room10_PlayerOutOfRoom", "FireTemple_Room04_IsAtCorrectArea",
    "FireTemple_Room12_IsAtCorrectArea", "GerudoTrainingGround_Dungeon_Room03_InSecretRoom",
    "GerudoTrainingGround_Dungeon_Room08_InSecretRoom", "InsideJabuJabuBelly_Room09_TBoxNearRuto",
    "InsideJabuJabuBelly_Room12_TBoxNearRuto", "InsideJabuJabuBelly_Room14_IsNearGimmick", "InsideJabuJabuBelly_Room14_PlayerIsUnder",
    "InsideJabuJabuBelly_Room18_IsInHiddenArea", "InsideTheDekuTree_RoomA_NearScaffold", "ShadowTemple_Level_Room_09_Away",
    "ShadowTemple_Level_Room_13_PlayerPosCheck", "SpiritTemple_Level_Room_02_PlayerPosChange1", "SpiritTemple_LevelRoom_02_PlayerPosChange1_2",
    "SpiritTemple_LevelRoom_02_PlayerPosChange2", "SpiritTemple_LevelRoom_02_PlayerPosChange2_2", "SpiritTemple_Room16_PlayerPosCheck",
    "WaterTemple_Room00_Switch_NearThePlatform", "WaterTemple_Room00_Switch_NearTheShutter", "IceCavern_Room01Demo_Far",
    # (the Water Temple's Dark Link rooms)
    "WaterTemple_Room23_DeleteBackRoom", "WaterTemple_Room23_DeleteFrontRoom", "WaterTemple_Room23_ResetDeletedRoom",
    "WaterTemple_SwitchDarkLinkDome", "WaterTemple_Room22_CreateDome",
    # (the Shadow Temple's boat lift)
    "ShadowTemple_Level_PaddelShip_Elevator_AbyssTriggered",
    # (where this player came into a map from: the map's logic makes its enemies by it (Death Mountain Trail's
    # DeathMountainTrail_Child_Prefab_84f0 makes one of two groups of its Tektites; Zora River's Banc shows its Blue Tektites by
    # it). Shared, a joiner's was taken back to the lobby's after every map load and its logic deleted its Tektites (the lab,
    # 12-10). MountainTrail_ArriveFromKakarikoVillage is own already (lowered_flags.txt))
    "MountainTrail_ArriveFromGoronCity", "MountainTrail_ArriveFromDodongoCavern", "MountainTrail_ArriveFromMountainCrater",
    "ZoraRiver_ArriveFromZoraDomain",
)


def lowered(path):
    """lowered_flags.txt: ({(key, value): class}, {(key, value) of the start flags})"""
    out = {}
    with open(path) as f:
        for n, line in enumerate(f, 1):
            words = line.split("#", 1)[0].split()
            if not words:
                continue
            if len(words) != 3 or words[0] not in CLASSES or words[1] not in ("b", "k"):
                raise SystemExit("%s:%d: not 'once|own|down|start b|k value'" % (path, n))
            out.setdefault(words[0] == "start", {})[(words[1] == "k", int(words[2], 0))] = CLASSES[words[0]]
    return out.get(False, {}), set(out.get(True, {}))


def h(name):
    return ctrlguide.murmur3(name.encode())


def personal():
    names = list(PERSONAL) + list(HINTS_MORE) + list(PER_PLAYER)
    for kind, list_ in HINTS.items():
        names += ["NaviHint_%s_%s_FirstTime_HasRead" % (kind, n) for n in list_.split()]
    return {h(n) for n in names}


def quests(data):
    """the quest steps' Enums: [(name hash, [value hashes in order])], by name hash"""
    games = {h(p + n) for p in MINIGAMES for n in MINIGAME_NAMES}
    out = []
    for e in data["Enum"]:
        raw = list(e.get("RawValues", ()))
        if (e.get("SaveFileIndex") != 0 or e.get("ResetTypeValue", 0) & 3 or not raw or raw[0] != "NotReady" or len(raw) < 2
                or int(e["Hash"]) in games or PLAYING & set(raw)):
            continue
        out.append((int(e["Hash"]), [int(v) for v in e["Values"]]))
    return sorted(out)


# (host/netplay.c, the right side's popups: what another player found, by its own name in every language the game has;
# quest items marked)
LANGS = ("USen", "EUen", "USfr", "EUfr", "EUde", "EUit", "EUes", "USes", "USpt", "EUnl", "EUpl", "EUru", "JPja", "KRko", "CNzh",
         "TWzh")
QUEST_ITEMS = ("Item_Stone_", "Item_Medal_", "Item_Melody_", "Item_Ocarina_Time")
FOUND_CLASSES = (VALUE_OWNED, VALUE_COUNT, VALUE_MASK, VALUE_TRADE, VALUE_MOST)


def item_names(data, structs, romfs, folder):
    """netplay/item_names.txt: a line a pouch item whose finding is told (its value's name hash, q quest or i item, its actor's
    name (its icon's), its name in each of LANGS, tab apart); made from the player's own game, never kept in the repo"""
    sys.path.insert(0, os.path.join(ROOT, "scripts", "text_tweak"))
    import mals_dump  # noqa: E402
    import collections
    import re
    pouch = structs[h("PouchData")]["DefaultValue"]
    names = {}
    for f in os.listdir(romfs + "/Pack/Actor"):
        if f.endswith(".pack.zs"):
            names[h(f[:-8])] = f[:-8]
    dicts = mals_dump.zs_dicts(romfs)
    per_lang = []
    for lang in LANGS:
        got = {}
        fn = next((n for n in os.listdir(os.path.join(romfs, "Mals")) if n.startswith(lang + ".")), None)
        if fn:
            sarc = mals_dump.unzs(os.path.join(romfs, "Mals", fn), dicts["zs.zsdic"])
            for f, (a, b) in mals_dump.sarc_files(sarc).items():
                if f != "ActorMsg/PouchContent.msbt":
                    continue
                enc, _, labels, texts, _ = mals_dump.msbt(sarc[a:b])
                tags = collections.defaultdict(lambda: [0, ""])
                for i, t in enumerate(texts):
                    lab = labels.get(i, "")
                    if lab.endswith("_Name"):
                        got[lab[:-5]] = re.sub(r"\{[^}]*\}", "", mals_dump.render(t, enc, tags, lab)).replace("\t", " ").strip()
        per_lang.append(got)
    lines = []
    for m in pouch:
        item = names.get(int(m["Hash"]))
        if item is None or not per_lang[0].get(item):
            continue
        cls = (VALUE_AMMO if item in AMMO else VALUE_COUNT if item in COUNTS else VALUE_MOST if item in MOSTS
               else VALUE_MASK if item.startswith("Armor_Child_Mask_") else VALUE_TRADE if item in TRADE else VALUE_OWNED)
        if cls not in FOUND_CLASSES:
            continue
        kind = "q" if item.startswith(QUEST_ITEMS) else "i"
        lines.append("%08x\t%s\t%s\t%s" % (h("PouchData.%s.StockNum" % item), kind, item,
                                            "\t".join(g.get(item) or per_lang[0][item] for g in per_lang)))
    with open(os.path.join(folder, "item_names.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    return len(lines)


def values(data, structs):
    """the shared values: [(name hash, type, class)], by name hash"""
    pouch = structs[h("PouchData")]["DefaultValue"]
    names = {h(n): n for n in BOTTLES}
    for f in os.listdir(LIST_ROMFS[0] + "/Pack/Actor"):
        if f.endswith(".pack.zs"):
            names[h(f[:-8])] = f[:-8]
    out = []
    for m in pouch:
        item = names.get(int(m["Hash"]))
        if item is None:
            continue
        cls = (VALUE_AMMO if item in AMMO else VALUE_COUNT if item in COUNTS else VALUE_MOST if item in MOSTS
               else VALUE_MASK if item.startswith("Armor_Child_Mask_")
               else VALUE_TRADE if item in TRADE else VALUE_OWNED)
        out.append((h("PouchData.%s.StockNum" % item), 0, cls))
    out += [(h("PlayerStatus." + n), 0, VALUE_MOST) for n in STATUS_COUNTS] + [(h("PlayerStatus.CurrentRupee"), 0, VALUE_RUPEES)]
    want = {h(n) for n in MAX_NUMS}
    maxes = [e for e in structs.values() if {int(m["Hash"]) for m in e.get("DefaultValue", ())} == want]
    if len(maxes) != 1:
        raise SystemExit("sync_list: the ammo and wallet sizes' struct not found once (%d)" % len(maxes))
    out += [(int(m["Value"]), 0, VALUE_MOST) for m in maxes[0]["DefaultValue"]]
    out += [(int(e["Hash"]), 1, VALUE_BOTTLE) for e in data["Enum"]
            if e.get("SaveFileIndex") == 0 and list(e.get("RawValues", ()))[:2] == ["Empty", "RedPotion"]]
    ints = {int(e["Hash"]) for e in data["Int"]}
    missing = [v for v, t, _ in out if t == 0 and v not in ints]
    if missing:
        raise SystemExit("sync_list: %d values not in the game data list" % len(missing))
    return sorted(out)


def progress_in_status(data, structs):
    """PlayerStatus' members that are progress: each bottle's owned flag (the Bool beside its BottleItem), the Stone of Agony
    got"""
    bools = {int(e["Hash"]) for e in data["Bool"]}
    out = {h("PlayerStatus.IsEquipAgonyStone")}
    for e in structs.values():
        mem = e.get("DefaultValue", ())
        if any(int(m["Hash"]) == h("BottleItem") for m in mem):
            out |= {int(m["Value"]) for m in mem if int(m["Value"]) in bools}
    return out


def members(structs, top):
    """the hashes a struct holds, its structs' too"""
    seen, todo = set(), [h(top)]
    while todo:
        for m in structs.get(todo.pop(), {}).get("DefaultValue", ()):
            v = int(m["Value"])
            if v not in seen:
                seen.add(v)
                todo.append(v)
    return seen


def main():
    a = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    a.add_argument("out")
    a.add_argument("--romfs", required=True)
    a = a.parse_args()
    rom = add_anims.Romfs(a.romfs)
    LIST_ROMFS[:] = [a.romfs]
    root, _ = byml.read(rom.read(LIST))
    data = root["Data"]
    structs = {int(e["Hash"]): e for e in data["Struct"]}
    own = personal()
    for s in OWN_STRUCTS:
        own |= members(structs, s)
    own -= progress_in_status(data, structs)
    bools = sorted(int(e["Hash"]) for e in data["Bool"]
                   if e.get("SaveFileIndex") == 0 and not e.get("ResetTypeValue", 0) & 3 and int(e["Hash"]) not in own)
    keys = sorted(int(e["Hash"]) for e in data["Bool64bitKey"] if e.get("SaveFileIndex") == 0 and e.get("ResetTypeValue") == 24)
    cls, starts = lowered(os.path.join(HERE, "lowered_flags.txt"))
    classes = bytes(cls.get((False, b), 0) for b in bools) + bytes(cls.get((True, k), 0) for k in keys)
    places = {(False, b): i for i, b in enumerate(bools)}
    places.update({(True, k): len(bools) + i for i, k in enumerate(keys)})
    start = sorted(places[s] for s in starts if s in places)
    if len(start) != len(starts):
        raise SystemExit("lowered_flags.txt: a start flag is not in the list")
    out = struct.pack("<4s3I", b"TFSY", VERSION, len(bools), len(keys))
    out += struct.pack("<%dI" % len(bools), *bools) + struct.pack("<%dQ" % len(keys), *keys) + classes
    out += struct.pack("<I%dI" % len(start), len(start), *start)
    steps = quests(data)
    out += struct.pack("<I", len(steps))
    for name, vals in steps:
        out += struct.pack("<II%dI" % len(vals), name, len(vals), *vals)
    vals = values(data, structs)
    out += struct.pack("<I", len(vals))
    for name, typ, cls in vals:
        out += struct.pack("<IBBH", name, typ, cls, 0)
    folder = os.path.join(a.out, "netplay")
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, "sync.bin"), "wb") as f:
        f.write(out)
    try:
        print("sync_list: %d items' names for the finding popups" % item_names(data, structs, a.romfs, folder), flush=True)
    except Exception as e:   # (the sync goes on without them: no popups)
        print("sync_list: the items' names not made (%s)" % e, flush=True)
    print("sync_list: %d flags, %d opened-for-good keys; %d one-off, %d the player's own, %d going down (%d start flags); %d quests"
          " (%d steps' bits); values: %s" % (len(bools), len(keys), classes.count(1), classes.count(2), classes.count(3), len(start),
                                             len(steps), sum(len(v) - 1 for _, v in steps),
                                             ", ".join("%d %s" % (sum(1 for _, _, c in vals if c == k), n) for k, n in
                                                       ((1, "owned"), (2, "counts"), (3, "ammo"), (4, "masks"), (5, "rupees"),
                                                        (6, "bottle contents"), (7, "trade"), (8, "grow only")))), flush=True)


if __name__ == "__main__":
    main()
