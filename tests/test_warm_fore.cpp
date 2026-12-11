// tests/test_warm_fore.py: gpu/vk/warm_fore.h's rules and record, no game or GPU
#include "../gpu/vk/warm_fore.h"

#include <cstdio>
#include <cstdlib>
#include <string>

static int failures = 0;
static void check(bool ok, const char* what) {
    if (!ok) std::printf("FAIL: %s\n", what), failures++;
}

int main(int argc, char** argv) {
    using namespace warm_fore;
    const std::string dir = argc > 1 ? argv[1] : ".";
    // (the rule: the switch over the default; unset, idle on AMD's drivers but RADV and on Most, all elsewhere)
    check(rest(nullptr, false, false) == Rest::All, "unset, not AMD, All: all");
    check(rest(nullptr, true, false) == Rest::Idle, "unset, AMD: idle");
    check(rest(nullptr, false, true) == Rest::Idle, "unset, Most: idle");
    check(rest("all", true, true) == Rest::All, "all over AMD and Most");
    check(rest("off", false, false) == Rest::Off, "off");
    check(rest("idle", false, false) == Rest::Idle, "idle on any GPU");
    check(rest("", true, false) == Rest::Idle && rest("bogus", false, false) == Rest::All, "other text: as unset");
    // (how many before the title: the noted ones, or every one)
    check(fore(9479, 42530, Rest::Idle) == 9479, "idle: the noted ones");
    check(fore(9479, 42530, Rest::Off) == 9479, "off: the noted ones");
    check(fore(9479, 42530, Rest::All) == 42530, "all: every one");
    check(fore(kMinNamed - 1, 42530, Rest::Idle) == 42530, "too few noted: every one");
    check(fore(kMinNamed, 42530, Rest::Idle) == kMinNamed, "enough noted: those");
    check(fore(5000, 5000, Rest::Idle) == 5000 && fore(6000, 5000, Rest::Idle) == 5000, "every one noted: every one");
    // (the record: written, read for its stamp only, advanced)
    const std::string path = dir + "/warm_fore_test.rest";
    std::vector<uint64_t> keys;
    for (uint64_t k = 0; k < 1000; k++) keys.push_back(0x9E3779B97F4A7C15ull * (k + 1));
    check(record_write(path, 0xABCDull, keys), "written");
    Record r;
    check(record_read(path, 0xABCDull, &r) && r.keys == keys && r.cursor == 0 && !r.done(), "read back whole, nothing built");
    check(!record_read(path, 0xABCEull, &r), "another stamp's: not read");
    check(unsampled(r).size() == keys.size(), "while any is to build, the whole rest is not sampled");
    check(cursor_write(path, 640), "advanced");
    check(record_read(path, 0xABCDull, &r) && r.cursor == 640 && r.keys == keys, "the cursor read back, the keys as they were");
    check(unsampled(r).size() == keys.size(), "partly built: still not sampled");
    check(cursor_write(path, 1000) && record_read(path, 0xABCDull, &r) && r.done() && unsampled(r).empty(), "all built: sampled again");
    check(record_write(path, 0xABCDull, {}) && record_read(path, 0xABCDull, &r) && r.done(), "an empty rest: done");
    if (FILE* f = fopen(path.c_str(), "wb")) {
        fputs("not a record", f);
        fclose(f);
    }
    check(!record_read(path, 0xABCDull, &r), "not a record: not read");
    remove(path.c_str());
    check(!record_read(path, 0xABCDull, &r) && !cursor_write(path, 1), "no file: nothing");
    // (the cursor: only a run built whole from it counts)
    std::vector<bool> built(10, false);
    check(cursor_after(built, 0) == 0, "nothing built");
    built[1] = built[2] = true;
    check(cursor_after(built, 0) == 0, "claim 0 not back yet: stays");
    built[0] = true;
    check(cursor_after(built, 0) == 3, "0, 1, 2 back: 3");
    built[4] = true;
    check(cursor_after(built, 3) == 3, "3 not back: stays");
    for (size_t i = 0; i < built.size(); i++) built[i] = true;
    check(cursor_after(built, 3) == 10, "all back: the end");
    if (failures) return 1;
    std::printf("warm_fore: all checks passed\n");
    return 0;
}
