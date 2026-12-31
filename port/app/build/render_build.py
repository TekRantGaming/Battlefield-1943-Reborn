"""Our renderer in the host program (docs/app-render.md): which files of port/renderer join it, and how they compile.

app_build.py uses this file for its compile, link and test. Nothing here runs by itself.

The renderer's files need no SDK of ReXGlue and no NativeXRenderer. They read the Vulkan headers, xxHash and Dear
ImGui from port/third_party (reborn_build.THIRD). Their compile, and the compile of the files of port/app/src that hold
the renderer (HOLDERS), is checked with reborn_build.rexglue_files, which knows Reborn's own folders.
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
APP = os.path.dirname(HERE)
PORT = os.path.dirname(APP)
ROOT = os.path.dirname(PORT)
sys.path.insert(0, os.path.join(PORT, 'runtime', 'build'))
sys.path.insert(0, os.path.join(PORT, 'reborn', 'build'))
sys.path.insert(0, os.path.join(PORT, 'renderer', 'features', 'weather'))
import program_build as weather_build  # noqa: E402  (the sky, the weather and the night: docs/r2d/sky.md)
import fsr3_build  # noqa: E402
import reborn_build  # noqa: E402
import runtime_build as rb  # noqa: E402

RENDERER = os.path.join(PORT, 'renderer')
# Whole folders: every .cpp of each.
FOLDERS = ['backend', 'device/src', 'resources/src', 'draw/src', 'cmdbuf/src', 'sync/src', 'features/present/src', 'features/split',
           'shaders/translate']
FILES = ['features/frame/frame_points.cpp', 'features/game/frame.cpp', 'features/game/kept_draws.cpp']
# Each of these files names more, one a line: the shaders made in the program, and the features. A feature's glue joins
# the frame's list by a static object, so they are linked as objects.
FEATURE_LISTS = ['shaders/sources.txt', 'features/api/sources.txt']
LIBRARY_INCLUDES = [('Vulkan-Headers', 'include'), ('xxHash',), ('imgui',)]
# The files of port/app/src that hold the renderer.
HOLDERS = ('bind_render', 'bind_frame', 'bind_features', 'bind_sky', 'bind_library', 'bind_record', 'bind_stream',
           'bind_play')
# Hooks of Reborn's over which the renderer has its own, which runs Reborn's: the object, and the function. Reborn's is
# renamed bf_reborn_<name> in a copy of the object, which is linked in place of it.
SHARED_HOOKS = [('reborn_game_fixes.o', 'sub_827BE2D0')]


def slashes(path):
    return path.replace('\\', '/')


def weather_third_party():
    """The folder with the WeatherSphere that our sky and weather are written for: its constant block, its shaders and its
    pictures go with the release of the code beside them."""
    return os.path.join(reborn_build.REBORN, 'third_party')


# Is NVIDIA's DLSS in the program, in its menu and beside it? TekRantGaming decided so on 28 December 2026 (docs/r2d/temporal.md,
# "The licences of the libraries"). False keeps all of it out, and so does BF_BUILD_DLSS=0 in the environment.
DLSS = True


# Is Intel's XeSS in the program, in its menu and beside it? Not now: on 28 December 2026 the graphics device was lost while it
# ran, and nobody knows why yet (docs/r2d/temporal.md, "Intel XeSS is left out"). A test build has it with BF_BUILD_XESS=1.
XESS = False


def xess():
    """Is XeSS in this build? On Linux it is in none: Intel has no library for it."""
    return rb.WINDOWS and os.environ.get('BF_BUILD_XESS', '1' if XESS else '0') == '1'


def dlss():
    """NVIDIA's DLSS SDK (its headers and the small library for the link), or None in a build without DLSS and on Linux.
    Its licence keeps it out of this repository. Reborn's own private build has it, from NVIDIA's GitHub (NVIDIA/DLSS)."""
    if not rb.WINDOWS or os.environ.get('BF_BUILD_DLSS', '1' if DLSS else '0') != '1':
        return None
    builds = reborn_build.REBORN_BUILDS
    if reborn_build.JOINED and 'BF_BUILD_DLSS' not in os.environ and not os.path.isdir(builds):
        return None  # whoever builds the public source has no SDK of NVIDIA's, and needs none
    for preset in sorted(os.listdir(builds)) if os.path.isdir(builds) else []:
        parts = os.path.join(reborn_build.REBORN_BUILDS, preset, '_deps')
        for name in sorted(os.listdir(parts), reverse=True) if os.path.isdir(parts) else []:
            library = os.path.join(parts, name, 'lib', 'Windows_x86_64', 'x64', 'nvsdk_ngx_d.lib')
            if name.startswith('nvidia-dlss-') and os.path.isfile(library):
                return os.path.join(parts, name, 'include'), library
    raise SystemExit('this build is to have NVIDIA DLSS, and its SDK is not there: %s has no _deps/nvidia-dlss-* with include and '
                     'lib/Windows_x86_64/x64/nvsdk_ngx_d.lib. BF_BUILD_DLSS=0 builds without DLSS' % builds)


def dlss_library(folder):
    """The library for the link, as a list, from a copy in the build's own folder: the linker writes the path of a library that has
    debug information into the PDB, and nothing of a release may say where this PC keeps its files."""
    if not dlss():
        return []
    copy = os.path.join(folder, os.path.basename(dlss()[1]))
    shutil.copyfile(dlss()[1], copy)
    return [copy]


def sources():
    out = []
    for folder in FOLDERS:
        at = os.path.join(RENDERER, *folder.split('/'))
        out += [os.path.join(at, n) for n in sorted(os.listdir(at))
                if n.endswith('.cpp')]
    names = list(FILES)
    for listed in FEATURE_LISTS:
        with open(os.path.join(RENDERER, *listed.split('/')), encoding='utf-8') as inp:
            names += [line.strip() for line in inp if line.strip() and not line.startswith('#')]
    out += [os.path.join(RENDERER, *name.split('/')) for name in names]
    return out + weather_build.sources(weather_third_party())


def is_renderer(source):
    return slashes(source).lower().startswith(slashes(RENDERER).lower() + '/') or weather_build.is_ours(source)


def holds_renderer(source):
    """A file of port/app that includes the renderer's headers: those of HOLDERS and render_test."""
    name = os.path.basename(source)
    return slashes(source).lower().startswith(slashes(APP).lower() + '/') and (
        name.startswith(HOLDERS) or name.startswith('render_'))


