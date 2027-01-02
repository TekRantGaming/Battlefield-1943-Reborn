"""What the program needs beside bf1943.exe, and the resources linked into it (part of app_build.py).

app_build.py link writes build/app/<os>/<variant>/bf1943.exe and calls fill() at its end. "app_build.py folder" calls it
alone, after a change of the data. The folder is then complete: scripts/r2d/game_test.py takes it with --build.

What goes in, as Reborn 0.4.8.14's CMakeLists.txt copies it beside its own program:
- SDL 3 and FFmpeg's sound decoders, which our own build makes (port/reborn/build/sdl_build.py, ffmpeg_build.py), and
  WebView2Loader.dll (Microsoft's, for the news window's videos).
- data, with WeatherSphere's sounds in data/sounds/weather, fonts, and glyphs with our own pictures of the buttons.
- licences: the texts of what the program contains, and the list that says which text is about what
  (port/app/notices/third_party.md). fill() stops when the list names a text that is not there, or a text lies there that
  the list does not name. WeatherSphere's NOTICE goes unchanged with every copy.
- on Windows the libraries of the temporal upscalers (AMD, Intel, NVIDIA), but only when the menu offers these upscalers
  (kTemporalUpscalers in game_menu.cpp). port/third_party/upscaler-libraries says which they are and where they lie.
Not in it: ReXGlue's modules and NativeXRenderer's module, which the program does not use.

The resources: the version in the file's details, the icon and the UTF-8 manifest of bf/src, as Reborn's build links
them. Without that manifest a folder name with an accent cannot be opened.
"""
import hashlib
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PORT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(PORT, 'runtime', 'build'))
sys.path.insert(0, os.path.join(PORT, 'reborn', 'build'))
import reborn_build  # noqa: E402
import render_build  # noqa: E402
import runtime_build as rb  # noqa: E402
sys.path.insert(0, os.path.join(reborn_build.PORT, 'renderer', 'shaders', 'setup'))
import shader_places  # noqa: E402

REBORN = reborn_build.REBORN
THIRD = reborn_build.THIRD
FEATURES = os.path.join(PORT, 'renderer', 'features')
WEATHERSPHERE = reborn_build.WEATHERSPHERE

