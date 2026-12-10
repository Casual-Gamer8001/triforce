// prepare_threads::count (gpu/vk/prepare_threads.h): the workers of the shader preparation before the title.
// tests/test_prepare_threads.py
#include "../gpu/vk/prepare_threads.h"

#include <cstdio>
#include <cstdlib>
#include <string>

static int failures = 0;
static void expect(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        failures++;
    }
}

int main() {
    const uint64_t GB = 1ull << 30;
    using prepare_threads::count;
    using prepare_threads::half;
    // (what it was: half the processors, 1 to 32)
    expect(half(1) == 1 && half(2) == 1 && half(12) == 6 && half(24) == 12 && half(64) == 32 && half(128) == 32, "half, as before");
    // (a player's PC: normal priority, RAM free at the start)
    expect(count(12, 24 * GB, false, 0) == 9, "12 processors, 24 GB free: three quarters, 9");
    expect(count(24, 26 * GB, false, 0) == 18, "24 processors, 26 GB free: three quarters, 18");
    expect(count(8, 16 * GB, false, 0) == 6 && count(4, 16 * GB, false, 0) == 3, "8 and 4 processors: 6 and 3");
    expect(count(1, 8 * GB, false, 0) == 1 && count(2, 8 * GB, false, 0) == 2, "one and two processors");
    expect(count(128, 256 * GB, false, 0) == 64 && count(64, 256 * GB, false, 0) == 48, "64 at most; 64 processors: 48");
    // (1 GB free a worker past half)
    expect(count(24, 16 * GB, false, 0) == 16, "24 processors, 16 GB free: 16");
    expect(count(32, 11 * GB, false, 0) == 16, "32 processors, 11 GB free: half, 16, not fewer");
    expect(count(16, 9 * GB + GB / 2, false, 0) == 9, "16 processors, 9.5 GB free: 9");
    expect(count(16, 3 * GB, false, 0) == 8 && count(16, GB / 2, false, 0) == 8, "little RAM free: half, as before, never fewer");
    for (unsigned cpus = 1; cpus <= 256; cpus++)
        for (uint64_t ram = 0; ram <= 80 * GB; ram += GB / 2) {
            const unsigned n = count(cpus, ram, false, 0);
            if (n < half(cpus) || n > cpus || n > 64 || (n > half(cpus) && (uint64_t)n * GB > ram)) {
                std::printf("FAIL: %u processors, %llu MB free: %u workers\n", cpus, (unsigned long long)(ram >> 20), n);
                failures++;
            }
        }
    // ((Triforce, 12-03) AMD's Windows driver: 512 MB free a worker past half (kRamAWorkerLlpc). The Ally X: 16 processors,
    // 7-8.4 GB free at an update's start: 12 workers, where 1 GB a worker gave 8)
    const uint64_t llpc = prepare_threads::kRamAWorkerLlpc;
    expect(llpc == 512ull << 20, "kRamAWorkerLlpc: 512 MB");
    expect(count(16, 7 * GB, false, 0, llpc) == 12 && count(16, 7 * GB, false, 0) == 8, "the Ally X at 7 GB free: 12 on LLPC, 8 otherwise");
    expect(count(16, 5 * GB, false, 0, llpc) == 10 && count(16, 3 * GB, false, 0, llpc) == 8, "LLPC: 512 MB a worker past half, never fewer than half");
    expect(count(24, 64 * GB, true, 0, llpc) == 12 && count(24, 2 * GB, false, 20, llpc) == 20 && count(24, 0, false, 0, llpc) == 12,
           "LLPC: above normal, the switch and RAM not known as before");
    expect(count(16, 7 * GB, false, 0, 0) == count(16, 7 * GB, false, 0, 1), "a per-worker of 0 is taken as 1 byte, no division by 0");
    for (unsigned cpus = 1; cpus <= 64; cpus++)
        for (uint64_t ram = 0; ram <= 40 * GB; ram += GB / 4) {
            const unsigned n = count(cpus, ram, false, 0, llpc);
            if (n < half(cpus) || n > prepare_threads::three_quarters(cpus) || (n > half(cpus) && (uint64_t)n * llpc > ram)) {
                std::printf("FAIL: LLPC, %u processors, %llu MB free: %u workers\n", cpus, (unsigned long long)(ram >> 20), n);
                failures++;
            }
        }
    // (the RAM not known: as before)
    expect(count(24, 0, false, 0) == 12, "RAM not known: half");
    // (a process started above normal priority, a lab run at High: half, as before, whatever the RAM)
    expect(count(24, 64 * GB, true, 0) == 12 && count(8, 64 * GB, true, 0) == 4, "above normal priority: half");
    // (RX_VK_PREPARE_THREADS)
    expect(count(24, 2 * GB, true, 20) == 20, "the switch decides, whatever the RAM and the priority");
    expect(count(4, 64 * GB, false, 1) == 1, "the switch: one");
    expect(count(8, 64 * GB, false, 1000) == 64, "the switch: 64 at most");
    expect(count(24, 26 * GB, false, -3) == 18 && count(24, 26 * GB, false, 0) == 18, "the switch not set, or not a count: the rule");
    // (the translation pass on AMD's Windows driver for RDNA 1 and 2: kAmdOlderMost at most, fewer where count gives fewer;
    // other drivers and the switch: count's number)
    using prepare_threads::translate;
    const unsigned most = prepare_threads::kAmdOlderMost;
    expect(translate(count(24, 26 * GB, false, 0), true, false) == most, "AMD's older driver, 24 processors: the cap");
    expect(translate(count(24, 64 * GB, true, 0), true, false) == most, "AMD's older driver, above normal: the cap over half");
    expect(translate(count(4, 64 * GB, false, 0), true, false) == count(4, 64 * GB, false, 0) && translate(2, true, false) == 2, "AMD's older driver, few processors: count's");
    expect(translate(count(24, 26 * GB, false, 20), true, true) == 20, "AMD's older driver: the switch still decides");
    expect(translate(count(24, 26 * GB, false, 0), false, false) == 18, "other drivers: count's");
    // ((Triforce) the process heap's signature: the segment heap's, the NT heap's, anything else not known)
    expect(prepare_threads::segment_heap(0xDDEEDDEEu) && !prepare_threads::segment_heap(0xFFEEFFEEu) && !prepare_threads::segment_heap(0),
           "segment_heap: the segment heap's signature only");
    expect(std::string(prepare_threads::heap_name(0xDDEEDDEEu)) == "segment" && std::string(prepare_threads::heap_name(0xFFEEFFEEu)) == "NT" &&
           std::string(prepare_threads::heap_name(0x12345678u)) == "not known", "heap_name");
    if (failures) return EXIT_FAILURE;
    std::printf("prepare threads: all checks passed\n");
    return EXIT_SUCCESS;
}
