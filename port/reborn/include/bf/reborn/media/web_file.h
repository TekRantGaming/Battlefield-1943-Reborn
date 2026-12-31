// A file on the web that is read while it comes, from any place in it.
//
// The films under EXTRAS are played from the Internet Archive's own files (docs/r2d/extras.md). A film is up to 1.2 GB, so it is
// never fetched whole: one request asks for "from this byte on", a part of a few megabytes is kept, and the connection waits
// while that part is full. A jump to another place in the film is a new request there. Windows' own WinHTTP does the asking; on
// Linux it is the curl program, as in Reborn's http.cpp.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace bf::reborn::media
{

class WebFile
{
public:
    // How the bytes are fetched: calls `take` for each piece until it says no more. True when the file ended by itself.
    using Fetch = std::function<bool(const std::string &url, std::uint64_t from, const std::function<bool(const std::uint8_t *, std::size_t)> &take)>;

    explicit WebFile(std::string url, Fetch fetch = {});
    ~WebFile();
    WebFile(const WebFile &) = delete;
    WebFile &operator=(const WebFile &) = delete;

    // `size` bytes from `at`. Waits until they are there. False after stop(), at the file's end, and when the web does not
    // answer (failed()).
    bool read(std::uint64_t at, void *to, std::size_t size);
    // From any thread: whoever waits in read() comes back, and nothing more is fetched.
    void stop();
    bool failed() const;
    // How many bytes are there already behind `at`.
    std::uint64_t ahead(std::uint64_t at) const;

    static constexpr std::size_t kAhead = 24u << 20; // that much is fetched before it is needed
    static constexpr std::size_t kBehind = 2u << 20; // and that much kept behind, sound and picture lie side by side
    static constexpr std::size_t kNear = 3u << 20;   // a place that near is waited for, a farther one is asked for

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
};

// The system's way to fetch, and what the log calls it.
bool fetch_from(const std::string &url, std::uint64_t from, const std::function<bool(const std::uint8_t *, std::size_t)> &take);

} // namespace bf::reborn::media
