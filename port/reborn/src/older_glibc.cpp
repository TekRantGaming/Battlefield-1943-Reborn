// The program for Linux is built on glibc 2.39 and must start on 2.35 (Ubuntu 22.04, Debian 12), as Reborn's does. Eleven
// names of the C library would ask for a newer one: strtol and scanf in the form of C23 (they read 0b101 too), an fmod
// without errno, and arc4random for std::random_device. They are defined here on top of what glibc 2.35 has, for the
// program (reborn_build.py) and for SDL's library (sdl_build.py). app_build.py's link checks the result.
#if defined(__linux__)
#include <cstdarg>
#include <cstddef>
#include <sys/random.h>
#endif
#if defined(__GLIBC__)

struct _IO_FILE;
extern "C" {
#define OURS __attribute__((visibility("hidden"), used))
// Declared by hand: with the C library's own headers these names would be the newer ones again.
#define SAME(result, name, text)                                                              \
    result name(const text*, text**, int);                                                    \
    OURS result __isoc23_##name(const text* s, text** e, int base) { return name(s, e, base); }
SAME(long, strtol, char)
SAME(long long, strtoll, char)
SAME(unsigned long, strtoul, char)
SAME(unsigned long long, strtoull, char)
SAME(long, wcstol, wchar_t)
#undef SAME

int __isoc99_vsscanf(const char*, const char*, va_list);
int __isoc99_vfscanf(_IO_FILE*, const char*, va_list);
OURS int __isoc23_vsscanf(const char* s, const char* form, va_list to) { return __isoc99_vsscanf(s, form, to); }
OURS int __isoc23_sscanf(const char* s, const char* form, ...) {
    va_list to;
    va_start(to, form);
    const int found = __isoc99_vsscanf(s, form, to);
    va_end(to);
    return found;
}
OURS int __isoc23_fscanf(_IO_FILE* file, const char* form, ...) {
    va_list to;
    va_start(to, form);
    const int found = __isoc99_vfscanf(file, form, to);
    va_end(to);
    return found;
}

double older_fmod(double, double);
float older_fmodf(float, float);
__asm__(".symver older_fmod, fmod@GLIBC_2.2.5");
__asm__(".symver older_fmodf, fmodf@GLIBC_2.2.5");
OURS double fmod(double x, double y) { return older_fmod(x, y); }
OURS float fmodf(float x, float y) { return older_fmodf(x, y); }

OURS unsigned arc4random() {
    unsigned value = 0;
    while (getrandom(&value, sizeof(value), 0) != static_cast<long>(sizeof(value))) {
    }
    return value;
}
}
#endif