DRAWN = '5841097E.matched'
SHADERS = 'bf1943-shaders.list'
MORE_SHADERS = os.path.join(PORT, 'renderer', 'shaders', 'data', '5841097E.list')
BOT_MAPS = os.path.join(reborn_build.LOCAL, 'bot-maps')
OWN_WALKS = ('Large_Conquest', 'Gilbert_Islands', 'Isle_of_Arran')  # the maps of ours: Reborn has no walking map for them
# The song of the Christmas light show, the one song of the event that players get (TekRantGaming, 28 December 2026).
EVENT_SONG = os.path.join(os.path.dirname(REBORN), 'server', 'event', 'kinetic_krampus.bfmusic')
DRAWN_LIST = os.path.join(PORT, 'renderer', 'shaders', 'data', DRAWN)
UPSCALERS = os.path.join(THIRD, 'upscaler-libraries')  # the makers' licences and the sums of their libraries
NOTICES = 'Third party notices.md'  # the list
# The name in the folder licences, and the text. Every one must be there.
LICENCES = [
    (NOTICES, os.path.join(PORT, 'app', 'notices', 'third_party.md')),
    ('Small parts.txt', os.path.join(PORT, 'app', 'notices', 'small_parts.txt')),
    ('Isle of Arran heights.txt', os.path.join(PORT, 'app', 'notices', 'arran_heights.txt')),
    ('Isle of Arran sounds.txt', os.path.join(PORT, 'app', 'notices', 'arran_sounds.txt')),
    ('WeatherSphere NOTICE.txt', os.path.join(WEATHERSPHERE, 'NOTICE')),
    ('WeatherSphere.txt', os.path.join(WEATHERSPHERE, 'LICENSE')),
    ('WeatherSphere (MIT).txt', os.path.join(WEATHERSPHERE, 'LICENSE-MIT')),
    ('WeatherSphere (Apache 2.0).txt', os.path.join(WEATHERSPHERE, 'LICENSE-APACHE')),
    ('WeatherSphere in NativeXRenderer.md', os.path.join(FEATURES, 'weather', 'LICENSE-WeatherSphere-in-NativeXRenderer')),
    # ReXGlue and Xenia: what of them our runtime and layer follow, with the BSD licence's words, which go with every copy.
    ('ReXGlue SDK and Xenia, runtime.md', os.path.join(PORT, 'runtime', 'NOTICE.md')),
    ('ReXGlue SDK and Xenia, platform.md', os.path.join(PORT, 'platform', 'NOTICE.md')),
    ('ReXGlue SDK and Xenia, layer.md', os.path.join(PORT, 'reborn', 'NOTICE.md')),
    ('Shader translation.md', os.path.join(PORT, 'renderer', 'shaders', 'translate', 'NOTICE.md')),
    ('NativeXRenderer.txt', os.path.join(PORT, 'renderer', 'LICENSE-NativeXRenderer')),
    ('King Kong Recompiled.txt', os.path.join(FEATURES, 'motion', 'LICENSE-KingKongRecompiled')),
    ('GHMetalRecomp.txt', os.path.join(REBORN, 'licences', 'GHMetalRecomp.txt')),
    ('three.js particle fluids.txt', os.path.join(FEATURES, 'sky', 'NOTICE-threejs-particle-fluids')),
    ('AMD FSR 1.txt', os.path.join(FEATURES, 'present', 'third_party', 'LICENSE-fsr1.txt')),
    ('AMD FSR 3.1.txt', os.path.join(THIRD, 'fidelityfx-fsr3-vk', 'LICENSE.txt')),
    ('AMD FSR SDK.txt', os.path.join(UPSCALERS, 'LICENSE-FSR.txt')),
    *([('Intel XeSS.txt', os.path.join(UPSCALERS, 'LICENSE-XeSS.txt'))] if render_build.xess() else []),
    ('NVIDIA DLSS.txt', os.path.join(UPSCALERS, 'LICENSE-DLSS.txt')),
    ('AMD CAS.txt', os.path.join(FEATURES, 'present', 'third_party', 'LICENSE-cas.txt')),
    ('NVIDIA Image Scaling.txt', os.path.join(FEATURES, 'present', 'third_party', 'LICENSE-nis.txt')),
    ('SMAA.txt', os.path.join(FEATURES, 'aa', 'LICENSE-SMAA.txt')),
    ('XeGTAO.md', os.path.join(FEATURES, 'ao', 'shaders', 'NOTICE.md')),
    ('Apache License 2.0.txt', os.path.join(THIRD, 'Vulkan-Headers', 'LICENSES', 'Apache-2.0.txt')),
    ('SDL 3.txt', os.path.join(THIRD, 'sdl3', 'LICENSE.txt')),
    ('SDL 3, parts of it.txt', os.path.join(PORT, 'app', 'notices', 'sdl3_parts.txt')),
    ('FFmpeg.txt', os.path.join(THIRD, 'FFmpeg', 'COPYING.LGPLv2.1')),
    ('Dear ImGui.txt', os.path.join(THIRD, 'imgui', 'LICENSE.txt')),
    ('xxHash.txt', os.path.join(THIRD, 'xxHash', 'LICENSE')),
    ('toml++.txt', os.path.join(THIRD, 'tomlplusplus', 'LICENSE')),
    ('CLI11.txt', os.path.join(PORT, 'reborn', 'LICENSE-CLI11')),
    ('Vulkan Headers.md', os.path.join(THIRD, 'Vulkan-Headers', 'LICENSE.md')),
    ('miniz.txt', os.path.join(REBORN, 'third_party', 'miniz', 'LICENSE')),
    ('Recast and Detour.txt', os.path.join(REBORN, 'third_party', 'recastnavigation', 'License.txt')),
    ('Microsoft WebView2.txt', os.path.join(REBORN, 'third_party', 'webview2', 'LICENSE.txt')),
    ('vgmstream.txt', os.path.join(REBORN, 'licences', 'vgmstream.txt')),
    ('Oswald font.txt', os.path.join(REBORN, 'fonts', 'OFL.txt')),
    ('Noto Sans JP font.txt', os.path.join(REBORN, 'fonts', 'NotoSansJP-OFL.txt')),
    ('Big Shoulders font.txt', os.path.join(REBORN, 'fonts', 'BigShoulders-OFL.txt')),
    ('Special Elite font.txt', os.path.join(REBORN, 'fonts', 'SpecialElite-LICENSE.txt')),
    ('Button prompts.txt', os.path.join(PORT, 'reborn', 'data', 'glyphs', 'LICENSE.txt')),
    ('Button prompts (Kenney).txt', os.path.join(REBORN, 'glyphs', 'kenney-LICENSE.txt')),
]
# Reborn's own licence is at the top of its repository. A clone has it there. The copy that scripts/coverage/setup.py
# makes has not: read from the clone it was made from.
REBORN_LICENCES = [('Battlefield 1943 Reborn (GNU GPL 3).txt', 'LICENSE'),
                   ('Battlefield 1943 Reborn (licence and additional permission).md', 'LICENSE-EXCEPTION.md'),
                   ('Battlefield 1943 Reborn (MIT, before 25 Nov 2026).md', 'LICENSE-MIT-EARLIER.md')]
