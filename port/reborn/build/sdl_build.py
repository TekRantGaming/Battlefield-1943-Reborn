"""SDL 3, built here from its own sources as a library beside the program: SDL3.dll on Windows, libSDL3.so.0 on Linux
(part of reborn_build.py).

SDL is Sam Lantinga's and its contributors' (zlib licence, port/third_party/sdl3). The program takes its window,
pads, keyboard, mouse and sound from it. The library is a complete SDL 3 for other programs too: every name of its
interface is there, and SDL's own switch SDL3_DYNAMIC_API still puts another SDL 3 in its place.

CONFIG is what SDL's CMake finds and chooses, written down: what holds on both systems, and what one of them has
alone. It is the choice of ReXGlue's build of SDL, which the program used until 23 December 2026, but for parts that
nothing of ours calls: SDL's own drawing (its GPU interface), Steam's storage and PipeWire's cameras. SDL's 2D
drawing, cameras, haptics, sensors and power were off there too. Pads still rumble: that goes through SDL's gamepad
part.

SOURCES are the files that give something under this configuration.

On Linux SDL opens the system's libraries by itself (OPENED), so that the program starts on a PC without one of
them. Their headers must be there for the build. On Ubuntu these are the packages libx11-dev libxext-dev
libxcursor-dev libxi-dev libxfixes-dev libxrandr-dev libxss-dev libxtst-dev libwayland-dev libxkbcommon-dev
libdecor-0-dev libasound2-dev libpulse-dev libpipewire-0.3-dev libudev-dev libdbus-1-dev libfribidi-dev libthai-dev.

VERIFIED on 23 December 2026 for Windows, beside the library of ReXGlue's build: the same 1,285 names, and the same
answers of 107 of them (screens and their modes, sound devices, a hidden window, a pad of the test's own, key names,
the 309 pads it knows, 2,000 sounds turned into other formats, bit for bit).
"""
import os
import subprocess

import runtime_build
from library_build import compile_all, link, run, version_resource

