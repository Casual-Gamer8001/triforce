"""(Triforce VR) First person turns Link to the head's view at every camera update (host/vr_game.c turn_link), but not
while the game itself moves him along a path from his facing or holds something in front of him by it: opening a door,
a block grabbed, pushed or pulled, a climb, a ladder, a ledge (game_steers). Turned to the head there, the door's walk
went where the head looked (Link dropped off the floor in the doorway of his house) and a held block swung with him into
what blocks it, its push-back coming out at the let-go (the fling). No game or headset: the states are named here, the
held ones as the game's own strings name them (a run's "vr: facing:" lines name the ones it meets).

Checks that turn_link asks game_steers after the attack states and before face_link, that a held state still counts as
first person for the sticks (fp_at, as a strafe does) and is logged once per hold, and that game_steers' list (the
start of the state's name, as its strncmp has it) holds the states named below and none of the free ones.

python -I -B tests/test_vr_facing_hold.py
"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# Link's states (component 107 +0x244) the game steers him in: held, never turned to the head
HELD = ("OpenDoor", "GrabPushPull", "GrabPushPullCapstan", "PushPull", "Climb", "ClimbLadder", "Clamber", "CliffHoldJump")
# states he moves freely in, as the VR code already names them (carrying, crouching, the sidestep...): turned to the head as before
FREE = ("Wait", "Crouch", "Crawl", "Jump", "Fall", "LiftReady", "LiftUp", "LiftThrow", "SideStep", "SideStepLand", "LockOnMove",
        "ChargeWait", "DemoOcarina", "EvtGet", "EvtFlinchLong", "")


def block(text, marker):
    if marker not in text:
        raise SystemExit("no longer there: " + marker)
    start = text.index(marker)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def main():
    src = (ROOT / "host" / "vr_game.c").read_text(encoding="utf-8")
    steers = block(src, "static int game_steers(const char *st) {")
    if "if (!strncmp(st, steered[i], strlen(steered[i]))) return 1;" not in steers:
        raise SystemExit("game_steers no longer matches a state by the start of its name")
    found = re.search(r"static const char \*const steered\[\] = \{([^}]*)\};", steers)
    if not found:
        raise SystemExit("game_steers has no list of the steered states")
    steered = re.findall(r'"([^"]*)"', found.group(1))
    if not steered or "" in steered:
        raise SystemExit("game_steers' list is empty or has an empty name, which would hold every state: %r" % steered)

    def held(state):   # (the C loop: strncmp over each name's own length)
        return any(state.startswith(name) for name in steered)

    for state in HELD:
        if not held(state):
            raise SystemExit("%s is not held: Link would be turned to the head while the game steers him" % state)
    for state in FREE:
        if held(state):
            raise SystemExit("%s is held: Link would stop facing the head's way while he moves freely" % (state or "(no state)"))

    turn = block(src, "static void turn_link(const double ahead[3]) {")
    order = ['oot_link_state_at(st, 0x244);',
             'if (!strncmp(st, "Cut", 3) || !strcmp(st, "ChargeWait") || !strncmp(st, "ChargeAttack", 12)) return;',
             "if (game_steers(st)) {",
             "face_link(actor, s, co)"]
    at = [turn.find(needle) for needle in order]
    if -1 in at:
        raise SystemExit("turn_link no longer has: " + order[at.index(-1)])
    if at != sorted(at):
        raise SystemExit("turn_link must read the state, then leave attacks, then hold while the game steers, then face Link")
    hold = block(turn, "if (game_steers(st)) {")
    if "fp_at = now_ns();" not in hold or "return;" not in hold:
        raise SystemExit("a held state must still count as first person (fp_at) and must not turn Link")
    if hold.index("fp_at = now_ns();") > hold.index("return;"):
        raise SystemExit("fp_at must be kept before the hold returns")
    for needle in ('hos_log("vr: facing: Link\'s state %s", st)', 'hos_log("vr: facing: held while %s (the game steers him)", st)',
                   "seen_n < 64", "if (strcmp(held_in, st))", "held_in[0] = 0;"):
        if needle not in turn:
            raise SystemExit("turn_link no longer logs each state once and each hold once: " + needle)
    print("game_steers holds %s; %d held and %d free states checked" % (", ".join(steered), len(HELD), len(FREE)))


if __name__ == "__main__":
    main()
