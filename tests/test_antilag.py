"""AMD Anti-Lag 2 (gpu/vk/vk_antilag.cpp): compiles its actual frame calls against the Vulkan headers with a recording
vkAntiLagUpdateAMD, and checks that the device and the present path call them. No GPU or driver required.

((Triforce) The driver is called with the lock let go: the input stage's call is the driver's wait until the frame should
start, and frame generation's display thread, giving a set's present stage, waited for that whole sleep. The recording
driver gives a display thread's present stage from inside the input stage's call: with the lock held there it never returns.
Turning off is told once, after the calls that are out.)

python -I -B tests/test_antilag.py --headers <Vulkan-Headers/include> [--cxx g++]
"""
import argparse
from pathlib import Path
import subprocess
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]

ROOT = Path(__file__).resolve().parents[1]
p = argparse.ArgumentParser(description=__doc__)
p.add_argument("--headers", type=Path, required=True)
p.add_argument("--cxx", default="g++")
a = p.parse_args()
source = (ROOT / "gpu" / "vk" / "vk_antilag.cpp").read_text(encoding="utf-8")


def block(text, marker):
    """From marker to the brace closing its first one"""
    start = text.index(marker)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


# the wiring: the device asks for the extension and its feature, the present gives the present stage before
# vkQueuePresentKHR, and the input stage comes after the present (with Reflex's sleep)
main = (ROOT / "gpu" / "vk" / "vk_main.cpp").read_text(encoding="utf-8")
for call in ("antilag_device_extensions(want, exts);", "antilag_device_features(tail);", "antilag_device_created();"):
    if call not in main:
        raise SystemExit("vk_main.cpp no longer calls " + call)
if main.index("antilag_device_features(tail);") > main.index("vkGetPhysicalDeviceFeatures2(dev.physical, &f);"):
    raise SystemExit("vk_main.cpp: Anti-Lag 2's feature joins the chain after the features were queried")
replay = (ROOT / "gpu" / "vk" / "vk_replay.cpp").read_text(encoding="utf-8")
# ((Triforce) the present's last step is present_out, on the presenting thread or the present thread: RX_VK_PRESENT_THREAD,
# which stays off while Anti-Lag 2 gives its stages, as its present stage would come after the next frame's input stage.
# (Triforce, 12-03) Unless RX_VK_ANTILAG_THREAD=1: the presenting thread then takes the frame's index at the hand-over and the
# present thread gives that one)
present = block(replay, "static void present_out(const PresentOut& o, std::unique_lock<QueueMutex>& qk, bool on_thread) {")
if "antilag_present();" not in present or present.index("antilag_present();") > present.index("vkQueuePresentKHR("):
    raise SystemExit("present_out: Anti-Lag 2's present stage is not given before vkQueuePresentKHR")
wanted_src = block(replay, "bool present_thread_wanted() {")
if ('present_thread_antilag_off(getenv("RX_VK_ANTILAG_THREAD"))' not in wanted_src
        or "antilag_off && antilag_running()" not in wanted_src):
    raise SystemExit("vk_replay.cpp: the present thread does not stay off while Anti-Lag 2 runs (unless RX_VK_ANTILAG_THREAD=1)")
if "uint64_t antilag = 0;" not in block(replay, "struct PresentOut {"):
    raise SystemExit("vk_replay.cpp: a present handed to the present thread carries no Anti-Lag 2 frame index")
image = block(replay, "void present_image(VkImage src, uint32_t sw, uint32_t sh, const int crop[4], VkImageView view) {")
if "dev.swap_generation, f.done, antilag_frame()};" not in image:
    raise SystemExit("present_image: the frame's Anti-Lag 2 index is not taken at the hand-over")
thread_main = block(replay, "void present_thread_main() {")
if ("antilag_present_frame = o.antilag;" not in thread_main
        or thread_main.index("antilag_present_frame = o.antilag;") > thread_main.index("present_out(o, qk, true);")):
    raise SystemExit("present_thread_main: the present stage is not the handed-over frame's")
if "reflex_sleep(); antilag_input();" not in block(replay, "void do_present("):
    raise SystemExit("do_present: Anti-Lag 2's input stage is not given after the present")

functions = "\n".join(block(source, m) + (";" if m.startswith("struct") else "") for m in (
    "struct AntiLag {", "AntiLag& al()", "void update(", "bool on()", "bool take_off()", "void send_off()", "void stage(",
    "uint64_t antilag_frame()", "void antilag_present()", "void antilag_input()", "bool antilag_running()"))