WINDOWS = runtime_build.WINDOWS
NAME = 'SDL3.dll' if WINDOWS else 'libSDL3.so.0'
OLDER_GLIBC = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'src', 'older_glibc.cpp')
VERSION = (3, 5, 0)
CONFIG = {
    'HAVE_': '''GCC_ATOMICS FLOAT_H STDARG_H STDDEF_H STDINT_H LIBC INTTYPES_H LIMITS_H MALLOC_H MATH_H MEMORY_H
        SIGNAL_H STDIO_H STDLIB_H STRING_H SYS_TYPES_H WCHAR_H MALLOC GETENV PUTENV ABS MEMSET MEMCPY MEMMOVE MEMCMP
        WCSLEN WCSNLEN WCSSTR WCSCMP WCSNCMP WCSTOL STRLEN STRNLEN STRPBRK STRCHR STRRCHR STRSTR STRTOL STRTOUL
        STRTOLL STRTOULL STRTOD ATOI ATOF STRCMP STRNCMP VSSCANF VSNPRINTF ACOS ACOSF ASIN ASINF ATAN ATANF ATAN2
        ATAN2F CEIL CEILF COPYSIGN COPYSIGNF COS COSF EXP EXPF FABS FABSF FLOOR FLOORF FMOD FMODF ISINF
        ISINF_FLOAT_MACRO ISNAN ISNAN_FLOAT_MACRO LOG LOGF LOG10 LOG10F LROUND LROUNDF MODF MODFF POW POWF ROUND
        ROUNDF SCALBN SCALBNF SIN SINF SQRT SQRTF TAN TANF TRUNC TRUNCF _EXIT''',
    'SDL_': '''RENDER_DISABLED CAMERA_DISABLED HAPTIC_DISABLED POWER_DISABLED SENSOR_DISABLED GPU_DISABLED
        AUDIO_DRIVER_DUMMY JOYSTICK_HIDAPI JOYSTICK_VIRTUAL HAPTIC_DUMMY SENSOR_DUMMY VIDEO_DRIVER_DUMMY
        VIDEO_DRIVER_OFFSCREEN CAMERA_DRIVER_DUMMY TRAY_DUMMY DISABLE_LSX DISABLE_LASX DISABLE_NEON''',
}
CONFIG_WINDOWS = {
    'HAVE_': '''_STRREV ITOA _LTOA _ULTOA _I64TOA _UI64TOA _COPYSIGN _FSEEKI64 DDRAW_H DSOUND_H DINPUT_H XINPUT_H
        WINDOWS_GAMING_INPUT_H GAMEINPUT_H DXGI_H DXGI1_5_H DXGI1_6_H MMDEVICEAPI_H TPCSHRD_H ROAPI_H
        SHELLSCALINGAPI_H''',
    'SDL_': '''AUDIO_DRIVER_DSOUND AUDIO_DRIVER_WASAPI JOYSTICK_DINPUT JOYSTICK_GAMEINPUT JOYSTICK_RAWINPUT
        JOYSTICK_WGI JOYSTICK_XINPUT PROCESS_WINDOWS LOADSO_WINDOWS THREAD_GENERIC_COND_SUFFIX
        THREAD_GENERIC_RWLOCK_SUFFIX THREAD_WINDOWS TIME_WINDOWS TIMER_WINDOWS VIDEO_DRIVER_WINDOWS
        FILESYSTEM_WINDOWS FSOPS_WINDOWS''',
}
CONFIG_LINUX = {  # SDL's CMake also found strlcpy, strlcat, wcslcpy, wcslcat: older systems have no such functions
    'HAVE_': '''ALLOCA_H ICONV_H STRINGS_H DLOPEN FDATASYNC GETHOSTNAME SETENV UNSETENV BCOPY INDEX RINDEX STRTOK_R
        ISINFF ISNANF FOPEN64 FSEEKO FSEEKO64 MEMFD_CREATE POSIX_FALLOCATE SIGACTION SIGTIMEDWAIT SA_SIGACTION
        ST_MTIM SETJMP NANOSLEEP GMTIME_R LOCALTIME_R NL_LANGINFO SYSCONF CLOCK_GETTIME GETPAGESIZE ICONV
        PTHREAD_SETNAME_NP SEM_TIMEDWAIT GETAUXVAL PPOLL GETRESUID GETRESGID DBUS_DBUS_H FCITX INOTIFY_INIT1 INOTIFY
        O_CLOEXEC LINUX_INPUT_H LIBUDEV_H LIBDECOR_H FRIBIDI_H LIBTHAI_H POSIX_SPAWN_FILE_ACTIONS_ADDCHDIR_NP''',
    'SDL_': '''AUDIO_DRIVER_ALSA AUDIO_DRIVER_PIPEWIRE AUDIO_DRIVER_PULSEAUDIO INPUT_LINUXEV INPUT_LINUXKD
        JOYSTICK_LINUX PROCESS_POSIX LOADSO_DLOPEN THREAD_PTHREAD THREAD_PTHREAD_RECURSIVE_MUTEX TIME_UNIX
        TIMER_UNIX VIDEO_DRIVER_WAYLAND VIDEO_DRIVER_X11 VIDEO_DRIVER_X11_HAS_XKBLIB
        VIDEO_DRIVER_X11_SUPPORTS_GENERIC_EVENTS VIDEO_DRIVER_X11_XCURSOR VIDEO_DRIVER_X11_XDBE
        VIDEO_DRIVER_X11_XFIXES VIDEO_DRIVER_X11_XINPUT2 VIDEO_DRIVER_X11_XINPUT2_SUPPORTS_MULTITOUCH
        VIDEO_DRIVER_X11_XINPUT2_SUPPORTS_SCROLLINFO VIDEO_DRIVER_X11_XINPUT2_SUPPORTS_GESTURE
        VIDEO_DRIVER_X11_XRANDR VIDEO_DRIVER_X11_XSCRNSAVER VIDEO_DRIVER_X11_XSHAPE VIDEO_DRIVER_X11_XSYNC
        VIDEO_DRIVER_X11_XTEST VIDEO_VULKAN FILESYSTEM_UNIX FSOPS_POSIX USE_IME''',
    '': 'DYNAPI_NEEDS_DLOPEN',
}
OPENED = {
    'AUDIO_DRIVER_ALSA_DYNAMIC': 'libasound.so.2',
    'AUDIO_DRIVER_PIPEWIRE_DYNAMIC': 'libpipewire-0.3.so.0',
    'AUDIO_DRIVER_PULSEAUDIO_DYNAMIC': 'libpulse.so.0',
    'FRIBIDI_DYNAMIC': 'libfribidi.so.0',
    'LIBTHAI_DYNAMIC': 'libthai.so.0',
    'UDEV_DYNAMIC': 'libudev.so.1',
    'VIDEO_DRIVER_WAYLAND_DYNAMIC': 'libwayland-client.so.0',
    'VIDEO_DRIVER_WAYLAND_DYNAMIC_CURSOR': 'libwayland-cursor.so.0',
    'VIDEO_DRIVER_WAYLAND_DYNAMIC_EGL': 'libwayland-egl.so.1',
    'VIDEO_DRIVER_WAYLAND_DYNAMIC_LIBDECOR': 'libdecor-0.so.0',
    'VIDEO_DRIVER_WAYLAND_DYNAMIC_XKBCOMMON': 'libxkbcommon.so.0',
    'VIDEO_DRIVER_X11_DYNAMIC': 'libX11.so.6',
    'VIDEO_DRIVER_X11_DYNAMIC_XCURSOR': 'libXcursor.so.1',
    'VIDEO_DRIVER_X11_DYNAMIC_XEXT': 'libXext.so.6',
    'VIDEO_DRIVER_X11_DYNAMIC_XFIXES': 'libXfixes.so.3',
    'VIDEO_DRIVER_X11_DYNAMIC_XINPUT2': 'libXi.so.6',
    'VIDEO_DRIVER_X11_DYNAMIC_XRANDR': 'libXrandr.so.2',
    'VIDEO_DRIVER_X11_DYNAMIC_XSS': 'libXss.so.1',
    'VIDEO_DRIVER_X11_DYNAMIC_XTEST': 'libXtst.so.6',
}
SOURCES = {  # a name without an ending is SDL_<name>.c
    '': 'SDL.c assert error guid hashtable hints log properties utils',
    'atomic': 'atomic spinlock',
    'audio': 'audio audiocvt audioqueue audioresample audiotypecvt mixer wave',
    'audio/dummy': 'dummyaudio',
    'camera': 'camera',
    'core': 'core_unsupported',
    'cpuinfo': 'cpuinfo',
    'dialog': 'dialog dialog_utils',
    'dynapi': 'dynapi',
    'events': '''categories clipboardevents displayevents dropevents events eventwatch keyboard keymap mouse pen quit
        touch windowevents''',
    'filesystem': 'filesystem',
    'gpu': 'gpu',
    'gpu/xr': 'openxrdyn',
    'haptic': 'haptic',
    'haptic/dummy': 'syshaptic',
    'haptic/hidapi': 'hidapihaptic hidapihaptic_lg4ff',
    'hidapi': 'hidapi',
    'io': 'asyncio iostream',
    'io/generic': 'asyncio_generic',
    'joystick': 'controller_type.c gamepad joystick steam_virtual_gamepad',
    'joystick/hidapi': '''hidapi_8bitdo hidapi_combined hidapi_flydigi hidapi_gamecube hidapi_gamesir hidapi_gip
        hidapi_lg4ff hidapi_luna hidapi_ps3 hidapi_ps4 hidapi_ps5 hidapi_rumble hidapi_shield hidapi_sinput
        hidapi_stadia hidapi_steam hidapi_steam_hori hidapi_steam_triton hidapi_steamdeck hidapi_switch hidapi_wii
        hidapi_xbox360 hidapi_xbox360w hidapi_xboxone hidapi_zuiki hidapijoystick report_descriptor''',
    'joystick/virtual': 'virtualjoystick',
    'locale': 'locale',
    'main': 'main_callbacks',
    'main/generic': 'sysmain_callbacks',
    'misc': 'url',
    'power': 'power',
    'process': 'process',
    'render': 'render yuv_sw',
    'sensor': 'sensor',
    'sensor/dummy': 'dummysensor',
    'stdlib': 'crc16 crc32 getenv iconv malloc memcpy memmove memset murmur3 qsort random stdlib string strtokr',
    'storage': 'storage',
    'storage/generic': 'genericstorage',
    'thread': 'thread',
    'time': 'time',
    'timer': 'timer',
    'tray': 'tray_utils',
    'tray/dummy': 'tray',
    'video': '''RLEaccel blit blit_0 blit_1 blit_A blit_N blit_auto blit_copy blit_slow bmp clipboard fillrect pixels
        rect rotate stb stretch surface video video_unsupported yuv''',
    'video/dummy': 'nullevents nullframebuffer nullvideo',
    'video/offscreen': 'offscreenevents offscreenframebuffer offscreenvideo offscreenwindow',
    'video/yuv2rgb': 'yuv_rgb_sse.c yuv_rgb_std.c',
}
SOURCES_WINDOWS = {
    'audio/directsound': 'directsound',
    'audio/wasapi': 'wasapi',
    'core/windows': 'SDL_gameinput.cpp hid immdevice windows xinput',
    'dialog/windows': 'windowsdialog',
    'filesystem/windows': 'sysfilesystem sysfsops',
    'joystick/gdk': 'SDL_gameinputjoystick.cpp',
    'joystick/windows': 'dinputjoystick rawinputjoystick windows_gaming_input windowsjoystick xinputjoystick',
    'loadso/windows': 'sysloadso',
    'locale/windows': 'syslocale',
    'main/windows': 'sysmain_runapp',
    'misc/windows': 'sysurl',
    'process/windows': 'windowsprocess',
    'thread/generic': 'syscond sysrwlock',
    'thread/windows': 'syscond_cv sysmutex sysrwlock_srw syssem systhread systls',
    'time/windows': 'systime',
    'timer/windows': 'systimer',
    'video/windows': '''SDL_windowsgameinput.cpp windowsclipboard windowsevents windowsframebuffer windowskeyboard
        windowsmessagebox windowsmodes windowsmouse windowsrawinput windowsshape windowsvideo windowswindow''',
}
SOURCES_LINUX = {
    '': 'list',
    'audio/alsa': 'alsa_audio',
    'audio/pipewire': 'pipewire',
    'audio/pulseaudio': 'pulseaudio',
    'core/linux': 'dbus evdev evdev_capabilities evdev_kbd fcitx ime progressbar system_theme threadprio udev',
    'core/unix': 'appid fribidi gtk libthai poll',
    'dialog/unix': 'portaldialog unixdialog zenitydialog zenitymessagebox',
    'events': 'imKStoUCS.c keysym_to_keycode keysym_to_scancode scancode_tables',
    'filesystem/posix': 'sysfsops',
    'filesystem/unix': 'sysfilesystem',
    'joystick/linux': 'sysjoystick',
    'loadso/dlopen': 'sysloadso',
    'locale/unix': 'syslocale',
    'main': 'runapp',
    'misc/unix': 'sysurl',
    'process/posix': 'posixprocess',
    'thread/pthread': 'syscond sysmutex sysrwlock syssem systhread systls',
    'time/unix': 'systime',
    'timer/unix': 'systimer',
    'video': 'vulkan_utils',
    'video/offscreen': 'offscreenvulkan',
    'video/wayland': '''waylandclipboard waylandcolor waylanddatamanager waylanddyn waylandevents waylandkeyboard
        waylandmessagebox waylandmouse waylandshmbuffer waylandvideo waylandvulkan waylandwindow''',
    'video/x11': '''edid-parse.c x11clipboard x11dyn x11events x11framebuffer x11keyboard x11messagebox x11modes
        x11mouse x11pen x11settings x11shape x11toolkit x11touch x11video x11vulkan x11window
        x11xfixes x11xinput2 x11xsync x11xtest xsettings-client.c''',
}
WINDOWS_LIBRARIES = ['kernel32', 'user32', 'gdi32', 'winmm', 'imm32', 'ole32', 'oleaut32', 'version', 'uuid',
                     'advapi32', 'setupapi', 'shell32']