def flags(source):
    """The flags a file needs over the host's own, or [] for one that has nothing of the renderer."""
    weather = weather_build.is_ours(source) or os.path.basename(source).startswith(('bind_sky', 'ground_game'))
    if not is_renderer(source) and not holds_renderer(source) and not weather:
        return []
    out = []
    if weather:
        out += weather_build.flags(os.path.join(weather_third_party(), 'weathersphere'),
                                   os.path.join(reborn_build.OUT, 'stage'), reborn_build.THIRD)
    for part in LIBRARY_INCLUDES:
        out += ['-isystem', os.path.join(reborn_build.THIRD, *part)]
    if os.path.basename(source) == 'fsr_source.cpp' and not rb.WINDOWS:
        out += fsr3_build.flags()
    if os.path.basename(source) == 'dlss.cpp' and dlss():
        out += ['-isystem', dlss()[0]]
    if os.path.basename(source) == 'xess.cpp' and not xess():
        out += ['-DBF_NO_XESS']
    if os.path.basename(source).startswith('render_'):  # a test reads the sources' headers by their folder
        out += ['-I' + os.path.join(APP, 'src')]
    return out + ['-D_CRT_SECURE_NO_WARNINGS']


def foreign_files(dependencies):
    """The files of ReXGlue or NativeXRenderer among those a compile read."""
    return reborn_build.rexglue_files(dependencies)


def shared_hooks(objects, folder):
    """The link's list of Reborn's objects with the hooks of SHARED_HOOKS renamed in copies, written to folder."""
    out = list(objects)
    for name, function in SHARED_HOOKS:
        at = [i for i, path in enumerate(out) if os.path.basename(path) == name]
        if len(at) != 1:
            raise SystemExit('%s is not one of the objects of Reborn' % name)
        copy = os.path.join(folder, 'renamed_' + name)
        subprocess.run([rb.tool('llvm-objcopy'), '--redefine-sym', '%s=bf_reborn_%s' % (function, function),
                        out[at[0]], copy], check=True)
        out[at[0]] = copy
    return out