# winver.h's numbers that the version resource names. No Windows SDK is needed for the rest.
WINVER = {'VS_VERSION_INFO': '1', 'VS_FFI_FILEFLAGSMASK': '0x3F', 'VOS_NT_WINDOWS32': '0x40004', 'VFT_APP': '1'}


def slashes(path):
    return path.replace('\\', '/')


def files_of(folder):
    """Each file of a folder, by its path from there with /."""
    out = {}
    for at, _, names in os.walk(folder):
        for name in names:
            path = os.path.join(at, name)
            out[slashes(os.path.relpath(path, folder))] = path
    return out


def same(source, target):
    return (os.path.isfile(target) and os.path.getsize(source) == os.path.getsize(target)
            and int(os.path.getmtime(source)) == int(os.path.getmtime(target)))


def mirror(wanted, folder):
    """The folder with these files and no other: {path in it: source}. Returns how many were copied."""
    copied = 0
    for relative, source in sorted(wanted.items()):
        target = os.path.join(folder, *relative.split('/'))
        if same(source, target):
            continue
        os.makedirs(os.path.dirname(target), exist_ok=True)
        if os.path.exists(target):
            os.remove(target)  # a kept copy of the folder may share this file (a hard link), and must not change with it
        shutil.copy2(source, target)
        copied += 1
    if os.path.isdir(folder):
        for relative, path in files_of(folder).items():
            if relative not in wanted:
                os.remove(path)
    return copied


def reborn_licences(folder):
    """Reborn's own licence texts."""
    clone = os.path.join(rb.bflib.local_dir(), 'reborn-src')
    for name, path in REBORN_LICENCES:
        here = os.path.join(reborn_build.COPY, path)
        if os.path.isfile(here):
            with open(here, 'rb') as inp:
                text = inp.read().replace(b'\r\n', b'\n')
        else:
            result = subprocess.run(['git', '-C', clone, 'show', 'v%s:%s' % (reborn_build.RELEASE, path)],
                                    capture_output=True)
            if result.returncode:
                raise SystemExit('no %s: it is not in %s, and %s has no tag v%s'
                                 % (path, reborn_build.COPY, clone, reborn_build.RELEASE))
            text = result.stdout
        with open(os.path.join(folder, name), 'wb') as out:
            out.write(text)


def check_notices(folder):
    """The list of notices names each text of the folder licences, and nothing that is not there. A name with a folder
    lies in the program's folder."""
    texts = set(os.listdir(os.path.join(folder, 'licences')))
    with open(os.path.join(folder, 'licences', NOTICES), encoding='utf-8') as inp:
        named = set(re.findall(r'`([^`\n]+\.(?:md|txt))`', inp.read()))
    faults = ['%s is not in the list' % name for name in sorted(texts - named - {NOTICES})]
    for name in sorted(named):
        path = os.path.join(folder, *(name if '/' in name else 'licences/' + name).split('/'))
        if not os.path.isfile(path):
            faults.append('the list names %s, which is not there' % name)
    if faults:
        raise SystemExit('port/app/notices/third_party.md and the texts differ:\n  %s' % '\n  '.join(faults))


def shader_list(theirs, folder):
    """Reborn's list of where the game's shaders lie in the player's files, with ours behind it, since Reborn reads one list
    (port/renderer/shaders/setup/shader_places.py). Written into the folder where it differs; the path."""
    with open(theirs, 'rb') as inp:
        text = inp.read()
    known = {line.split()[0] for line in text.splitlines() if line.strip()}
    with open(MORE_SHADERS, 'rb') as inp:
        more = [line for line in inp.read().splitlines() if line.strip() and line.split()[0] not in known]
    text = text.rstrip(b'\r\n') + b'\n' + b''.join(line + b'\n' for line in more)
    # A pipeline whose shaders have no place cannot be made at a first start, and nothing says so (docs/r2d/layer.md).
    known |= {line.split()[0] for line in more}
    lost = sorted({name for _, name in shader_places.drawn(DRAWN_LIST)} - {int(name, 16) for name in known if len(name) == 16})
    if lost:
        raise SystemExit('%d shaders of %s have no place in the lists: %s. setup/shader_places.py --drawn finds them.'
                         % (len(lost), DRAWN, ' '.join('%016x' % name for name in lost)))
    path = os.path.join(folder, SHADERS)
    if os.path.isfile(path):
        with open(path, 'rb') as inp:
            if inp.read() == text:
                return path
    with open(path, 'wb') as out:
        out.write(text)
    return path


