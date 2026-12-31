// The setup of the import bindings of task T-0166, and the answer to a call that no native group takes.
#include <bf/app/app_host.h>

#include <atomic>
#include <mutex>
#include <set>
#include <string>

#include <bf/runtime/log.h>

#include "bind_audio.h"
#include "bind_common.h"

namespace bf::app
{

void bind_time();
void bind_threads();
void bind_sync(AppHost &host);
void bind_sync_loaded(AppHost &host);

void bind_platform(AppHost &host)
{
    bind_time();
    bind_threads();
    bind_sync(host);
    bind_audio_setup();
}

void bind_loaded(AppHost &host)
{
    bind_sync_loaded(host);
}

void unbind_platform() {}

void not_answered(const char *import, PPCContext &ctx, u32 status, u32 detail)
{
    static std::mutex lock;
    static std::set<std::string> told;
    {
        std::lock_guard<std::mutex> hold(lock);
        if (told.insert(import).second)
            bf::runtime::log_message(bf::runtime::LogLevel::warn,
                                     "{}: a call no group of the platform answers ({:08X}); it gives {:08X}",
                                     {import, detail, status});
    }
    ctx.r3.u64 = status;
}

} // namespace bf::app
