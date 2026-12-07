"""Compile the actual Vulkan capture callback; boot vblanks must not invent images.

Vita3K DisplayFrameInfo initially has no base, size or pitch. A managed vblank
waits for the render attempt to finish while guest execution is fenced. Waiting
for an image in that state prevents the guest from creating its first surface.
"""
from pathlib import Path
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root / 'host/emucap_vita3k.cpp').read_text()
start = source.index('void emucap_vita3k_capture_vulkan(')
end = source.index('\nvoid emucap_vita3k_start(', start)
harness = r'''
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>
struct DisplayState {
    std::mutex display_info_mutex;
    struct { uintptr_t base = 0; } next_rendered_frame;
};
namespace renderer {
enum class Backend { Vulkan, OpenGL };
struct State {
    Backend current_backend = Backend::Vulkan;
    uint32_t width = 0, height = 0;
    std::vector<uint32_t> pixels;
    unsigned calls = 0;
    std::vector<uint32_t> dump_frame(DisplayState&,uint32_t& w,uint32_t& h) {
        ++calls; w=width; h=height; return pixels;
    }
};
}
static bool g_producer = true;
static std::mutex g_frame_mutex;
static std::condition_variable g_frame_cv;
struct Image { uint32_t width=0,height=0; std::vector<uint8_t> rgb; };
static Image g_frame;
static std::atomic<uint64_t> g_presented{0};
static uint64_t g_capture_complete=0;
static thread_local uint64_t g_capture_ticket=0;
'''
harness += source[start:end]
harness += r'''
static void require(bool condition,const char* message) {
    if(!condition) { std::fprintf(stderr,"FAIL: %s\n",message); std::exit(1); }
}
int main() {
    DisplayState display;
    renderer::State state;
    g_capture_ticket=4; g_capture_complete=3;
    emucap_vita3k_capture_vulkan(state,display);
    require(g_capture_complete==4,"initial no-framebuffer render attempt never acknowledges the fenced vblank");
    require(g_presented==0 && g_frame.rgb.empty(),"boot acknowledgement must not publish a fabricated image");
    require(state.calls==0,"absent guest framebuffer must not request Vulkan surface readback");

    g_frame.width=1; g_frame.height=1; g_frame.rgb={8,9,10};
    g_presented=7; g_capture_ticket=5;
    emucap_vita3k_capture_vulkan(state,display);
    require(g_capture_complete==5 && g_presented==7 && g_frame.rgb==std::vector<uint8_t>({8,9,10}),
        "no framebuffer must preserve the previous real image and presentation count");

    display.next_rendered_frame.base=0x1000;
    g_capture_ticket=6;
    emucap_vita3k_capture_vulkan(state,display);
    require(g_capture_complete==5 && g_presented==7,"invalid existing surface must not acknowledge successful readback");
    state.width=2; state.height=1; state.pixels.resize(2);
    const uint8_t rgba[]={17,34,51,68,85,102,119,136};
    std::memcpy(state.pixels.data(),rgba,sizeof rgba);
    emucap_vita3k_capture_vulkan(state,display);
    require(g_capture_complete==6 && g_presented==8 && g_frame.width==2 && g_frame.height==1,
        "real surface must publish its own dimensions and presentation exactly once");
    require(g_frame.rgb==std::vector<uint8_t>({17,34,51,85,102,119}),"real RGBA readback must retain RGB bytes");
    state.current_backend=renderer::Backend::OpenGL; g_capture_ticket=7;
    emucap_vita3k_capture_vulkan(state,display);
    require(g_capture_complete==6 && g_presented==8,"OpenGL must keep its separate capture path");
    state.current_backend=renderer::Backend::Vulkan; g_producer=false;
    emucap_vita3k_capture_vulkan(state,display);
    require(g_capture_complete==6 && g_presented==8,"unmanaged invocation must remain inert");
    std::puts("PASS: actual Vulkan callback separates no-surface render acknowledgement from real image publication");
}
'''
with tempfile.TemporaryDirectory() as temporary:
    directory = Path(temporary)
    (directory / 'capture.cpp').write_text(harness)
    subprocess.run(['c++','-std=c++17','-Wall','-Wextra','-Werror',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all',
                    str(directory/'capture.cpp'),'-o',str(directory/'capture')],check=True)
    subprocess.run([str(directory/'capture')],check=True,
                   env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
