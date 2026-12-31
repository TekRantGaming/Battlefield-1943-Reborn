// The router of objects of task T-0166 (object_router.h).
#include "object_router.h"

#include <cstdint>

#include <bf/runtime/log.h>

#include "platform/core/sync/sync_entries.h"

namespace bf::app
{

namespace sync = bf::platform::sync;
using bf::loader::start::Object;

namespace
{

// A Found holds its object in the token itself, so every Found of one object has the same token: the threads group
// compares them (ObDereferenceObject), and Reborn's layer keeps one view of an object by it. A kernel object is its
// address, with the reference the kernel state's runtime took. A sync object is its handle with the lowest bit set and
// holds no reference: the dispatcher keeps the object while it has handles.
constexpr std::uintptr_t kSyncBit = 1;
static_assert(alignof(Object) > kSyncBit);

void *sync_token(u32 handle)
{
    return reinterpret_cast<void *>(std::uintptr_t{handle} << 1 | kSyncBit);
}

bool is_sync(const void *token)
{
    return (reinterpret_cast<std::uintptr_t>(token) & kSyncBit) != 0;
}

u32 sync_handle(const void *token)
{
    return static_cast<u32>(reinterpret_cast<std::uintptr_t>(token) >> 1);
}

th::ObjectType type_of(const sync::Object &o)
{
    switch (o.kind)
    {
    case sync::Kind::kEvent: return th::ObjectType::kEvent;
    case sync::Kind::kSemaphore: return th::ObjectType::kSemaphore;
    case sync::Kind::kMutant: return th::ObjectType::kMutant;
    }
    return th::ObjectType::kOther;
}

u32 raw_of(const sync::Object &o)
{
    switch (o.kind)
    {
    case sync::Kind::kEvent: return ObjectRouter::kTypeEvent;
    case sync::Kind::kSemaphore: return ObjectRouter::kTypeSemaphore;
    case sync::Kind::kMutant: return ObjectRouter::kTypeMutant;
    }
    return 0;
}

} // namespace

th::Found ObjectRouter::inner_of(const th::Found &found)
{
    return found.token && !is_sync(found.token) ? found : th::Found{};
}

bool ObjectRouter::wrap_kernel(const th::Found &inner, th::Found *out)
{
    *out = inner;
    // T-0165's runtime numbers its kinds 0 (module) and 1 (thread). Reborn's traces print XObject::Type.
    const Object *object = static_cast<const Object *>(inner.token);
    out->raw_type = object->kind() == Object::Kind::Thread ? kTypeThread : kTypeModule;
    return true;
}

bool ObjectRouter::find_thread_by_handle(u32 handle, th::Found *out)
{
    th::Found inner;
    if (!inner_.find_thread_by_handle(handle, &inner))
        return false;
    return wrap_kernel(inner, out);
}

u32 ObjectRouter::resume_thread(const th::Found &thread, u32 *previous)
{
    return inner_.resume_thread(inner_of(thread), previous);
}

u32 ObjectRouter::thread_pcr(const th::Found &thread)
{
    return inner_.thread_pcr(inner_of(thread));
}

i32 ObjectRouter::host_priority(const th::Found &thread)
{
    return inner_.host_priority(inner_of(thread));
}

void ObjectRouter::set_priority(const th::Found &thread, i32 increment, th::HostPriority level)
{
    inner_.set_priority(inner_of(thread), increment, level);
}

void ObjectRouter::set_host_affinity(const th::Found &thread, u32 cpu)
{
    inner_.set_host_affinity(inner_of(thread), cpu);
}

bool ObjectRouter::find(u32 handle, th::Found *out)
{
    if (sync::is_our_handle(handle))
    {
        sync::Object *object = sync::dispatcher().lookup_handle(handle);
        if (!object)
            return false;
        out->token = sync_token(handle);
        out->type = type_of(*object);
        out->guest = object->guest;
        out->raw_type = raw_of(*object);
        return true;
    }
    th::Found inner;
    if (!inner_.find(handle, &inner))
        return false;
    return wrap_kernel(inner, out);
}

bool ObjectRouter::find_by_guest(u32 guest, th::Found *out)
{
    th::Found inner;
    if (!inner_.find_by_guest(guest, &inner))
        return false;
    return wrap_kernel(inner, out);
}

u32 ObjectRouter::first_handle(const th::Found &object)
{
    if (!object.token)
        return 0;
    return is_sync(object.token) ? sync_handle(object.token) : inner_.first_handle(object);
}

void ObjectRouter::retain_handle(const th::Found &object)
{
    if (object.token && !is_sync(object.token))
        inner_.retain_handle(object);
}

void ObjectRouter::release_handle_of(const th::Found &object)
{
    if (!object.token)
        return;
    if (is_sync(object.token))
        sync::dispatcher().close_handle(sync_handle(object.token));
    else
        inner_.release_handle_of(object);
}

void ObjectRouter::drop(const th::Found &object)
{
    if (object.token && !is_sync(object.token))
        inner_.drop(object);
}

void ObjectRouter::warn(const char *text)
{
    bf::runtime::write_log(bf::runtime::LogLevel::warn, "{}", text);
}

void ObjectRouter::info(const char *text)
{
    bf::runtime::write_log(bf::runtime::LogLevel::info, "{}", text);
}

} // namespace bf::app
