// perf-1219 (D2105), a measuring build only (BF_PGO_GENERATE, CMakeLists.txt): clang's profile counts written every
// 20 s to LLVM_PROFILE_FILE, whole each time, so a run that ends without exit() still leaves its counts. The file
// name is set here: the profile runtime this toolchain has (a MinGW archive) registers itself from a static
// constructor that the MSVC C runtime never runs.
#if defined(BF_PGO_GENERATE)
#include <chrono>
#include <cstdlib>
#include <thread>

extern "C" int __llvm_profile_write_file(void);
extern "C" void __llvm_profile_set_filename(const char*);

namespace {
struct PgoWriter {
  PgoWriter() {
#if defined(_MSC_VER) || defined(_WIN32)
    char* path = nullptr;
    size_t length = 0;
    if (_dupenv_s(&path, &length, "LLVM_PROFILE_FILE") || !path) return;
    __llvm_profile_set_filename(path);  // (kept: the runtime holds the pointer)
#else
    const char* path = std::getenv("LLVM_PROFILE_FILE");
    if (!path) return;
    __llvm_profile_set_filename(path);
#endif
    std::thread([] {
      for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(20));
        __llvm_profile_write_file();
      }
    }).detach();
  }
} g_pgo_writer;
}  // namespace
#endif
