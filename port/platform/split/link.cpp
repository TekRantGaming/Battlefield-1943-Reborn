// Split screen's two programs (link.h).
#include "link.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <thread>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <climits>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

namespace bf::split
{
namespace
{

bool fail(std::string *error, std::string why)
{
    if (error)
        *error = std::move(why);
    return false;
}

void begin_block(void *at)
{
    std::memset(at, 0, sizeof(Block));
    Block *b = new (at) Block();
    b->version = kVersion;
    b->size = sizeof(Block);
    b->magic = kMagic;
}

// What an earlier second program left.
void begin_second(Block &b, std::uint32_t pid)
{
    b.made.store(0);
    b.shown.store(0);
    b.taken.store(0);
    for (std::uint32_t i = 0; i < kPictures; ++i)
    {
        b.hands[i].store(std::uint32_t(Hands::kFree));
        b.number[i].store(0);
    }
    b.asks.store(0);
    b.state.store(std::uint32_t(Second::kStarts));
    b.second_pid.store(pid);
}

bool fits(const Block *b) { return b && b->magic == kMagic && b->version == kVersion && b->size == sizeof(Block); }

#if defined(_WIN32)
std::wstring wide(const std::string &s)
{
    std::wstring w(std::size_t(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), int(w.size()));
    return w;
}
std::string narrow(const std::wstring &w)
{
    std::string s(std::size_t(WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), int(s.size()), nullptr, nullptr);
    return s;
}
std::string windows_says(const char *what) { return std::string(what) + " failed: " + std::to_string(GetLastError()); }

// One word of a command line as CommandLineToArgvW reads it back.
std::wstring as_one_word(const std::wstring &word)
{
    if (!word.empty() && word.find_first_of(L" \t\"") == std::wstring::npos)
        return word;
    std::wstring out = L"\"";
    std::size_t slashes = 0;
    for (const wchar_t c : word)
    {
        if (c == L'\\')
        {
            ++slashes;
            continue;
        }
        out.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, L'\\');
    return out + L'"';
}
#endif

} // namespace

bool Link::is_second()
{
    const char *const word = std::getenv(kWord);
    return word && *word;
}

#if defined(_WIN32)

Link::~Link()
{
    if (first_ && process_)
        end(0);
    if (block_)
        UnmapViewOfFile(block_);
    if (mapping_)
        CloseHandle(reinterpret_cast<HANDLE>(mapping_));
    if (process_)
        CloseHandle(process_);
    if (job_)
        CloseHandle(job_);
}

bool Link::make(std::string *error)
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    name_ = "Local\\Battlefield 1943 Reborn split " + std::to_string(GetCurrentProcessId()) + " " + std::to_string(now.QuadPart);
    const HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Block), wide(name_).c_str());
    if (!mapping || GetLastError() == ERROR_ALREADY_EXISTS)
        return fail(error, windows_says("CreateFileMapping"));
    mapping_ = reinterpret_cast<std::uint64_t>(mapping);
    void *const at = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Block));
    if (!at)
        return fail(error, windows_says("MapViewOfFile"));
    begin_block(at);
    block_ = static_cast<Block *>(at);
    block_->first_pid.store(GetCurrentProcessId());
    first_ = true;
    // Windows ends the second program when the last handle of this job goes, which is when this process does.
    job_ = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job_ || !SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        return fail(error, windows_says("CreateJobObject"));
    return true;
}

