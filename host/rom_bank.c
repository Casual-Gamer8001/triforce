/* (Triforce, the radial menus) A sound of one of the game's sound banks (Sound/Resource/<bank>.bars.zs: zstd, then BARS), for
   the sounds the game keeps whole in a bank and not as a stream file of its own (the pause menu's refusal,
   SE_Sys_PlusMenu_ItemInvalid00, and its item bar's cursor, SE_Sys_ShortCut_ItemSelect00: host/menu_sound.c). After the
   contribution "radial menus and assignable D-pad" (against v0.6.0).

   BARS (little-endian): "BARS", its size (u32), the byte order mark (FF FE), the version (u16), the entries' count (u32), then
   the entries' CRC32s of their names (count of u32, sorted), then each entry's two offsets (count of u32 pairs): its AMTA's
   and its BWAV's, from the bank's start. An entry's BWAV runs to the next offset of any entry above it (an AMTA or a BWAV),
   or the bank's end; it is taken only when it is kept whole there: the sample count of its first channel (+0x18) is its
   prefetch's (+0x1c; a prefetched sound has the rest in a stream file). Every offset and length read from the bank is
   checked against the bytes there, in 64 bits; the BWAV itself is checked again by its decoder (menu_sound.c). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../third_party/zstd/lib/zstd.h"

uint8_t *hos_fs_rom_file(const char *rel, uint64_t most, uint64_t *size);   /* nn_fs.c */
uint32_t sz_crc32(uint32_t crc, const void *data, size_t n);                 /* save_zip.c: CRC-32 as zlib's */

#define BANK_MOST (64ull << 20)   /* (a bank file, and a bank unpacked, at most) */

static uint32_t rd32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* The BWAV of entry name in a bank's bytes b[0..n): its place and size, 0 when the bank has none such whole */
int hos_rom_bank_find(const uint8_t *b, uint64_t n, const char *name, uint64_t *at_out, uint64_t *size_out) {
    if (n < 0x10 || memcmp(b, "BARS", 4) || b[8] != 0xff || b[9] != 0xfe) return 0;
    const uint64_t count = rd32(b + 12), crcs = 0x10, pairs = crcs + 4 * count, tables_end = pairs + 8 * count;
    if (!count || tables_end > n) return 0;
    const uint32_t crc = sz_crc32(0, name, strlen(name));
    for (uint64_t i = 0; i < count; i++) {
        if (rd32(b + crcs + 4 * i) != crc) continue;
        const uint64_t at = rd32(b + pairs + 8 * i + 4);
        if (at < tables_end || at >= n) return 0;
        uint64_t end = n;
        for (uint64_t k = 0; k < 2 * count; k++) {   /* (the next offset of any entry above it: AMTA or BWAV) */
            const uint64_t other = rd32(b + pairs + 4 * k);
            if (other > at && other < end) end = other;
        }
        /* (its header and its first channel's 0x4c bytes; the first channel's sample count, +0x18, and its prefetch's, +0x1c) */
        if (end - at < 0x10 + 0x4c || memcmp(b + at, "BWAV", 4) || rd32(b + at + 0x18) != rd32(b + at + 0x1c)) return 0;
        *at_out = at, *size_out = end - at;
        return 1;
    }
    return 0;
}

/* rel: "<bank file>#<entry>"; a malloc'd BWAV and its size, NULL when the bank or the entry is missing, or the entry is more
   than most bytes */
uint8_t *hos_rom_bank_sound(const char *rel, uint64_t most, uint64_t *size) {
    const char *hash = strchr(rel, '#');
    if (!hash || hash == rel || !hash[1]) return NULL;
    char bank[256];
    const size_t n = (size_t)(hash - rel);
    if (n >= sizeof bank) return NULL;
    memcpy(bank, rel, n), bank[n] = 0;
    uint64_t zsize = 0;
    uint8_t *z = hos_fs_rom_file(bank, BANK_MOST, &zsize);
    if (!z) return NULL;
    const unsigned long long full = ZSTD_getFrameContentSize(z, (size_t)zsize);   /* (unknown or an error: above BANK_MOST) */
    uint8_t *b = full && full <= BANK_MOST ? (uint8_t *)malloc((size_t)full) : NULL;
    const size_t got = b ? ZSTD_decompress(b, (size_t)full, z, (size_t)zsize) : 0;
    free(z);
    uint64_t at = 0, len = 0;
    uint8_t *out = NULL;
    if (b && !ZSTD_isError(got) && hos_rom_bank_find(b, got, hash + 1, &at, &len) && len <= most && (out = (uint8_t *)malloc((size_t)len))) {
        memcpy(out, b + at, (size_t)len);
        *size = len;
    }
    free(b);
    return out;
}
