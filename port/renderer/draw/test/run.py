"""The differential test of the draw path's CPU parts (task T-0041).

It builds test_draw_call.cpp (the split of draws, checked by hand worked cases) and test_primitives.cpp with
our code of ../src, and sdk_primitives.cpp with the SDK's own
primitive_processor.cpp from local/reborn of the main checkout (never committed), into the ignored build folder,
and runs it for each seed and each set of capabilities. Then test_pipeline_state.cpp, our fixed function state
against sdk_pipeline_state.cpp with the SDK's util/draw.cpp and registers.cpp, for each seed, after a check
built here from DiligentCore's interface headers (in the NativeXRenderer tree there) that diligent_view.h holds
DiligentCore's values and defaults. Then test_clear.cpp: our clear plan against the decompiled library's ClearF
(src/d3d/c1094/clear.cpp of this tree, which passes Level 1) built for the PC, for each seed, and test_resolve.cpp:
our resolve plan against the decompiled Resolve and texture level code (src/d3d/c1086, src/d3d/c1089), built for 32
bit x86 with the format table read from the main checkout's image (local/image.bin, never committed). Then
test_geometry.cpp: the geometry buffers (src/geometry.cpp) on the GPU through the Vulkan backend core, with a
per byte model of the guest buffer and draws that mark the indices they are run for, and test_targets.cpp: the
host render targets (src/targets.cpp) made, cleared in our render passes and read back (both skipped with --no-gpu).
Then test_shader_info.cpp: what each translation of T-0043's prepared set binds (src/shader_info.cpp) against
SPIRV-Cross's reflection (DiligentCore's copy in local/reborn, through spirv_cross_reference.cc), and
test_pipelines.cpp: a pipeline of ours (src/pipelines.cpp) for every shader of that set, made by worker threads, and
the fixed state drawn on the GPU against a model of Vulkan's tests and blending (skipped with --no-gpu). The set is
the main checkout's local/T-0169/setB.bfps (version 2, with each shader's analysis) unless --set names another; it is
never committed. And
test_host_clear.cpp: ClearF's plans recorded as host clears (src/host_clear.cpp) into random targets at two render
scales, read back against a model (skipped with --no-gpu). And test_samplers.cpp: our samplers (src/samplers.cpp)
against NativeXRenderer's own FindSampler and DiligentCore's own SamplerVkImpl body and conversions, taken from
local/reborn into the build folder (never committed), and made on the GPU with the first seed (not with --no-gpu).
And test_texture_formats.cpp: our host formats and swizzles (src/texture_formats.cpp) against NativeXRenderer's own
table and GetHostFormat through DiligentCore's own TexFormatToVkFormat, and the SDK's own swizzle functions.
And test_resolved_textures.cpp: our resolve registry (src/resolved_textures.cpp) against NativeXRenderer's own
ResolvedTextures and its helpers, taken from local/reborn into the build folder (never committed), and its images on
the GPU with the first seed (not with --no-gpu). And the shaders of the resolve copies: ../shaders compiled with the
glslang of port/third_party must be src/blit_spirv.inc and
src/vertex_write_spirv.inc (--write-shaders writes them).
And test_blit.cpp: our resolve copies (src/blit.cpp) against NativeXRenderer's own Blitter shaders, taken from its
blit.cpp in local/reborn and compiled the same way, byte for byte on the GPU (not with --no-gpu). And
test_host_resolve.cpp: our Resolve on the host (src/host_resolve.cpp) against NativeXRenderer's own ExecuteResolve and
ResolveClears, taken from local/reborn into the build folder (never committed), then end to end on the GPU with the
first seed (not with --no-gpu).
And test_given.cpp: resolves that hand the target's own picture to the texture (src/given.cpp) next to the same resolves
copied, bit for bit, and the draws that fill their target (src/fills.cpp), on the GPU (not with --no-gpu).
And test_texture_views.cpp: our texture views (src/texture_views.cpp) against NativeXRenderer's own Textures look ups
over its own ResolvedTextures, taken from local/reborn into the build folder (never committed), on the GPU (not with
--no-gpu). And test_host_draw.cpp: the recording of a draw (src/host_draw.cpp) with every piece it is made of, frames of
random draws through the test's shaders (shaders/draw_test.*) read back against a model, at render scales 1 and 2,
on the GPU (not with --no-gpu). And test_draw_over.cpp (task T-0264): kept draws drawn again with a feature's own
fragment shader, attachment, depth test EQUAL and set (shaders/draw_over_test.*), read back against a model, at render
scales 1 and 2, on the GPU (not with --no-gpu). And test_programs.cpp: our shader registers from the shader objects
(src/programs.h) against the decompiled update before a draw (src/d3d/c1093/update_state.cpp), as a 32 bit program.
And test_draw_textures.cpp: the textures and sets kept from draw to draw (src/draw_textures.cpp) against the look ups
they stand for, done anew at every draw, on the GPU (not with --no-gpu).

Usage: python -I port/renderer/draw/test/run.py [--rounds N] [--seed N ...] [--caps nxr|all|none ...] [--no-gpu]
       [--set FILE] [--only constants|constant_buffers|samplers|texture_formats|textures|texture_sets|vertex_ranges|
              resolved_textures|blit|host_resolve|given|texture_views|draw_textures|host_draw|draw_over|calls|
              session|pipelines|matched_pipelines|geometry|vertex_resolves|programs|rules|shadows|targets]
       [--write-shaders]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.append(str(HERE.parents[1] / 'backend' / 'test'))
import bflib  # noqa: E402
import quiet  # noqa: E402

OURS = ['primitives.cpp', 'draw_call.cpp', 'pipeline_state.cpp', 'clear.cpp']
SDK_FILES = ['src/graphics/primitive_processor.cpp']
SDK_PIPELINE_FILES = ['src/graphics/util/draw.cpp', 'src/graphics/registers.cpp']
DILIGENT = 'bf/third_party/native-x-renderer/thirdparty/diligent-core/Graphics/GraphicsEngine/interface'
SPIRV_CROSS = 'bf/third_party/native-x-renderer/thirdparty/diligent-core/ThirdParty/SPIRV-Cross'
SPIRV_CROSS_FILES = ['spirv_cross.cpp', 'spirv_parser.cpp', 'spirv_cross_parsed_ir.cpp', 'spirv_cfg.cpp']
NXR = 'bf/third_party/native-x-renderer/src'


# Built into the ignored build folder by main: diligent_view.h against DiligentCore's own headers.
DILIGENT_CHECK = r"""
#include <cstdio>
#include "BlendState.h"
#include "DepthStencilState.h"
#include "RasterizerState.h"
#include "diligent_view.h"
#define SAME(name) static_assert(int(dl::name) == int(Diligent::name), #name);
SAME(BLEND_FACTOR_UNDEFINED) SAME(BLEND_FACTOR_ZERO) SAME(BLEND_FACTOR_ONE) SAME(BLEND_FACTOR_SRC_COLOR)
SAME(BLEND_FACTOR_INV_SRC_COLOR) SAME(BLEND_FACTOR_SRC_ALPHA) SAME(BLEND_FACTOR_INV_SRC_ALPHA)
SAME(BLEND_FACTOR_DEST_ALPHA) SAME(BLEND_FACTOR_INV_DEST_ALPHA) SAME(BLEND_FACTOR_DEST_COLOR)
SAME(BLEND_FACTOR_INV_DEST_COLOR) SAME(BLEND_FACTOR_SRC_ALPHA_SAT) SAME(BLEND_FACTOR_BLEND_FACTOR)
SAME(BLEND_FACTOR_INV_BLEND_FACTOR)
SAME(BLEND_OPERATION_UNDEFINED) SAME(BLEND_OPERATION_ADD) SAME(BLEND_OPERATION_SUBTRACT)
SAME(BLEND_OPERATION_REV_SUBTRACT) SAME(BLEND_OPERATION_MIN) SAME(BLEND_OPERATION_MAX)
SAME(COLOR_MASK_RED) SAME(COLOR_MASK_GREEN) SAME(COLOR_MASK_BLUE) SAME(COLOR_MASK_ALPHA)
SAME(STENCIL_OP_UNDEFINED) SAME(STENCIL_OP_KEEP) SAME(STENCIL_OP_ZERO) SAME(STENCIL_OP_REPLACE)
SAME(STENCIL_OP_INCR_SAT) SAME(STENCIL_OP_DECR_SAT) SAME(STENCIL_OP_INVERT) SAME(STENCIL_OP_INCR_WRAP)
SAME(STENCIL_OP_DECR_WRAP)
SAME(COMPARISON_FUNC_UNKNOWN) SAME(COMPARISON_FUNC_NEVER) SAME(COMPARISON_FUNC_LESS) SAME(COMPARISON_FUNC_EQUAL)
SAME(COMPARISON_FUNC_LESS_EQUAL) SAME(COMPARISON_FUNC_GREATER) SAME(COMPARISON_FUNC_NOT_EQUAL)
SAME(COMPARISON_FUNC_GREATER_EQUAL) SAME(COMPARISON_FUNC_ALWAYS)
SAME(FILL_MODE_UNDEFINED) SAME(FILL_MODE_WIREFRAME) SAME(FILL_MODE_SOLID)
SAME(CULL_MODE_UNDEFINED) SAME(CULL_MODE_NONE) SAME(CULL_MODE_FRONT) SAME(CULL_MODE_BACK)
int main() {
  int bad = 0;
  Diligent::StencilOpDesc ds; dl::StencilOpDesc vs;
  bad += int(ds.StencilFailOp) != int(vs.StencilFailOp) || int(ds.StencilDepthFailOp) != int(vs.StencilDepthFailOp) ||
         int(ds.StencilPassOp) != int(vs.StencilPassOp) || int(ds.StencilFunc) != int(vs.StencilFunc);
  Diligent::RenderTargetBlendDesc db; dl::RenderTargetBlendDesc vb;
  bad += bool(db.BlendEnable) != vb.BlendEnable || int(db.SrcBlend) != int(vb.SrcBlend) ||
         int(db.DestBlend) != int(vb.DestBlend) || int(db.BlendOp) != int(vb.BlendOp) ||
         int(db.SrcBlendAlpha) != int(vb.SrcBlendAlpha) || int(db.DestBlendAlpha) != int(vb.DestBlendAlpha) ||
         int(db.BlendOpAlpha) != int(vb.BlendOpAlpha) || int(db.RenderTargetWriteMask) != int(vb.RenderTargetWriteMask);
  std::printf("diligent view: %s\n", bad ? "defaults differ" : "values and defaults are DiligentCore's");
  return bad;
}
"""


def reborn_root():
    """The Reborn copy the references are read from: local/reborn of main, or local/reborn-048 (0.4.8, SDK 0.10)
    when local/reborn is already 0.4.8.7, whose SDK 0.12 moved the files these references build (task T-0245)."""
    local = Path(bflib.main_root()) / 'local'
    if (local / 'reborn' / 'sdk' / 'src-bf' / SDK_FILES[0]).exists():
        return local / 'reborn'
    return local / 'reborn-048'


def clang():
    for name in ('clang++', 'clang++.exe'):
        found = shutil.which(name)
        if found:
            return found
    sys.exit('run.py: clang++ not found')


# Visual Studio's clang links user32 only when it is told to, and its headers call getenv and others deprecated.
SYSTEM_LIBRARIES = ['-luser32'] if os.name == 'nt' else ['-ldl']
HOST_FLAGS = ['-D_CRT_SECURE_NO_WARNINGS'] if os.name == 'nt' else []
JOBS = int(os.environ.get('BF_JOBS', '2'))  # compilers at once: rule 15 of docs/recomp-into-decomp.md
POOL = ThreadPoolExecutor(JOBS)
MEMORY = 10 << 30  # what Windows must still be able to promise before a compiler starts
PENDING = []  # the compiles in work: (future, source)


def made_from(dep):
    """The files a compiler's dependency file (-MD) names, or None without one."""
    try:
        text = dep.read_text(encoding='utf-8', errors='replace')
    except OSError:
        return None
    text = text.replace('\\\n', ' ')
    _, _, files = text.partition('.o:')
    return [re.sub(r'\\(.)', lambda m: m.group(1) if m.group(1) in ' #' else m.group(0), f)
            for f in re.findall(r'(?:\\[ #]|\S)+', files)]


def up_to_date(obj, command):
    """Whether an object is newer than all it was made from and was made by the same command."""
    try:
        made = obj.stat().st_mtime
        if Path(str(obj) + '.cmd').read_text(encoding='utf-8') != command:
            return False
        files = made_from(Path(str(obj) + '.d'))
        return bool(files) and all(os.stat(f).st_mtime < made for f in files)
    except OSError:
        return False


def wait_for_memory(seconds=600):
    """On Windows, until enough memory is free: a PC that runs out of it takes the desktop down with the compiler."""
    if os.name != 'nt':
        return
    import ctypes

    class Status(ctypes.Structure):
        _fields_ = [('size', ctypes.c_uint32), ('load', ctypes.c_uint32)] + [
            (n, ctypes.c_uint64) for n in ('total', 'free', 'total_page', 'free_page', 'total_own', 'free_own', 'more')]

    status = Status(ctypes.sizeof(Status))
    until = time.monotonic() + seconds
    while time.monotonic() < until:
        ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status))
        if status.free_page >= MEMORY:
            return
        time.sleep(3)


def compile_job(cmd, obj, command):
    if up_to_date(obj, command):
        return None
    quiet.wait()
    wait_for_memory()
    record = Path(str(obj) + '.cmd')
    record.unlink(missing_ok=True)
    result = subprocess.run(cmd, capture_output=True, text=True)
    if result.returncode:
        return result.stdout + result.stderr or 'exit %d' % result.returncode
    record.write_text(command, encoding='utf-8')
    return None