bool Link::start(const Start &what, std::string *error)
{
    if (!first_)
        return fail(error, "no link was made");
    if (runs())
        return fail(error, "the second program runs already");
    std::wstring program = wide(what.program);
    if (program.empty())
    {
        program.resize(32768);
        program.resize(GetModuleFileNameW(nullptr, program.data(), DWORD(program.size())));
    }
    std::wstring line = as_one_word(program);
    for (const std::string &word : what.words)
        line += L" " + as_one_word(wide(word));
    std::vector<std::pair<std::string, std::string>> more = what.env;
    more.emplace_back(kWord, name_);
    std::wstring env;
    if (wchar_t *const all = GetEnvironmentStringsW())
    {
        for (const wchar_t *at = all; *at; at += wcslen(at) + 1)
        {
            const std::wstring entry = at;
            const std::size_t equals = entry.find(L'=', 1); // the names of the drives' folders begin with one
            const std::wstring name = entry.substr(0, equals);
            bool drop = what.drops && what.drops(narrow(name));
            for (const auto &m : more)
                drop = drop || _wcsicmp(name.c_str(), wide(m.first).c_str()) == 0;
            if (!drop)
                env += entry + L'\0';
        }
        FreeEnvironmentStringsW(all);
    }
    for (const auto &m : more)
        if (!m.second.empty())
            env += wide(m.first + "=" + m.second) + L'\0';
    env += L'\0';
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    // Held until it is in the job: a program that began before could be left behind.
    const DWORD flags = CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED | (what.below_normal ? BELOW_NORMAL_PRIORITY_CLASS : 0);
    if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, flags, env.data(),
                        what.folder.empty() ? nullptr : wide(what.folder).c_str(), &si, &pi))
        return fail(error, windows_says("CreateProcess"));
    if (!AssignProcessToJobObject(job_, pi.hProcess))
    {
        const std::string why = windows_says("AssignProcessToJobObject");
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return fail(error, why);
    }
    if (process_)
        CloseHandle(process_);
    process_ = pi.hProcess;
    pid_ = pi.dwProcessId;
    exit_code_ = -1;
    begin_second(*block_, pid_);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    return true;
}

bool Link::runs()
{
    if (!process_ || exit_code_ != -1)
        return false;
    if (WaitForSingleObject(process_, 0) == WAIT_TIMEOUT)
        return true;
    DWORD code = 0;
    GetExitCodeProcess(process_, &code);
    exit_code_ = int(code) == -1 ? -2 : int(code);
    return false;
}

void Link::end(int wait_ms)
{
    if (!runs())
        return;
    block_->asks.fetch_or(kAskEnd);
    if (wait_ms > 0)
        WaitForSingleObject(process_, DWORD(wait_ms));
    if (runs())
    {
        TerminateProcess(process_, 0);
        WaitForSingleObject(process_, 5000);
        runs();
    }
    TerminateJobObject(job_, 0); // and a server of its own
    block_->asks.fetch_and(~std::uint32_t(kAskEnd));
}

bool Link::open(std::string *error)
{
    const char *const word = std::getenv(kWord);
    if (!word || !*word)
        return fail(error, "this program is no second one");
    const HANDLE mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, wide(word).c_str());
    if (!mapping)
        return fail(error, windows_says("OpenFileMapping"));
    mapping_ = reinterpret_cast<std::uint64_t>(mapping);
    block_ = static_cast<Block *>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Block)));
    if (!fits(block_))
        return fail(error, "the first program is of another build");
    const HANDLE first = OpenProcess(SYNCHRONIZE, FALSE, block_->first_pid.load());
    if (!first)
        return fail(error, windows_says("OpenProcess"));
    std::thread([first] {
        WaitForSingleObject(first, INFINITE);
        TerminateProcess(GetCurrentProcess(), 0); // the job does it too
    }).detach();
    return true;
}

std::uint64_t Link::give(std::uint64_t native) { return native; }

bool Link::take(std::uint64_t given, std::uint64_t &native)
{
    HANDLE ours = nullptr;
    if (!given || !process_ ||
        !DuplicateHandle(process_, reinterpret_cast<HANDLE>(given), GetCurrentProcess(), &ours, 0, FALSE, DUPLICATE_SAME_ACCESS))
        return false;
    native = reinterpret_cast<std::uint64_t>(ours);
    return true;
}

void Link::close_native(std::uint64_t native)
{
    if (native)
        CloseHandle(reinterpret_cast<HANDLE>(native));
}

void Link::drain() {}

#else