def upscaler_libraries():
    """The libraries of the temporal upscalers: {name: path}, each with the sum that upscaler-libraries/README.md names.
    None where the menu does not offer them."""
    with open(os.path.join(reborn_build.OUT, 'stage', 'src', 'game_menu.cpp'), encoding='utf-8') as inp:
        offered = re.search(r'^inline constexpr bool kTemporalUpscalers = (true|false);', inp.read(), re.M)
    if not offered:
        raise SystemExit('game_menu.cpp has no line "inline constexpr bool kTemporalUpscalers = true|false;"')
    if not rb.WINDOWS or offered.group(1) == 'false':
        return {}
    with open(os.path.join(UPSCALERS, 'README.md'), encoding='utf-8') as inp:
        sums = dict(re.findall(r'^\| `([^`]+\.dll)` \|.*`([0-9a-f]{64})` \|$', inp.read(), re.M))
    folder = os.environ.get('BF_UPSCALER_LIBRARIES') or os.path.join(rb.bflib.local_dir(), 'r2d', 'vendor', 'upscalers')
    if reborn_build.JOINED and not os.path.isdir(folder):  # whoever builds the public source: the menu then leaves them out by itself
        print('without the temporal upscalers: %s is not there (port/third_party/upscaler-libraries/README.md)' % folder)
        return {}
    if not render_build.dlss():
        del sums['nvngx_dlss.dll']
    if not render_build.xess():
        del sums['libxess.dll']
    out = {}
    for name, wanted in sums.items():
        path = os.path.join(folder, name)
        if not os.path.isfile(path):
            raise SystemExit('the menu offers the temporal upscalers, and %s is not there (port/third_party/'
                             'upscaler-libraries/README.md)' % path)
        with open(path, 'rb') as inp:
            if hashlib.file_digest(inp, 'sha256').hexdigest() != wanted:
                raise SystemExit('%s is not the library that port/third_party/upscaler-libraries/README.md names' % path)
        out[name] = path
    return out


