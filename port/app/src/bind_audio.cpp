// The audio output group's imports (task T-0056) on the host (task T-0166).
//
// The answers are the group's (output_core.cpp, output_system.cpp). Here it gets the guest space and its system heap,
// a host thread of the kernel state of T-0165 for the worker (a Thread with a host function), and the function table
// of the runtime for the guest's render callback (FunctionTable::execute on that thread's context). The device and
// Reborn's settings come through reborn_audio.h.
//
// As SDK 0.12, the one device of the process opens at the host's setup, before the game asks for its layout. The
// worker starts at the first register.
//
// XAudioSubmitRenderDriverFrame and XAudioGetVoiceCategoryVolume are defined by Reborn (audio_settings.cpp) and
// call their original by name: the bound answers here are that original, so Reborn's code runs first, as with
// the group's ReXGlue binding.
#include <bf/app/app_host.h>

#include <chrono>
#include <mutex>
#include <string>
#include <thread>

#include <bf/runtime/dispatch.h>
#include <bf/runtime/hook.h>
#include <bf/runtime/log.h>

#include "bind_audio.h"
#include "bind_common.h"
#include "platform/audio/output/thread_priority.h"
#include "platform/core/memory/native/mapped_space.h"
#include "reborn_audio.h"

namespace bf::app
{

RebornAudio &reborn_audio()
{
    static RebornAudio audio;
    return audio;
}

} // namespace bf::app

namespace
{

namespace out = bf::platform::audio;
namespace start = bf::loader::start;
using bf::app::AppHost;
using bf::runtime::LogLevel;

class HostMemory final : public out::GuestMemory
{
public:
    out::u8 *translate(out::u32 address) override
    {
        return AppHost::current()->space().translate_virtual(address);
    }
    // Memory::SystemHeapAlloc with its default alignment (0x20), as the group's ReXGlue binding calls it.
    out::u32 heap_alloc(out::u32 size) override
    {
        return AppHost::current()->guest_space().system_heap_alloc(size, 0x20);
    }
    void heap_free(out::u32 address) override { AppHost::current()->guest_space().system_heap_free(address); }
};

class HostClock final : public out::Clock
{
public:
    out::i64 now_us() override
    {
        return std::chrono::duration_cast<std::chrono::microseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }
    void sleep_us(out::i64 us) override { std::this_thread::sleep_for(std::chrono::microseconds(us)); }
};

// The guest's render callback on the worker's host thread.
class HostCaller final : public out::GuestCaller
{
public:
    void call(out::u32 function, out::u32 argument) override
    {
        const std::uint64_t args[] = {argument};
        if (bf::runtime::FunctionTable *table = bf::runtime::FunctionTable::current())
            table->execute(*thread->context(), function, args, 1);
    }
    start::Thread *thread = nullptr;
};

HostMemory g_memory;
HostClock g_clock;

out::i32 render_wait_ms()
{
    auto *fn = bf::app::reborn_audio().render_wait_ms;
    return fn ? fn() : 12;
}

out::RenderReadyCheck render_ready_check()
{
    auto *fn = bf::app::reborn_audio().ready_check;
    return fn ? fn() : nullptr;
}

void write_line(out::AudioLogLevel level, const std::string &line)
{
    if (auto *fn = bf::app::reborn_audio().log)
        return fn(level, line);
    bf::runtime::write_log(level == out::AudioLogLevel::warning ? LogLevel::warn
                           : level == out::AudioLogLevel::info  ? LogLevel::info
                                                                : LogLevel::debug,
                           "{}", line);
}

void raise_priority(const char *what)
{
    out::raise_audio_thread_priority(what);
}

out::OutputSystem::Options system_options(const out::ClientSignals &signals)
{
    const bf::app::RebornAudio &reborn = bf::app::reborn_audio();
    out::OutputSystem::Options options;
    options.queued_frames = signals.maximum();
    options.force_stereo = reborn.force_stereo && reborn.force_stereo();
    options.settings = reborn.mix_settings;
    options.log = write_line;
    return options;
}

struct Output
{
    out::ClientSignals signals{out::queued_frames_for(
        bf::app::reborn_audio().max_queued_frames ? bf::app::reborn_audio().max_queued_frames() : 8)};
    out::OutputSystem system{bf::app::reborn_audio().device ? bf::app::reborn_audio().device() : nullptr, signals,
                             g_memory, system_options(signals)};
    out::ClientTable table{g_memory, system, signals};
    HostCaller caller;
    out::Worker worker{table, signals, caller, g_clock};
    std::once_flag worker_started;

