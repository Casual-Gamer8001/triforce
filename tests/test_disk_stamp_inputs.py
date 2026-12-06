"""What the program cache's stamp holds of the C++ side (disk_stamp and program_cache_build_part, gpu/vk/vk_shader.cpp): the
stamp drops every player's translated programs when it moves, so it holds the sizes of what a record keeps as it lies in memory
and nothing else.

Checked here, from the source:
  - no sizeof of a type that a record does not hold as it lies: sizeof(Program) was one (its records are written field by field,
    put_head), and any member added to Program made every player prepare every shader again;
  - the C++ library's version for each of the three libraries (libc++, MSVC's, libstdc++).

No compiler, Vulkan, GPU or game. py -3 -I -B tests/test_disk_stamp_inputs.py
"""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
SHADER = ROOT / "gpu" / "vk" / "vk_shader.cpp"
# (the types a record holds as they lie: put_info's Shader::Info, put_list's vectors)
WRITTEN_WHOLE = {"Shader::Info", "std::vector<uint32_t>"}


def code(text):
    return re.sub(r"//[^\n]*|/\*.*?\*/", "", text, flags=re.S)


def body(text, marker):
    if text.count(marker) != 1:
        raise SystemExit("FAIL: expected one %r in vk_shader.cpp" % marker)
    at = text.index("{", text.index(marker)) + 1
    start, depth = at, 1
    while depth:
        depth += (text[at] == "{") - (text[at] == "}")
        at += 1
    return text[start:at]


def main():
    text = SHADER.read_text(encoding="utf-8")
    fails = []
    for name in ("uint64_t disk_stamp()", "uint64_t program_cache_build_part()"):
        stamp = code(body(text, name))
        types = {t.strip() for t in re.findall(r"sizeof\(([^()]+)\)", stamp) if "::" in t or t.strip()[0].isupper()}
        if not types <= WRITTEN_WHOLE:
            fails.append("%s takes the size of %s, which no record holds as it lies" % (name, sorted(types - WRITTEN_WHOLE)))
        for macro in ("_LIBCPP_VERSION", "_MSVC_STL_VERSION", "_GLIBCXX_RELEASE"):
            if "(uint32_t)" + macro not in stamp:
                fails.append("%s does not hold %s" % (name, macro))
    if "void put_head(std::vector<uint8_t>& o, const Program& p)" not in text:
        fails.append("put_head is gone: are Program's records still written field by field?")
    if fails:
        print("FAIL: " + "; ".join(fails))
        return 1
    print("PASS: the program cache's stamp holds the sizes of what its records keep as they lie, not Program's, and each "
          "C++ library's version")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