def fill(folder):
    """Everything the program needs beside it, copied where it differs. Returns the count of files copied."""
    wanted = {}
    for name in ('data', 'fonts', 'glyphs'):
        wanted[name] = files_of(os.path.join(REBORN, name))
        if not wanted[name]:
            raise SystemExit('%s has no files' % os.path.join(REBORN, name))
    # Our pictures of buttons and keys in the place of Reborn's (port/reborn/data/make_glyphs.py). Of Reborn's stay the
    # drawings of whole controllers and their licence.
    ours = files_of(os.path.join(PORT, 'reborn', 'data', 'glyphs'))
    if not ours:
        raise SystemExit('port/reborn/data/glyphs has no pictures')
    wanted['glyphs'] = {name: path for name, path in wanted['glyphs'].items()
                        if name.startswith('devices/') or name == 'kenney-LICENSE.txt'}
    wanted['glyphs'].update(ours)
    # The stored pipelines of the SDK's Direct3D 12 renderer: no renderer of this program reads them.
    for name in [n for n in wanted['data'] if n.endswith('.xpso')]:
        del wanted['data'][name]
    # The page "Two ways to play" and the menu's music of Christmas 2026 are out of the program (patch 0214).
    for name in [n for n in wanted['data'] if n.startswith(('briefing/', 'christmas/music/'))]:
        del wanted['data'][name]
    weather = files_of(os.path.join(WEATHERSPHERE, 'data', 'sounds', 'weather'))
    if not weather:
        raise SystemExit('WeatherSphere has no sounds in data/sounds/weather')
    wanted['data'].update(('sounds/weather/' + name, path) for name, path in weather.items())
    # The pictures of our loading screen (port/reborn/include/bf/reborn/menu/loading_page.inc).
    pictures = files_of(os.path.join(PORT, 'reborn', 'data', 'loading'))
    if not pictures:
        raise SystemExit('port/reborn/data/loading has no pictures')
    wanted['data'].update(('loading/' + name, path) for name, path in pictures.items())
    # The bots' walking maps made by our own builder (scripts/r2d/bot_maps.py), which knows a thin wall from a fence. They come from
    # the game's levels, so they are not in git: without them a build carries Reborn's.
    walks = files_of(BOT_MAPS)
    gone = [name + '.nav' for name in OWN_WALKS if name + '.nav' not in walks]
    if walks and gone:
        raise SystemExit('%s has no %s: bots would know no way on that map and take no boat (scripts/r2d/bot_maps.py makes it)' % (BOT_MAPS, ' and no '.join(gone)))
    if gone:
        print('no walking maps of our own in this build: %s has none' % BOT_MAPS)
    wanted['data'].update(('bots/navmesh/' + name, path) for name, path in walks.items() if name.endswith(('.nav', '.nav.sum')))
    # The light show's song, by its one name: the songs of the boss fight beside it stay out. It is not in git.
    wanted['data']['christmas/event/NOTICE.md'] = os.path.join(PORT, 'reborn', 'data', 'christmas', 'event', 'NOTICE.md')
    if os.path.isfile(EVENT_SONG):
        wanted['data']['christmas/event/' + os.path.basename(EVENT_SONG)] = EVENT_SONG
    else:
        print("the Christmas light show has no song in this build: %s is not on this PC" % os.path.basename(EVENT_SONG))
    # What the game is drawn with, by hashes: those pipelines are made first (port/renderer/shaders/setup/matched_lists.py).
    wanted['data']['shaders/' + DRAWN] = os.path.join(PORT, 'renderer', 'shaders', 'data', DRAWN)
    wanted['data']['shaders/' + SHADERS] = shader_list(wanted['data']['shaders/' + SHADERS], os.path.dirname(folder))
    licences = dict(LICENCES)
    if not render_build.xess():  # its row goes with its library
        with open(licences[NOTICES], encoding='utf-8') as inp:
            rows = [line for line in inp if '`Intel XeSS.txt`' not in line]
        licences[NOTICES] = os.path.join(os.path.dirname(folder), NOTICES)
        with open(licences[NOTICES], 'w', encoding='utf-8', newline='\n') as out:
            out.writelines(rows)
    missing = [path for path in licences.values() if not os.path.isfile(path)]
    if missing:
        raise SystemExit('licence texts are missing:\n  %s' % '\n  '.join(missing))
    copied = sum(mirror(files, os.path.join(folder, name)) for name, files in wanted.items())
    copied += mirror(licences, os.path.join(folder, 'licences'))
    reborn_licences(os.path.join(folder, 'licences'))
    check_notices(folder)
    reborn_build.copy_libraries(folder)
    if rb.WINDOWS:
        loader = os.path.join(REBORN, 'third_party', 'webview2', 'x64', 'WebView2Loader.dll')
        target = os.path.join(folder, 'WebView2Loader.dll')
        if not same(loader, target):
            if os.path.exists(target):
                os.remove(target)  # as in mirror
            shutil.copy2(loader, target)
    libraries = upscaler_libraries()
    for name in ('amd_fidelityfx_loader_vk.dll', 'amd_fidelityfx_upscaler_vk.dll', 'libxess.dll', 'nvngx_dlss.dll'):
        target = os.path.join(folder, name)
        if name in libraries and same(libraries[name], target):
            continue
        if os.path.exists(target):
            os.remove(target)
        if name in libraries:
            shutil.copy2(libraries[name], target)
            copied += 1
    return copied


def resources(folder):
    """The program's version, icon and manifest as a compiled resource file in folder (Windows), for the link."""
    with open(os.path.join(REBORN, 'src', 'bf1943_version.rc.in'), encoding='utf-8') as inp:
        text = inp.read()
    numbers = (reborn_build.VERSION.split('.') + ['0'])[:4]
    values = {'BF_ICON_FILE': slashes(os.path.join(REBORN, 'res', 'bf1943.ico')), 'BF_VERSION': reborn_build.VERSION}
    values.update(zip(('BF_VERSION_MAJOR', 'BF_VERSION_MINOR', 'BF_VERSION_PATCH', 'BF_VERSION_HOTFIX'), numbers))
    text = re.sub(r'@(\w+)@', lambda m: values[m.group(1)], text)
    text = text.replace('#include <winver.h>', ''.join('#define %s %s\n' % item for item in WINVER.items()))
    # Type 24 is a manifest, 1 is the name Windows reads for a program.
    text += '\n1 24 "%s"\n' % slashes(os.path.join(REBORN, 'src', 'bf1943.manifest'))
    source = os.path.join(folder, 'bf1943.rc')
    with open(source, 'w', encoding='utf-8', newline='\n') as out:
        out.write(text)
    target = source[:-3] + '.res'
    result = subprocess.run([rb.tool('llvm-rc'), '/C', '65001', '/FO', target, source], capture_output=True, text=True,
                            errors='replace')
    if result.returncode:
        raise SystemExit('the resources do not compile:\n%s' % (result.stderr or result.stdout)[:2000])
    return target