def compile_one(cxx, source, obj, args):
    """Compiles one file in the pool, unless its object is up to date. link() waits for it."""
    cmd = [cxx, '-c', str(source), '-o', str(obj), '-MD', '-MF', str(obj) + '.d'] + HOST_FLAGS + args
    PENDING.append((POOL.submit(compile_job, cmd, Path(obj), '\n'.join(cmd)), source))


def finish_compiles():
    """Waits for the compiles in work. Ends the run when one failed."""
    failed = []
    for future, source in PENDING:
        text = future.result()
        if text:
            sys.stderr.write(text)
            failed.append(source.name)
    PENDING.clear()
    if failed:
        sys.exit('run.py: compile failed: %s' % ', '.join(failed))


def link(command):
    """Links a test once its compiles are done."""
    finish_compiles()
    result = subprocess.run(command, capture_output=True, text=True)
    if result.returncode:
        sys.stderr.write(result.stdout + result.stderr)
        sys.exit('run.py: link failed')


RESOLVE_TRAP = 'extern "C" [[noreturn]] void bf_test_trap();\n'


def build_resolve_test(cxx, out):
    """Builds test_resolve: ours, the decompiled Resolve (c1086) and texture code (c1089), for 32 bit x86."""
    image = bflib.Image()
    if not image.has(0x820C3260, 128):
        sys.exit('run.py: the image is not at %s' % image.path)
    rout = out / 'resolve'
    rout.mkdir(parents=True, exist_ok=True)
    table = ', '.join('0x%04X' % image.u16(0x820C3260 + 2 * i) for i in range(64))
    (rout / 'resolve_tables.h').write_text('// Written by run.py from the image. Never committed.\n#pragma once\n'
                                           '#define BF_TEST_FORMAT_TABLE {%s}\n' % table)
    (rout / 'trap.h').write_text('#pragma once\n' + RESOLVE_TRAP)
    objcopy = shutil.which('llvm-objcopy') or shutil.which('llvm-objcopy.exe')
    if not objcopy:
        sys.exit('run.py: llvm-objcopy not found')
    target = ['--target=i686-w64-windows-gnu', '-std=c++20', '-O2']
    decomp = target + ['-w', '-I' + str(ROOT / 'include'), '-I' + str(ROOT / 'src'), '-I' + str(rout)]
    trap = ['-include', str(rout / 'trap.h'), '-D__builtin_trap()=bf_test_trap()']
    objects = []
    obj = rout / 'decomp_resolve.o'
    compile_one(cxx, ROOT / 'src' / 'd3d' / 'c1086' / 'resolve.cpp', obj, decomp + trap)
    objects.append(obj)
    for name in ('texture_levels', 'texture_layout'):
        obj = rout / ('decomp_%s.o' % name)
        compile_one(cxx, ROOT / 'src' / 'd3d' / 'c1089' / (name + '.cpp'), obj, decomp + trap)
        # Chunk c1089 reads the format table as pairs of bytes: its own copy, under another name.
        finish_compiles()
        subprocess.check_call([objcopy, '--redefine-sym', 'g_0x820C3260=g_0x820C3260_c1089',
                               '--redefine-sym', '.refptr.g_0x820C3260=.refptr.g_0x820C3260_c1089', str(obj)])
        objects.append(obj)
    ours = target + ['-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter']
    for name in ('resolve.cpp', 'draw_call.cpp'):
        obj = rout / ('ours_' + name.replace('.cpp', '.o'))
        compile_one(cxx, HERE.parent / 'src' / name, obj, ours)
        objects.append(obj)
    for name in ('test_resolve.cpp', 'test_resolve_c1089.cpp'):
        obj = rout / name.replace('.cpp', '.o')
        compile_one(cxx, HERE / name, obj, decomp)
        objects.append(obj)
    exe = rout / ('test_resolve' + ('.exe' if os.name == 'nt' else ''))
    link([cxx] + target + ['-static', '-o', str(exe)] + [str(o) for o in objects])
    return exe


def build_calls_test(cxx, out, vulkan):
    """Builds test_calls: our reading of the calls against the decompiled views, as a 32 bit program (the views keep
    guest pointers in 32 bit words, and BF_CHECK_LAYOUT checks their offsets as they compile)."""
    cout = out / 'calls'
    cout.mkdir(parents=True, exist_ok=True)
    target = ['--target=i686-w64-windows-gnu', '-std=c++20', '-O2']
    objects = []
    obj = cout / 'ours_calls.o'
    compile_one(cxx, HERE.parent / 'src' / 'calls.cpp', obj,
                target + ['-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter', '-I' + str(vulkan)])
    objects.append(obj)
    for name in ('clear.cpp',):
        obj = cout / ('ours_' + name.replace('.cpp', '.o'))
        compile_one(cxx, HERE.parent / 'src' / name, obj, target + ['-Wall', '-Wextra', '-Werror'])
        objects.append(obj)
    obj = cout / 'test_calls.o'
    compile_one(cxx, HERE / 'test_calls.cpp', obj,
                target + ['-w', '-DBF_CHECK_LAYOUT', '-DBF_TEST_CALLS', '-I' + str(ROOT / 'include'), '-I' + str(ROOT / 'src'),
                          '-I' + str(vulkan)])
    objects.append(obj)
    exe = cout / ('test_calls' + ('.exe' if os.name == 'nt' else ''))
    link([cxx] + target + ['-static', '-o', str(exe)] + [str(o) for o in objects])
    return exe


def build_programs_test(cxx, out):
    """Builds test_programs: our shader registers (src/programs.h) against the decompiled fn_82179DE8 (c1093), for 32
    bit x86, so that the decompiled views keep their 32 bit pointers and BF_CHECK_LAYOUT checks their offsets."""
    pout = out / 'programs'
    pout.mkdir(parents=True, exist_ok=True)
    target = ['--target=i686-w64-windows-gnu', '-std=c++20', '-O2']
    decomp = target + ['-w', '-DBF_CHECK_LAYOUT', '-I' + str(ROOT / 'include'), '-I' + str(ROOT / 'src')]
    objects = []
    obj = pout / 'decomp_update_state.o'
    compile_one(cxx, ROOT / 'src' / 'd3d' / 'c1093' / 'update_state.cpp', obj, decomp)
    objects.append(obj)
    obj = pout / 'test_programs.o'
    compile_one(cxx, HERE / 'test_programs.cpp', obj, decomp)
    objects.append(obj)
    exe = pout / ('test_programs' + ('.exe' if os.name == 'nt' else ''))
    link([cxx] + target + ['-static', '-o', str(exe)] + [str(o) for o in objects])
    return exe