namespace
{
// Where the second program finds the block and the socket. High enough to be nobody else's.
constexpr int kMemoryAt = 190, kSocketAt = 191;
} // namespace

Link::~Link()
{
    if (first_ && pid_)
        end(0);
    if (block_)
        munmap(block_, sizeof(Block));
    for (const int f : {memory_, ours_, theirs_})
        if (f >= 0)
            ::close(f);
    for (const auto &g : got_)
        ::close(g.second);
}

bool Link::make(std::string *error)
{
    memory_ = memfd_create("bf1943-split", MFD_CLOEXEC);
    if (memory_ < 0 || ftruncate(memory_, sizeof(Block)) != 0)
        return fail(error, std::string("memfd_create failed: ") + std::strerror(errno));
    void *const at = mmap(nullptr, sizeof(Block), PROT_READ | PROT_WRITE, MAP_SHARED, memory_, 0);
    if (at == MAP_FAILED)
        return fail(error, std::string("mmap failed: ") + std::strerror(errno));
    begin_block(at);
    block_ = static_cast<Block *>(at);
    block_->first_pid.store(std::uint32_t(getpid()));
    first_ = true;
    return true;
}

bool Link::start(const Start &what, std::string *error)
{
    if (!first_)
        return fail(error, "no link was made");
    if (runs())
        return fail(error, "the second program runs already");
    std::string program = what.program;
    if (program.empty())
    {
        program.resize(PATH_MAX);
        const ssize_t n = readlink("/proc/self/exe", program.data(), program.size());
        if (n <= 0)
            return fail(error, "this program's own path is not known");
        program.resize(std::size_t(n));
    }
    // A socket for each start: what an earlier second one still had on the way is gone with it, and its end says that the other
    // side is gone.
    if (ours_ >= 0)
        ::close(ours_);
    for (const auto &g : got_)
        ::close(g.second);
    got_.clear();
    int both[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, both) != 0)
        return fail(error, std::string("socketpair failed: ") + std::strerror(errno));
    ours_ = both[0];
    std::vector<std::string> words = {program}, env;
    words.insert(words.end(), what.words.begin(), what.words.end());
    std::vector<std::pair<std::string, std::string>> more = what.env;
    more.emplace_back(kWord, "fd");
    for (char **at = environ; at && *at; ++at)
    {
        const std::string entry = *at, name = entry.substr(0, entry.find('='));
        bool drop = what.drops && what.drops(name);
        for (const auto &m : more)
            drop = drop || name == m.first;
        if (!drop)
            env.push_back(entry);
    }
    for (const auto &m : more)
        if (!m.second.empty())
            env.push_back(m.first + "=" + m.second);
    std::vector<char *> argv, envp;
    for (auto &w : words)
        argv.push_back(w.data());
    for (auto &e : env)
        envp.push_back(e.data());
    argv.push_back(nullptr);
    envp.push_back(nullptr);
    begin_second(*block_, 0); // it writes its number itself (open)
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_adddup2(&files, memory_, kMemoryAt);
    posix_spawn_file_actions_adddup2(&files, both[1], kSocketAt);
    if (!what.folder.empty())
        posix_spawn_file_actions_addchdir_np(&files, what.folder.c_str());
    pid_t pid = 0;
    const int code = posix_spawn(&pid, program.c_str(), &files, nullptr, argv.data(), envp.data());
    posix_spawn_file_actions_destroy(&files);
    ::close(both[1]);
    if (code != 0)
        return fail(error, std::string("posix_spawn failed: ") + std::strerror(code));
    pid_ = std::uint32_t(pid);
    exit_code_ = -1;
    return true;
}

bool Link::runs()
{
    if (!pid_ || exit_code_ != -1)
        return false;
    int status = 0;
    if (waitpid(pid_t(pid_), &status, WNOHANG) == 0)
        return true;
    exit_code_ = WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
    return false;
}

