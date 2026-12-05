"""NetPlay: a player's netplay/lowered.txt (the flags their game lowered itself that lowered_flags.txt has no class for)
against lowered_flags.txt: python lowered_review.py <lowered.txt>... Prints each new one once, in lowered_flags.txt's form
(as own; once for a cutscene's or a trigger's), with how many of the files had it."""
import collections
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import sync_list  # noqa: E402


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    known, _ = sync_list.lowered(os.path.join(HERE, "lowered_flags.txt"))
    seen = collections.Counter()
    for path in sys.argv[1:]:
        found = set()
        with open(path) as f:
            for line in f:
                words = line.split()
                if len(words) == 2 and words[0] in ("b", "k"):
                    found.add((words[0] == "k", int(words[1], 0)))
        seen.update(found)
    new = sorted(e for e in seen if e not in known)
    for key, value in new:
        print("own  %s 0x%0*x  # seen in %d of %d files" % ("k" if key else "b", 16 if key else 8, value, seen[(key, value)],
                                                          len(sys.argv) - 1))
    print("# %d new, %d already in lowered_flags.txt" % (len(new), len(seen) - len(new)), file=sys.stderr)


if __name__ == "__main__":
    main()
