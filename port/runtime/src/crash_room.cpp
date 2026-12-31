// Room for the crash report of a thread whose stack ran over (bf/runtime/crash_room.h).
#include <bf/runtime/crash_room.h>

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

void bf::runtime::keep_crash_room()
{
    ULONG room = 64 * 1024;
    SetThreadStackGuarantee(&room);
}

#else

#include <cstddef>

#include <signal.h>
#include <sys/mman.h>

namespace
{

constexpr std::size_t kRoom = 128 * 1024;

class SignalStack
{
public:
    void make()
    {
        stack_t have{};
        if (memory_ || (sigaltstack(nullptr, &have) == 0 && !(have.ss_flags & SS_DISABLE)))
            return;
        void *memory = mmap(nullptr, kRoom, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (memory == MAP_FAILED)
            return;
        stack_t ours{};
        ours.ss_sp = memory;
        ours.ss_size = kRoom;
        if (sigaltstack(&ours, nullptr) == 0)
            memory_ = memory;
        else
            munmap(memory, kRoom);
    }

    ~SignalStack()
    {
        if (!memory_)
            return;
        stack_t none{};
        none.ss_flags = SS_DISABLE;
        sigaltstack(&none, nullptr);
        munmap(memory_, kRoom);
    }

private:
    void *memory_ = nullptr;
};

thread_local SignalStack t_stack;

} // namespace

void bf::runtime::keep_crash_room()
{
    t_stack.make();
}

#endif
