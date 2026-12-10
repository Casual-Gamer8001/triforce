// (Triforce, the radial menus) The radial menus' item names in the game's own words (item_names.h): the <name>_Name texts of
// ActorMsg/PouchContent.msbt in the Mals archive of the game's language (Mals/<region>.Product.<n>.sarc.zs).
// The archive's MSBT is UTF-8 (its header's encoding byte 0): the labels' hash table in LBL1, the texts in TXT2, a text's
// inline tags (0x0e group, type, size, data; 0x0f group, type) left out.
// The archive is read on a thread of its own (a few MB unpacked: never on the pad's or the render thread), once for each
// language the game runs in; until it is read the names are the radial menus' own (English). Every offset and count read
// from the files is checked against the bytes there.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "game_assets.h"
#include "item_names.h"
#include "vk_internal.h"

// the game's language this run, as its Mals archive names it (vk_menu.cpp)
const char* menu_game_mals();

namespace {

struct Name {
    std::string key, text;
};
struct Table {
    char region[8] = "";
    std::vector<Name> names;
};
std::mutex lock;
std::vector<Table*> tables;   // (each language's, kept for the run: item_name_text's texts stay valid)
const Table* now_table;       // (the one for the language now; null while it is read)
std::atomic<bool> reading{false};

uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
uint32_t rd32(const uint8_t* p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

// A SARC archive's member: its place and size, 0 when it is not there
int sarc_member(const uint8_t* p, size_t n, const char* name, size_t* at, size_t* size) {
    if (n < 0x20 || memcmp(p, "SARC", 4) || p[6] != 0xff || p[7] != 0xfe) return 0;   // (little-endian only)
    const size_t head = rd16(p + 4), data = rd32(p + 12);
    if (head + 12 > n || memcmp(p + head, "SFAT", 4)) return 0;
    const unsigned count = rd16(p + head + 6);
    const size_t table = head + 12 + (size_t)count * 16 + 8, len = strlen(name);
    if (table > n) return 0;
    for (unsigned i = 0; i < count; i++) {
        const size_t e = head + 12 + (size_t)i * 16;
        const size_t s = table + (size_t)(rd32(p + e + 4) & 0xffffff) * 4, lo = rd32(p + e + 8), hi = rd32(p + e + 12);
        if (s + len + 1 > n || memcmp(p + s, name, len + 1)) continue;
        if (lo > hi || data > n || hi > n - data) return 0;
        *at = data + lo, *size = hi - lo;
        return 1;
    }
    return 0;
}

// The MSBT's texts whose labels end in _Name, into out
void read_msbt(const uint8_t* b, size_t n, std::vector<Name>& out) {
    if (n < 0x20 || memcmp(b, "MsgStdBn", 8) || b[8] != 0xff || b[9] != 0xfe || b[0xc] != 0) return;   // little-endian UTF-8 only
    const unsigned sections = rd16(b + 0xe);
    size_t off = 0x20, lbl = 0, lbl_end = 0, txt = 0, txt_end = 0;
    for (unsigned s = 0; s < sections && off + 16 <= n; s++) {
        const size_t size = rd32(b + off + 4), body = off + 16;
        if (size > n - body) return;
        if (!memcmp(b + off, "LBL1", 4)) lbl = body, lbl_end = body + size;
        if (!memcmp(b + off, "TXT2", 4)) txt = body, txt_end = body + size;
        off = (body + size + 15) & ~(size_t)15;
    }
    if (!lbl || !txt || lbl_end - lbl < 4 || txt_end - txt < 4) return;
    const uint32_t texts = rd32(b + txt), slots = rd32(b + lbl);
    if ((uint64_t)texts * 4 + 4 > txt_end - txt || (uint64_t)slots * 8 + 4 > lbl_end - lbl) return;
    for (uint32_t k = 0; k < slots; k++) {
        size_t p = lbl + rd32(b + lbl + 8 + 8 * (size_t)k);
        for (uint32_t c = rd32(b + lbl + 4 + 8 * (size_t)k); c && p < lbl_end; c--) {
            const size_t len = b[p];
            if (p + 1 + len + 4 > lbl_end) return;
            const uint32_t idx = rd32(b + p + 1 + len);
            if (len > 5 && !memcmp(b + p + 1 + len - 5, "_Name", 5) && idx < texts) {
                const size_t from = txt + rd32(b + txt + 4 + 4 * (size_t)idx);
                const size_t to = idx + 1 < texts ? txt + rd32(b + txt + 4 + 4 * ((size_t)idx + 1)) : txt_end;
                if (from < to && to <= txt_end) {
                    Name name;
                    name.key.assign((const char*)b + p + 1, len - 5);
                    for (size_t i = from; i < to && b[i];) {
                        if (b[i] == 0x0e && i + 7 <= to) i += 7 + rd16(b + i + 5);
                        else if (b[i] == 0x0f) i += 5;
                        else name.text += (char)b[i++];
                    }
                    out.push_back(std::move(name));
                }
            }
            p += 1 + len + 4;
        }
    }
}

// The language's archive read (on the reading thread)
void read_region(std::string region) {
    Table* t = new Table;
    snprintf(t->region, sizeof t->region, "%s", region.c_str());
    const std::string prefix = region + ".";
    const std::string path = game_asset_find("Mals", prefix.c_str(), ".sarc.zs");
    size_t n = 0, at = 0, size = 0;
    uint8_t* sarc = path.empty() ? nullptr : game_asset_load(path.c_str(), &n);
    if (sarc && sarc_member(sarc, n, "ActorMsg/PouchContent.msbt", &at, &size)) read_msbt(sarc + at, size, t->names);
    free(sarc);
    mkwvk::logf("radial menus: %d item names from %s", (int)t->names.size(), path.empty() ? prefix.c_str() : path.c_str());
    std::lock_guard<std::mutex> lk(lock);
    tables.push_back(t);
    reading.store(false, std::memory_order_release);
}

}   // namespace

const char* item_name_text(const char* item, const char* fallback) {
    if (!item) return fallback;
    const char* region = menu_game_mals();
    if (!region) region = "USen";
    std::lock_guard<std::mutex> lk(lock);
    if (!now_table || strcmp(now_table->region, region)) {
        now_table = nullptr;
        for (const Table* t : tables)
            if (!strcmp(t->region, region)) now_table = t;
        bool idle = false;
        if (!now_table && reading.compare_exchange_strong(idle, true)) std::thread(read_region, std::string(region)).detach();
    }
    if (now_table)
        for (const Name& n : now_table->names)
            if (n.key == item) return n.text.empty() ? fallback : n.text.c_str();
    return fallback;
}