def run_programs_test(exe, seeds, rounds):
    failed = 0
    for seed in seeds:
        command = [str(exe), '--seed', str(seed), '--rounds', str(max(rounds // 5, 1000))]
        failed += quiet.run(command).returncode != 0
    return failed


def run_calls_test(exe, seeds, rounds):
    failed = 0
    for seed in seeds:
        # Each round fills a device of 24 KB twice: a twentieth of the rounds of the others.
        command = [str(exe), '--seed', str(seed), '--rounds', str(max(rounds // 20, 1000))]
        failed += quiet.run(command).returncode != 0
    return failed


BACKEND = re.findall(r'_bf_backend_dir\}/(\w+\.cpp)"',  # as its own build lists them
                     (ROOT / 'port' / 'renderer' / 'backend' / 'backend.cmake').read_text(encoding='utf-8'))


def shader_setup():
    """../../shaders/setup/our_build.py: the sources of the shaders made in the program, and xxHash's header."""
    folder = str(ROOT / 'port' / 'renderer' / 'shaders' / 'setup')
    if folder not in sys.path:
        sys.path.insert(0, folder)
    import our_build
    return our_build


def shader_sources():
    """What a session holds of ../../shaders: the files of sources.txt there, and the translator."""
    shaders = ROOT / 'port' / 'renderer' / 'shaders'
    listed = (shaders / 'sources.txt').read_text(encoding='utf-8').splitlines()
    names = [line.strip() for line in listed if line.strip() and not line.startswith('#')]
    return [shaders.parent / n for n in names] + sorted((shaders / 'translate').glob('*.cpp'))


def build_gpu_test(cxx, out, vulkan, name, ours, extra=(), folders=()):
    """Builds a test that runs on the GPU: our files of ../src with the backend core (and `extra` sources, and `folders`
    of headers)."""
    gout = out / name
    gout.mkdir(parents=True, exist_ok=True)
    flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers',
             '-I' + str(vulkan)] + ['-I' + str(f) for f in folders]
    sources = [ROOT / 'port' / 'renderer' / 'backend' / n for n in BACKEND] + list(extra)
    matched = ROOT / 'port' / 'renderer' / 'shaders' / 'matched.cpp'  # what a pixel shader asks of its draws
    if 'pipelines.cpp' in ours and matched not in sources:
        sources.append(matched)
    sources += [HERE.parent / 'src' / n for n in ours] + [HERE / (name + '.cpp')]
    objects = []
    for source in sources:
        obj = gout / (source.parent.parent.name + '_' + source.name.replace('.cpp', '.o'))
        compile_one(cxx, source, obj, flags)
        objects.append(obj)
    exe = gout / (name + ('.exe' if os.name == 'nt' else ''))
    libs = SYSTEM_LIBRARIES
    link([cxx, '-o', str(exe)] + [str(o) for o in objects] + libs)
    return exe


def build_geometry_test(cxx, out, vulkan):
    """Builds test_geometry: the copies of the guest memory's ranges on the GPU."""
    return build_gpu_test(cxx, out, vulkan, 'test_geometry', ['primitives.cpp', 'geometry.cpp'],
                          [ROOT / 'port' / 'renderer' / 'resources' / 'src' / 'ranges.cpp'])


def run_geometry_test(exe, seeds, rounds):
    """Runs it with two staging rings: the default, and one so small that most copies need a buffer of their own."""
    command = [str(exe), '--rounds', str(max(rounds // 5, 100))]
    for seed in seeds:
        command += ['--seed', str(seed)]
    command += ['--staging', str(32 << 20), '--staging', '65536']
    return int(quiet.run(command).returncode != 0)


def build_vertex_resolves_test(cxx, out, vulkan, sdk):
    """Builds test_vertex_resolves: our layout of a resolve's vertices (D140) against the SDK's own GetTiledOffset2D,
    taken from its texture util.cpp into the build folder (never committed), and a model of NativeXRenderer's
    kMirrorWriteShader in the test."""
    vout = out / 'vertex_resolves'
    vout.mkdir(parents=True, exist_ok=True)
    util = (sdk / 'src' / 'graphics' / 'pipeline' / 'texture' / 'util.cpp').read_text(encoding='utf-8')
    body = nxr_function(util, 'int32_t GetTiledOffset2D(', "the SDK's texture util.cpp")
    body = body.replace('int32_t GetTiledOffset2D(', 'int32_t sdk_tiled_offset_2d(', 1)
    body = body.replace('rex::align(pitch, xenos::kTextureTileWidthHeight)', '((pitch + 31u) & ~31u)')
    if 'rex::' in body or 'xenos::' in body:
        sys.exit("run.py: the SDK's GetTiledOffset2D needs more than the test gives it")
    (vout / 'sdk_tiled.inc').write_text('// From the SDK (local/), for the test only.\n#pragma once\n#include <cstdint>\n'
                                        + body + '\n', encoding='utf-8')
    flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers',
             '-I' + str(vulkan), '-I' + str(vout)]
    resources = ROOT / 'port' / 'renderer' / 'resources' / 'src'
    sources = [ROOT / 'port' / 'renderer' / 'backend' / n for n in BACKEND]
    sources += [resources / n for n in ('fetch.cpp', 'formats.cpp', 'layout.cpp', 'ranges.cpp')]
    sources += [HERE.parent / 'src' / n for n in ('targets.cpp', 'blit.cpp', 'resolved_textures.cpp',
                                                  'vertex_resolves.cpp', 'vertex_writer.cpp')]
    sources += [HERE / 'test_vertex_resolves.cpp']
    objects = []
    obj = vout / 'sdk_tiled.o'
    compile_one(cxx, HERE / 'sdk_tiled.cc', obj, flags)
    objects.append(obj)
    for source in sources:
        obj = vout / (source.parent.parent.name + '_' + source.name.replace('.cpp', '.o'))
        compile_one(cxx, source, obj, flags)
        objects.append(obj)
    exe = vout / ('test_vertex_resolves' + ('.exe' if os.name == 'nt' else ''))
    libs = SYSTEM_LIBRARIES
    link([cxx, '-o', str(exe)] + [str(o) for o in objects] + libs)
    return exe


def build_shader_info_test(cxx, out):
    """Builds test_shader_info: our reading of the translations against SPIRV-Cross's reflection."""
    cross = reborn_root() / SPIRV_CROSS
    if not (cross / 'spirv_cross.hpp').exists():
        sys.exit('run.py: SPIRV-Cross is not at %s' % cross)
    sout = out / 'shader_info'
    sout.mkdir(parents=True, exist_ok=True)
    objects = []
    for name in SPIRV_CROSS_FILES:
        obj = sout / ('cross_' + name.replace('.cpp', '.o'))
        if not obj.exists() or obj.stat().st_mtime < (cross / name).stat().st_mtime:
            compile_one(cxx, cross / name, obj, ['-std=c++17', '-O1', '-w', '-I' + str(cross)])
        objects.append(obj)
    obj = sout / 'spirv_cross_reference.o'
    compile_one(cxx, HERE / 'spirv_cross_reference.cc', obj, ['-std=c++20', '-O2', '-Wall', '-Werror',
                                                             '-I' + str(cross)])
    objects.append(obj)
    flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror']
    for source in (HERE.parent / 'src' / 'shader_info.cpp', ROOT / 'port' / 'renderer' / 'shaders' / 'prepared_set.cpp',
                   HERE / 'test_shader_info.cpp'):
        obj = sout / (source.name.replace('.cpp', '.o'))
        compile_one(cxx, source, obj, flags)
        objects.append(obj)
    exe = sout / ('test_shader_info' + ('.exe' if os.name == 'nt' else ''))
    link([cxx, '-o', str(exe)] + [str(o) for o in objects])
    return exe


def nxr_function(text, head, where, close='\n}\n'):
    """The text of one function of NativeXRenderer, from its first line to the closing brace in column 0 (or to
    `close`)."""
    start = text.find(head)
    if start < 0:
        sys.exit('run.py: %s has no %s' % (where, head))
    end = text.find(close, start)
    if end >= 0:
        end += len(close) - 3
    if end < 0:
        sys.exit('run.py: %s: the end of %s is not found' % (where, head))
    return text[start:end + 3]


def build_constants_test(cxx, out, sdk_flags, sdk):
    """Builds test_constants: ours against NativeXRenderer's FillSystemConstants, taken from local/ into the build
    folder (never committed) and built with the SDK's headers."""
    nxr = reborn_root() / NXR
    cout = out / 'constants'
    cout.mkdir(parents=True, exist_ok=True)
    draw = (nxr / 'draw.cpp').read_text(encoding='utf-8')
    targets = (nxr / 'targets.cpp').read_text(encoding='utf-8')
    parts = [nxr_function(targets, 'bool Fixed16Range() {', 'targets.cpp'),
             nxr_function(targets, 'bool GuestColorRange(uint32_t format, float range[4]) {', 'targets.cpp'),
             nxr_function(draw, 'void DrawPath::FillSystemConstants(const DrawContext& draw) {', 'draw.cpp')]
    (cout / 'nxr_fill_system_constants.inc').write_text(
        '// Taken by run.py from NativeXRenderer in local/reborn. Never committed.\n' + '\n'.join(parts) + '\n',
        encoding='utf-8')
    flags = sdk_flags + ['-I' + str(sdk / 'thirdparty' / n) for n in ('vulkan-headers/include', 'glslang', 'renderdoc')]
    objects = []
    obj = cout / 'nxr_system_constants.o'
    compile_one(cxx, HERE / 'nxr_system_constants.cc', obj, flags + ['-I' + str(cout)])
    objects.append(obj)
    obj = cout / 'sdk_registers.o'
    compile_one(cxx, sdk / 'src' / 'graphics' / 'registers.cpp', obj, flags)
    objects.append(obj)
    ours = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers']
    for source in (HERE.parent / 'src' / 'constants.cpp', HERE.parent / 'src' / 'shader_info.cpp',
                   ROOT / 'port' / 'renderer' / 'shaders' / 'prepared_set.cpp', HERE / 'test_constants.cpp'):
        obj = cout / source.name.replace('.cpp', '.o')
        compile_one(cxx, source, obj, ours)
        objects.append(obj)
    exe = cout / ('test_constants' + ('.exe' if os.name == 'nt' else ''))
    link([cxx, '-o', str(exe)] + [str(o) for o in objects])
    return exe


def run_constants_test(exe, seeds, rounds, shader_set):
    """The constants for each seed (the set with the first), and once with NativeXRenderer's D139 off."""
    failed = 0
    for i, seed in enumerate(seeds):
        command = [str(exe), '--seed', str(seed), '--rounds', str(rounds)]
        if i == 0:
            command += ['--set', str(shader_set)]
        failed += quiet.run(command).returncode != 0
    env = dict(os.environ, NXR_D139='0')
    command = [str(exe), '--seed', str(seeds[0]), '--rounds', str(rounds), '--no-d139']
    failed += quiet.run(command, env=env).returncode != 0
    return failed


def build_pipelines_test(cxx, out, vulkan):
    """Builds test_pipelines: the pipelines of the draws on the GPU."""
    return build_gpu_test(cxx, out, vulkan, 'test_pipelines',
                          ['targets.cpp', 'blit.cpp', 'shader_info.cpp', 'pipelines.cpp'],
                          [ROOT / 'port' / 'renderer' / 'shaders' / 'prepared_set.cpp'])


def run_pipelines_test(exe, seeds, rounds, shader_set):
    """The game's shaders once, with eight workers; the fixed state for each seed, the first seed with the workers too
    (a draw then waits for its pipeline)."""
    rounds = str(max(rounds // 50, 100))
    command = [str(exe), '--set', str(shader_set), '--threads', '8', '--seed', str(seeds[0]), '--rounds', rounds]
    failed = quiet.run(command).returncode != 0
    for seed in seeds[1:]:
        failed += quiet.run([str(exe), '--seed', str(seed), '--rounds', rounds]).returncode != 0
    return failed


def build_constant_buffers_test(cxx, out, vulkan):
    """Builds test_constant_buffers: the constant ring and its descriptors on the GPU."""
    return build_gpu_test(cxx, out, vulkan, 'test_constant_buffers',
                          ['shader_info.cpp', 'pipelines.cpp', 'constant_buffers.cpp'],
                          [ROOT / 'port' / 'renderer' / 'shaders' / 'prepared_set.cpp'])


def run_constant_buffers_test(exe, seeds, rounds):
    """The constant ring for each seed, with a ring of 32 MiB and one of 64 KiB."""
    failed = 0
    for seed in seeds:
        command = [str(exe), '--seed', str(seed), '--rounds', str(max(rounds // 20, 100))]
        failed += quiet.run(command).returncode != 0
    return failed


DILIGENT_ROOT = 'bf/third_party/native-x-renderer/thirdparty/diligent-core'
DILIGENT_CONVERSIONS = [
    'VkFilter FilterTypeToVkFilter(FILTER_TYPE FilterType)\n{',
    'VkSamplerMipmapMode FilterTypeToVkMipmapMode(FILTER_TYPE FilterType)\n{',
    'VkSamplerAddressMode AddressModeToVkAddressMode(TEXTURE_ADDRESS_MODE AddressMode)\n{',
    'VkBorderColor BorderColorToVkBorderColor(const Float32 BorderColor[])\n{',
    'VkCompareOp ComparisonFuncToVkCompareOp(COMPARISON_FUNCTION CmpFunc)\n{',
]
SAMPLER_BODY_START = '    VkSamplerCreateInfo SamplerCI{};\n'
SAMPLER_BODY_END = '    m_VkSampler = LogicalDevice.CreateSampler(SamplerCI);\n'


def build_samplers_test(cxx, out, sdk_flags, sdk, vulkan):
    """Builds test_samplers: ours against NativeXRenderer's FindSampler and DiligentCore's SamplerVkImpl, both taken
    from local/ into the build folder (never committed), with the backend core for the part on the GPU."""
    reborn = reborn_root()
    nxr = reborn / NXR
    diligent = reborn / DILIGENT_ROOT
    sout = out / 'samplers'
    sout.mkdir(parents=True, exist_ok=True)
    head = '// Taken by run.py from %s in local/reborn. Never committed.\n'
    textures = (nxr / 'textures.cpp').read_text(encoding='utf-8')
    parts = [nxr_function(textures, 'TEXTURE_ADDRESS_MODE AddressMode(xenos::ClampMode mode) {', 'textures.cpp'),
             nxr_function(textures, 'ISampler* Textures::FindSampler(', 'textures.cpp')]
    (sout / 'nxr_samplers.inc').write_text(head % 'NativeXRenderer' + '\n'.join(parts), encoding='utf-8')
    conversions = (diligent / 'Graphics/GraphicsEngineVulkan/src/VulkanTypeConversions.cpp').read_text(encoding='utf-8')
    accessories = (diligent / 'Graphics/GraphicsAccessories/interface/GraphicsAccessories.hpp').read_text(encoding='utf-8')
    math = (diligent / 'Common/interface/BasicMath.hpp').read_text(encoding='utf-8')
    parts = [nxr_function(conversions, h, 'VulkanTypeConversions.cpp') for h in DILIGENT_CONVERSIONS]
    parts += [nxr_function(accessories, 'inline bool IsComparisonFilter(FILTER_TYPE FilterType)\n{',
                           'GraphicsAccessories.hpp'),
              nxr_function(accessories, 'inline bool IsAnisotropicFilter(FILTER_TYPE FilterType)\n{',
                           'GraphicsAccessories.hpp'),
              nxr_function(math, 'template <typename T>\nconstexpr T clamp(T val, T _min, T _max)\n{', 'BasicMath.hpp')]
    (sout / 'diligent_sampler_vk.inc').write_text(head % 'DiligentCore' + '\n'.join(parts), encoding='utf-8')
    sampler = (diligent / 'Graphics/GraphicsEngineVulkan/src/SamplerVkImpl.cpp').read_text(encoding='utf-8')
    start, end = sampler.find(SAMPLER_BODY_START), sampler.find(SAMPLER_BODY_END)
    if start < 0 or end < start:
        sys.exit('run.py: SamplerVkImpl.cpp: the body that fills VkSamplerCreateInfo is not found')
    (sout / 'diligent_sampler_body.inc').write_text(head % 'DiligentCore' + sampler[start:end], encoding='utf-8')

    platform = '-DPLATFORM_WIN32=1' if os.name == 'nt' else '-DPLATFORM_LINUX=1'
    ref_flags = sdk_flags + ['-I' + str(sdk / 'thirdparty' / n) for n in ('vulkan-headers/include', 'glslang',
                                                                           'renderdoc')]
    ref_flags += [platform, '-I' + str(reborn / DILIGENT), '-I' + str(sout)]
    objects = []
    obj = sout / 'nxr_samplers.o'
    compile_one(cxx, HERE / 'nxr_samplers.cc', obj, ref_flags)
    objects.append(obj)
    for name in ('util.cpp', 'info_formats.cpp'):
        obj = sout / ('sdk_texture_' + name.replace('.cpp', '.o'))
        compile_one(cxx, sdk / 'src' / 'graphics' / 'pipeline' / 'texture' / name, obj, sdk_flags)
        objects.append(obj)
    ours = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers', '-I' + str(vulkan)]
    sources = [ROOT / 'port' / 'renderer' / 'backend' / n for n in BACKEND]
    sources += [ROOT / 'port' / 'renderer' / 'resources' / 'src' / n for n in ('fetch.cpp', 'formats.cpp')]
    sources += [HERE.parent / 'src' / 'samplers.cpp', HERE / 'test_samplers.cpp']
    for source in sources:
        obj = sout / (source.parent.parent.name + '_' + source.name.replace('.cpp', '.o'))
        compile_one(cxx, source, obj, ours)
        objects.append(obj)
    exe = sout / ('test_samplers' + ('.exe' if os.name == 'nt' else ''))
    libs = SYSTEM_LIBRARIES
    link([cxx, '-o', str(exe)] + [str(o) for o in objects] + libs)
    return exe


def build_texture_formats_test(cxx, out, sdk_flags, sdk, vulkan):
    """Builds test_texture_formats: ours against NativeXRenderer's kHostFormats and GetHostFormat, DiligentCore's
    TexFormatToVkFormat and the SDK's GuestToHostSwizzle, taken from local/ into the build folder (never committed),
    and the SDK's SwizzleSigns."""
    reborn = reborn_root()
    nxr = reborn / NXR
    diligent = reborn / DILIGENT_ROOT
    tout = out / 'texture_formats'
    tout.mkdir(parents=True, exist_ok=True)
    head = '// Taken by run.py from %s in local/reborn. Never committed.\n'
    source = (nxr / 'guest_textures.cpp').read_text(encoding='utf-8')
    swap = nxr_function(source, 'constexpr uint32_t SwapRedBlue(uint32_t swizzle) {', 'guest_textures.cpp')
    first = source.find('using rex::graphics::xenos::XE_GPU_TEXTURE_SWIZZLE_RGBA;')
    if first < 0 or first > source.find(swap):
        sys.exit('run.py: guest_textures.cpp: the swizzle names before SwapRedBlue are not found')
    (tout / 'nxr_host_format_helpers.inc').write_text(
        head % 'NativeXRenderer' + source[first:source.find(swap)] + swap, encoding='utf-8')
    header = (nxr / 'guest_textures.h').read_text(encoding='utf-8')
    (tout / 'nxr_host_format_struct.inc').write_text(
        head % 'NativeXRenderer' + nxr_function(header, '  struct HostFormat {', 'guest_textures.h', '\n  };\n'),
        encoding='utf-8')
    table = nxr_function(source, 'const GuestTextures::HostFormat GuestTextures::kHostFormats[64] = {',
                         'guest_textures.cpp', '\n};\n')
    get_head = 'const GuestTextures::HostFormat& GuestTextures::GetHostFormat(TextureKey key) const {'
    get = nxr_function(source, get_head, 'guest_textures.cpp')
    # The one change: the member block_compression_ becomes an argument of the same name.
    get = get.replace(get_head, 'const GuestTextures::HostFormat& GuestTextures::GetHostFormat(TextureKey key, '
                                'bool block_compression_) {', 1)
    (tout / 'nxr_host_formats.inc').write_text(head % 'NativeXRenderer' + table + '\n' + get, encoding='utf-8')
    conversions = (diligent / 'Graphics/GraphicsEngineVulkan/src/VulkanTypeConversions.cpp').read_text(encoding='utf-8')
    start = conversions.find('class TexFormatToVkFormatMapper\n{')
    end = nxr_function(conversions, 'VkFormat TexFormatToVkFormat(TEXTURE_FORMAT TexFmt)\n{', 'VulkanTypeConversions.cpp')
    stop = conversions.find(end)
    if start < 0 or stop < start:
        sys.exit('run.py: VulkanTypeConversions.cpp: TexFormatToVkFormatMapper is not found')
    (tout / 'diligent_tex_format_vk.inc').write_text(head % 'DiligentCore' + conversions[start:stop] + end,
                                                     encoding='utf-8')
    cache = (sdk / 'src' / 'graphics' / 'pipeline' / 'texture' / 'cache.cpp').read_text(encoding='utf-8')
    (tout / 'sdk_guest_to_host_swizzle.inc').write_text(
        '// Taken by run.py from the SDK in local/reborn. Never committed.\n' +
        nxr_function(cache, 'uint32_t TextureCache::GuestToHostSwizzle(uint32_t guest_swizzle, '
                            'uint32_t host_format_swizzle) {', 'cache.cpp'), encoding='utf-8')

    # The image of a texture: NativeXRenderer's CreateTexture up to its call of the device, and the part of
    # DiligentCore's TextureDescToVkImageCreateInfo that fills the type, flags, format, size, levels and layers.
    create_head = 'GuestTextures::CreateTexture(TextureKey key) {'
    at = source.find(create_head)
    begin_text = '  const HostFormat& host_format = GetHostFormat(key);\n'
    end_text = '  device_->CreateTexture(desc, nullptr, &texture);\n'
    begin = source.find(begin_text, at)
    end = source.find(end_text, begin)
    if at < 0 or begin < 0 or end < 0:
        sys.exit('run.py: guest_textures.cpp: the body of CreateTexture is not found')
    body = source[begin:end]
    body = body.replace('GetHostFormat(key)', 'GetHostFormat(key, block_compression_)', 1)
    body = body.replace('return nullptr;', 'return false;').replace('  RefCntAutoPtr<ITexture> texture;\n', '')
    (tout / 'nxr_create_texture.inc').write_text(head % 'NativeXRenderer' + body + '  out = desc;\n  return true;\n',
                                                 encoding='utf-8')
    vk_impl = (diligent / 'Graphics/GraphicsEngineVulkan/src/TextureVkImpl.cpp').read_text(encoding='utf-8')
    begin_text = '    VkImageCreateInfo ImageCI = {};\n'
    end_text = '    ImageCI.arrayLayers   = Desc.GetArraySize();\n'
    begin = vk_impl.find(begin_text)
    end = vk_impl.find(end_text, begin)
    if begin < 0 or end < 0:
        sys.exit('run.py: TextureVkImpl.cpp: the image create info is not found')
    (tout / 'diligent_image_ci.inc').write_text(head % 'DiligentCore' + vk_impl[begin:end + len(end_text)],
                                                encoding='utf-8')

    platform = '-DPLATFORM_WIN32=1' if os.name == 'nt' else '-DPLATFORM_LINUX=1'
    ref_flags = sdk_flags + ['-I' + str(sdk / 'thirdparty' / n) for n in ('vulkan-headers/include', 'glslang',
                                                                           'renderdoc')]
    ref_flags += [platform, '-I' + str(reborn / DILIGENT), '-I' + str(tout)]
    objects = []
    obj = tout / 'nxr_texture_formats.o'
    compile_one(cxx, HERE / 'nxr_texture_formats.cc', obj, ref_flags)
    objects.append(obj)
    for name in ('util.cpp', 'info_formats.cpp'):
        obj = tout / ('sdk_texture_' + name.replace('.cpp', '.o'))
        compile_one(cxx, sdk / 'src' / 'graphics' / 'pipeline' / 'texture' / name, obj, sdk_flags)
        objects.append(obj)
    ours = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-I' + str(vulkan)]
    for source in (HERE.parent / 'src' / 'texture_formats.cpp', HERE.parent / 'src' / 'texture_image.cpp',
                   HERE / 'test_texture_formats.cpp'):
        obj = tout / (source.parent.parent.name + '_' + source.name.replace('.cpp', '.o'))
        compile_one(cxx, source, obj, ours)
        objects.append(obj)
    exe = tout / ('test_texture_formats' + ('.exe' if os.name == 'nt' else ''))
    link([cxx, '-o', str(exe)] + [str(o) for o in objects])
    return exe


def build_textures_test(cxx, out, vulkan):
    """Builds test_textures: the host textures and the texture bindings on the GPU, with T-0042's loads."""
    resources = ROOT / 'port' / 'renderer' / 'resources' / 'src'
    return build_gpu_test(cxx, out, vulkan, 'test_textures',
                          ['texture_formats.cpp', 'texture_image.cpp', 'host_textures.cpp', 'texture_bindings.cpp'],
                          [resources / n for n in ('fetch.cpp', 'formats.cpp', 'layout.cpp', 'load.cpp', 'ranges.cpp')])


def run_textures_test(exe, seeds, rounds):
    """The host textures and the bindings for each seed."""
    failed = 0
    for seed in seeds:
        command = [str(exe), '--seed', str(seed), '--rounds', str(max(rounds // 50, 100))]
        failed += quiet.run(command).returncode != 0
    return failed


def build_texture_sets_test(cxx, out, vulkan):
    """Builds test_texture_sets: sets 2 and 3 of a draw on the GPU, with the bindings, textures and samplers."""
    resources = ROOT / 'port' / 'renderer' / 'resources' / 'src'
    return build_gpu_test(cxx, out, vulkan, 'test_texture_sets',
                          ['shader_info.cpp', 'pipelines.cpp', 'samplers.cpp', 'texture_formats.cpp',
                           'texture_image.cpp', 'host_textures.cpp', 'texture_bindings.cpp', 'texture_sets.cpp',
                           'targets.cpp', 'blit.cpp', 'resolved_textures.cpp', 'texture_views.cpp'],
                          [resources / n for n in ('fetch.cpp', 'formats.cpp', 'layout.cpp', 'load.cpp', 'ranges.cpp')])


def run_texture_sets_test(exe, seeds, rounds):
    """Sets 2 and 3 for each seed."""
    failed = 0
    for seed in seeds:
        command = [str(exe), '--seed', str(seed), '--rounds', str(max(rounds // 20, 100))]
        failed += quiet.run(command).returncode != 0
    return failed


def build_draw_textures_test(cxx, out, vulkan):
    """Builds test_draw_textures: the textures and sets kept from draw to draw next to the look ups done anew."""
    resources = ROOT / 'port' / 'renderer' / 'resources' / 'src'
    return build_gpu_test(cxx, out, vulkan, 'test_draw_textures',
                          ['shader_info.cpp', 'samplers.cpp', 'texture_formats.cpp', 'texture_image.cpp',
                           'host_textures.cpp', 'texture_bindings.cpp', 'texture_sets.cpp', 'targets.cpp', 'blit.cpp',
                           'resolved_textures.cpp', 'texture_views.cpp', 'draw_textures.cpp'],
                          [resources / n for n in ('fetch.cpp', 'formats.cpp', 'layout.cpp', 'load.cpp', 'ranges.cpp')])


def run_draw_textures_test(exe, seeds, rounds):
    """The kept textures and sets for each seed, and for the one that keeps little (seeds 2, 6 and so on)."""
    failed = 0
    for seed in seeds:
        for s in (seed, 4 * seed + 2):
            command = [str(exe), '--seed', str(s), '--rounds', str(max(rounds // 10, 500))]
            failed += quiet.run(command).returncode != 0
    return failed


def build_vertex_ranges_test(cxx, out, sdk_flags, sdk):
    """Builds test_vertex_ranges: ours against the vertex part of NativeXRenderer's DrawInternal on the SDK's own
    RegisterFile and xe_gpu_vertex_fetch_t (nxr_vertex_ranges.cc, built with the SDK's headers)."""
    vout = out / 'vertex_ranges'
    vout.mkdir(parents=True, exist_ok=True)
    objects = []
    obj = vout / 'nxr_vertex_ranges.o'
    compile_one(cxx, HERE / 'nxr_vertex_ranges.cc', obj, sdk_flags)
    objects.append(obj)
    ours = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers']
    for source in (HERE.parent / 'src' / 'vertex_ranges.cpp', HERE / 'test_vertex_ranges.cpp'):
        obj = vout / source.name.replace('.cpp', '.o')
        compile_one(cxx, source, obj, ours)
        objects.append(obj)
    exe = vout / ('test_vertex_ranges' + ('.exe' if os.name == 'nt' else ''))
    link([cxx, '-o', str(exe)] + [str(o) for o in objects])
    return exe


def write_resolved_incs(rout):
    """Takes NativeXRenderer's ResolvedTextures and its helpers, and DiligentCore's TexFormatToVkFormat, from local/
    into `rout` (never committed): the files nxr_resolved_textures.cc and nxr_resolve_formats.cc include."""
    reborn = reborn_root()
    nxr = reborn / NXR
    diligent = reborn / DILIGENT_ROOT
    rout.mkdir(parents=True, exist_ok=True)
    head = '// Taken by run.py from %s in local/reborn. Never committed.\n'
    scale = (nxr / 'scale.h').read_text(encoding='utf-8')
    (rout / 'nxr_render_scale.inc').write_text(
        head % 'NativeXRenderer' + nxr_function(scale, 'struct RenderScale {', 'scale.h', '\n};\n'), encoding='utf-8')
    header = (nxr / 'targets.h').read_text(encoding='utf-8')
    freed = nxr_function(header, 'struct Freed {', 'targets.h', '\n};\n')
    begin = header.find('struct ResolvedTexture {')
    end = header.find('// Whether a fetch of this guest format can read what a resolve wrote')
    if begin < 0 or end < begin:
        sys.exit('run.py: targets.h: ResolvedTexture and ResolvedTextures are not found')
    (rout / 'nxr_resolved_decl.inc').write_text(head % 'NativeXRenderer' + freed + '\n' + header[begin:end],
                                                encoding='utf-8')
    source = (nxr / 'targets.cpp').read_text(encoding='utf-8')
    (rout / 'nxr_host_texture_format.inc').write_text(
        head % 'NativeXRenderer' + nxr_function(source, 'TEXTURE_FORMAT HostTextureFormat(uint32_t format) {',
                                                'targets.cpp'), encoding='utf-8')
    begin = source.find('ITextureView* ResolvedTexture::SliceView(uint32_t slice) {')
    end = source.rfind('}  // namespace native_x_renderer')
    if begin < 0 or end < begin:
        sys.exit('run.py: targets.cpp: the resolved textures are not found')
    impl = source[begin:end]
    for drop in ('uint64_t RenderTargets::bytes() const { return Bytes(targets_); }\n',
                 nxr_function(impl, 'Freed RenderTargets::EndFrame(uint64_t unused_frames) {', 'targets.cpp')):
        if drop not in impl:
            sys.exit('run.py: targets.cpp: %s is not found' % drop.splitlines()[0])
        impl = impl.replace(drop, '', 1)
    if 'RenderTargets' in impl:
        sys.exit('run.py: targets.cpp: more of RenderTargets than expected among the resolved textures')
    impl = impl.replace('rex::memory::', 'fake_memory::')
    (rout / 'nxr_resolved_impl.inc').write_text(head % 'NativeXRenderer' + impl, encoding='utf-8')
    renderer = (nxr / 'renderer.cpp').read_text(encoding='utf-8')
    (rout / 'nxr_resolve_guest_bytes.inc').write_text(
        head % 'NativeXRenderer' + nxr_function(renderer, 'uint32_t ResolveGuestBytes(uint32_t fetch0, uint32_t fetch5',
                                                'renderer.cpp'), encoding='utf-8')
    conversions = (diligent / 'Graphics/GraphicsEngineVulkan/src/VulkanTypeConversions.cpp').read_text(encoding='utf-8')
    start = conversions.find('class TexFormatToVkFormatMapper\n{')
    last = nxr_function(conversions, 'VkFormat TexFormatToVkFormat(TEXTURE_FORMAT TexFmt)\n{', 'VulkanTypeConversions.cpp')
    stop = conversions.find(last)
    if start < 0 or stop < start:
        sys.exit('run.py: VulkanTypeConversions.cpp: TexFormatToVkFormatMapper is not found')
    (rout / 'diligent_tex_format_vk.inc').write_text(head % 'DiligentCore' + conversions[start:stop] + last,
                                                     encoding='utf-8')

    return reborn


def build_resolved_textures_test(cxx, out, sdk_flags, sdk, vulkan):
    """Builds test_resolved_textures: ours against NativeXRenderer's own ResolvedTextures, HostTextureFormat,
    ResolvableFormat and ResolveGuestBytes, taken from local/ into the build folder (never committed), with stand ins
    for DiligentCore and the SDK's memory (nxr_resolved_textures.cc), and HostTextureFormat through DiligentCore's
    TexFormatToVkFormat (nxr_resolve_formats.cc). Our side also runs on the GPU through the backend core."""
    rout = out / 'resolved_textures'
    reborn = write_resolved_incs(rout)
    platform = '-DPLATFORM_WIN32=1' if os.name == 'nt' else '-DPLATFORM_LINUX=1'
    ref_flags = sdk_flags + ['-I' + str(sdk / 'thirdparty' / n) for n in ('vulkan-headers/include', 'glslang',
                                                                           'renderdoc')]
    ref_flags += ['-I' + str(rout), '-I' + str(HERE)]
    objects = []
    obj = rout / 'nxr_resolved_textures.o'
    compile_one(cxx, HERE / 'nxr_resolved_textures.cc', obj, ref_flags)
    objects.append(obj)
    obj = rout / 'nxr_resolve_formats.o'
    compile_one(cxx, HERE / 'nxr_resolve_formats.cc', obj, ref_flags + [platform, '-I' + str(reborn / DILIGENT)])
    objects.append(obj)
    for name in ('util.cpp', 'info_formats.cpp'):
        obj = rout / ('sdk_texture_' + name.replace('.cpp', '.o'))
        compile_one(cxx, sdk / 'src' / 'graphics' / 'pipeline' / 'texture' / name, obj, sdk_flags)
        objects.append(obj)
    ours = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers', '-I' + str(vulkan)]
    resources = ROOT / 'port' / 'renderer' / 'resources' / 'src'
    sources = [ROOT / 'port' / 'renderer' / 'backend' / n for n in BACKEND]
    sources += [resources / n for n in ('fetch.cpp', 'formats.cpp', 'layout.cpp', 'ranges.cpp')]
    sources += [HERE.parent / 'src' / n for n in ('targets.cpp', 'blit.cpp', 'resolved_textures.cpp')]
    sources += [HERE / 'test_resolved_textures.cpp']
    for source in sources:
        obj = rout / (source.parent.parent.name + '_' + source.name.replace('.cpp', '.o'))
        compile_one(cxx, source, obj, ours)
        objects.append(obj)
    exe = rout / ('test_resolved_textures' + ('.exe' if os.name == 'nt' else ''))
    libs = SYSTEM_LIBRARIES
    link([cxx, '-o', str(exe)] + [str(o) for o in objects] + libs)
    return exe


def build_texture_views_test(cxx, out, sdk_flags, sdk, vulkan):
    """Builds test_texture_views: ours against NativeXRenderer's own Textures look ups over its own ResolvedTextures,
    taken from local/ into the build folder (never committed), with a stand in for GuestTextures that asks our
    bindings (nxr_texture_views.cc). Our side runs on the GPU through the backend core."""
    vout = out / 'texture_views'
    reborn = write_resolved_incs(vout)
    nxr = reborn / NXR
    head = '// Taken by run.py from %s in local/reborn. Never committed.\n'
    header = (nxr / 'textures.h').read_text(encoding='utf-8')
    cls = nxr_function(header, 'class Textures {', 'textures.h', '\n};\n')
    # The one change: the private members are public, so that the test can name the placeholders.
    if cls.count('\n private:\n') != 1:
        sys.exit('run.py: textures.h: the private part of Textures is not where it was')
    cls = cls.replace('\n private:\n', '\n public:  // private in NativeXRenderer\n', 1)
    (vout / 'nxr_textures_class.inc').write_text(head % 'NativeXRenderer' + cls, encoding='utf-8')
    source = (nxr / 'textures.cpp').read_text(encoding='utf-8')
    heads = ['RefCntAutoPtr<ITexture> CreatePlaceholder(IRenderDevice* device, RESOURCE_DIMENSION type,',
             'bool ReadsPackedWords(const ResolvedTexture& texture, const xenos::xe_gpu_texture_fetch_t& fetch,',
             'bool MayReadResolve(const xenos::xe_gpu_texture_fetch_t& fetch) {',
             'bool Textures::Initialize(IRenderDevice* device, ResolvedTextures& resolved, GuestTextures& guest) {',
             'void Textures::Sync() {', 'void Textures::Count(uint8_t kind) {',
             'ITextureView* Textures::View(uint32_t fetch_constant, const xenos::xe_gpu_texture_fetch_t& fetch,',
             'ITextureView* Textures::FindView(const xenos::xe_gpu_texture_fetch_t& fetch, uint32_t fetch_constant,',
             'bool Textures::IsResolved(uint32_t fetch_constant, const xenos::xe_gpu_texture_fetch_t& fetch) {',
             'const ResolvedTexture* Textures::Resolved(const xenos::xe_gpu_texture_fetch_t& fetch) {',
             'void Textures::HostSwizzle(uint32_t fetch_constant, const xenos::xe_gpu_texture_fetch_t& fetch,',
             'void Textures::FindSwizzle(uint32_t fetch_constant, const xenos::xe_gpu_texture_fetch_t& fetch,',
             'bool Textures::ReadsPacked(uint32_t fetch_constant, const xenos::xe_gpu_texture_fetch_t& fetch) {']
    parts = [nxr_function(source, h, 'textures.cpp') for h in heads]
    (vout / 'nxr_textures_impl.inc').write_text(head % 'NativeXRenderer' + '\n'.join(parts) + '\n', encoding='utf-8')
    cache = (sdk / 'src' / 'graphics' / 'pipeline' / 'texture' / 'cache.cpp').read_text(encoding='utf-8')
    (vout / 'sdk_guest_to_host_swizzle.inc').write_text(
        '// Taken by run.py from the SDK in local/reborn. Never committed.\n' +
        nxr_function(cache, 'uint32_t TextureCache::GuestToHostSwizzle(uint32_t guest_swizzle, '
                            'uint32_t host_format_swizzle) {', 'cache.cpp'), encoding='utf-8')

    platform = '-DPLATFORM_WIN32=1' if os.name == 'nt' else '-DPLATFORM_LINUX=1'
    ref_flags = sdk_flags + ['-I' + str(sdk / 'thirdparty' / n) for n in ('vulkan-headers/include', 'glslang',
                                                                           'renderdoc')]
    ref_flags += [platform, '-I' + str(vout), '-I' + str(HERE)]
    objects = []
    obj = vout / 'nxr_texture_views.o'
    compile_one(cxx, HERE / 'nxr_texture_views.cc', obj, ref_flags)
    objects.append(obj)
    for name in ('util.cpp', 'info_formats.cpp'):
        obj = vout / ('sdk_texture_' + name.replace('.cpp', '.o'))
        compile_one(cxx, sdk / 'src' / 'graphics' / 'pipeline' / 'texture' / name, obj, sdk_flags)
        objects.append(obj)
    ours = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers', '-I' + str(vulkan)]
    resources = ROOT / 'port' / 'renderer' / 'resources' / 'src'
    sources = [ROOT / 'port' / 'renderer' / 'backend' / n for n in BACKEND]
    sources += [resources / n for n in ('fetch.cpp', 'formats.cpp', 'layout.cpp', 'load.cpp', 'ranges.cpp')]
    sources += [HERE.parent / 'src' / n for n in ('texture_formats.cpp', 'texture_image.cpp', 'host_textures.cpp',
                                                  'texture_bindings.cpp', 'targets.cpp', 'blit.cpp',
                                                  'resolved_textures.cpp',
                                                  'texture_views.cpp')]
    sources += [HERE / 'test_texture_views.cpp']
    for source in sources:
        obj = vout / (source.parent.parent.name + '_' + source.name.replace('.cpp', '.o'))
        compile_one(cxx, source, obj, ours)
        objects.append(obj)
    exe = vout / ('test_texture_views' + ('.exe' if os.name == 'nt' else ''))
    libs = SYSTEM_LIBRARIES
    link([cxx, '-o', str(exe)] + [str(o) for o in objects] + libs)
    return exe


def run_texture_views_test(exe, seeds, rounds):
    """The texture views for each seed, on the GPU."""
    failed = 0
    for seed in seeds:
        command = [str(exe), '--seed', str(seed), '--rounds', str(max(rounds // 10, 100))]
        failed += quiet.run(command).returncode != 0
    return failed


def run_resolved_textures_test(exe, seeds, rounds, gpu):
    """The registry for each seed; the part on the GPU with the first seed only."""
    failed = 0
    for i, seed in enumerate(seeds):
        command = [str(exe), '--seed', str(seed), '--rounds', str(rounds)]
        if not gpu or i:
            command.append('--no-gpu')
        failed += quiet.run(command).returncode != 0
    return failed


# Our shaders of the resolve copies (../shaders), in the order of src/blit_spirv.inc, with their array names.
BLIT_SHADERS = [('blit.vert', 'kBlitVertex'), ('blit_color.frag', 'kBlitColor'), ('blit_depth.frag', 'kBlitDepth'),
                ('blit_color_scaled.frag', 'kBlitColorScaled'), ('blit_depth_scaled.frag', 'kBlitDepthScaled'),
                ('blit_depth_stencil_packed.frag', 'kBlitDepthStencilPacked'), ('blit_color_msaa.frag', 'kBlitColorMsaa'),
                ('blit_depth_msaa_to_depth.frag', 'kBlitDepthMsaaToDepth'),
                ('blit_depth_to_depth.frag', 'kBlitDepthToDepth'), ('blit_color_delta.frag', 'kBlitColorDelta')]
# NativeXRenderer's shaders of the same kinds, from its blit.cpp: (file, the raw strings it is made of).
NXR_BLIT_SHADERS = [('nxr_vertex.vert', ['kVertexShader']), ('nxr_color.frag', ['kConstants', 'kColorBody']),
                    ('nxr_depth.frag', ['kConstants', 'kDepthBody']),
                    ('nxr_color_scaled.frag', ['kConstants', 'kScaledBody']),
                    ('nxr_depth_scaled.frag', ['kConstants', 'kDepthScaledBody']),
                    ('nxr_depth_stencil_packed.frag', ['kConstants', 'kDepthStencilPackedBody']),
                    ('nxr_color_msaa.frag', ['kConstants', 'kColorMsaaBody']),
                    ('nxr_depth_msaa_to_depth.frag', ['kConstants', 'kDepthMsaaToDepthBody']),
                    ('nxr_depth_to_depth.frag', ['kConstants', 'kDepthToDepthBody']),
                    ('nxr_color_delta.frag', ['kConstants', 'kColorDeltaBody'])]
# As NativeXRenderer's CompileGlsl: Vulkan 1.1, SPIR-V 1.3.
GLSLANG_FLAGS = ['-V', '--target-env', 'vulkan1.1']


def glslang_validator():
    """The compiler of our shaders, our own build of glslang 11.0, the version that NativeXRenderer has."""
    sys.path.insert(0, str(ROOT / 'port' / 'renderer' / 'shaders'))
    import glslang_build
    return Path(glslang_build.validator())


def compile_glsl(validator, source, spv):
    # A card that answers like this one (other_card.h) binds the game's memory as four buffers.
    parts = ['-DPARTS=4'] if 'parts' in os.environ.get('BF_TEST_CARD', '').split(',') else []
    result = subprocess.run([str(validator)] + GLSLANG_FLAGS + parts + ['-o', str(spv), str(source)],
                            capture_output=True, text=True)
    if result.returncode:
        sys.stderr.write(result.stdout + result.stderr)
        sys.exit('run.py: GLSL did not compile: %s' % source.name)
    data = spv.read_bytes()
    return [int.from_bytes(data[i:i + 4], 'little') for i in range(0, len(data), 4)]


# Our shaders in ../src: the file, what it says of itself, the shaders in it.
SPIRV_FILES = [('blit_spirv.inc', 'the shaders of the resolve copies (../shaders), for blit.cpp', BLIT_SHADERS),
               ('vertex_write_spirv.inc', '../shaders/vertex_write.comp and vertex_rows.comp, for vertex_writer.cpp',
                [('vertex_write.comp', 'kVertexWrite'), ('vertex_rows.comp', 'kVertexRows')])]


def spirv_text(validator, out, of, shaders):
    """A file of SPIRV_FILES as our shaders compile to."""
    sout = out / 'blit_ours'
    sout.mkdir(parents=True, exist_ok=True)
    lines = ['// The SPIR-V of %s. Written by test/run.py' % of,
             '// --write-shaders with our glslang (glslangValidator %s). Not edited by hand: run.py fails'
             % ' '.join(GLSLANG_FLAGS),
             '// when it differs from what the shaders compile to.']
    for name, array in shaders:
        words = compile_glsl(validator, HERE.parent / 'shaders' / name, sout / (name + '.spv'))
        lines.append('')
        lines.append('// %s' % name)
        lines.append('const uint32_t %s[] = {' % array)
        for i in range(0, len(words), 8):
            lines.append('    ' + ', '.join('0x%08X' % w for w in words[i:i + 8]) + ',')
        lines.append('};')
    return '\n'.join(lines) + '\n'


def check_blit_spirv(validator, out, write):
    """Fails when a file of SPIRV_FILES is not what the shaders compile to; with `write`, writes them."""
    failed = 0
    for name, of, shaders in SPIRV_FILES:
        path = HERE.parent / 'src' / name
        text = spirv_text(validator, out, of, shaders)
        if write:
            path.write_text(text, encoding='utf-8', newline='\n')
            print('run.py: wrote %s' % name)
            continue
        same = path.exists() and path.read_text(encoding='utf-8') == text
        print('our shaders: %s' % (('src/%s is what the shaders compile to' if same else
                                    'FAIL src/%s differs from the shaders (run.py --write-shaders)') % name))
        failed += not same
    return failed


def build_blit_test(cxx, out, vulkan, validator):
    """Builds test_blit, and NativeXRenderer's shaders of blit.cpp (taken from local/reborn into the build folder,
    never committed) compiled as its CompileGlsl does. The one change: its constant block becomes push constants."""
    nxr = reborn_root() / NXR
    text = (nxr / 'blit.cpp').read_text(encoding='utf-8')
    bout = out / 'test_blit' / 'nxr'
    bout.mkdir(parents=True, exist_ok=True)
    strings = {}
    for name in ('kVertexShader', 'kConstants', 'kColorBody', 'kDepthBody', 'kScaledBody', 'kDepthScaledBody',
                 'kDepthStencilPackedBody', 'kColorMsaaBody', 'kDepthMsaaToDepthBody', 'kDepthToDepthBody',
                 'kColorDeltaBody'):
        found = re.search(r'constexpr const char\* %s = R"\((.*?)\)";' % name, text, re.S)
        if not found:
            sys.exit('run.py: %s not found in NativeXRenderer\'s blit.cpp' % name)
        strings[name] = found.group(1)
    block = 'layout(set = 0, binding = 1) uniform BlitConstants'
    if block not in strings['kConstants']:
        sys.exit('run.py: NativeXRenderer\'s constant block is not where it was')
    strings['kConstants'] = strings['kConstants'].replace(block, 'layout(push_constant) uniform BlitConstants')
    for name, parts in NXR_BLIT_SHADERS:
        source = ''.join(strings[p] for p in parts)
        if parts[0] == 'kConstants':
            source = '#version 450\n' + source  # as its Initialize puts it before every pixel shader
        glsl = bout / name
        glsl.write_text('// Taken by run.py from NativeXRenderer in local/reborn. Never committed.\n' + source,
                        encoding='utf-8')
        compile_glsl(validator, glsl, bout / (name.rsplit('.', 1)[0] + '.spv'))
    # The test's own shaders of the host MSAA rounds (T-0222): the fill of each sample of a multisampled image.
    for name in ('msaa_fill.frag', 'msaa_fill_depth.frag'):
        compile_glsl(validator, HERE / 'shaders' / name, bout / (name.rsplit('.', 1)[0] + '.spv'))
    return build_gpu_test(cxx, out, vulkan, 'test_blit', ['blit.cpp']), bout


def run_blit_test(built, seeds, rounds):
    exe, nxr_dir = built
    failed = 0
    for seed in seeds:
        command = [str(exe), '--seed', str(seed), '--rounds', str(max(rounds // 50, 100)), '--nxr', str(nxr_dir),
                   '--msaa-rounds', str(max(rounds // 200, 100))]
        failed += quiet.run(command).returncode != 0
    return failed


def nxr_between(text, start, end, where):
    """The text of NativeXRenderer from the line `start` begins to the line `end` begins (not included)."""
    a = text.find(start)
    b = text.find(end, a + 1) if a >= 0 else -1
    if a < 0 or b < 0:
        sys.exit('run.py: %s: a part of ExecuteResolve is not where it was (%s)' % (where, start.strip()[:40]))
    return text[a:b]


def build_host_resolve_test(cxx, out, sdk_flags, sdk):
    """Builds test_host_resolve: ours against NativeXRenderer's ExecuteResolve and ResolveClears, taken from local/
    into the build folder (never committed) with stand ins for what they call (nxr_host_resolve.cc)."""
    nxr = reborn_root() / NXR
    hout = out / 'host_resolve'
    hout.mkdir(parents=True, exist_ok=True)
    renderer = (nxr / 'renderer.cpp').read_text(encoding='utf-8')
    internal = (nxr / 'internal.h').read_text(encoding='utf-8')
    body = nxr_function(renderer, 'void ExecuteResolve(const Command& c) {', 'renderer.cpp')
    copy_end = '    g_blit.Copy(context, srv, kind, from, target_view, to, options);\n  });\n'
    a = body.find('  // The rectangle the copy reads, then narrowed')
    b = body.find(copy_end, a)
    if a < 0 or b < 0:
        sys.exit('run.py: renderer.cpp: the copy of ExecuteResolve is not where it was')
    parts = [nxr_function(internal, 'inline uint32_t GpuAddress(uint32_t address) {', 'internal.h'),
             nxr_function(renderer, 'Blitter::Rect HostRect(const RenderScale& scale, const Blitter::Rect& r) {',
                          'renderer.cpp'),
             nxr_function(renderer, 'bool ClipToTarget(const HostTarget& target, Blitter::Rect& r) {', 'renderer.cpp'),
             nxr_function(renderer, 'void ResolveClears(const Command& c, HostTarget* source, '
                          'const Blitter::Rect& copied) {', 'renderer.cpp'),
             'void execute_resolve(const Command& c) {\n'
             '  uint32_t flags = c.r[1], level = c.r[5], slice = c.r[6];\n'
             '  GuestSurface surface = Tiled(c.surfaces[0]);\n'
             '  HostTarget* source = TargetFor(surface);\n'
             '  MsaaRead(source);\n',
             body[a:b + len(copy_end)],
             nxr_between(body, '  // A depth resolve that a fetch reads as k_8_8_8_8', '  // Frame generation (D123)',
                         'renderer.cpp'),
             nxr_between(body, '  g_resolved.Touch(target, ResolveGuestBytes(', '  if (target->vertex_data',
                         'renderer.cpp'),
             '}\n']
    (hout / 'nxr_host_resolve.inc').write_text(
        '// Taken by run.py from NativeXRenderer in local/reborn. Never committed.\n' + '\n'.join(parts) + '\n',
        encoding='utf-8')
    flags = sdk_flags + ['-I' + str(hout), '-I' + str(HERE), '-I' + str(nxr)]
    objects = []
    obj = hout / 'nxr_host_resolve.o'
    compile_one(cxx, HERE / 'nxr_host_resolve.cc', obj, flags)
    objects.append(obj)
    vulkan = ROOT / 'port' / 'third_party' / 'Vulkan-Headers' / 'include'
    ours = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers', '-I' + str(vulkan)]
    sources = [HERE.parent / 'src' / n for n in ('host_resolve.cpp', 'given.cpp', 'resolved_textures.cpp', 'targets.cpp',
                                                 'host_clear.cpp', 'blit.cpp', 'resolve.cpp')]
    resources = ROOT / 'port' / 'renderer' / 'resources' / 'src'
    sources += [resources / n for n in ('fetch.cpp', 'formats.cpp', 'layout.cpp', 'ranges.cpp')]
    sources += [HERE / 'test_host_resolve.cpp']
    sources += [ROOT / 'port' / 'renderer' / 'backend' / n for n in BACKEND]
    for source in sources:
        obj = hout / (source.parent.parent.name + '_' + source.name.replace('.cpp', '.o'))
        compile_one(cxx, source, obj, ours)
        objects.append(obj)
    exe = hout / ('test_host_resolve' + ('.exe' if os.name == 'nt' else ''))
    libs = SYSTEM_LIBRARIES
    link([cxx, '-o', str(exe)] + [str(o) for o in objects] + libs)
    return exe


def run_host_resolve_test(exe, seeds, rounds, gpu):
    """The plan for each seed; with the first seed also resolves end to end on the GPU."""
    failed = 0
    for i, seed in enumerate(seeds):
        command = [str(exe), '--seed', str(seed), '--rounds', str(rounds)]
        if gpu and not i:
            command += ['--gpu', str(max(rounds // 100, 50))]
        failed += quiet.run(command).returncode != 0
    return failed


def build_given_test(cxx, out, vulkan):
    """Builds test_given: two sets of targets and textures told the same, one of which copies every resolve."""
    resources = ROOT / 'port' / 'renderer' / 'resources' / 'src'
    return build_gpu_test(cxx, out, vulkan, 'test_given',
                          ['given.cpp', 'fills.cpp', 'host_resolve.cpp', 'resolved_textures.cpp', 'targets.cpp',
                           'host_clear.cpp',
                           'blit.cpp', 'resolve.cpp'],
                          [resources / n for n in ('fetch.cpp', 'formats.cpp', 'layout.cpp', 'ranges.cpp')])


def run_given_test(exe, seeds, rounds):
    """The resolves that copy nothing, for each seed."""
    failed = 0
    for seed in seeds:
        failed += quiet.run([str(exe), '--seed', str(seed), '--frames', str(max(rounds // 250, 200))]).returncode != 0
    return failed


def run_texture_formats_test(exe, seeds, rounds):
    failed = 0
    for seed in seeds:
        # Each round fills a device of 24 KB twice: a twentieth of the rounds of the others.
        command = [str(exe), '--seed', str(seed), '--rounds', str(max(rounds // 20, 1000))]
        failed += quiet.run(command).returncode != 0
    return failed


def run_vertex_resolves_test(exe, seeds, rounds, gpu):
    failed = 0
    for seed in seeds:
        command = [str(exe), '--seed', str(seed), '--rounds', str(max(rounds // 20, 1000))]
        failed += quiet.run(command + ([] if gpu else ['--no-gpu'])).returncode != 0
    return failed


def run_samplers_test(exe, seeds, rounds, gpu):
    """The samplers for each seed; the part on the GPU with the first seed only."""
    failed = 0
    for i, seed in enumerate(seeds):
        command = [str(exe), '--seed', str(seed), '--rounds', str(rounds)]
        if not gpu or i:
            command.append('--no-gpu')
        failed += quiet.run(command).returncode != 0
    return failed


HOST_DRAW_SOURCES = ['primitives.cpp', 'draw_call.cpp', 'geometry.cpp', 'targets.cpp', 'pipeline_state.cpp',
                     'shader_info.cpp', 'pipelines.cpp', 'matched_pipelines.cpp', 'constants.cpp',
                     'constant_buffers.cpp', 'samplers.cpp', 'texture_formats.cpp', 'texture_image.cpp',
                     'host_textures.cpp', 'texture_bindings.cpp', 'texture_sets.cpp', 'resolved_textures.cpp',
                     'texture_views.cpp', 'draw_textures.cpp', 'vertex_ranges.cpp',
                     'host_clear.cpp', 'clear.cpp', 'resolve.cpp', 'blit.cpp', 'host_resolve.cpp', 'given.cpp',
                     'fills.cpp', 'host_draw.cpp',
                     'vertex_resolves.cpp', 'vertex_writer.cpp', 'soft_shadows.cpp', 'tape.cpp']
# Of ../../shaders: a draw's shaders, and the pipelines whose shaders know their textures with what is kept of them.
HOST_DRAW_SHADERS = ('prepared_set.cpp', 'modification.cpp', 'matched.cpp', 'matched_list.cpp', 'stored_pipeline.cpp',
                     'driver_cache.cpp')


SHADOWS_CVAR_H = """// Written by run.py for the test of the shadows (task T-0223): NativeXRenderer's cvars as plain variables. Never
// committed.
#pragma once
#include <string>
#define REXCVAR_DEFINE_STRING(name, value, category, description) std::string cvar_##name = value
#define REXCVAR_DEFINE_BOOL(name, value, category, description) bool cvar_##name = value
#define REXCVAR_DEFINE_DOUBLE(name, value, category, description) double cvar_##name = value
#define REXCVAR_DECLARE(type, name) extern type cvar_##name
#define REXCVAR_GET(name) (::cvar_##name)
"""
SHADOWS_LOGGING_H = """// Written by run.py for the test of the shadows (task T-0223): no log. Never committed.
#pragma once
#define REXLOG_INFO(...) ((void)0)
#define REXLOG_WARN(...) ((void)0)
#define REXLOG_ERROR(...) ((void)0)
"""
SHADOWS_DRAW_H = """// Written by run.py for the test of the shadows (task T-0223): NativeXRenderer's DrawPath with only the members its
// shadows.cpp and the parts of draw.cpp under test use, with their types as its draw.h declares them. Never committed.
#pragma once
#include <cstdint>
namespace native_x_renderer {
struct DeviceStandIn {
  uint64_t frame = 0;
  uint64_t frames_presented() const { return frame; }
};
class DrawPath {
 public:
  struct ShadowMap {
    float cascades[3][3][4] = {};
    uint64_t frame = ~uint64_t(0);
  };
  struct ShadowTurn {
    bool on = false;
    float dir[4] = {};
    float caster[3][3][4] = {};
    float receiver[3][3][4] = {};
    float inverse[3][3][3] = {};
  };
  void UpdateSoftShadows();
  void Stage(uint64_t shader_hash, uint32_t stage, const uint32_t* regs, uint32_t first, const uint64_t* float_bitmap);
  void NoteShadowMap(uint32_t stage, uint32_t fetch_constant, const void* view);
  uint32_t soft_shadow_fetch_constant_ = UINT32_MAX;
  float soft_shadow_[4][4] = {};
  float draw_shadow_[3][3][4] = {};
  bool draw_shadow_valid_ = false;
  float frame_shadow_[3][3][4] = {};
  uint64_t frame_shadow_frame_ = ~0ull;
  ShadowMap shadow_map_;
  bool shadow_map_pending_ = false;
  float seen_shadow_[3][3][4] = {};
  bool seen_shadow_valid_ = false;
  float seen_camera_[3] = {};
  bool seen_camera_valid_ = false;
  ShadowTurn shadow_turn_;
  DeviceStandIn device_storage_;
  DeviceStandIn* device_ = &device_storage_;
};
}  // namespace native_x_renderer
"""


def shadows_root():
    """The NativeXRenderer the shadows test reads: 0.4.8.7's (the parity target) in local/reborn. Its parts under test
    need no SDK."""
    return Path(bflib.main_root()) / 'local' / 'reborn' / NXR


def build_shadows_test(cxx, out, vulkan):
    """Builds test_shadows: ours (targets.cpp, soft_shadows.cpp, constants.cpp) against NativeXRenderer's TargetFor,
    the start's shadow scale, ApplyOutdoorLight's cascades, FillSystemConstants' soft shadow rows and its shadows.cpp,
    taken from local/reborn into the build folder (never committed) with the stand ins above (nxr_shadows.cc)."""
    nxr = shadows_root()
    sout = out / 'test_shadows'
    stub = sout / 'stub'
    (stub / 'rex').mkdir(parents=True, exist_ok=True)
    (stub / 'rex' / 'cvar.h').write_text(SHADOWS_CVAR_H, encoding='utf-8')
    (stub / 'rex' / 'logging.h').write_text(SHADOWS_LOGGING_H, encoding='utf-8')
    (stub / 'draw.h').write_text(SHADOWS_DRAW_H, encoding='utf-8')
    gen = sout / 'nxr'
    gen.mkdir(parents=True, exist_ok=True)
    renderer = (nxr / 'renderer.cpp').read_text(encoding='utf-8')
    draw = (nxr / 'draw.cpp').read_text(encoding='utf-8')
    targets_h = (nxr / 'targets.h').read_text(encoding='utf-8')
    note = '// Taken by run.py from NativeXRenderer in local/reborn. Never committed.\n'
    parts = {
        'nxr_target_for.inc': nxr_between(renderer, 'enum class Binding { kUnknown, kDepthOnly, kWithColor };',
                                          '\n}  // namespace\n}  // namespace native_x_renderer::renderer\nnamespace native_x_renderer {\nvoid DumpNextDraws',
                                          'renderer.cpp') +
        nxr_function(renderer, 'HostTarget* TargetFor(const GuestSurface& surface, Binding binding = Binding::kUnknown) {',
                     'renderer.cpp'),
        'nxr_shadow_scale.inc': nxr_between(renderer, "  // The shadow maps' scale (D92)", '  // Occlusion queries measured here',
                                            'renderer.cpp'),
        'nxr_mark_shadow.inc': nxr_between(targets_h, '  void MarkShadow(const GuestSurface& surface)', '  size_t count() const',
                                           'targets.h'),
        'nxr_light_table.inc': nxr_between(draw, 'struct LightRegisters {', '// D241: the pixel shaders that draw the ground',
                                           'draw.cpp'),
        'nxr_light_used.inc': nxr_between(draw, '  auto used = [&](uint32_t reg) { return reg < 255 && (float_bitmap',
                                          '  // NXR_WEAPON_DUMP=<seconds>', 'draw.cpp'),
        'nxr_light_listed.inc': nxr_between(draw, '  const LightRegisters* end = std::end(kLightRegisters);\n  const LightRegisters* r =',
                                            '  // D218: a vertex shader the light table does not list', 'draw.cpp'),
        'nxr_light_cascades.inc': nxr_between(draw, '  if (stage && used(r->camera) && draw_shadow_valid_) {',
                                              '  // The wet weapon shines', 'draw.cpp'),
        'nxr_d258.inc': nxr_between(draw, '  if (colorcontrol.alpha_test_enable && !REXCVAR_GET(native_x_renderer_soft_shadows_alpha_tested))',
                                    '}\n\nuint32_t DrawPath::TakePackedRead()', 'draw.cpp'),
    }
    for name, text in parts.items():
        (gen / name).write_text(note + text, encoding='utf-8')
    (gen / 'bf_lights.inc').write_text((nxr / 'bf_lights.inc').read_text(encoding='utf-8'), encoding='utf-8')
    # shadows.cpp from the build folder, so that its "draw.h" is the stand in.
    (gen / 'nxr_shadows_cpp.cc').write_text('#line 1 "shadows.cpp"\n' + (nxr / 'shadows.cpp').read_text(encoding='utf-8'),
                                            encoding='utf-8')
    reference = ['-std=c++20', '-O2', '-w', '-I' + str(stub), '-I' + str(gen), '-I' + str(HERE)]
    objects = []
    for source, name in ((HERE / 'nxr_shadows.cc', 'nxr_shadows.o'), (gen / 'nxr_shadows_cpp.cc', 'nxr_shadows_cpp.o')):
        obj = sout / name
        compile_one(cxx, source, obj, reference)
        objects.append(obj)
    flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers',
             '-I' + str(vulkan)]
    sources = [ROOT / 'port' / 'renderer' / 'backend' / n for n in BACKEND]
    sources += [HERE.parent / 'src' / n for n in ('targets.cpp', 'blit.cpp', 'soft_shadows.cpp', 'constants.cpp')]
    sources += [HERE / 'test_shadows.cpp']
    for source in sources:
        obj = sout / (source.parent.parent.name + '_' + source.name.replace('.cpp', '.o'))
        compile_one(cxx, source, obj, flags)
        objects.append(obj)
    exe = sout / ('test_shadows' + ('.exe' if os.name == 'nt' else ''))
    libs = SYSTEM_LIBRARIES
    link([cxx, '-o', str(exe)] + [str(o) for o in objects] + libs)
    return exe


def run_shadows_test(exe, seeds, rounds):
    """The shadows for each seed, after the light table is checked against NativeXRenderer's."""
    failed = quiet.run([sys.executable, '-I', str(HERE / 'light_list.py'), '--check']).returncode != 0
    for seed in seeds:
        failed += quiet.run([str(exe), '--seed', str(seed), '--rounds', str(rounds)]).returncode != 0
    return failed


def build_rules_test(cxx, out, vulkan):
    """Builds test_rules: the rules of NativeXRenderer 0.4.8.7 that task T-0245 brings (ground_shaders.h, the nan_clip
    bit, alpha_to_coverage_setting, compile_threads, Geometry::memory_parts). No GPU is used, but pipelines.cpp
    links the backend core."""
    return build_gpu_test(cxx, out, vulkan, 'test_rules', ['shader_info.cpp', 'pipelines.cpp', 'pipeline_state.cpp'])


def build_host_draw_test(cxx, out, vulkan, validator):
    """Builds test_host_draw: the recording of a draw on the GPU, with every piece of ../src it is made of, and the
    test's shaders (shaders/draw_test.*) compiled with our glslang into the build folder."""
    resources = ROOT / 'port' / 'renderer' / 'resources' / 'src'
    shaders = ROOT / 'port' / 'renderer' / 'shaders'
    exe = build_gpu_test(cxx, out, vulkan, 'test_host_draw', HOST_DRAW_SOURCES,
                         [resources / n for n in ('fetch.cpp', 'formats.cpp', 'layout.cpp', 'load.cpp', 'ranges.cpp')] +
                         [shaders / n for n in HOST_DRAW_SHADERS], [shader_setup().xxhash()])
    sout = out / 'test_host_draw'
    spirv = []
    for name in ('draw_test.vert', 'draw_test.frag'):
        spv = sout / (name + '.spv')
        compile_glsl(validator, HERE / 'shaders' / name, spv)
        spirv.append(spv)
    return exe, spirv


def build_draw_over_test(cxx, out, vulkan, validator):
    """Builds test_draw_over (task T-0264): a kept draw drawn again with a feature's fragment shader, with every piece
    of ../src a draw is made of and features/game/kept_draws.cpp, and the test's shaders compiled with the SDK's
    glslang into the build folder."""
    resources = ROOT / 'port' / 'renderer' / 'resources' / 'src'
    shaders = ROOT / 'port' / 'renderer' / 'shaders'
    exe = build_gpu_test(cxx, out, vulkan, 'test_draw_over', HOST_DRAW_SOURCES,
                         [resources / n for n in ('fetch.cpp', 'formats.cpp', 'layout.cpp', 'load.cpp', 'ranges.cpp')] +
                         [shaders / n for n in HOST_DRAW_SHADERS] +
                         [ROOT / 'port' / 'renderer' / 'features' / 'game' / 'kept_draws.cpp'],
                         [shader_setup().xxhash()])
    sout = out / 'test_draw_over'
    spirv = []
    for name in ('draw_over_test.vert', 'draw_test.frag', 'draw_over_test.frag'):
        spv = sout / (name + '.spv')
        compile_glsl(validator, HERE / 'shaders' / name, spv)
        spirv.append(spv)
    return exe, spirv


def run_draw_over_test(built, seeds, rounds):
    """The kept draws drawn again for each seed, at render scales 1 and 2."""
    exe, (vs, ps, over) = built
    failed = 0
    for seed in seeds:
        for scale in ('1', '2'):
            command = [str(exe), '--seed', str(seed), '--rounds', str(max(rounds // 2000, 50)), '--scale', scale,
                       '--vs', str(vs), '--ps', str(ps), '--over', str(over)]
            failed += quiet.run(command).returncode != 0
    return failed


def build_session_test(cxx, out, vulkan):
    """Builds test_session: the session (src/session.cpp) with every piece of ../src it holds."""
    resources = ROOT / 'port' / 'renderer' / 'resources' / 'src'
    return build_gpu_test(cxx, out, vulkan, 'test_session', HOST_DRAW_SOURCES + ['program_cache.cpp', 'session.cpp'],
                          [resources / n for n in ('fetch.cpp', 'formats.cpp', 'layout.cpp', 'load.cpp', 'ranges.cpp')] +
                          shader_sources(), [shader_setup().xxhash()])


def build_matched_pipelines_test(cxx, out, vulkan):
    """Builds test_matched_pipelines: the pipelines whose shaders know their textures (src/matched_pipelines.h), with
    shaders that our translator makes from a line of microcode."""
    return build_gpu_test(cxx, out, vulkan, 'test_matched_pipelines',
                          ['targets.cpp', 'blit.cpp', 'shader_info.cpp', 'pipelines.cpp', 'matched_pipelines.cpp'],
                          shader_sources(), [shader_setup().xxhash()])


def run_matched_pipelines_test(exe, out):
    """It, with no thread that makes pipelines beside the others, and with four."""
    folder = str(out / 'test_matched_pipelines' / 'list')
    return sum(quiet.run([str(exe), folder, '--threads', n]).returncode != 0 for n in ('0', '4'))


def run_session_test(exe, out, seeds, rounds):
    """The session for each seed, with a set of its own in the build folder. Once more with a thread for the driver's
    calls (BF_RENDER_CALLS), unless the caller says it."""
    runs = [(seed, os.environ.get('BF_RENDER_CALLS', '0')) for seed in seeds]
    if 'BF_RENDER_CALLS' not in os.environ:
        runs.append((seeds[-1] + 1, '1'))
    failed = 0
    for seed, calls in runs:
        command = [str(exe), '--seed', str(seed), '--frames', str(max(rounds // 400, 25)),
                   '--set', str(out / 'test_session' / 'session.bfps')]
        failed += quiet.run(command, env=dict(os.environ, BF_RENDER_CALLS=calls)).returncode != 0
    return failed


def run_host_draw_test(built, seeds, rounds):
    """The recording of a draw for each seed, at render scales 1 and 2, without host MSAA, with 2 and 4 samples (T-0222),
    and with a number that changes while it draws (0)."""
    exe, (vs, ps) = built
    failed = 0
    for seed in seeds:
        for scale in ('1', '2'):
            for msaa in ('1', '2', '4', '0'):
                command = [str(exe), '--seed', str(seed), '--frames', str(max(rounds // 200, 50)), '--scale', scale,
                           '--msaa', msaa, '--vs', str(vs), '--ps', str(ps)]
                failed += quiet.run(command).returncode != 0
    return failed


# These run in a fresh copy of the repository. The others compare with the SDK's sources or read the prepared set.
NEED_NOTHING = ('constant_buffers', 'textures', 'texture_sets', 'given', 'draw_textures', 'host_draw', 'draw_over', 'session',
                'matched_pipelines', 'geometry', 'rules', 'targets')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--rounds', type=int, default=100000)
    parser.add_argument('--seed', type=int, action='append')
    parser.add_argument('--caps', action='append', choices=['nxr', 'all', 'none'])
    parser.add_argument('--no-gpu', action='store_true', help='skip the geometry test, which needs a Vulkan device')
    parser.add_argument('--set', help='the prepared shader set (default: local/T-0169/setB.bfps of main)')
    parser.add_argument('--only', choices=['constants', 'constant_buffers', 'samplers', 'texture_formats', 'textures',
                                           'texture_sets', 'vertex_ranges', 'resolved_textures', 'blit',
                                           'host_resolve', 'given', 'texture_views', 'draw_textures', 'host_draw', 'draw_over',
                                           'calls', 'session', 'pipelines', 'matched_pipelines', 'geometry',
                                           'vertex_resolves', 'programs', 'rules', 'shadows', 'targets'],
                        help='build and run only that test')
    parser.add_argument('--write-shaders', action='store_true',
                        help='compile ../shaders into src/blit_spirv.inc and src/vertex_write_spirv.inc, then stop')
    args = parser.parse_args()
    shader_set = Path(args.set) if args.set else Path(bflib.main_root()) / 'local' / 'T-0169' / 'setB.bfps'
    sdk = reborn_root() / 'sdk' / 'src-bf'
    if args.only not in NEED_NOTHING:
        if not shader_set.exists():
            sys.exit('run.py: the prepared shader set is not at %s (give it with --set)' % shader_set)
        if not (sdk / SDK_FILES[0]).exists():
            sys.exit('run.py: the SDK is not at %s' % sdk)
    installed = sdk / 'out' / 'install' / 'win-amd64' / 'include'
    out = ROOT / 'build' / 'T-0041' / 'draw_test'
    out.mkdir(parents=True, exist_ok=True)
    cxx = clang()
    vulkan = ROOT / 'port' / 'third_party' / 'Vulkan-Headers' / 'include'
    ours_flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter', '-I' + str(vulkan)]
    sdk_flags = ['-std=c++23', '-O2', '-DNDEBUG', '-w', '-mssse3', '-DSPDLOG_FMT_EXTERNAL', '-DFMT_HEADER_ONLY',
                 '-I' + str(sdk / 'include'), '-I' + str(installed)]
    seeds = args.seed or [1, 2, 3]
    validator = glslang_validator()
    if args.write_shaders:
        return check_blit_spirv(validator, out, True)
    if args.only == 'blit':
        failed = check_blit_spirv(validator, out, False)
        if not args.no_gpu:
            failed += run_blit_test(build_blit_test(cxx, out, vulkan, validator), seeds, args.rounds)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'host_resolve':
        failed = run_host_resolve_test(build_host_resolve_test(cxx, out, sdk_flags, sdk), seeds, args.rounds,
                                       not args.no_gpu)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'given':
        failed = run_given_test(build_given_test(cxx, out, vulkan), seeds, args.rounds)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'calls':
        failed = run_calls_test(build_calls_test(cxx, out, vulkan), seeds, args.rounds)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'rules':
        failed = quiet.run([str(build_rules_test(cxx, out, vulkan))]).returncode != 0
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'targets':
        exe = build_gpu_test(cxx, out, vulkan, 'test_targets', ['targets.cpp', 'blit.cpp'])
        failed = quiet.run([str(exe)]).returncode != 0
        print('run.py: failed' if failed else 'run.py: all passed')
        return 1 if failed else 0
    if args.only == 'shadows':
        failed = run_shadows_test(build_shadows_test(cxx, out, vulkan), seeds, args.rounds)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'programs':
        failed = run_programs_test(build_programs_test(cxx, out), seeds, args.rounds)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'session':
        failed = run_session_test(build_session_test(cxx, out, vulkan), out, seeds, args.rounds)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'pipelines':
        failed = run_pipelines_test(build_pipelines_test(cxx, out, vulkan), seeds, args.rounds, shader_set)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'matched_pipelines':
        failed = run_matched_pipelines_test(build_matched_pipelines_test(cxx, out, vulkan), out)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'host_draw':
        failed = run_host_draw_test(build_host_draw_test(cxx, out, vulkan, validator), seeds, args.rounds)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'draw_over':
        failed = run_draw_over_test(build_draw_over_test(cxx, out, vulkan, validator), seeds, args.rounds)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'texture_views':
        failed = run_texture_views_test(build_texture_views_test(cxx, out, sdk_flags, sdk, vulkan), seeds, args.rounds)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'textures':
        failed = run_textures_test(build_textures_test(cxx, out, vulkan), seeds, args.rounds)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'resolved_textures':
        failed = run_resolved_textures_test(build_resolved_textures_test(cxx, out, sdk_flags, sdk, vulkan), seeds,
                                            args.rounds, not args.no_gpu)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'vertex_resolves':
        failed = run_vertex_resolves_test(build_vertex_resolves_test(cxx, out, vulkan, sdk), seeds, args.rounds,
                                          not args.no_gpu)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'vertex_ranges':
        failed = run_texture_formats_test(build_vertex_ranges_test(cxx, out, sdk_flags, sdk), seeds, args.rounds)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'draw_textures':
        failed = run_draw_textures_test(build_draw_textures_test(cxx, out, vulkan), seeds, args.rounds)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'texture_sets':
        failed = run_texture_sets_test(build_texture_sets_test(cxx, out, vulkan), seeds, args.rounds)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'texture_formats':
        failed = run_texture_formats_test(build_texture_formats_test(cxx, out, sdk_flags, sdk, vulkan), seeds,
                                          args.rounds)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'samplers':
        failed = run_samplers_test(build_samplers_test(cxx, out, sdk_flags, sdk, vulkan), seeds, args.rounds,
                                   not args.no_gpu)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'constant_buffers':
        failed = run_constant_buffers_test(build_constant_buffers_test(cxx, out, vulkan), seeds, args.rounds)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    if args.only == 'geometry':
        failed = run_geometry_test(build_geometry_test(cxx, out, vulkan), seeds, args.rounds)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    constants_exe = build_constants_test(cxx, out, sdk_flags, sdk)
    if args.only == 'constants':
        failed = run_constants_test(constants_exe, seeds, args.rounds, shader_set)
        print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
        return 1 if failed else 0
    objects = []
    for name in OURS:
        obj = out / ('ours_' + name.replace('.cpp', '.o'))
        compile_one(cxx, HERE.parent / 'src' / name, obj, ours_flags)
        objects.append(obj)
    obj = out / 'test_primitives.o'
    compile_one(cxx, HERE / 'test_primitives.cpp', obj, ours_flags)
    objects.append(obj)
    obj = out / 'sdk_primitives.o'
    compile_one(cxx, HERE / 'sdk_primitives.cpp', obj, sdk_flags)
    objects.append(obj)
    for rel in SDK_FILES:
        obj = out / ('sdk_' + Path(rel).name.replace('.cpp', '.o'))
        if not obj.exists() or obj.stat().st_mtime < (sdk / rel).stat().st_mtime:
            compile_one(cxx, sdk / rel, obj, sdk_flags)
        objects.append(obj)
    exe = out / ('test_primitives' + ('.exe' if os.name == 'nt' else ''))
    link([cxx, '-o', str(exe)] + [str(o) for o in objects])

    split_exe = out / ('test_draw_call' + ('.exe' if os.name == 'nt' else ''))
    obj = out / 'test_draw_call.o'
    compile_one(cxx, HERE / 'test_draw_call.cpp', obj, ours_flags)
    link([cxx, '-o', str(split_exe), str(obj), str(out / 'ours_draw_call.o')])

    # The fixed function state against the SDK and NativeXRenderer's rules.
    platform = '-DPLATFORM_WIN32=1' if os.name == 'nt' else '-DPLATFORM_LINUX=1'
    diligent = reborn_root() / DILIGENT
    pipeline_flags = sdk_flags + ['-I' + str(vulkan)]
    check_source = out / 'diligent_check.cpp'
    check_source.write_text(DILIGENT_CHECK)
    check_exe = out / ('diligent_check' + ('.exe' if os.name == 'nt' else ''))
    result = quiet.run([cxx, '-std=c++20', '-w', platform, '-I' + str(diligent), '-I' + str(HERE),
                             str(check_source), '-o', str(check_exe)], capture_output=True, text=True)
    if result.returncode:
        sys.stderr.write(result.stdout + result.stderr)
        sys.exit('run.py: diligent_view.h does not hold the values of DiligentCore')
    if quiet.run([str(check_exe)]).returncode:
        sys.exit('run.py: diligent_view.h does not hold the defaults of DiligentCore')
    pipeline_objects = [out / 'ours_pipeline_state.o']
    obj = out / 'test_pipeline_state.o'
    compile_one(cxx, HERE / 'test_pipeline_state.cpp', obj, ours_flags)
    pipeline_objects.append(obj)
    obj = out / 'sdk_pipeline_state.o'
    compile_one(cxx, HERE / 'sdk_pipeline_state.cpp', obj, pipeline_flags)
    pipeline_objects.append(obj)
    for rel in SDK_PIPELINE_FILES:
        obj = out / ('sdk_' + Path(rel).name.replace('.cpp', '.o'))
        if not obj.exists() or obj.stat().st_mtime < (sdk / rel).stat().st_mtime:
            compile_one(cxx, sdk / rel, obj, pipeline_flags)
        pipeline_objects.append(obj)
    pipeline_exe = out / ('test_pipeline_state' + ('.exe' if os.name == 'nt' else ''))
    link([cxx, '-o', str(pipeline_exe)] + [str(o) for o in pipeline_objects])

    # The clear against the decompiled ClearF.
    decomp_flags = ['-std=c++20', '-O2', '-w', '-I' + str(ROOT / 'include'), '-I' + str(ROOT / 'src')]
    clear_objects = [out / 'ours_clear.o']
    obj = out / 'test_clear.o'
    compile_one(cxx, HERE / 'test_clear.cpp', obj, decomp_flags)
    clear_objects.append(obj)
    obj = out / 'decomp_clear.o'
    compile_one(cxx, ROOT / 'src' / 'd3d' / 'c1094' / 'clear.cpp', obj, decomp_flags)
    clear_objects.append(obj)
    clear_exe = out / ('test_clear' + ('.exe' if os.name == 'nt' else ''))
    link([cxx, '-o', str(clear_exe)] + [str(o) for o in clear_objects])

    # The resolve against the decompiled Resolve and texture level code, as a 32 bit program: the decompiled code
    # keeps guest pointers in 32 bit words. The format table comes from the image into a header of the build folder.
    resolve_exe = build_resolve_test(cxx, out)
    calls_exe = build_calls_test(cxx, out, vulkan)
    geometry_exe = targets_exe = pipelines_exe = host_clear_exe = None
    if not args.no_gpu:
        geometry_exe = build_geometry_test(cxx, out, vulkan)
        targets_exe = build_gpu_test(cxx, out, vulkan, 'test_targets', ['targets.cpp', 'blit.cpp'])
        pipelines_exe = build_pipelines_test(cxx, out, vulkan)
        host_clear_exe = build_gpu_test(cxx, out, vulkan, 'test_host_clear',
                                        ['targets.cpp', 'blit.cpp', 'host_clear.cpp'])
    shader_info_exe = build_shader_info_test(cxx, out)

    failed = quiet.run([str(split_exe)]).returncode != 0
    failed += check_blit_spirv(validator, out, False)
    for seed in args.seed or [1, 2, 3]:
        result = quiet.run([str(clear_exe), '--seed', str(seed), '--rounds', str(args.rounds * 2)])
        failed += result.returncode != 0
    for seed in args.seed or [1, 2, 3]:
        result = quiet.run([str(resolve_exe), '--seed', str(seed), '--rounds', str(args.rounds * 2)])
        failed += result.returncode != 0
    failed += run_calls_test(calls_exe, args.seed or [1, 2, 3], args.rounds)
    failed += run_programs_test(build_programs_test(cxx, out), args.seed or [1, 2, 3], args.rounds)
    for seed in args.seed or [1, 2, 3]:
        result = quiet.run([str(pipeline_exe), '--seed', str(seed), '--rounds', str(args.rounds * 10)])
        failed += result.returncode != 0
    if geometry_exe:
        failed += run_geometry_test(geometry_exe, args.seed or [1, 2, 3], args.rounds)
    if targets_exe:
        failed += quiet.run([str(targets_exe)]).returncode != 0
    if host_clear_exe:
        for seed in args.seed or [1, 2, 3]:
            command = [str(host_clear_exe), '--seed', str(seed), '--rounds', str(max(args.rounds // 50, 100))]
            failed += quiet.run(command).returncode != 0
    failed += quiet.run([str(shader_info_exe), '--set', str(shader_set)]).returncode != 0
    failed += quiet.run([str(build_rules_test(cxx, out, vulkan))]).returncode != 0
    failed += run_shadows_test(build_shadows_test(cxx, out, vulkan), args.seed or [1, 2, 3], args.rounds)
    if pipelines_exe:
        failed += run_pipelines_test(pipelines_exe, seeds, args.rounds, shader_set)
    failed += run_constants_test(constants_exe, args.seed or [1, 2, 3], args.rounds, shader_set)
    if not args.no_gpu:
        failed += run_constant_buffers_test(build_constant_buffers_test(cxx, out, vulkan), seeds, args.rounds)
    failed += run_samplers_test(build_samplers_test(cxx, out, sdk_flags, sdk, vulkan), seeds, args.rounds,
                                not args.no_gpu)
    failed += run_texture_formats_test(build_texture_formats_test(cxx, out, sdk_flags, sdk, vulkan), seeds,
                                       args.rounds)
    failed += run_texture_formats_test(build_vertex_ranges_test(cxx, out, sdk_flags, sdk), seeds, args.rounds)
    failed += run_vertex_resolves_test(build_vertex_resolves_test(cxx, out, vulkan, sdk), seeds, args.rounds,
                                       not args.no_gpu)
    failed += run_resolved_textures_test(build_resolved_textures_test(cxx, out, sdk_flags, sdk, vulkan), seeds,
                                         args.rounds, not args.no_gpu)
    failed += run_host_resolve_test(build_host_resolve_test(cxx, out, sdk_flags, sdk), seeds, args.rounds,
                                       not args.no_gpu)
    if not args.no_gpu:
        failed += run_given_test(build_given_test(cxx, out, vulkan), seeds, args.rounds)
        failed += run_textures_test(build_textures_test(cxx, out, vulkan), seeds, args.rounds)
        failed += run_texture_sets_test(build_texture_sets_test(cxx, out, vulkan), seeds, args.rounds)
        failed += run_draw_textures_test(build_draw_textures_test(cxx, out, vulkan), seeds, args.rounds)
        failed += run_texture_views_test(build_texture_views_test(cxx, out, sdk_flags, sdk, vulkan), seeds,
                                         args.rounds)
        failed += run_blit_test(build_blit_test(cxx, out, vulkan, validator), seeds, args.rounds)
        failed += run_host_draw_test(build_host_draw_test(cxx, out, vulkan, validator), seeds, args.rounds)
        failed += run_draw_over_test(build_draw_over_test(cxx, out, vulkan, validator), seeds, args.rounds)
        failed += run_session_test(build_session_test(cxx, out, vulkan), out, seeds, args.rounds)
        failed += run_matched_pipelines_test(build_matched_pipelines_test(cxx, out, vulkan), out)
    for caps in args.caps or ['nxr', 'none', 'all']:
        for seed in args.seed or [1, 2, 3]:
            result = quiet.run([str(exe), '--seed', str(seed), '--rounds', str(args.rounds), '--caps', caps])
            failed += result.returncode != 0
    print('run.py: %s' % ('all passed' if not failed else '%d runs failed' % failed))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
