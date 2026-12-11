"""The pushed descriptors are remembered as one vector of words, compared and kept in place.

A program change pushes every write, and the next draws of it push the writes that changed. The old bookkeeping was a vector of
vectors resized to each program's writes, so a program with more writes than the one before it grew new vectors word by word.
python -I -B tests/test_push_state.py [--cxx g++]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def block(text, marker):
    start = text.index(marker)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    a = p.parse_args()
    source = (ROOT / "gpu" / "vk" / "vk_draw.cpp").read_text(encoding="utf-8")
    old = block(source, "void write_words(")
    app = block(source, "void words_append(")
    same = block(source, "int words_same_store(")
    bind = block(source, "bool bind_descriptors(")
    if "RX_VK_PUSH_STATE_OLD" not in bind:
        raise SystemExit("the old bookkeeping has no switch")
    full = bind[: bind.index("static thread_local std::vector<VkWriteDescriptorSet> changed")]
    if "pushed_words_store(ps.words, ps.at, dwr.writes)" not in full or "ps.n = dwr.writes.size()" not in full:
        raise SystemExit("a full push does not remember its words")
    # ((Triforce) RX_VK_PUSH_WORDS_BULK: a full push's words sized once and filled, the same words as words_append's)
    of = block(source, "inline size_t words_of(")
    bulk = block(source, "inline void words_store_all(")
    check = block(source, "[[gnu::noinline]] void push_words_bulk_check(")
    store = block(source, "inline void pushed_words_store(")
    if "if (mode == 1) return words_store_all(" not in store or "words_append(w, words)" not in store:
        raise SystemExit("pushed_words_store does not take words_store_all at 1 and words_append otherwise")
    fixture = f'''#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
#define CHECK(x) do {{ if (!(x)) {{ std::fprintf(stderr, "FAIL:%d %s\\n", __LINE__, #x); std::exit(1); }} }} while (0)
typedef uint64_t VkBuffer; typedef uint64_t VkSampler; typedef uint64_t VkImageView; typedef uint64_t VkBufferView;
typedef uint64_t VkDeviceSize;
struct VkDescriptorBufferInfo {{ VkBuffer buffer; VkDeviceSize offset, range; }};
struct VkDescriptorImageInfo {{ VkSampler sampler; VkImageView imageView; int imageLayout; }};
struct VkWriteDescriptorSet {{
    uint32_t dstBinding, descriptorCount, descriptorType;
    const VkDescriptorImageInfo* pImageInfo; const VkDescriptorBufferInfo* pBufferInfo; const VkBufferView* pTexelBufferView;
}};
// ((Triforce, 12-05) depth_layouts.h's view_word, as it is: a view's word, its layout folded in when it is not GENERAL (1))
namespace depth_layouts {{
inline uint64_t view_word(uint64_t view, int layout) {{ return layout == 1 ? view : view ^ ((uint64_t)(uint32_t)layout << 56); }}
}}
#include <atomic>
#include <cstddef>
#include <cstring>
#include <random>
static int g_mode = 1;
static int push_words_bulk_mode() {{ return g_mode; }}
static int logged = 0;
#define logf(...) (logged++)
{old}
{of}
{app}
{same}
{bulk}
std::atomic<uint64_t> push_words_checks{{0}}, push_words_mismatches{{0}};
{check}
{store}
// (a randomized push: buffers, images, texel views, writes of no descriptor, the info pointers mixed as a write may hold them)
static void random_push(std::mt19937_64& r, std::vector<VkWriteDescriptorSet>& ws, std::vector<VkDescriptorBufferInfo>& bs,
                        std::vector<VkDescriptorImageInfo>& is, std::vector<VkBufferView>& ts) {{
    const size_t n = r() % 40;
    ws.assign(n, VkWriteDescriptorSet{{}});
    bs.assign(n * 40 + 1, {{}}), is.assign(n * 40 + 1, {{}}), ts.assign(n * 40 + 1, 0);
    size_t bi = 0, ii = 0, ti = 0;
    for (auto& w : ws) {{
        w.dstBinding = (uint32_t)(r() % 64), w.descriptorType = (uint32_t)(r() % 11), w.descriptorCount = (uint32_t)(r() % 40);
        const int kinds = (int)(r() % 8);   // (which of the three pointers are set: words_append takes the first set)
        for (uint32_t k = 0; k < w.descriptorCount; k++) {{
            bs[bi + k] = {{r(), r(), r()}};
            is[ii + k] = {{r(), r(), (int)(r() % 3 == 0 ? 1 : r() % 8)}};
            ts[ti + k] = r();
        }}
        if (kinds & 1) w.pBufferInfo = &bs[bi];
        if (kinds & 2) w.pImageInfo = &is[ii];
        if (kinds & 4) w.pTexelBufferView = &ts[ti];
        bi += w.descriptorCount, ii += w.descriptorCount, ti += w.descriptorCount;
    }}
}}
int main() {{
    {{   // ((Triforce) RX_VK_PUSH_WORDS_BULK: words_store_all's words and offsets are words_append's, bit for bit)
        std::mt19937_64 r(1208);
        std::vector<VkWriteDescriptorSet> ws;
        std::vector<VkDescriptorBufferInfo> bs;
        std::vector<VkDescriptorImageInfo> is;
        std::vector<VkBufferView> ts;
        std::vector<uint64_t> ref, got{{7, 7, 7}};   // (leftover words: sized anew)
        std::vector<uint32_t> ref_at, got_at{{9}};
        for (int round = 0; round < 20000; round++) {{
            random_push(r, ws, bs, is, ts);
            ref.clear(), ref_at.clear();
            for (const auto& w : ws) {{
                ref_at.push_back((uint32_t)ref.size()), words_append(w, ref);
                std::vector<uint64_t> one;
                words_append(w, one);
                CHECK(one.size() == words_of(w));
            }}
            words_store_all(ws.data(), ws.size(), got, got_at);
            CHECK(got == ref && got_at == ref_at);
            g_mode = round % 3;   // (the three modes, flipped between pushes: the same words each way)
            pushed_words_store(got, got_at, ws);
            CHECK(got == ref && got_at == ref_at);
        }}
        CHECK(push_words_mismatches.load() == 0 && push_words_checks.load() > 6000 && logged == 0);
    }}
    VkDescriptorBufferInfo b[2] = {{{{1, 2, 3}}, {{4, 5, 6}}}};
    VkDescriptorImageInfo i[1] = {{{{7, 8, 1}}}};
    VkBufferView t[1] = {{9}};
    VkWriteDescriptorSet w[3] = {{}};
    w[0].dstBinding = 0, w[0].descriptorCount = 2, w[0].descriptorType = 6, w[0].pBufferInfo = b;
    w[1].dstBinding = 1, w[1].descriptorCount = 1, w[1].descriptorType = 1, w[1].pImageInfo = i;
    w[2].dstBinding = 2, w[2].descriptorCount = 1, w[2].descriptorType = 4, w[2].pTexelBufferView = t;
    std::vector<uint64_t> words, old_words, one;
    std::vector<uint32_t> at;
    for (auto& x : w) at.push_back((uint32_t)words.size()), words_append(x, words);
    for (auto& x : w) write_words(x, one), old_words.insert(old_words.end(), one.begin(), one.end());
    CHECK(words == old_words);                       // (the same words as the vector of vectors held)
    CHECK(at.size() == 3 && at[1] == 7 && at[2] == 10 && words.size() == 12);
    const uint64_t* e = words.data();
    auto same = [&](int k) {{ return words_same_store(w[k], words.data() + at[k], e + (k < 2 ? at[k + 1] : words.size())); }};
    for (int k = 0; k < 3; k++) CHECK(same(k) == 1);
    b[1].range = 60;                                 // (a buffer range changed: that write only)
    CHECK(same(0) == 0);
    CHECK(same(0) == 1);                             // (and kept: the same again)
    CHECK(same(1) == 1 && same(2) == 1);
    i[0].imageView = 80;
    CHECK(same(1) == 0 && same(1) == 1);
    i[0].imageLayout = 4;                            // ((Triforce, 12-05) the same view in another layout: pushed again)
    CHECK(same(1) == 0 && same(1) == 1);
    i[0].imageLayout = 1;
    CHECK(same(1) == 0 && same(1) == 1);
    t[0] = 90;
    CHECK(same(2) == 0 && same(2) == 1);
    CHECK(words[at[0] + 6] == 60 && words[at[1] + 2] == 80 && words[at[2] + 1] == 90 && words.size() == 12);
    w[0].descriptorCount = 1;                        // (a write that is not the one the words were made for: refused, nothing touched)
    const std::vector<uint64_t> before = words;
    CHECK(same(0) == -1 && words == before);
    std::printf("PASS: pushed descriptors are compared and kept in one vector\\n");
}}
'''
    with tempfile.TemporaryDirectory(prefix="push-state-") as tmp:
        cpp = Path(tmp) / "fixture.cpp"
        exe = Path(tmp) / "fixture"
        cpp.write_text(fixture, encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", str(cpp), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
