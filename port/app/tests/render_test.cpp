// The render test of port/app (docs/app-render.md, "The tests"): the host program's setup, our renderer on a window that
// is never shown, and the calls of the game's Direct3D library, from a host thread of the kernel state. Nothing else of
// the game runs. The test makes a device. Each frame clears the back buffer to another colour, resolves it into the front
// buffer and presents it, once straight and once by a recorded command buffer. The front buffer is then read back from
// the graphics card. The device's first state, the fences with all that waits for one, the times of the card, the call at
// each refresh of the screen and the game's own frame limit are looked at on the way.
//
// app_build.py test builds it as the host test and runs it after that one.
//
//   render_test <folder of default.xex>
//
// BF_RENDER_TEST_COSTS=1 writes what each kind of state call takes and does nothing else.
#include <bf/app/app_host.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <functional>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

#include <bf/runtime/context.h>
#include <bf/runtime/dispatch.h>
#include <bf/runtime/hook.h>
#include <rex/image_info.h>

#include "../src/bind_library.h"
#include "../src/bind_play.h"
#include "../src/bind_record.h"
#include "../src/bind_render.h"
#include "../src/bind_render_begin.h"
#include "../src/bind_render_calls.h"
#include "../src/bind_render_session.h"
#include "../src/bind_render_stack.h"
#include "../src/bind_stream.h"
#include "platform/core/memory/kernel_memory.h"
#include "platform/core/memory/native/mapped_space.h"
#include "renderer/device/src/context.h"
#include "renderer/device/src/guest.h"
#include "renderer/device/src/layout.h"
#include "renderer/draw/src/session.h"
#include "renderer/features/present/src/overlay.h"

extern const rex::PPCImageInfo PPCImageConfig;

// The hooks that tell_costs calls (../src/bind_library.cpp).
REX_EXTERN(sub_82172788);
REX_EXTERN(sub_82162FE0);
REX_EXTERN(sub_82163188);
REX_EXTERN(sub_82163328);
REX_EXTERN(sub_82163760);
REX_EXTERN(sub_82163548);
REX_EXTERN(sub_8217AD60);
REX_EXTERN(sub_8217AE38);
REX_EXTERN(sub_821644B0);
REX_EXTERN(sub_82163B88);
REX_EXTERN(sub_8217B710);
REX_EXTERN(sub_82161E38);
REX_EXTERN(sub_82161798);
REX_EXTERN(sub_821618B8);

// Whether a level loads is asked of Reborn's code (port/reborn/src/resource_release.cpp), which is not linked here.
bool level_loads_at(std::uint8_t *) { return false; }