    Output() { system.start(); }

    void start_worker()
    {
        std::call_once(worker_started, [this] {
            bf::runtime::write_log(LogLevel::info, "host: the audio output group answers XAudio (queued frames {}, "
                                                   "render wait {} ms, {} channels)",
                                   signals.maximum(), render_wait_ms(), system.channels());
            worker.set_thread_start(raise_priority);
            worker.set_log([](const std::string &line) { write_line(out::AudioLogLevel::info, line); });
            // XHostThread(kernel, 128 KB, 0, the worker).
            start::Thread::Params params;
            params.stack_size = 128 * 1024;
            params.guest = false;
            params.host_fn = [this] {
                worker.run(&render_wait_ms, &render_ready_check);
                return 0;
            };
            auto *thread = new start::Thread(AppHost::current()->kernel(), std::move(params));
            caller.thread = thread;
            thread->set_name("BF Audio Worker");
            thread->create();
        });
    }
};

Output &output()
{
    static Output *o = new Output(); // never destroyed: the process ends with the worker still waiting
    return *o;
}

} // namespace

void bf::app::bind_audio_setup()
{
    output();
}

BF_APP_IMPORT(XAudioGetSpeakerConfig)
{
    ctx.r3.u64 = out::xaudio_get_speaker_config(g_memory, ctx.r3.u32, output().system.channels());
}

BF_APP_IMPORT(XAudioGetVoiceCategoryVolume)
{
    ctx.r3.u64 = out::xaudio_get_voice_category_volume(g_memory, ctx.r3.u32, ctx.r4.u32);
}

BF_APP_IMPORT(XAudioGetVoiceCategoryVolumeChangeMask)
{
    ctx.r3.u64 = out::xaudio_get_voice_category_volume_change_mask(g_memory, g_clock, ctx.r3.u32, ctx.r4.u32);
}

BF_APP_IMPORT(XAudioRegisterRenderDriverClient)
{
    output().start_worker();
    const out::u32 r = out::xaudio_register_render_driver_client(g_memory, output().table, ctx.r3.u32, ctx.r4.u32);
    bf::runtime::write_log(LogLevel::info, "host: XAudioRegisterRenderDriverClient (result {:08X}, driver {:08X})", r,
                           r == 0 ? out::load_be32(g_memory.translate(ctx.r4.u32)) : 0u);
    ctx.r3.u64 = r;
}

BF_APP_IMPORT(XAudioUnregisterRenderDriverClient)
{
    ctx.r3.u64 = out::xaudio_unregister_render_driver_client(output().table, ctx.r3.u32);
}

BF_APP_IMPORT(XAudioSubmitRenderDriverFrame)
{
    ctx.r3.u64 = out::xaudio_submit_render_driver_frame(output().table, ctx.r3.u32, ctx.r4.u32);
}

// The game's own XAudio threads: 827E7E78 mixes each frame while the render callback (827E7FF0) waits for it, and
// 827E7F40 helps with its parts. They need the priority of the callback's thread. On a PC with every processor busy the
// first woke up to 30 ms late or lost its processor for up to 194 ms within 2 ms of work, and each time the sound had a
// gap (recorded in a match, docs/r2d/layer.md). The SDK raises only the callback's thread.
REX_EXTERN(__imp__sub_827E7E78);
REX_HOOK_RAW(sub_827E7E78)
{
    raise_priority("the game's mixing thread (XAudio)");
    __imp__sub_827E7E78(ctx, base);
}

REX_EXTERN(__imp__sub_827E7F40);
REX_HOOK_RAW(sub_827E7F40)
{
    raise_priority("the game's second mixing thread (XAudio)");
    __imp__sub_827E7F40(ctx, base);
}