LINUX_PACKAGES = 'dbus-1 libpipewire-0.3 fribidi libdecor-0'.split()  # those whose headers are in folders of their own


def pkg_config(*words):
    """What the system says of an installed library."""
    result = subprocess.run(['pkg-config', *words], capture_output=True, text=True)
    if result.returncode:
        raise SystemExit('SDL 3 needs headers that are not here: %s' % result.stderr.strip())
    return result.stdout.split()


def lines():
    """The lines of SDL_build_config.h for this system."""
    out = []
    for part in (CONFIG, CONFIG_WINDOWS if WINDOWS else CONFIG_LINUX):
        out += ['%s%s 1' % (head, name) for head, names in part.items() for name in names.split()]
    if not WINDOWS:
        out += ['SDL_%s "%s"' % item for item in OPENED.items()]
        for name, package in (('XKBCOMMON', 'xkbcommon'), ('LIBDECOR', 'libdecor-0')):
            version = pkg_config('--modversion', package)[0].split('.')
            out += ['SDL_%s_VERSION_%s %s' % (name, *item) for item in zip(('MAJOR', 'MINOR', 'PATCH'), version)]
    return out


def wayland(sdl, folder):
    """The code for the protocols of Wayland that SDL speaks, as the system's wayland-scanner writes it: {file: the
    object's name}."""
    out = {}
    os.makedirs(folder, exist_ok=True)
    for name in sorted(os.listdir(os.path.join(sdl, 'wayland-protocols'))):
        protocol, target = os.path.join(sdl, 'wayland-protocols', name), os.path.join(folder, name[:-len('.xml')])
        for kind, ending in (('client-header', '-client-protocol.h'), ('private-code', '-protocol.c')):
            if not os.path.isfile(target + ending) or os.path.getmtime(target + ending) < os.path.getmtime(protocol):
                run(['wayland-scanner', kind, protocol, target + ending])
        out[target + '-protocol.c'] = 'wayland_' + name[:-len('.xml')]
    return out


