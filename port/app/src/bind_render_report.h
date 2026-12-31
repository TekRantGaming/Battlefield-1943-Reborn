// The file of a test's report, written by a thread of its own. A report is written every 120 frames of play, and on a
// full PC to open and close one small file took 1 to 5 seconds: the thread that draws stood that long, and the game
// with it (docs/app-render.md, "The long stops"). Here the caller writes into a pipe and only the other thread waits
// for the disk. Of two reports for one file the newer one stays, in whatever order their threads come to the disk.
#pragma once
#include <cstdint>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#else
#include <unistd.h>
#endif

#include "renderer/sync/src/thread_name.h"

namespace bf::app::render {

class ReportFiles {
 public:
  // The report's text goes into the FILE, which the caller closes. Null when there is none.
  static FILE* open(const std::string& path) {
    int ends[2] = {-1, -1};
#if defined(_WIN32)
    if (_pipe(ends, 1 << 20, _O_BINARY | _O_NOINHERIT) != 0) return nullptr;
    FILE* const to = _fdopen(ends[1], "wb");
#else
    if (pipe(ends) != 0) return nullptr;
    FILE* const to = fdopen(ends[1], "w");
#endif
    if (!to) {
      close_end(ends[0]);
      close_end(ends[1]);
      return nullptr;
    }
    ReportFiles& all = files();
    uint64_t number;
    {
      std::lock_guard<std::mutex> hold(all.lock_);
      number = ++all.given_;
    }
    std::thread([from = ends[0], path, number] {
      name_this_thread("BF Report");
      write(from, path, number);
    }).detach();
    return to;
  }

  // The program's end: a report asked for after this is written by the caller itself, after the ones under way.
  static FILE* open_last(const std::string& path) {
    ReportFiles& all = files();
    std::lock_guard<std::mutex> disk(all.disk_);
    std::lock_guard<std::mutex> hold(all.lock_);
    all.written_[path] = ++all.given_;
    return std::fopen(path.c_str(), "w");
  }

 private:
  // Never destroyed: a writer may still run when the program ends.
  static ReportFiles& files() {
    static ReportFiles* const all = new ReportFiles;
    return *all;
  }

  static void close_end(int end) {
#if defined(_WIN32)
    _close(end);
#else
    ::close(end);
#endif
  }

  static void write(int from, const std::string& path, uint64_t number) {
    std::string text;
    for (char part[16384];;) {
#if defined(_WIN32)
      const int got = _read(from, part, sizeof(part));
#else
      const long got = ::read(from, part, sizeof(part));
#endif
      if (got <= 0) break;
      text.append(part, size_t(got));
    }
    close_end(from);
    ReportFiles& all = files();
    std::lock_guard<std::mutex> disk(all.disk_);
    {
      std::lock_guard<std::mutex> hold(all.lock_);
      uint64_t& last = all.written_[path];
      if (last > number) return;  // a newer one is there
      last = number;
    }
    if (FILE* const f = std::fopen(path.c_str(), "wb")) {
      std::fwrite(text.data(), 1, text.size(), f);
      std::fclose(f);
    }
  }

  std::mutex disk_;  // one file at a time
  std::mutex lock_;  // the fields below
  uint64_t given_ = 0;
  std::map<std::string, uint64_t> written_;  // of each file the number of its report
};

}  // namespace bf::app::render