namespace
{

using bf::app::AppHost;
using bf::device::Guest;
using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
namespace mem = bf::platform::memory;
namespace render = bf::app::render;
namespace present = bf::render::present;
namespace start = bf::loader::start;

int g_checks = 0;
int g_failed = 0;
void *g_window = nullptr;           // never shown
std::atomic<bool> g_vsync{false};   // Reborn's V-Sync

void check(bool ok, const std::string &what)
{
    ++g_checks;
    if (!ok)
    {
        ++g_failed;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

std::string hex(u32 value)
{
    char text[16];
    std::snprintf(text, sizeof(text), "%08X", value);
    return text;
}

// The library's functions and fields that the test uses (src/d3d).
constexpr u32 kSynchronize = 0x82160848;
constexpr u32 kPresent = 0x82160850;
constexpr u32 kSetSwapCallback = 0x82160FF0;
constexpr u32 kBlockUntilIdle = 0x82165D60;
constexpr u32 kInsertFence = 0x82165DE0;
constexpr u32 kInsertCallback = 0x82165EA8;
constexpr u32 kResolve = 0x821685D0;
constexpr u32 kCreateDevice = 0x8216B890;
constexpr u32 kLockRect = 0x821721E8;
constexpr u32 kUnlock = 0x821722D0;
constexpr u32 kCreateQuery = 0x821734E8;
constexpr u32 kAddRefQuery = 0x821735D0;
constexpr u32 kReleaseQuery = 0x821735E8;
constexpr u32 kIssueQuery = 0x82173830;
constexpr u32 kQueryData = 0x82173AB8;
constexpr u32 kSetRenderTarget = 0x82163C20;
constexpr u32 kSetStream = 0x821644B0;          // the device, the stream, the buffer, where it begins, the stride
constexpr u32 kSetVertexConstants = 0x8217AD60; // the device, the first, the values, how many, the groups' bits
constexpr u32 kSetPixelConstants = 0x8217AE38;
constexpr u32 kDrawVertices = 0x8217F868;       // the device, the primitive, the first, how many
constexpr u32 kBeginCommandBuffer = 0x82177190;
constexpr u32 kEndCommandBuffer = 0x82177780;
constexpr u32 kRunCommandBuffer = 0x82177CF8;
constexpr u32 kClearF = 0x8217F260;

constexpr u32 kFenceNext = 10908;
constexpr u32 kPresentInterval = 13596;
constexpr u32 kFrontBuffer = 14828;
constexpr u32 kBackBuffer = 14832;
constexpr u32 kDisplay = 21544;
constexpr u32 kTextureFetch = 28;
constexpr u32 kMainDevice = 0x820007F0; // the import of the kernel's variable

// Of the engine: its function for each refresh of the screen and what that counts, its function that notes when the card
// is done with a part of the frame, and its table of those times.
constexpr u32 kRefreshCallback = 0x822BBB40, kRefreshesCounted = 0x82AF450C;
constexpr u32 kEndOfPart = 0x82599248, kEndTimes = 0x82AF7DA8;

constexpr u32 kWidth = 1280, kHeight = 720;
constexpr u32 kFrames = 6;
constexpr u32 kClearTargetDepthStencil = 1 | 16 | 32;

// D3DFORMATs of the XDK.
constexpr u32 kColour = 0x18280186;     // A8R8G8B8
constexpr u32 kDepth = 0x2D200196;      // D24S8
constexpr u32 kFrontFormat = 0x28280106; // LE_X8R8G8B8

struct Test
{
    PPCContext &ctx;
    Guest memory;
    bf::runtime::FunctionTable &table;
    u8 *base;

    u32 call(u32 address, std::initializer_list<u64> args, double f1 = 0.0)
    {
        ctx.f1.f64 = f1;
        return u32(table.execute(ctx, address, args.begin(), args.size()));
    }
    // Memory of the console's own heap, zeroed, on 16 bytes.
    u32 take(u32 bytes)
    {
        const u32 at = AppHost::current()->space().system_heap_alloc(bytes, 16);
        AppHost::current()->space().zero(at, bytes);
        return at;
    }
    u32 colour_at(float r, float g, float b)
    {
        const u32 at = take(16);
        const float values[4] = {r, g, b, 1.0f};
        for (u32 i = 0; i < 4; ++i)
        {
            u32 bits;
            std::memcpy(&bits, &values[i], 4);
            memory.store32(at + 4 * i, bits);
        }
        return at;
    }
};

// ---- the frames ----

struct Colour
{
    float r, g, b;
};
constexpr Colour kColours[kFrames] = {{1.0f, 0.5f, 0.25f}, {0.25f, 1.0f, 0.5f}, {0.5f, 0.25f, 1.0f},
                                      {0.0f, 0.75f, 0.5f}, {0.75f, 0.0f, 1.0f}, {0.25f, 0.5f, 0.75f}};

void clear_and_resolve(Test &t, u32 device, u32 front, const Colour &colour)
{
    // The slot of a float in the registers and on the stack is passed over.
    t.call(kClearF, {device, kClearTargetDepthStencil, 0, t.colour_at(colour.r, colour.g, colour.b), 0, 0}, 1.0);
    t.call(kResolve, {device, 0, 0, front, 0, 0, 0, 0, 0, 0, 0});
}

// The colour in the middle of the front buffer, as the graphics card has it and a shader of the game reads it.
bool front_colour(Test &t, u32 front, u8 (&out)[4])
{
    const u32 address = bf::device::gpu_address(t.memory.load32(front + kTextureFetch + 4) & 0xFFFFF000u);
    const u32 swizzle = (t.memory.load32(front + kTextureFetch + 12) >> 1) & 0xFFFu;
    render::drain_program();
    std::lock_guard<std::mutex> hold(render::session_mutex());
    bf::render::draw::HostSession *const session = render::session();
    bf::render::draw::HostSession::Picture picture;
    if (!session || !session->read_resolved(address, picture) || picture.bytes_per_texel != 4)
        return false;
    const u8 *const texel =
        picture.texels.data() + 4 * (std::size_t(picture.height / 2) * picture.width + picture.width / 2);
    const bool blue_first = picture.format == VK_FORMAT_B8G8R8A8_UNORM || picture.format == VK_FORMAT_B8G8R8A8_SRGB;
    const u8 stored[8] = {texel[blue_first ? 2 : 0], texel[1], texel[blue_first ? 0 : 2], texel[3], 0, 255, 0, 0};
    for (u32 i = 0; i < 4; ++i)
        out[i] = stored[(swizzle >> (3 * i)) & 7];
    check(picture.width == u32(kWidth * session->scale() + 0.5f) && picture.height == u32(kHeight * session->scale() + 0.5f),
          "the front buffer has the render scale: " + std::to_string(picture.width) + " x " +
              std::to_string(picture.height));
    return true;
}

void check_colour(Test &t, u32 front, const Colour &colour, const std::string &what)
{
    u8 got[4] = {};
    check(front_colour(t, front, got), what + ": the front buffer can be read back");
    const int wanted[3] = {int(colour.r * 255.0f + 0.5f), int(colour.g * 255.0f + 0.5f), int(colour.b * 255.0f + 0.5f)};
    char text[128];
    std::snprintf(text, sizeof(text), ": the colour is %u %u %u, wanted %d %d %d", got[0], got[1], got[2], wanted[0],
                  wanted[1], wanted[2]);
    bool same = true;
    for (int i = 0; i < 3; ++i)
        same = same && std::abs(int(got[i]) - wanted[i]) <= 1;
    check(same, what + text);
}

// ---- the parts ----

u32 make_device(Test &t, u32 type)
{
    const u32 parameters = t.take(124), out = t.take(4);
    const auto set = [&](u32 at, u32 value) { t.memory.store32(parameters + at, value); };
    set(0, kWidth);
    set(4, kHeight);
    set(8, kColour);
    set(12, 1);
    set(36, 1); // a depth surface of its own
    set(40, kDepth);
    set(52, 1); // each frame stays one refresh of the screen
    set(64, kFrontFormat);
    const u32 result = t.call(kCreateDevice, {0, type, 0, 0, parameters, out});
    const u32 device = t.memory.load32(out);
    check(result == 0 && device, "CreateDevice of type " + std::to_string(type) + ": " + hex(result));
    return device;
}

void test_device(Test &t, u32 device)
{
    std::fprintf(stderr, "step: the device's first state\n");
    const auto word = [&](u32 at) { return t.memory.load32(device + at); };
    check(t.memory.load32(t.memory.load32(kMainDevice)) == device, "the kernel's variable names the device");
    check(word(kDisplay) == kWidth && word(kDisplay + 4) == kHeight && word(kDisplay + 8) == kWidth && word(kDisplay + 12) == 60,
          "the screen: " + std::to_string(word(kDisplay)) + " x " + std::to_string(word(kDisplay + 4)) + " at " +
              std::to_string(word(kDisplay + 12)));
    bool all = true;
    for (u32 at = 0; at < 40; at += 4)
        all = all && word(at) == 0xFFFFFFFFu;
    check(all, "everything is to be sent by the first draw");
    check(word(kFenceNext) == 3, "the first fence is " + hex(word(kFenceNext)));
}

// Waits for `done`, five seconds at most: a full PC may be slow.
bool soon(const std::function<bool()> &done)
{
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!done())
    {
        if (std::chrono::steady_clock::now() > until)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

void test_fences(Test &t, u32 device)
{
    std::fprintf(stderr, "step: the fences\n");
    const u32 before = t.memory.load32(device + kFenceNext);
    const u32 fence = t.call(kInsertFence, {device});
    const u32 next = t.memory.load32(device + kFenceNext);
    check(fence == before && next == fence + 2,
          "InsertFence gives " + hex(fence) + ", which was to come, and the next is " + hex(next));
    const u64 written = render::program_stream().written();
    t.call(kBlockUntilIdle, {device});
    check(render::played() >= written, "BlockUntilIdle: everything is played");

    // An event: asked for too early, then on its way, then done.
    const u32 query = t.call(kCreateQuery, {device, 8, 1}), data = t.take(4);
    check(query != 0, "CreateQuery");
    check(t.call(kQueryData, {query, data, 4, 0}) == 0x8876086A, "GetData before Issue");
    t.call(kIssueQuery, {query, 1});
    check(soon([&] { return t.call(kQueryData, {query, data, 4, 0}) == 0; }) && t.memory.load32(data) == 1,
          "an event is done soon after Issue, and nobody else had to make its fence");
    t.call(kIssueQuery, {query, 1});
    t.call(kInsertFence, {device});
    t.call(kBlockUntilIdle, {device});
    check(t.call(kQueryData, {query, data, 4, 0}) == 0, "after BlockUntilIdle an event is done at once");
    check(t.call(kAddRefQuery, {query}) == 2 && t.call(kReleaseQuery, {query}) == 1 && t.call(kReleaseQuery, {query}) == 0,
          "the query's references");
}

// A lock waits for the resolve into the texture, and tells where the texels are.
void test_lock(Test &t, u32 device)
{
    std::fprintf(stderr, "step: a lock\n");
    constexpr u32 kReadOnly = 0x10;
    const u32 front = t.memory.load32(device + kFrontBuffer), out = t.take(8);
    clear_and_resolve(t, device, front, kColours[2]);
    const u64 written = render::program_stream().written();
    check(render::played() < written, "the resolve waits in the stream, for nobody asked for it yet");
    t.call(kLockRect, {front, 0, out, 0, kReadOnly});
    check(render::played() >= written, "a lock waits until the resolve is played");
    check(t.memory.load32(out) == 4 * kWidth && t.memory.load32(out + 4) != 0,
          "the locked texels: " + std::to_string(t.memory.load32(out)) + " bytes a row at " + hex(t.memory.load32(out + 4)));
    t.call(kUnlock, {front, 0});
}

// The engine measures the card's parts of a frame by two functions that it wants called there.
void test_times(Test &t, u32 device)
{
    std::fprintf(stderr, "step: the times of the card's work\n");
    const u32 front = t.memory.load32(device + kFrontBuffer);
    const auto stamp = [&](u32 slot) {
        t.memory.store64(kEndTimes + 8 * slot, 0);
        t.call(kInsertCallback, {device, 0, kEndOfPart, slot});
    };
    stamp(0);
    clear_and_resolve(t, device, front, kColours[3]);
    stamp(1);
    t.call(kBlockUntilIdle, {device});
    const u64 first = t.memory.load64(kEndTimes), second = t.memory.load64(kEndTimes + 8);
    check(first != 0 && second >= first, "two times of the card, one after the other");
}

// The engine's function for each refresh of the screen, which counts them.
void test_refresh(Test &t, u32 device)
{
    std::fprintf(stderr, "step: the refresh of the screen\n");
    const u32 none = t.memory.load32(kRefreshesCounted);
    t.call(kSetSwapCallback, {device, kRefreshCallback});
    // The thread that calls it starts here, which takes a while on a PC that is busy with other programs.
    for (int i = 0; i < 500 && t.memory.load32(kRefreshesCounted) == none; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const u32 before = t.memory.load32(kRefreshesCounted);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    const u32 count = t.memory.load32(kRefreshesCounted) - before;
    check(count >= 5 && count <= 40, "refreshes in half a second: " + std::to_string(count));
    t.call(kSetSwapCallback, {device, 0});
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const u32 last = t.memory.load32(kRefreshesCounted);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    check(t.memory.load32(kRefreshesCounted) == last, "without the function nothing is counted");
}

// The game's lock at 30 frames a second: each stays two refreshes. Then none, and two frames ahead of our thread.
void test_pace(Test &t, u32 device)
{
    std::fprintf(stderr, "step: the game's own frame limit\n");
    const u32 front = t.memory.load32(device + kFrontBuffer), kept = t.memory.load32(device + kPresentInterval);
    const auto frames = [&](u32 interval, u32 count) {
        t.memory.store32(device + kPresentInterval, interval);
        t.call(kBlockUntilIdle, {device});
        const auto begun = std::chrono::steady_clock::now();
        for (u32 i = 0; i < count; ++i)
        {
            t.call(kSynchronize, {device});
            clear_and_resolve(t, device, front, kColours[i % kFrames]);
            t.call(kPresent, {device, front, 0});
        }
        t.call(kBlockUntilIdle, {device});
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count();
    };
    // Other games may fill the card meanwhile, and then every frame takes 35 to 100 ms, whatever the limit is. So the frames
    // without a limit come first, the best of three tries, and say how long the card makes everybody wait.
    double free = frames(0x80000000u, 31);
    for (int again = 0; again < 2 && free > 400.0; ++again)
        free = std::min(free, frames(0x80000000u, 31));
    const double locked = frames(2, 31);
    check(locked > 930.0 && locked < 2000.0 + 2 * free, "31 frames that stay two refreshes: " + std::to_string(int(locked)) + " ms");
    const double each = frames(1, 31);
    check(each > 430.0 && each < 1500.0 + 2 * free, "31 frames that stay one: " + std::to_string(int(each)) + " ms");
    // A limit that never goes gives 517 ms on a free card. Behind 620 the card is so full that nobody can tell.
    if (free > 620.0)
        std::fprintf(stderr, "not judged: the card is full, 31 frames without a limit took %d ms\n", int(free));
    else
        check(free < 0.8 * each, "31 frames without a limit: " + std::to_string(int(free)) + " ms");
    render::reborn_render().two_frames = [] { return true; };
    const u64 issued = render::swaps_issued();
    frames(0x80000000u, 31);
    check(render::swaps_issued() - issued == 31, "two frames ahead");
    check_colour(t, front, kColours[30 % kFrames], "the last of them");
    render::reborn_render().two_frames = nullptr;
    t.memory.store32(device + kPresentInterval, kept);
}

void test_frames(Test &t, u32 device)
{
    std::fprintf(stderr, "step: the frames\n");
    const u32 front = t.memory.load32(device + kFrontBuffer);
    check(front != 0 && t.memory.load32(device + kBackBuffer) != 0, "the device's own surfaces");
    if (!front)
        return;
    const u64 issued = render::swaps_issued(), played = render::swaps_played();
    const render::FrameCounts before = render::frame_counts();
    for (u32 i = 0; i < kFrames; ++i)
    {
        t.call(kSynchronize, {device});
        clear_and_resolve(t, device, front, kColours[i]);
        if (i == 0 || i + 1 == kFrames)
            check_colour(t, front, kColours[i], "frame " + std::to_string(i));
        t.call(kPresent, {device, front, 0});
    }
    test_fences(t, device);
    render::drain_program();
    const render::FrameCounts after = render::frame_counts();
    check(after.clears - before.clears == kFrames && after.resolves - before.resolves == kFrames,
          "clears and resolves: " + std::to_string(after.clears - before.clears) + ", " +
              std::to_string(after.resolves - before.resolves));
    check(render::swaps_issued() - issued == kFrames, "swaps: " + std::to_string(render::swaps_issued() - issued));
    check(render::swaps_played() - played == kFrames, "swaps played: " + std::to_string(render::swaps_played() - played));
    check(after.submits > before.submits, "the work was submitted");
}

// A clear and a resolve recorded by a device without hardware, then run by the main one.
void test_command_buffer(Test &t, u32 device)
{
    std::fprintf(stderr, "step: a recorded command buffer\n");
    const u32 recorder = make_device(t, 2);
    const u32 front = t.memory.load32(device + kFrontBuffer), back = t.memory.load32(device + kBackBuffer);
    if (!recorder || !front)
        return;
    const render::RecordCounts before = render::record_counts();
    const u32 buffer = t.take(256);
    // The object as the game's own function makes it: 82176F60 gives it its memory. Ours needs none.
    const Colour colour{0.5f, 0.75f, 0.0f};
    t.call(kSetRenderTarget, {recorder, 0, back});
    t.call(kBeginCommandBuffer, {recorder, buffer, 0, 0, 0, 0, 0, 0});
    clear_and_resolve(t, recorder, front, colour);
    t.call(kEndCommandBuffer, {recorder});
    check_colour(t, front, kColours[kFrames - 1], "a recorded list does nothing before it runs");
    t.call(kRunCommandBuffer, {device, buffer, 0xFFFFFFFFu});
    check_colour(t, front, colour, "the recorded list");
    const render::RecordCounts after = render::record_counts();
    check(after.kept - before.kept == 2 && after.lost == before.lost && after.unknown == before.unknown,
          "recorded calls: kept " + std::to_string(after.kept - before.kept) + ", lost " +
              std::to_string(after.lost - before.lost) + ", unknown " + std::to_string(after.unknown - before.unknown));
    t.call(kPresent, {device, front, 0});
}

// What a draw leaves out because the drawing thread has it already (BF_RENDER_SAME, bind_record.h): random constants and
// streams on the main device and in recorded lists, of few values, so that most are set again as they were. The reader
// compares all that was left out with what it has. Then a constant changes behind the writer's back, and the reader has to
// find it.
void test_left_out(Test &t, u32 device)
{
    std::fprintf(stderr, "step: what draws leave out\n");
    const u32 recorder = make_device(t, 2);
    if (!recorder)
        return;
    render::carry_same(render::Same::kCheck);
    std::mt19937 random(25);
    const auto below = [&](u32 most) { return u32(random() % most); };
    constexpr u32 kValues = 3, kVectors = 16, kRounds = 400;
    u32 values[kValues], buffers[kValues], lists[2];
    // The same in each group of four vectors, so that a group is often set again as it was, wherever its values come from.
    for (u32 v = 0; v < kValues; ++v)
    {
        values[v] = t.take(16 * kVectors);
        for (u32 i = 0; i < 4 * kVectors; ++i)
            t.memory.store32(values[v] + 4 * i, 0x3F800000u + 0x10000 * v + i % 16);
    }
    for (u32 &one : buffers)
    {
        one = t.take(64);
        t.memory.store32(one + 24, 0xA0000000u + 0x1000 * below(4));
        t.memory.store32(one + 28, 65536);
    }
    for (u32 &one : lists)
        one = t.take(256);
    u32 draws = 0;
    // A few states, then a draw. It has no shader: the reader takes its state and draws nothing.
    const auto draw = [&](u32 on)
    {
        for (u32 n = below(4); n; --n)
        {
            const u32 group = below(16), groups = 1 + below(kVectors / 4);
            if (below(3) == 0)
                t.call(kSetStream, {on, below(3), buffers[below(kValues)], 16 * below(2), 32, 0});
            else
                t.call(below(2) ? kSetVertexConstants : kSetPixelConstants,
                       {on, 4 * group, values[below(kValues)], 4 * groups, (~u64(0) << (64 - groups)) >> group});
        }
        t.call(kDrawVertices, {on, 4, 0, 3});
        ++draws;
    };
    const render::SameCounts before = render::same_counts();
    for (u32 round = 0; round < kRounds; ++round)
    {
        const u32 list = lists[below(2)];
        t.call(kBeginCommandBuffer, {recorder, list, 0, 0, 0, 0, 0, 0});
        for (u32 n = 1 + below(6); n; --n)
            draw(recorder);
        t.call(kEndCommandBuffer, {recorder});
        for (u32 n = below(5); n; --n)
            draw(device);
        t.call(kRunCommandBuffer, {device, list, 0xFFFFFFFFu});
        for (u32 n = below(8); n; --n)
            draw(device);
    }
    render::drain_program();
    const render::SameCounts after = render::same_counts();
    const std::string counted = std::to_string(draws) + " draws left out " + std::to_string(after.looked - before.looked) +
                                " groups of constants and streams, the reader did not have " +
                                std::to_string(after.wrong - before.wrong);
    std::printf("%s\n", counted.c_str());
    check(after.looked - before.looked > draws / 4 && after.wrong == before.wrong, counted);

    // Group 3 of the vertex constants goes out once, then its first word changes in the device and in what it believes sent.
    constexpr u32 kGroup = 3, kWord = bf::device::at::kVertexConstants + 64 * kGroup;
    t.call(kSetVertexConstants, {device, 4 * kGroup, values[0], 4, (u64(1) << 63) >> kGroup});
    t.call(kDrawVertices, {device, 4, 0, 3});
    render::met_device(device, t.base).state.sent.constants[16 * kGroup] ^= 1;
    t.memory.store32(device + kWord, t.memory.load32(device + kWord) ^ 1);
    t.memory.store64(device + bf::device::at::kVertexConstantsDirty, (u64(1) << 63) >> kGroup);
    t.call(kDrawVertices, {device, 4, 0, 3});
    render::drain_program();
    check(render::same_counts().wrong == after.wrong + 1, "a constant that changed behind the writer's back is found");
    render::carry_same(render::Same::kLeftOut);
}

#if defined(_WIN32)
// Present stands in the driver for a second, and the window's thread makes the overlay's frame for as long: what a PC
// that other programs fill does to us. The game goes on; before, it stood too (docs/app-render.md, "The long stops").
constexpr int kStandsFor = 1000, kLongest = 400; // milliseconds
PFN_vkQueuePresentKHR g_present = nullptr;
std::atomic<int> g_slow{0}; // presents that stand
VKAPI_ATTR VkResult VKAPI_CALL slow_present(VkQueue queue, const VkPresentInfoKHR *info)
{
    if (g_slow.load() > 0 && g_slow.fetch_sub(1) > 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(kStandsFor));
    return g_present(queue, info);
}

render::OverlayHand<int> g_hand;
int g_overlay_frame = 1;
int *g_overlay_taken = nullptr;
std::atomic<int> g_overlay_slow{0};
std::atomic<int> g_overlays{0}, g_overlays_late{0};

void ask_overlay()
{
    if (g_hand.ask())
        std::thread([] {
            if (g_overlay_slow.load() > 0 && g_overlay_slow.fetch_sub(1) > 0)
                std::this_thread::sleep_for(std::chrono::milliseconds(kStandsFor));
            g_hand.made(&g_overlay_frame);
        }).detach();
}

// A white triangle.
void draw_overlay(present::Overlay &overlay, VkCommandBuffer commands, const present::PassTarget &target)
{
    static const present::OverlayVertex corners[3] = {
        {10, 10, 0, 0, 0xFFFFFFFFu}, {90, 10, 0, 0, 0xFFFFFFFFu}, {10, 90, 0, 0, 0xFFFFFFFFu}};
    static const std::uint16_t order[3] = {0, 1, 2};
    present::OverlayCommand command;
    command.clip[2] = command.clip[3] = 100;
    command.element_count = 3;
    present::OverlayFrame frame;
    frame.display_w = float(target.width);
    frame.display_h = float(target.height);
    frame.list_count = 1;
    frame.total_vertices = frame.total_indices = 3;
    frame.lists.push_back({corners, 3, order, 3, {command}});
    overlay.draw(commands, target, frame);
    ++g_overlays;
}

void test_stops(Test &t, u32 device)
{
    std::fprintf(stderr, "step: a driver and a window's thread that stand\n");
    const u32 front = t.memory.load32(device + kFrontBuffer);
    render::drain_program();
    render::show_counts(); // the thread that shows is through with its picture
    auto &fn = render::session()->device().fn;
    g_present = fn.vkQueuePresentKHR;
    fn.vkQueuePresentKHR = slow_present;
    // The longest time that the game stood in one frame, in milliseconds.
    const auto longest = [&](u32 count, u32 slow_at, std::atomic<int> &slow) {
        double most = 0.0;
        for (u32 i = 0; i < count; ++i)
        {
            if (i == slow_at)
                slow.store(1);
            const auto begun = std::chrono::steady_clock::now();
            clear_and_resolve(t, device, front, kColours[i % kFrames]);
            t.call(kPresent, {device, front, 0});
            most = std::max(most, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count());
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return most;
    };
    for (const bool vsync : {false, true})
    {
        g_vsync.store(vsync);
        longest(5, 99, g_slow);
        render::drain_program();
        const render::ShowCounts before = render::show_counts();
        const double ms = longest(60, 10, g_slow);
        render::drain_program();
        const render::ShowCounts after = render::show_counts();
        const std::string with = vsync ? " with V-Sync" : " without V-Sync";
        // A card with one graphics queue, as AMD's and Intel's: the present and our submits share it, so the game waits for the
        // driver there, and no longer than that (docs/renderer-backend.md).
        const bool own_queue = render::session()->device().presenter.handle != VK_NULL_HANDLE;
        check(ms < (own_queue ? 0 : kStandsFor) + kLongest,
              "the game stands " + std::to_string(int(ms)) + " ms while a present stands a second" + with);
        check(after.late > before.late && after.shown > before.shown + 5,
              "pictures shown" + with + ": " + std::to_string(after.shown - before.shown) + ", late " +
                  std::to_string(after.late - before.late));
    }
    g_vsync.store(false);
    longest(5, 99, g_slow);
    render::drain_program();
    render::show_counts();
    fn.vkQueuePresentKHR = g_present;

    render::RebornRender &reborn = render::reborn_render();
    reborn.overlay_ask = ask_overlay;
    static int waited_in_vain = 0; // frames
    waited_in_vain = 0;
    reborn.overlay_build = [](std::chrono::milliseconds patience) {
        ask_overlay();
        const render::OverlayBuilt built = g_hand.take(g_overlay_taken, patience);
        g_overlays_late += built == render::OverlayBuilt::kLate;
        waited_in_vain += built == render::OverlayBuilt::kLate && patience.count() > 0;
        return built;
    };
    reborn.overlay_draw = draw_overlay;
    const double ms = longest(300, 20, g_overlay_slow); // longer than the second
    // On a full PC the window's thread begins its second late, and is through with it when these frames are over: then the new
    // overlays come a little later, but come they must.
    for (int more = 0; more < 20 && g_overlays <= 20; ++more)
        longest(30, 99, g_overlay_slow);
    render::drain_program();
    check(ms < kLongest, "the game stands " + std::to_string(int(ms)) + " ms while the window's thread stands a second");
    check(g_overlays > 20 && g_overlays_late > 3, "overlays drawn new " + std::to_string(g_overlays) + " times, the last one again " +
                                                      std::to_string(g_overlays_late) + " times");
    check(int(g_overlays_late) - waited_in_vain > 20,
          "while the window's thread stands few frames wait for it, " + std::to_string(waited_in_vain) + " of " +
              std::to_string(g_overlays_late) + " without an overlay");
    while (g_overlay_slow.load() > 0 || g_hand.take(g_overlay_taken, std::chrono::seconds(5)) == render::OverlayBuilt::kLate)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    reborn.overlay_build = nullptr;
    reborn.overlay_ask = nullptr;
    reborn.overlay_draw = nullptr;
}
#endif

// The window's size changes, V-Sync comes on and goes, the window is minimized and comes back. The swap chain follows,
// and no picture is lost but those that nobody could see.
void test_window(Test &t, u32 device)
{
#if defined(_WIN32)
    std::fprintf(stderr, "step: the window\n");
    const u32 front = t.memory.load32(device + kFrontBuffer);
    const auto frames = [&](u32 count) {
        render::drain_program(); // the counts are the drawing thread's
        const render::ShowCounts before = render::show_counts();
        for (u32 i = 0; i < count; ++i)
        {
            clear_and_resolve(t, device, front, kColours[i % kFrames]);
            t.call(kPresent, {device, front, 0});
        }
        render::drain_program();
        render::ShowCounts after = render::show_counts();
        after.shown -= before.shown;
        after.hidden -= before.hidden;
        after.no_picture -= before.no_picture;
        after.late -= before.late;
        after.rebuilt -= before.rebuilt;
        return after;
    };
    // The window's own thread takes the messages of this call, as in the game.
    const auto resize = [](int width, int height) {
        SetWindowPos(HWND(g_window), nullptr, 0, 0, width, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    };
    const auto told = [](const render::ShowCounts &c) {
        char text[192];
        std::snprintf(text, sizeof(text), ": shown %llu, late %llu, hidden %llu, without a picture %llu, %u x %u, V-Sync %d",
                      static_cast<unsigned long long>(c.shown), static_cast<unsigned long long>(c.late),
                      static_cast<unsigned long long>(c.hidden), static_cast<unsigned long long>(c.no_picture), c.width,
                      c.height, int(c.vsync));
        return std::string(text);
    };
    // On a full PC the driver may need longer than a frame waits for it: such a picture is late.
    const auto look = [&](const std::string &what, const render::ShowCounts &c, u64 shown, u64 hidden, u32 width,
                          u32 height, bool vsync) {
        check(c.shown + c.late == shown && c.hidden == hidden && c.no_picture == 0 && c.width == width && c.height == height &&
                  c.vsync == vsync,
              what + told(c));
    };
    look("the window as it was", frames(4), 4, 0, kWidth, kHeight, false);
    resize(1000, 600);
    look("a smaller window", frames(4), 4, 0, 1000, 600, false);
    g_vsync.store(true);
    look("V-Sync on", frames(6), 6, 0, 1000, 600, true);
    resize(640, 480);
    look("another size with V-Sync on", frames(6), 6, 0, 640, 480, true);
    g_vsync.store(false);
    look("V-Sync off", frames(6), 6, 0, 640, 480, false);
    resize(0, 0);
    look("a window of no size", frames(5), 0, 5, 640, 480, false);
    resize(int(kWidth), int(kHeight));
    look("the window is back", frames(4), 4, 0, kWidth, kHeight, false);
    for (int i = 0; i < 12; ++i)
    {
        resize(400 + 60 * i, 300 + 40 * i);
        g_vsync.store(i & 1);
        frames(1 + i % 3);
    }
    g_vsync.store(false);
    look("after twelve changes, one after the other", frames(4), 4, 0, 400 + 60 * 11, 300 + 40 * 11, false);
    resize(int(kWidth), int(kHeight));
    frames(2);
    check_colour(t, front, kColours[1], "the last picture after all of it");
#endif
}

// With V-Sync the pictures wait in line in front of the screen, unless the game's frames begin late (bind_render_begin.h).
void test_late_begin(Test &t, u32 device)
{
#if defined(_WIN32)
    const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
    const int nvidia = wine ? 0 : 1, radv = 0;
#else
    const int nvidia = 0, radv = 1;
#endif
    check(render::late_begin_default(VK_DRIVER_ID_NVIDIA_PROPRIETARY) == nvidia,
          "a frame begins late with NVIDIA's driver on Windows, not on Linux and not under Wine");
    check(render::late_begin_default(VK_DRIVER_ID_MESA_RADV) == radv, "and with Mesa's for AMD on Linux, not under Wine");
    for (const VkDriverId other : {VK_DRIVER_ID_AMD_PROPRIETARY, VK_DRIVER_ID_AMD_OPEN_SOURCE,
                                   VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS, VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA,
                                   VK_DRIVER_ID_MESA_NVK, VkDriverId(0)})
        check(render::late_begin_default(other) == 0, "no frame begins late with driver " + std::to_string(int(other)));
#if defined(_WIN32)
    if (!render::session()->device().features.present_wait)
        return;
    std::fprintf(stderr, "step: frames that begin late\n");
    using Clock = std::chrono::steady_clock;
    const auto in_ms = [](Clock::time_point at) {
        return std::chrono::duration<double, std::milli>(at.time_since_epoch()).count();
    };
    const u32 front = t.memory.load32(device + kFrontBuffer);
    struct Run
    {
        double a_second = 0, answer = 0; // from the beginning of a frame to its picture on the screen, ms
    };
    const auto run = [&](u32 count, std::chrono::milliseconds each) {
        constexpr u32 kLooked = 40;
        std::array<std::pair<u64, double>, kLooked> begun{};
        const auto start = Clock::now();
        for (u32 i = 0; i < count; ++i)
        {
            begun[i % kLooked] = {render::swaps_issued() + 1, in_ms(Clock::now())};
            if (each.count())
                std::this_thread::sleep_for(each);
            clear_and_resolve(t, device, front, kColours[i % kFrames]);
            t.call(kPresent, {device, front, 0});
        }
        Run r;
        r.a_second = count * 1000.0 / (in_ms(Clock::now()) - in_ms(start));
        std::vector<double> answers;
        for (const auto &[number, at] : begun)
            if (const double seen = render::begin_seen(number, std::chrono::seconds(1)); seen > 0)
                answers.push_back(seen - at);
        std::sort(answers.begin(), answers.end());
        r.answer = answers.empty() ? 0 : answers[answers.size() / 2];
        return r;
    };
    render::reborn_render().screen_rate = [] {
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        return EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode) ? double(mode.dmDisplayFrequency) : 0.0;
    };
    render::begin_noted();
    g_vsync.store(true);
    constexpr std::chrono::milliseconds kAtOnce{0};
    // BF_TEST_MORE=<n>: n times as many, to see what the rule makes of a full PC.
    const char *const more = std::getenv("BF_TEST_MORE");
    const u32 frames = 240 * std::clamp(more ? u32(std::strtoul(more, nullptr, 10)) : 1u, 1u, 60u);
    render::begin_late(0);
    const Run in_line = run(frames, kAtOnce);
    render::begin_late(2);
    const Run late = run(frames, kAtOnce);
    const render::BeginTimes known = render::begin_times();
    // Something holds the game at two refreshes for each picture for a while. The rule must not hold it there.
    const double refresh = 1000.0 / render::reborn_render().screen_rate();
    run(60, std::chrono::milliseconds(int(refresh * 1.7)));
    const Run let_go = run(240, kAtOnce);
    char text[320];
    std::snprintf(text, sizeof(text),
                  "with V-Sync a picture comes %.1f ms after its frame began at %.1f a second; begun late %.1f ms at %.1f with %u "
                  "refreshes in hand (%u pictures lost), and %.1f ms at %.1f after a slow while",
                  in_line.answer, in_line.a_second, late.answer, late.a_second, known.more, known.lost, let_go.answer,
                  let_go.a_second);
    std::fprintf(stderr, "%s\n", text);
    // A driver that says nothing of a hidden window's pictures has no answer.
    check(in_line.answer <= 0 ||
              (late.answer > 0 && late.answer < 0.7 * in_line.answer && late.a_second > 0.85 * in_line.a_second &&
               let_go.a_second > 0.8 * in_line.a_second),
          text);
    g_vsync.store(false);
    render::reborn_render().screen_rate = nullptr;
    run(5, kAtOnce);
    render::drain_program();
#endif
}

// What a draw changed of the state (bind_stream.h): the lines that differ are found and taken over, whatever changed.
void test_lines()
{
    using namespace render::stream;
    const auto carried = std::make_unique<Carried>();
    const auto now = std::make_unique<Fields>();
    u8 *const bytes = reinterpret_cast<u8 *>(now.get());
    std::vector<u8> before(sizeof(Fields));
    std::mt19937 random(1943);
    const auto same = [&] { return !std::memcmp(&carried->fields, now.get(), sizeof(Fields)); };
    for (u32 i = 0; i < sizeof(Fields); ++i)
        bytes[i] = u8(random());
    check(u32(__builtin_popcount(take_changed_lines(*carried, *now))) == kLines && same(), "the first draw takes every line");
    carried->all = false;
    check(!take_changed_lines(*carried, *now), "nothing changed");
    bool right = true;
    for (u32 round = 0; round < 50000 && right; ++round)
    {
        std::memcpy(before.data(), bytes, sizeof(Fields));
        for (u32 changes = random() % 6; changes; --changes)
        {
            // A bit, a byte, or the end of the fields.
            const u32 at = random() % 8 ? random() % u32(sizeof(Fields)) : u32(sizeof(Fields)) - 1 - random() % 16;
            bytes[at] = random() % 2 ? u8(bytes[at] ^ 1u << random() % 8) : u8(random());
        }
        u32 wanted = 0;
        for (u32 i = 0; i < sizeof(Fields); ++i)
            wanted |= bytes[i] != before[i] ? 1u << i / kLineBytes : 0u;
        right = take_changed_lines(*carried, *now) == wanted && same();
    }
    check(right, "the lines of the state that a draw changed");
}

// What a state call takes, in nanoseconds: the hook with all behind it, called as the game's code calls it.
void tell_costs(Test &t, u32 device)
{
    const u32 texture = t.memory.load32(device + kFrontBuffer), data = t.take(256 * 16), buffer = t.take(64);
    t.memory.store32(buffer + 24, 0xA0000000u);
    t.memory.store32(buffer + 28, 65536);
    struct Kind
    {
        const char *name;
        PPCFunc *hook;
        std::array<u64, 6> args; // r4 to r9
        u32 step;                // what r4 or, for a render state, r4's value goes through
    };
    const Kind kinds[] = {
        {"SetTexture", sub_82172788, {0, texture, u64(1) << 63, 0, 0, 0}, 16},
        {"MinFilter", sub_82162FE0, {0, 1, 0, 0, 0, 0}, 16},
        {"MagFilter", sub_82163188, {0, 1, 0, 0, 0, 0}, 16},
        {"MipFilter", sub_82163328, {0, 1, 0, 0, 0, 0}, 16},
        {"AddressU", sub_82163760, {0, 1, 0, 0, 0, 0}, 16},
        {"MipMapLodBias", sub_82163548, {0, 0x3F000000, 0, 0, 0, 0}, 16},
        {"SetVertexShaderConstantF, 1", sub_8217AD60, {0, data, 1, u64(1) << 63, 0, 0}, 64},
        {"SetVertexShaderConstantF, 4", sub_8217AD60, {0, data, 4, u64(1) << 63, 0, 0}, 64},
        {"SetVertexShaderConstantF, 48", sub_8217AD60, {0, data, 48, u64(0xFFF) << 52, 0, 0}, 64},
        {"SetPixelShaderConstantF, 1", sub_8217AE38, {0, data, 1, u64(1) << 63, 0, 0}, 64},
        {"SetStreamSource", sub_821644B0, {0, buffer, 0, 32, 0, 0}, 4},
        {"SetIndices", sub_82163B88, {buffer, 0, 0, 0, 0, 0}, 0},
        {"SetVertexDeclaration", sub_8217B710, {0, 0, 0, 0, 0, 0}, 0},
        {"ZEnable", sub_82161E38, {0, 0, 0, 0, 0, 0}, 2},
        {"AlphaBlendEnable", sub_82161798, {0, 0, 0, 0, 0, 0}, 2},
        {"SrcBlend", sub_821618B8, {0, 0, 0, 0, 0, 0}, 2},
    };
    constexpr u32 kCalls = 1u << 20;
    PPCContext &ctx = t.ctx;
    double all = 0;
    for (const Kind &kind : kinds)
    {
        double least = 1e9;
        for (u32 round = 0; round < 7; ++round)
        {
            const auto begun = std::chrono::steady_clock::now();
            for (u32 i = 0; i < kCalls; ++i)
            {
                ctx.r3.u64 = device;
                ctx.r4.u64 = kind.step ? i & (kind.step - 1) : kind.args[0];
                ctx.r5.u64 = kind.args[1];
                ctx.r6.u64 = kind.args[2];
                ctx.r7.u64 = kind.args[3];
                ctx.r8.u64 = kind.args[4];
                kind.hook(ctx, t.base);
            }
            const double took =
                std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - begun).count() / kCalls;
            least = std::min(least, took);
        }
        all += least;
        std::printf("%-30s %6.2f ns\n", kind.name, least);
    }
    std::printf("%-30s %6.2f ns\n", "all of them once", all);
}

#if defined(_WIN32)
// Where a thread stands for the walks, so that they have something to find.
HANDLE g_walk_begins, g_walk_ends;
__declspec(noinline) void stand_for_walks()
{
    SetEvent(g_walk_begins);
    WaitForSingleObject(g_walk_ends, INFINITE);
    SetEvent(g_walk_begins); // so that the wait above is a call, not the end of this function
}

// The function that an address lies in, by its first instruction. 0 without one.
DWORD64 function_at(DWORD64 address)
{
    DWORD64 image = 0;
    const PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(address, &image, nullptr);
    return function ? image + function->BeginAddress : 0;
}

// When the driver's calls have a thread of their own (../src/bind_render_calls.h).
void test_call_need()
{
    std::fprintf(stderr, "step: the need of a thread for the driver's calls\n");
    render::CallThreadNeed need;
    const auto frames = [&](int count, double held) {
        int until = 0; // the first frame with the other answer
        const bool before = need.frame(held);
        for (int i = 1; i < count; ++i)
            if (need.frame(held) != before && !until)
                until = i;
        return until;
    };
    check(need.frame(0.0), "it is there from the first frame on");
    check(frames(118, 0.5) == 0 && need.frame(0.5) == true && !need.frame(0.5), "it rests after 120 frames that were held");
    check(frames(5000, 0.9) == 0 && frames(7, 0.0) == 0 && need.frame(0.0), "it is back after 8 that were not");
    check(frames(3000, 0.1) == 0 && need.frame(0.1), "frames between the two change nothing");
    // A limit that is just met: three of four frames are held.
    int changes = 0;
    bool last = true;
    for (int i = 0; i < 4000; ++i)
    {
        const bool now = need.frame(i % 4 ? 0.3 : 0.0);
        changes += now != last;
        last = now;
    }
    check(changes == 0 && last, "a limit that is only just met: it stays");
    changes = 0;
    for (int i = 0; i < 4000; ++i)
    {
        const bool now = need.frame(i % 100 ? 0.3 : 0.0);
        changes += now != last;
        last = now;
    }
    check(changes == 1 && !last, "one slow frame in a hundred: it rests");
}

// The walk over a stopped thread's calls, for the watch over long stops (../src/bind_render_stack.h): it finds them,
// and nothing that a thread's registers and stack may hold brings the program down.
void test_walks()
{
    std::fprintf(stderr, "step: a walk over a thread's calls\n");
    constexpr int kMost = 48;
    DWORD64 stack[kMost];
    g_walk_begins = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_walk_ends = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread stands(stand_for_walks);
    WaitForSingleObject(g_walk_begins, INFINITE);
    Sleep(20);
    const HANDLE thread =
        render::open_own_thread(GetThreadId(stands.native_handle()), THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT);
    check(thread != nullptr, "a thread of this program is opened by its number");
    const NT_TIB *const block = render::thread_block(thread);
    SuspendThread(thread);
    CONTEXT real{};
    real.ContextFlags = CONTEXT_FULL;
    GetThreadContext(thread, &real);
    const render::StackLimits limits = render::stack_limits(block);
    int count = render::walk_stack(real, limits, stack, kMost);
    ResumeThread(thread);
    check(limits.low < real.Rsp && real.Rsp < limits.high, "the thread's stack has limits, and it stands inside them");
    const DWORD64 wanted = function_at(reinterpret_cast<DWORD64>(&stand_for_walks));
    check(count > 4 && std::any_of(stack, stack + count, [&](DWORD64 at) { return function_at(at) == wanted; }),
          "the walk of " + std::to_string(count) + " calls finds the function that waits");

    // The registers of another program's thread, as the watch had them on 24 December 2026: its number had been one of ours.
    const auto of = [&](DWORD64 rip, DWORD64 rsp) {
        CONTEXT made = real;
        made.Rip = rip, made.Rsp = rsp;
        return render::walk_stack(made, limits, stack, kMost);
    };
    check(of(real.Rip, 0xA3FBF8) == 1, "a stack pointer of another program ends the walk");
    check(of(real.Rip, 0) == 1 && of(real.Rip, limits.high) == 1 && of(real.Rip, limits.high - 4) == 1 &&
              of(real.Rip, limits.low - 8) == 1 && of(real.Rip, ~DWORD64(0) - 7) == 1,
          "so does one beside this thread's own stack");
    check(of(0x570C99090006728C, limits.high - 8) <= 2, "a made up return address ends it too");
    check(render::walk_stack(real, {}, stack, kMost) == 1, "without limits it tells only where the thread stands");

    // Any place of the program and of Windows with any registers, on a stack that holds anything. The functions that keep
    // a frame pointer take the stack from a register, so these walks leave the stack in the middle of a step.
    std::mt19937_64 random(1);
    std::vector<DWORD64> room(2048);
    const render::StackLimits made_up{reinterpret_cast<DWORD64>(room.data()),
                                      reinterpret_cast<DWORD64>(room.data() + room.size())};
    const auto anything = [&] {
        const u64 value = random();
        return value % 4 == 0   ? value
               : value % 4 == 1 ? value >> 40
               : value % 4 == 2 ? made_up.low + (value >> 40) % (made_up.high - made_up.low)
                                : value >> 17;
    };
    std::vector<DWORD64> places;
    for (const wchar_t *const module : {static_cast<const wchar_t *>(nullptr), L"ntdll.dll", L"kernelbase.dll"})
    {
        const auto image = reinterpret_cast<DWORD64>(GetModuleHandleW(module));
        const auto *const headers =
            reinterpret_cast<const IMAGE_NT_HEADERS *>(image + reinterpret_cast<const IMAGE_DOS_HEADER *>(image)->e_lfanew);
        const IMAGE_DATA_DIRECTORY &table = headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
        const auto *const functions = reinterpret_cast<const RUNTIME_FUNCTION *>(image + table.VirtualAddress);
        const u64 functions_count = table.Size / sizeof(RUNTIME_FUNCTION);
        for (int i = 0; i < 40000; ++i)
        {
            const RUNTIME_FUNCTION &one = functions[random() % functions_count];
            places.push_back(image + one.BeginAddress + random() % std::max<u64>(1, one.EndAddress - one.BeginAddress));
        }
    }
    int farthest = 0, beyond = 0;
    for (const DWORD64 place : places)
    {
        for (int i = 0; i < 64; ++i)
            room[random() % room.size()] = i % 2 ? places[random() % places.size()] : anything();
        CONTEXT made = real;
        for (DWORD64 *const one : {&made.Rax, &made.Rcx, &made.Rdx, &made.Rbx, &made.Rbp, &made.Rsi, &made.Rdi, &made.R8,
                                   &made.R9, &made.R10, &made.R11, &made.R12, &made.R13, &made.R14, &made.R15})
            *one = anything();
        made.Rip = place;
        made.Rsp = made_up.low + random() % room.size() * 8;
        count = render::walk_stack(made, made_up, stack, kMost);
        farthest = std::max(farthest, count);
        beyond += count == 1;
    }
    check(farthest > 1 && farthest <= kMost && beyond > 0,
          std::to_string(places.size()) + " made up walks: " + std::to_string(beyond) +
              " ended at their first step, the longest had " + std::to_string(farthest) + " calls");
    SetEvent(g_walk_ends);
    stands.join();
    CloseHandle(thread);

    // A thread of another program: this program once more, which never runs.
    wchar_t path[1024] = {};
    GetModuleFileNameW(nullptr, path, DWORD(std::size(path) - 1));
    STARTUPINFOW how{};
    how.cb = sizeof(how);
    PROCESS_INFORMATION other{};
    const bool made = CreateProcessW(path, nullptr, nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr,
                                     nullptr, &how, &other);
    const HANDLE seen = made ? OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, other.dwThreadId) : nullptr;
    check(seen && !render::open_own_thread(other.dwThreadId, THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT),
          "a thread of another program is not opened");
    if (made)
        TerminateProcess(other.hProcess, 0);
    for (const HANDLE one : {seen, made ? other.hThread : nullptr, made ? other.hProcess : nullptr, g_walk_begins, g_walk_ends})
        if (one)
            CloseHandle(one);
}
#endif

void run_all()
{
    test_lines();
#if defined(_WIN32)
    test_walks();
    test_call_need();
#endif
    AppHost &host = *AppHost::current();
    PPCContext &ctx = *start::Thread::current()->context();
    Test t{ctx, Guest(host.virtual_base()), *bf::runtime::FunctionTable::current(), host.virtual_base()};
    std::fprintf(stderr, "step: the device\n");
    const u32 device = make_device(t, 1);
    if (!device)
        return;
    if (const char *const costs = std::getenv("BF_RENDER_TEST_COSTS"); costs && *costs == '1')
        return tell_costs(t, device);
    test_device(t, device);
    test_frames(t, device);
    test_command_buffer(t, device);
    test_left_out(t, device);
    test_lock(t, device);
    test_times(t, device);
    test_refresh(t, device);
    test_pace(t, device);
    test_window(t, device);
    test_late_begin(t, device);
#if defined(_WIN32)
    test_stops(t, device);
#endif
    test_fences(t, device);
}

#if defined(_WIN32)
// A fault is told with its place in the program, for llvm-symbolizer and the link's map.
LONG WINAPI tell_fault(EXCEPTION_POINTERS *fault)
{
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto from = [base](std::uint64_t at) { return static_cast<unsigned long long>(at - base); };
    const EXCEPTION_RECORD &record = *fault->ExceptionRecord;
    std::fprintf(stderr, "fault %08lX at +%llX", record.ExceptionCode,
                 from(reinterpret_cast<std::uintptr_t>(record.ExceptionAddress)));
    if (record.NumberParameters >= 2)
        std::fprintf(stderr, ", %s %llX", record.ExceptionInformation[0] ? "writing" : "reading",
                     static_cast<unsigned long long>(record.ExceptionInformation[1]));
    std::fprintf(stderr, ", thread %lu; called from", GetCurrentThreadId());
    CONTEXT at = *fault->ContextRecord;
    for (int i = 0; i < 24 && at.Rip; ++i)
    {
        std::fprintf(stderr, " +%llX", from(at.Rip));
        DWORD64 image = 0;
        if (RUNTIME_FUNCTION *const function = RtlLookupFunctionEntry(at.Rip, &image, nullptr))
        {
            void *data = nullptr;
            DWORD64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, at.Rip, function, &at, &data, &frame, nullptr);
        }
        else
        {
            at.Rip = *reinterpret_cast<const DWORD64 *>(at.Rsp);
            at.Rsp += 8;
        }
    }
    std::fprintf(stderr, "\n");
    std::_Exit(3);
}
#endif

void *hidden_window()
{
#if defined(_WIN32)
    WNDCLASSW kind{};
    kind.lpfnWndProc = DefWindowProcW;
    kind.hInstance = GetModuleHandleW(nullptr);
    kind.lpszClassName = L"bf render test";
    RegisterClassW(&kind);
    return CreateWindowExW(0, kind.lpszClassName, L"", WS_POPUP, 0, 0, int(kWidth), int(kHeight), nullptr, nullptr,
                           kind.hInstance, nullptr);
#else
    return nullptr;
#endif
}

} // namespace

// The engine gives the library its memory (XMemAlloc and XMemFree are the engine's own). Here the kernel's heaps do:
// bit 31 of the attributes asks for physical memory. Nothing is given back.
REX_HOOK_RAW(sub_82377B80)
{
    const u32 bytes = ctx.r3.u32, attributes = ctx.r4.u32;
    u32 at = 0;
    if (attributes & 0x80000000u)
        at = mem::mm_allocate_physical_memory_ex(AppHost::current()->guest_space(), 0, bytes,
                                                 mem::kPageReadWrite | mem::kMemLargePages, 0, 0xFFFFFFFFu, 64 * 1024);
    else
        at = AppHost::current()->space().system_heap_alloc(bytes, 16);
    ctx.r3.u64 = at;
}
REX_HOOK_RAW(sub_82377CB8) { ctx.r3.u64 = 1; }

// The memory a game test reads the frame times from (scripts/r2d/times_pipe.py), with room for `kRoom` frames.
struct FrameTimes
{
    std::atomic<u64> count;
    u64 room;
    float ms[1];
};

const FrameTimes *share_frame_times()
{
#if defined(_WIN32)
    constexpr u32 kRoom = 1 << 16;
    const std::string name = "bf-render-test-" + std::to_string(GetCurrentProcessId());
    const HANDLE memory = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 16 + 4 * kRoom, name.c_str());
    auto *const times = memory ? static_cast<FrameTimes *>(MapViewOfFile(memory, FILE_MAP_WRITE, 0, 0, 0)) : nullptr;
    if (!times)
        return nullptr;
    times->room = kRoom;
    _putenv_s("BF_RENDER_FRAME_TIMES", name.c_str());
    _putenv_s("BF_FRAME_TIMES", "a file that nobody writes");
    return times;
#else
    return nullptr;
#endif
}

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
#if defined(_WIN32)
    SetUnhandledExceptionFilter(tell_fault);
    // The game puts itself one step above normal when it draws. A test beside other tests does not: its threads took six
    // processors from the games that were being measured (docs/r2d/core.md, 26 December).
    if (!std::getenv("BF_RENDER_PRIORITY"))
        _putenv_s("BF_RENDER_PRIORITY", "0");
#endif
    if (argc < 2)
    {
        std::printf("usage: render_test <folder of default.xex>\n");
        return 2;
    }
    std::unique_ptr<bf::reborn::Host> made = bf::reborn::create_host();
    check(made != nullptr, "create_host");
    if (!made)
        return 1;
    AppHost &host = static_cast<AppHost &>(*made);
    bf::reborn::StartConfig config;
    config.game_root = argv[1];
    config.image = &PPCImageConfig;
    config.command_line = "";
    check(host.setup(config) == 0, "setup");
    check(host.load_image("game:\\default.xex") == 0, "load_image");
    check(host.prepare_main_thread(nullptr), "prepare_main_thread");