def library(sdl, folder):
    """The library, built in folder when something of it changed. Returns what the program's link takes of it."""
    config = os.path.join(folder, 'config')
    runtime_build.write_changed(
        os.path.join(config, 'SDL_build_config.h'),
        "/* Made for Battlefield 1943 Reborn (port/reborn/build/sdl_build.py) in place of what SDL's CMake "
        'writes. */\n#ifndef SDL_build_config_h_\n#define SDL_build_config_h_\n#include <SDL3/SDL_platform_defines.h>\n'
        + ''.join('#define %s\n' % line for line in lines()) + '#endif\n')
    number = '%d.%d.%d' % VERSION
    runtime_build.write_changed(os.path.join(config, 'SDL3', 'SDL_revision.h'),
                                '#ifndef SDL_revision_h_\n#define SDL_revision_h_\n'
                                '#define SDL_REVISION "SDL-%s (Battlefield 1943 Reborn)"\n#endif\n' % number)
    sources = {}
    for part, names in list(SOURCES.items()) + list((SOURCES_WINDOWS if WINDOWS else SOURCES_LINUX).items()):
        for name in names.split():
            path = '/'.join(p for p in (part, name if '.' in name else 'SDL_%s.c' % name) if p)
            sources[os.path.join(sdl, 'src', *path.split('/'))] = os.path.splitext(path)[0].replace('/', '_')
    options = ['-DDLL_EXPORT', '-DUSING_GENERATED_CONFIG_H'] + \
        ['-DSDL_BUILD_%s_VERSION=%d' % item for item in zip(('MAJOR', 'MINOR', 'MICRO'), VERSION)] + \
        ['-I' + config, '-I' + os.path.join(sdl, 'include'), '-I' + os.path.join(sdl, 'src'),
         '-idirafter' + os.path.join(sdl, 'src', 'video', 'khronos')]
    if not WINDOWS:
        sources[OLDER_GLIBC] = 'older_glibc'
        sources.update(wayland(sdl, os.path.join(folder, 'wayland')))
        options += ['-fvisibility=hidden', '-pthread', '-D_REENTRANT', '-I' + os.path.join(folder, 'wayland')]
        options += ['-isystem' + word[2:] for word in pkg_config('--cflags-only-I', *LINUX_PACKAGES)]
        names = os.path.join(sdl, 'src', 'dynapi', 'SDL_dynapi.sym')
        return link(NAME, compile_all(sources, options, folder), folder,
                    ['-Wl,--version-script=' + names, '-pthread', '-lm'], [names])
    parts = compile_all(sources, options, folder)
    about = version_resource(folder, VERSION, {
        'CompanyName': 'Sam Lantinga and contributors', 'FileDescription': 'SDL 3', 'FileVersion': number,
        'InternalName': 'SDL', 'LegalCopyright': 'Copyright (C) 1997 to 2026 Sam Lantinga. zlib licence',
        'OriginalFilename': NAME, 'ProductName': 'Simple DirectMedia Layer', 'ProductVersion': number})
    return link(NAME, parts, folder, [about] + ['-l' + name for name in WINDOWS_LIBRARIES])
