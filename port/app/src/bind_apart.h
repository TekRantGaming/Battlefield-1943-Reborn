// A call of the game's code run apart: what it writes goes to a copy of the game's memory, and what it draws goes to a list that
// nobody plays. So a function of ours can do the same call as the game's own in the middle of a match, and every byte that the
// two wrote is compared. A call can be kept in a file too, with each page of memory that it touched, and be run again without
// the game (port/app/tests/host_test.cpp). For developers, on Windows: elsewhere nothing is run apart.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <bf/runtime/context.h>
#include <bf/runtime/function.h>

namespace bf::app::render
{

constexpr std::uint32_t kPage = 4096;

// Where a call that runs apart puts the vertices of a draw's own, begin and bytes: the same place for each, so that two runs can
// be compared. Nothing of the game's lies there, and each run has it empty.
constexpr std::uint32_t kVerticesApart = 0x9FF00000, kVerticesApartBytes = 0x00100000;

// Where the pages of a run come from.
class Pages
{
public:
    virtual ~Pages() = default;
    virtual const std::uint8_t *page(std::uint32_t number) const = 0; // null: not known here
    virtual std::vector<std::uint32_t> numbers() const = 0;
};

// One place to run a call in: 4 GB of addresses, whose pages come from the game's memory when they are touched.
class Apart final : public Pages
{
public:
    explicit Apart(std::uint8_t *game); // the base of the game's memory
    ~Apart() override;
    Apart(const Apart &) = delete;
    Apart &operator=(const Apart &) = delete;
    bool ready() const { return base_ != nullptr; }

    // The function with these registers, on this thread. Pages that `from` knows come from there, `ahead` before the function
    // begins. What the last run left is gone. The seconds that the function took.
    double run(PPCFunc *function, const PPCContext &registers, const Pages *from, bool ahead = false);

    const std::vector<std::uint32_t> &touched() const { return touched_; }
    std::vector<std::uint32_t> numbers() const override { return touched_; }
    const std::uint8_t *page(std::uint32_t number) const override;    // as it was before the run
    const std::uint8_t *now(std::uint32_t number) const;              // as the run left it. Null: not touched
    const std::vector<std::uint8_t> &drawn() const { return drawn_; } // the commands, then the devices' states

    bool bring(std::uint64_t address); // a page at its first touch, for the handler of the fault
    std::uint64_t begin() const { return reinterpret_cast<std::uint64_t>(base_); }

private:
    void put(std::uint32_t number, const std::uint8_t *bytes);
    void clear();

    [[maybe_unused]] std::uint8_t *game_ = nullptr; // these two on Windows alone, where a call can run apart
    [[maybe_unused]] const Pages *from_ = nullptr;
    std::uint8_t *base_ = nullptr;
    std::vector<std::uint32_t> touched_;
    std::unordered_map<std::uint32_t, std::unique_ptr<std::uint8_t[]>> before_;
    std::vector<std::uint8_t> drawn_;
};

// The places where two runs differ, as text: at most `most` of them, then how many more. Empty: every byte is the same. What
// lies below the stack pointer of the call is not looked at.
std::string differences(const Apart &a, const Apart &b, std::uint32_t stack, int most = 6);

// Calls in a file: the registers, and each page they touched as it was before.
class KeptCalls
{
public:
    struct Call final : Pages
    {
        PPCContext registers{};
        std::unordered_map<std::uint32_t, const std::uint8_t *> pages;
        const std::uint8_t *page(std::uint32_t number) const override;
        std::vector<std::uint32_t> numbers() const override;
    };
    bool read(const std::string &path);
    const std::vector<std::unique_ptr<Call>> &calls() const { return calls_; }

private:
    std::vector<std::uint8_t> bytes_;
    std::vector<std::unique_ptr<Call>> calls_;
};
// Adds the call that `run` made. One thread at a time.
bool keep_call(const std::string &path, const PPCContext &registers, const Apart &run);

// For the devices of a run apart (bind_library.cpp): from begin to end this thread's calls of the Direct3D library work with
// copies of the devices they name. The end gives the commands they wrote and what became of their states.
void devices_apart_begin();
void devices_apart_end(std::vector<std::uint8_t> &drawn);

} // namespace bf::app::render
