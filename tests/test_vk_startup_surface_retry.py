"""The window's first swapchain is tried again when the surface-capabilities query answers VK_ERROR_UNKNOWN for a moment
(gpu/vk/vk_main.cpp create_startup_swapchain).

AMD's Windows driver can answer vkGetPhysicalDeviceSurfaceCapabilitiesKHR, asked right after the window and its surface
are made, with VK_ERROR_UNKNOWN (-13): start() failed on it, and the game closed at its start. On that answer alone the
start lets the surface go, waits 50 ms, makes it again for the window (open_window_surface: the window's size, its surface,
the presents' queue) and tries again, 3 times at most. Any other failure fails at once, as before; a window with no size by
then gets no chain; a resize in the wait is taken.

create_startup_swapchain is cut from vk_main.cpp with tests/srccut.py and run against stand-ins for create_swapchain (a
script of the query's answers), the surface's calls and the window's size. The source checks hold create_swapchain to
noting its query's answer and start() to the helper on Windows. No GPU.

python -I -B tests/test_vk_startup_surface_retry.py [--cxx clang++]
"""
import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves tests/ off sys.path)
from srccut import block   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r'''
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>

using VkResult = int;
using VkSurfaceKHR = uint64_t;
constexpr VkSurfaceKHR VK_NULL_HANDLE = 0;
constexpr VkResult VK_SUCCESS = 0;
constexpr VkResult VK_ERROR_INITIALIZATION_FAILED = -3;
constexpr VkResult VK_ERROR_UNKNOWN = -13;

struct Device { int instance = 1; VkSurfaceKHR surface = VK_NULL_HANDLE; } dev;
VkResult last_surface_caps_result = VK_SUCCESS;
template <class... T> void logf(const char*, T...) {}

// (the case's script: what each create_swapchain's query answers; the window's size; whether the surface can be made)
std::vector<VkResult> script;
size_t calls = 0;
int destroyed = 0, opened = 0;
bool open_fails = false;
uint32_t client_w = 1920, client_h = 1080;
std::vector<uint32_t> widths;
VkSurfaceKHR next_surface = 100;

bool create_swapchain(uint32_t width, uint32_t height) {
    last_surface_caps_result = VK_SUCCESS;
    widths.push_back(width);
    (void)height;
    if (!dev.surface) return false;
    last_surface_caps_result = calls < script.size() ? script[calls] : VK_SUCCESS;
    calls++;
    return last_surface_caps_result == VK_SUCCESS;
}
void vkDestroySurfaceKHR(int, VkSurfaceKHR surface, const void*) { if (surface == dev.surface) destroyed++; }
bool open_window_surface(bool) {
    if (open_fails || !client_w || !client_h) return false;
    dev.surface = next_surface++;
    opened++;
    return true;
}
void window_size(uint32_t* w, uint32_t* h) { *w = client_w, *h = client_h; }

/* HELPER */

int problems = 0;
void reset(std::vector<VkResult> s) {
    script = s, calls = 0, destroyed = 0, opened = 0, open_fails = false, client_w = 1920, client_h = 1080;
    widths.clear();
    dev.surface = next_surface++;
}
#define CHECK(name, x) do { if (!(x)) { problems++; std::printf("FAIL %s: %s\n", name, #x); } } while (0)

int main() {
    reset({VK_SUCCESS});
    CHECK("made at once", create_startup_swapchain(1920, 1080) && calls == 1 && destroyed == 0 && opened == 0);
    reset({VK_ERROR_UNKNOWN, VK_SUCCESS});
    auto t0 = std::chrono::steady_clock::now();
    CHECK("a moment's VK_ERROR_UNKNOWN: the surface made again, made", create_startup_swapchain(1920, 1080) && calls == 2 &&
          destroyed == 1 && opened == 1);
    CHECK("50 ms between", std::chrono::steady_clock::now() - t0 >= std::chrono::milliseconds(45));
    reset({VK_ERROR_UNKNOWN, VK_ERROR_UNKNOWN, VK_ERROR_UNKNOWN, VK_SUCCESS});
    CHECK("three of them: made at the fourth", create_startup_swapchain(1920, 1080) && calls == 4 && opened == 3);
    reset({VK_ERROR_UNKNOWN, VK_ERROR_UNKNOWN, VK_ERROR_UNKNOWN, VK_ERROR_UNKNOWN, VK_SUCCESS});
    CHECK("four: fails, as before, after 3 tries again", !create_startup_swapchain(1920, 1080) && calls == 4 && opened == 3);
    reset({VK_ERROR_INITIALIZATION_FAILED, VK_SUCCESS});
    CHECK("another failure: fails at once", !create_startup_swapchain(1920, 1080) && calls == 1 && destroyed == 0 && opened == 0);
    reset({VK_ERROR_UNKNOWN, VK_SUCCESS});
    open_fails = true;
    CHECK("the surface not made again: fails", !create_startup_swapchain(1920, 1080) && calls == 1 && destroyed == 1);
    reset({VK_ERROR_UNKNOWN, VK_SUCCESS});
    client_w = client_h = 0;
    CHECK("minimized in the wait: no chain", !create_startup_swapchain(1920, 1080) && calls == 1);
    reset({VK_ERROR_UNKNOWN, VK_SUCCESS});
    client_w = 2560, client_h = 1440;
    CHECK("resized in the wait: the new size", create_startup_swapchain(1920, 1080) && widths.size() == 2 && widths[0] == 1920 &&
          widths[1] == 2560);
    if (problems) return 1;
    std::puts("ok");
    return 0;
}
'''


def source_problems(main):
    problems = []
    head = "bool create_swapchain(uint32_t width, uint32_t height) {"
    chain = block(main, head)
    if not chain[len(head):].lstrip().startswith("last_surface_caps_result = VK_SUCCESS;"):
        problems.append("create_swapchain does not clear the last query's answer first")
    query = "VkResult result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(dev.physical, dev.surface, &caps);\n    last_surface_caps_result = result;"
    if query not in chain:
        problems.append("create_swapchain does not note its surface-capabilities query's answer")
    start = block(main, "int start(void* hwnd) {")
    win = start[start.index("#ifdef _WIN32"):start.index("#else")]
    if "if (!create_startup_swapchain(" not in win or "if (!create_swapchain(" in win:
        problems.append("start() on Windows does not make its first chain by create_startup_swapchain")
    at = main.index("bool create_startup_swapchain(")
    if main.rfind("#ifdef _WIN32", 0, at) < main.rfind("#endif", 0, at):
        problems.append("create_startup_swapchain is not Windows-only")
    return problems


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="clang++")
    a = p.parse_args()
    source = (ROOT / "gpu/vk/vk_main.cpp").read_text(encoding="utf-8")
    problems = source_problems(source)
    for problem in problems:
        print("FAIL source:", problem)
    fixture = FIXTURE.replace("/* HELPER */", block(source, "bool create_startup_swapchain(uint32_t width, uint32_t height) {"))
    with tempfile.TemporaryDirectory(prefix="startup-surface-") as temp:
        cpp, exe = Path(temp) / "retry.cpp", Path(temp) / "retry.exe"
        cpp.write_text(fixture, encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-pthread", str(cpp), "-o", str(exe)], check=True)
        if subprocess.run([str(exe)], timeout=60).returncode:
            problems.append("the retry")
    if problems:
        sys.exit("FAILED: " + ", ".join(problems))
    print("PASS: a moment's VK_ERROR_UNKNOWN at the first surface query is tried again (3 x 50 ms, the surface made again); "
          "any other failure fails at once, as before")


if __name__ == "__main__":
    main()
