// SDK 0.12's own kernel inside a test: the thing our platform layer is compared with.
//
// Reborn 0.4.8.12 runs the game on this kernel (rexkernel.dll and its neighbours, from the installed SDK). A test
// starts it the way the SDK's own tools do, with no game, picture, sound or input, and calls its entries by the names
// the game imports them by, on a real guest thread. What it answers and what it writes into guest memory is then
// compared with our entry of the same name. Only tests use this: nothing here is part of the program.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

namespace bf::platform::tests {

class SdkKernel
{
public:
    // What a test does on a guest thread of that kernel.
    class Caller
    {
    public:
        virtual ~Caller() = default;
        // Calls an entry of xboxkrnl.exe or xam.xex. The first eight arguments go to r3 to r10, the rest to the guest
        // stack. The answer is r3.
        virtual uint32_t kernel(const char *name, std::initializer_list<uint64_t> arguments) = 0;
        virtual uint32_t xam(const char *name, std::initializer_list<uint64_t> arguments) = 0;
        // The host address of a guest address.
        virtual uint8_t *memory(uint32_t address) = 0;
        // Cleared bytes of the system heap.
        virtual uint32_t allocate(uint32_t bytes) = 0;
        // A guest function to give as an APC or callback, and r3 to r5 of its calls since the last question.
        virtual uint32_t routine() = 0;
        virtual std::vector<std::array<uint32_t, 3>> routine_calls() = 0;
    };

    // game must be a folder that is there: it becomes the game partition. The kernel keeps its own files in work.
    SdkKernel(const std::filesystem::path &game, const std::filesystem::path &work);
    ~SdkKernel();
    SdkKernel(const SdkKernel &) = delete;
    SdkKernel &operator=(const SdkKernel &) = delete;

    // False when it did not start; error says why.
    bool started() const;
    const std::string &error() const;

    // The devices and links of its file system. Each answers whether it was done.
    bool mount(const std::string &device, const std::filesystem::path &folder, bool writable);
    bool unmount(const std::string &device);
    bool link(const std::string &name, const std::string &target);
    bool unlink(const std::string &name);

    // Runs body on a new guest thread and waits until it returns.
    void run(const std::function<void(Caller &)> &body);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace bf::platform::tests