void Link::end(int wait_ms)
{
    if (!runs())
        return;
    block_->asks.fetch_or(kAskEnd);
    for (int waited = 0; waited < wait_ms && runs(); waited += 20)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    if (runs())
    {
        kill(pid_t(pid_), SIGKILL);
        for (int i = 0; i < 250 && runs(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    block_->asks.fetch_and(~std::uint32_t(kAskEnd));
}

bool Link::open(std::string *error)
{
    if (!is_second())
        return fail(error, "this program is no second one");
    // Not for the programs that this one starts.
    fcntl(kMemoryAt, F_SETFD, FD_CLOEXEC);
    fcntl(kSocketAt, F_SETFD, FD_CLOEXEC);
    void *const at = mmap(nullptr, sizeof(Block), PROT_READ | PROT_WRITE, MAP_SHARED, kMemoryAt, 0);
    if (at == MAP_FAILED)
        return fail(error, std::string("no shared memory: ") + std::strerror(errno));
    block_ = static_cast<Block *>(at);
    if (!fits(block_))
        return fail(error, "the first program is of another build");
    block_->second_pid.store(std::uint32_t(getpid()));
    memory_ = kMemoryAt;
    theirs_ = kSocketAt;
    std::thread([] {
        for (;;)
        {
            pollfd p{kSocketAt, 0, 0}; // nothing is ever sent this way: only its end is told
            if (poll(&p, 1, -1) > 0 && (p.revents & (POLLHUP | POLLERR | POLLNVAL)))
                _exit(0);
        }
    }).detach();
    return true;
}

std::uint64_t Link::give(std::uint64_t native)
{
    const std::uint64_t number = ++gives_;
    std::uint64_t word = number;
    iovec part{&word, sizeof(word)};
    alignas(cmsghdr) char room[CMSG_SPACE(sizeof(int))] = {};
    msghdr message{};
    message.msg_iov = &part;
    message.msg_iovlen = 1;
    message.msg_control = room;
    message.msg_controllen = sizeof(room);
    cmsghdr *const head = CMSG_FIRSTHDR(&message);
    head->cmsg_level = SOL_SOCKET;
    head->cmsg_type = SCM_RIGHTS;
    head->cmsg_len = CMSG_LEN(sizeof(int));
    const int file = int(native);
    std::memcpy(CMSG_DATA(head), &file, sizeof(file));
    return sendmsg(theirs_, &message, MSG_NOSIGNAL) == ssize_t(sizeof(word)) ? number : 0;
}

void Link::drain()
{
    for (;;)
    {
        std::uint64_t word = 0;
        iovec part{&word, sizeof(word)};
        alignas(cmsghdr) char room[CMSG_SPACE(sizeof(int))] = {};
        msghdr message{};
        message.msg_iov = &part;
        message.msg_iovlen = 1;
        message.msg_control = room;
        message.msg_controllen = sizeof(room);
        if (recvmsg(ours_, &message, MSG_DONTWAIT | MSG_CMSG_CLOEXEC) != ssize_t(sizeof(word)))
            return;
        for (cmsghdr *head = CMSG_FIRSTHDR(&message); head; head = CMSG_NXTHDR(&message, head))
            if (head->cmsg_level == SOL_SOCKET && head->cmsg_type == SCM_RIGHTS)
            {
                int file = -1;
                std::memcpy(&file, CMSG_DATA(head), sizeof(file));
                got_.emplace_back(word, file);
            }
    }
}

bool Link::take(std::uint64_t given, std::uint64_t &native)
{
    drain();
    // It stays with us: the first makes its device anew between the menu and the game, and takes the same pictures again.
    // What the second made long before is gone.
    std::erase_if(got_, [given](const std::pair<std::uint64_t, int> &old) {
        if (old.first + 8 >= given)
            return false;
        ::close(old.second);
        return true;
    });
    for (const auto &[number, file] : got_)
        if (number == given)
        {
            const int own = fcntl(file, F_DUPFD_CLOEXEC, 0);
            native = std::uint64_t(own);
            return own >= 0;
        }
    return false;
}

void Link::close_native(std::uint64_t native) { ::close(int(native)); }

#endif

} // namespace bf::split
