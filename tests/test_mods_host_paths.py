"""host/mods.c opens its host paths, which it joins with Windows' backslashes, through host_fopen: on Linux fopen takes a
backslash as part of a name (CreateFileA's POSIX side, host/posix/win32_posix.c, turns them into slashes; fopen does not).
12-07: every mod file's unpacked size read as 0 on the Steam Deck (zs_content_size), so no mod file got the room
hos_mods_table_size gives it, and NetPlay's larger actor tables (netplay/romfs/RSDB) aborted the game at its start.

    python -I -B tests/test_mods_host_paths.py
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def main():
    mods = (ROOT / "host" / "mods.c").read_text(encoding="utf-8")
    start = mods.index("static FILE *host_fopen(const char *path, const char *mode) {")
    end = mods.index("\n}\n", start)
    helper = mods[start:end]
    if "#ifdef _WIN32" not in helper or "path[i] == '\\\\' ? '/' : path[i]" not in helper:
        raise SystemExit("host/mods.c: host_fopen does not turn backslashes into slashes off Windows")
    rest = mods[:start] + mods[end:]
    calls = re.findall(r"\bfopen\(([^,]+),", rest)
    if calls:
        raise SystemExit("host/mods.c: fopen of %s, not host_fopen (a backslash path fails on Linux)" % ", ".join(calls))
    for name in ("read_whole", "zs_content_size"):
        body = mods[mods.index("static ", mods.index(name) - 40):]
        body = body[:body.index("\n}\n")]
        if "host_fopen(" not in body:
            raise SystemExit("host/mods.c: %s does not open its file through host_fopen" % name)
    print("PASS: host/mods.c opens host paths through host_fopen (backslashes made slashes on Linux)")


if __name__ == "__main__":
    sys.exit(main())