fixture = r'''
#include <vulkan/vulkan_core.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>
struct {VkDevice device=VK_NULL_HANDLE;} dev;
int want=1;
bool wanted(){return want>0;}
template<class... T> void logf(const char*,T...){}
constexpr uint64_t kAntiLagThisFrame = ~0ull;
thread_local uint64_t antilag_present_frame = kAntiLagThisFrame;
void antilag_present();
struct Call{VkAntiLagModeAMD mode;int stage;uint64_t frame;};
std::vector<Call> calls;
uint64_t inside_input=0;   // (a display thread's present stage for this frame, given from inside the input stage's call)
void VKAPI_CALL record(VkDevice,const VkAntiLagDataAMD* d){
    calls.push_back({d->mode,d->pPresentationInfo?(int)d->pPresentationInfo->stage:-1,
                     d->pPresentationInfo?d->pPresentationInfo->frameIndex:0});
    if(inside_input&&d->pPresentationInfo&&d->pPresentationInfo->stage==VK_ANTI_LAG_STAGE_INPUT_AMD){
        const uint64_t f=inside_input;inside_input=0;
        antilag_present_frame=f;antilag_present();antilag_present_frame=kAntiLagThisFrame;
    }
}
''' + functions + r'''
#define CHECK(c) do{if(!(c)){std::printf("FAIL line %d: %s\n",__LINE__,#c);return 1;}}while(0)
/// ((Triforce, 12-03) A present on a thread of its own (the present thread with RX_VK_ANTILAG_THREAD=1) with this frame index
void present_on_thread(uint64_t frame, int times=1){
    std::thread([=]{antilag_present_frame=frame;for(int i=0;i<times;i++)antilag_present();}).join();
}
int main(){
    // not available: nothing is ever called
    antilag_input();antilag_present();CHECK(calls.empty());
    al().ready=true;al().update=record;
    // a present before the first input stage gives nothing
    antilag_present();CHECK(calls.empty());
    // a frame: its input stage, then its present stage, with one index, mode On
    CHECK(antilag_running());   // ((Triforce) the present thread stays off from here)
    antilag_input();antilag_present();
    CHECK(calls.size()==2&&calls[0].stage==VK_ANTI_LAG_STAGE_INPUT_AMD&&calls[1].stage==VK_ANTI_LAG_STAGE_PRESENT_AMD);
    CHECK(calls[0].frame==calls[1].frame&&calls[0].mode==VK_ANTI_LAG_MODE_ON_AMD&&calls[1].mode==VK_ANTI_LAG_MODE_ON_AMD);
    antilag_input();CHECK(calls.size()==3&&calls[2].frame==calls[0].frame+1);
    const uint64_t f2=calls[2].frame;
    CHECK(antilag_frame()==f2);   // (frame generation's set made now: this frame)
    // ((Triforce) a display thread's present stage for the frame before, given while the input stage's call is out: not
    // waiting for it (with the lock held there, this never returned), and given once
    calls.clear();inside_input=f2;antilag_input();
    CHECK(calls.size()==2&&calls[0].stage==VK_ANTI_LAG_STAGE_INPUT_AMD&&calls[0].frame==f2+1);
    CHECK(calls[1].stage==VK_ANTI_LAG_STAGE_PRESENT_AMD&&calls[1].frame==f2);
    antilag_present_frame=f2;antilag_present();antilag_present_frame=kAntiLagThisFrame;CHECK(calls.size()==2);
    antilag_present_frame=0;antilag_present();antilag_present_frame=kAntiLagThisFrame;CHECK(calls.size()==2);   // (a made frame)
    antilag_present();CHECK(calls.size()==3&&calls[2].frame==f2+1);   // (the game's own present: its frame)
    // ((Triforce, 12-03) the present thread (RX_VK_ANTILAG_THREAD=1): the frame's index taken at the hand-over, the next
    // frame's input stage given before the thread presents; the present stage is the handed-over frame's, once; 0 none
    calls.clear();
    const uint64_t handed=antilag_frame();CHECK(handed==f2+1);
    antilag_input();
    present_on_thread(handed,2);
    CHECK(calls.size()==2&&calls[0].stage==VK_ANTI_LAG_STAGE_INPUT_AMD&&calls[0].frame==f2+2);
    CHECK(calls[1].stage==VK_ANTI_LAG_STAGE_PRESENT_AMD&&calls[1].frame==handed&&calls[1].mode==VK_ANTI_LAG_MODE_ON_AMD);
    calls.clear();present_on_thread(0);CHECK(calls.empty());
    // (a frame handed over before the row went off and on again: none)
    const uint64_t before_change=antilag_frame();
    want=0;antilag_input();want=1;antilag_input();
    calls.clear();present_on_thread(before_change);CHECK(calls.empty());
    antilag_present();CHECK(calls.size()==1&&calls[0].stage==VK_ANTI_LAG_STAGE_PRESENT_AMD);
    // the row off and on again: Off once, and the present waits for an input stage
    calls.clear();want=0;antilag_input();CHECK(calls.size()==1&&calls[0].mode==VK_ANTI_LAG_MODE_OFF_AMD&&calls[0].stage==-1);
    calls.clear();want=1;antilag_present();CHECK(calls.empty());
    antilag_input();antilag_present();CHECK(calls.size()==2&&calls[1].stage==VK_ANTI_LAG_STAGE_PRESENT_AMD);
    // the row off: Off once, then nothing
    calls.clear();want=0;antilag_input();antilag_present();antilag_input();
    CHECK(calls.size()==1&&calls[0].mode==VK_ANTI_LAG_MODE_OFF_AMD);
    CHECK(!antilag_running());
    std::puts("PASS: Anti-Lag 2's stages in order with one index a frame, the present thread's its handed-over frame's, "
              "Off told once, nothing while off");
}
'''
with tempfile.TemporaryDirectory(prefix="antilag-") as tmp:
    cpp, exe = Path(tmp) / "fixture.cpp", Path(tmp) / "fixture.exe"
    cpp.write_text(fixture, encoding="utf-8")
    subprocess.run([a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
                    "-pthread", "-I" + str(a.headers), str(cpp), "-o", str(exe)], check=True)
    raise SystemExit(subprocess.run([str(exe)]).returncode)
