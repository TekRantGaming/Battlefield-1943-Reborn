// A file on the web that is read while it comes (bf/reborn/media/web_file.h).
#include "bf/reborn/media/web_file.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <thread>

#if defined(_WIN32)
#include <windows.h>

#include <winhttp.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

namespace bf::reborn::media
{

struct WebFile::Shared
{
    std::string url;
    Fetch fetch;
    mutable std::mutex mutex;
    std::condition_variable changed;
    std::vector<std::uint8_t> bytes; // of the file, from `from` on
    std::uint64_t from = 0;
    std::uint64_t needed = 0;  // the end of what was asked for last: so much further it reads ahead
    std::uint64_t wanted = 0;  // where the next request begins
    unsigned request = 0;      // a new number for each place that is asked for
    bool ended = false, broken = false, stopped = false;

    std::uint64_t end() const { return from + bytes.size(); }

    void run()
    {
        std::unique_lock lock(mutex);
        int tries = 0;
        while (!stopped)
        {
            const unsigned mine = request;
            if (ended || broken)
            {
                changed.wait(lock, [&] { return stopped || request != mine; });
                continue;
            }
            if (end() != wanted)
                bytes.clear(), from = wanted;
            const std::uint64_t began = end();
            lock.unlock();
            const bool whole = fetch(url, began, [&](const std::uint8_t *data, std::size_t size) {
                std::unique_lock inner(mutex);
                changed.wait(inner, [&] { return stopped || request != mine || end() < needed + kAhead; });
                if (stopped || request != mine)
                    return false;
                if (needed > from + kBehind + kNear) // in large steps: each one moves what is kept
                {
                    const std::size_t old = std::size_t(std::min<std::uint64_t>(needed - kBehind, end()) - from);
                    bytes.erase(bytes.begin(), bytes.begin() + std::ptrdiff_t(old));
                    from += old;
                }
                bytes.insert(bytes.end(), data, data + size);
                changed.notify_all();
                return true;
            });
            lock.lock();
            if (stopped || request != mine)
            {
                tries = 0;
                continue;
            }
            if (whole)
            {
                ended = true;
            }
            else
            {
                // The line broke, or the archive let go of a connection that had waited. Again from where it was.
                if (end() > began)
                    tries = 0;
                wanted = end();
                if (++tries > 3)
                    broken = true;
                else
                    changed.wait_for(lock, std::chrono::milliseconds(700 * tries), [&] { return stopped || request != mine; });
            }
            changed.notify_all();
        }
    }
};

WebFile::WebFile(std::string url, Fetch fetch) : shared_(std::make_shared<Shared>())
{
    shared_->url = std::move(url);
    shared_->fetch = fetch ? std::move(fetch) : Fetch(fetch_from);
    // Not joined: a request that hangs must not hold up the menu. It has its own hold on what it writes to.
    std::thread([keep = shared_] { keep->run(); }).detach();
}

WebFile::~WebFile() { stop(); }

void WebFile::stop()
{
    const std::lock_guard lock(shared_->mutex);
    shared_->stopped = true;
    shared_->changed.notify_all();
}

bool WebFile::failed() const
{
    const std::lock_guard lock(shared_->mutex);
    return shared_->broken;
}

std::uint64_t WebFile::ahead(std::uint64_t at) const
{
    const std::lock_guard lock(shared_->mutex);
    return at >= shared_->from && at < shared_->end() ? shared_->end() - at : 0;
}

namespace
{
// Tests: the web that never answers.
bool no_web()
{
#if defined(BF_DEV_TOOLS)
    static const bool no = std::getenv("BF_DEV_NO_FILMS") != nullptr;
    return no;
#else
    return false;
#endif
}
} // namespace

bool WebFile::read(std::uint64_t at, void *to, std::size_t size)
{
    Shared &s = *shared_;
    std::unique_lock lock(s.mutex);
    for (;;)
    {
        if (s.stopped)
            return false;
        if (at >= s.from && at + size <= s.end())
        {
            std::memcpy(to, s.bytes.data() + (at - s.from), size);
            s.needed = at + size;
            s.changed.notify_all();
            return true;
        }
        const bool close_by = at >= s.from && at <= s.end() + kNear;
        if (close_by)
        {
            if (s.broken || s.ended)
                return false;
            s.needed = std::max(s.needed, at + size);
            s.changed.notify_all();
        }
        else
        {
            s.bytes.clear();
            s.from = s.wanted = at;
            s.needed = at + size;
            s.ended = s.broken = false;
            ++s.request;
            s.changed.notify_all();
        }
        s.changed.wait(lock);
    }
}

#if defined(_WIN32)

bool fetch_from(const std::string &url, std::uint64_t from, const std::function<bool(const std::uint8_t *, std::size_t)> &take)
{
    struct Handle
    {
        HINTERNET h = nullptr;
        ~Handle()
        {
            if (h)
                WinHttpCloseHandle(h);
        }
    };
    if (no_web())
        return false;
    const std::wstring wide(url.begin(), url.end());
    URL_COMPONENTSW parts{};
    parts.dwStructSize = sizeof(parts);
    wchar_t host[256], path[2048];
    parts.lpszHostName = host, parts.dwHostNameLength = 256;
    parts.lpszUrlPath = path, parts.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(wide.c_str(), 0, 0, &parts))
        return false;
    Handle session{WinHttpOpen(L"BF1943Reborn", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.h)
        return false;
    WinHttpSetTimeouts(session.h, 12000, 12000, 15000, 20000);
    Handle connection{WinHttpConnect(session.h, host, parts.nPort, 0)};
    if (!connection.h)
        return false;
    Handle request{WinHttpOpenRequest(connection.h, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                      parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)};
    if (!request.h)
        return false;
    const std::wstring range = L"Range: bytes=" + std::to_wstring(from) + L"-\r\n";
    DWORD code = 0, length = sizeof(code);
    if (!WinHttpSendRequest(request.h, range.c_str(), DWORD(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(request.h, nullptr) ||
        !WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &length, nullptr))
        return false;
    if (code == 416) // behind the end
        return true;
    if (code != 206 && !(code == 200 && from == 0))
        return false;
    std::vector<std::uint8_t> piece(256u << 10);
    for (;;)
    {
        DWORD there = 0, got = 0;
        if (!WinHttpQueryDataAvailable(request.h, &there))
            return false;
        if (!there)
            return true;
        if (!WinHttpReadData(request.h, piece.data(), std::min<DWORD>(there, DWORD(piece.size())), &got))
            return false;
        if (!got)
            return true;
        if (!take(piece.data(), got))
            return false;
    }
}

#else

bool fetch_from(const std::string &url, std::uint64_t from, const std::function<bool(const std::uint8_t *, std::size_t)> &take)
{
    int ends[2];
    if (no_web() || pipe2(ends, O_CLOEXEC) != 0)
        return false;
    const std::string range = std::to_string(from) + "-";
    const std::vector<std::string> words = {"curl", "-sSfL", "--connect-timeout", "12", "-A", "BF1943Reborn", "-r", range, url};
    std::vector<char *> args;
    for (const std::string &w : words)
        args.push_back(const_cast<char *>(w.c_str()));
    args.push_back(nullptr);
    std::vector<char *> env; // without the AppImage's own libraries
    for (char **e = environ; *e; ++e)
        if (std::strncmp(*e, "LD_LIBRARY_PATH=", 16) != 0)
            env.push_back(*e);
    env.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, ends[1], STDOUT_FILENO);
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    pid_t child = 0;
    const int started = posix_spawnp(&child, "curl", &actions, nullptr, args.data(), env.data());
    posix_spawn_file_actions_destroy(&actions);
    close(ends[1]);
    if (started != 0)
    {
        close(ends[0]);
        return false;
    }
    std::vector<std::uint8_t> piece(256u << 10);
    bool ours = false;
    for (int quiet = 0;;)
    {
        pollfd wait{ends[0], POLLIN, 0};
        const int ready = poll(&wait, 1, 500);
        if (ready < 0 && errno != EINTR)
            break;
        if (ready <= 0)
        {
            if (++quiet > 60 || !take(piece.data(), 0)) // half a minute without a byte
            {
                ours = true;
                break;
            }
            continue;
        }
        quiet = 0;
        const ssize_t got = ::read(ends[0], piece.data(), piece.size());
        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0)
            break;
        if (!take(piece.data(), std::size_t(got)))
        {
            ours = true;
            break;
        }
    }
    if (ours)
        kill(child, SIGKILL);
    close(ends[0]);
    int status = 0;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR)
    {
    }
    // 22 with a range behind the end is the archive's 416, and that is an end only when something was asked behind it.
    return !ours && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

#endif

} // namespace bf::reborn::media