    std::fprintf(stderr, "step: the renderer\n");
    render::reborn_render().display_vsync = [] { return g_vsync.load(); };
    render::StartOptions options;
    options.window = g_window = hidden_window();
    options.width = kWidth;
    options.height = kHeight;
    options.wanted_scale = 1.5;
    const FrameTimes *const times = share_frame_times();
    std::string error;
    const bool drawing = render::start(options, &error);
    check(drawing && render::started(), "the renderer starts: " + error);
    if (drawing)
    {
        // The library runs on a thread that the kernel state knows, with a block and a stack of its own.
        std::promise<void> done;
        std::future<void> ended = done.get_future();
        start::Thread::Params params;
        params.stack_size = 256 * 1024;
        params.guest = false;
        params.host_fn = [&done] {
            run_all();
            done.set_value();
            return 0;
        };
        auto *const thread = new start::Thread(host.kernel(), std::move(params));
        thread->set_name("Render test");
        thread->create();
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(120);
        bool finished = false;
        while (!finished && std::chrono::steady_clock::now() < until)
        {
#if defined(_WIN32)
            // A swap chain asks its window's thread for its size.
            MSG message;
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
                DispatchMessageW(&message);
#endif
            finished = ended.wait_for(std::chrono::milliseconds(5)) == std::future_status::ready;
        }
        check(finished, "the library's thread comes to its end in 120 s");
        const char *const costs = std::getenv("BF_RENDER_TEST_COSTS");
        if (finished && times && !(costs && *costs == '1')) // such a run shows no frames
        {
            // Every frame but the first has its time there, and Reborn's own way of writing them is off.
            const u64 frames = render::swaps_issued(), told = times->count.load();
            const char *const own = std::getenv("BF_FRAME_TIMES");
            bool all = true;
            for (u64 i = 0; i < std::min(told, times->room); ++i)
                all = all && times->ms[i] > 0.0f && times->ms[i] < 10000.0f;
            check(told > 300 && told + 1 == frames && all && !(own && *own),
                  "the time of each frame in the shared memory: " + std::to_string(told) + " of " + std::to_string(frames));
        }
        if (finished)
        {
            std::fprintf(stderr, "step: the end\n");
            render::stop();
            check(!render::started(), "the renderer stops");
        }
    }
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    std::fflush(stdout);
    // The thread of the screen's refresh and the main thread, which never ran, end with the process.
    std::_Exit(g_failed ? 1 : 0);
}
