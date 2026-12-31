"""The test of our present (task T-0210): the rules, the passes, the chain and the overlay against NativeXRenderer.

It takes from local/reborn of the main checkout (never committed) NativeXRenderer's code of the present: the render scale
block of renderer.cpp, ComposePicture, Scaling's Steps, Intermediate, DrawPass, DispatchNis, Apply and its sharpness
switch (scaling.cpp), DisplayGamma's Update and Apply (gamma.cpp), PresentModesFor and WantedPresentMode (device.cpp),
Overlay's Present, RenderOverlays and its texture requests (overlay.cpp), the pre game presenter's frame and stop
(pregame.cpp), and the GLSL of its passes (blit.cpp, scaling.cpp, overlay.cpp). Its C++
is built with stand ins of DiligentCore (nxr_present.cc), which record what it draws; the test runs that record on our
GPU with NativeXRenderer's own shaders, compiled with our glslang as its CompileGlsl does, its constant blocks read
as push constants. Our chain, passes and overlay run on the same GPU; every byte of the pictures must be equal.

It also checks that src/present_spirv.inc is what ../shaders compile to (AMD's and NVIDIA's headers from
NativeXRenderer's thirdparty folder in local/reborn), that src/nis_coef_*.inc are NVIDIA's tables, and that the
licences in ../third_party are the vendors'. --write writes those files.

Usage: python -I port/renderer/features/present/test/run.py [--rounds N] [--seed N ...] [--no-gpu] [--write]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
PRESENT = HERE.parent
ROOT = HERE.parents[4]
sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.append(str(HERE.parents[2] / 'backend' / 'test'))
import bflib  # noqa: E402
import quiet  # noqa: E402

NXR = 'bf/third_party/native-x-renderer'
BACKEND = re.findall(r'_bf_backend_dir\}/(\w+\.cpp)"',  # as its own build lists them
                     (ROOT / 'port' / 'renderer' / 'backend' / 'backend.cmake').read_text(encoding='utf-8'))
OURS = ['rules.cpp', 'passes.cpp', 'chain.cpp', 'overlay.cpp', 'presenter.cpp', 'pregame.cpp', 'frame_times.cpp']
GLSLANG_FLAGS = ['-V', '--target-env', 'vulkan1.1']  # as NativeXRenderer's CompileGlsl: Vulkan 1.1, SPIR-V 1.3
# Our shaders, in the order of src/present_spirv.inc: (file, array, extra glslang flags).
NIS_DEFINES = {
    'kNisScaler128': ['-DNIS_SCALER=1', '-DNIS_BLOCK_WIDTH=32', '-DNIS_BLOCK_HEIGHT=24', '-DNIS_THREAD_GROUP_SIZE=128'],
    'kNisScaler256': ['-DNIS_SCALER=1', '-DNIS_BLOCK_WIDTH=32', '-DNIS_BLOCK_HEIGHT=24', '-DNIS_THREAD_GROUP_SIZE=256'],
    'kNisSharpen128': ['-DNIS_SCALER=0', '-DNIS_BLOCK_WIDTH=32', '-DNIS_BLOCK_HEIGHT=32', '-DNIS_THREAD_GROUP_SIZE=128'],
    'kNisSharpen256': ['-DNIS_SCALER=0', '-DNIS_BLOCK_WIDTH=32', '-DNIS_BLOCK_HEIGHT=32', '-DNIS_THREAD_GROUP_SIZE=256'],
}
SHADERS = [('present.vert', 'kPresentVertex', []), ('gamma.frag', 'kGammaPixel', []),
           ('easu.frag', 'kEasuPixel', []), ('rcas.frag', 'kRcasPixel', []), ('cas.frag', 'kCasPixel', []),
           ('overlay.vert', 'kOverlayVertex', []), ('overlay.frag', 'kOverlayPixel', []),
           ('layer.frag', 'kLayerPixel', [])] + \
          [('nis.comp', name, flags) for name, flags in NIS_DEFINES.items()]
LICENCES = [('fsr1/LICENSE.txt', 'LICENSE-fsr1.txt'), ('cas/LICENSE.txt', 'LICENSE-cas.txt'),
            ('nis/LICENSE.txt', 'LICENSE-nis.txt')]


def clang():
    for name in ('clang++', 'clang++.exe'):
        found = shutil.which(name)
        if found:
            return found
    sys.exit('run.py: clang++ not found')


def compile_one(cxx, source, obj, args):
    quiet.wait()
    result = subprocess.run([cxx, '-c', str(source), '-o', str(obj)] + args, capture_output=True, text=True)
    if result.returncode:
        sys.stderr.write(result.stdout + result.stderr)
        sys.exit('run.py: compile failed: %s' % source.name)


def glslang_validator():
    """The compiler of our shaders, our own build of glslang."""
    sys.path.insert(0, str(ROOT / 'port' / 'renderer' / 'shaders'))
    import glslang_build
    return Path(glslang_build.validator())


def compile_glsl(validator, source, spv, flags=()):
    result = subprocess.run([str(validator)] + GLSLANG_FLAGS + list(flags) + ['-o', str(spv), str(source)],
                            capture_output=True, text=True)
    if result.returncode:
        sys.stderr.write(result.stdout + result.stderr)
        sys.exit('run.py: GLSL did not compile: %s' % source.name)
    data = spv.read_bytes()
    return [int.from_bytes(data[i:i + 4], 'little') for i in range(0, len(data), 4)]


def words_lines(array, words):
    lines = ['const uint32_t %s[] = {' % array]
    for i in range(0, len(words), 8):
        lines.append('    ' + ', '.join('0x%08X' % w for w in words[i:i + 8]) + ',')
    lines.append('};')
    return lines


def spirv_text(validator, thirdparty, out):
    sout = out / 'ours'
    sout.mkdir(parents=True, exist_ok=True)
    includes = ['-I' + str(PRESENT / 'shaders'), '-I' + str(thirdparty / 'fsr1'), '-I' + str(thirdparty / 'cas'),
                '-I' + str(thirdparty / 'nis')]
    lines = ['// The SPIR-V of our present\'s shaders (../shaders, with AMD\'s and NVIDIA\'s headers of ../third_party), for',
             '// passes.cpp. Written by test/run.py --write with our glslang (glslangValidator %s). Not edited'
             % ' '.join(GLSLANG_FLAGS),
             '// by hand: run.py fails when it differs from what the shaders compile to.']
    for name, array, flags in SHADERS:
        words = compile_glsl(validator, PRESENT / 'shaders' / name, sout / (array + '.spv'), includes + flags)
        lines.append('')
        lines.append('// %s %s' % (name, ' '.join(flags)) if flags else '// %s' % name)
        lines += words_lines(array, words)
    return '\n'.join(lines) + '\n'


def coefficient_text(config_h, name):
    """One of NVIDIA's coefficient tables of NIS_Config.h, as rows of the C initializer."""
    found = re.search(r'constexpr float %s\[kPhaseCount\]\[kFilterSize\] = \{(.*?)\};' % name, config_h, re.S)
    if not found:
        sys.exit('run.py: %s not found in NIS_Config.h' % name)
    rows = re.findall(r'\{([^{}]*)\}', found.group(1))
    if len(rows) != 64:
        sys.exit('run.py: %s has %d rows, not 64' % (name, len(rows)))
    lines = ['// NVIDIA Image Scaling\'s %s of NIS_Config.h (MIT, ../third_party/LICENSE-nis.txt), copied by' % name,
             '// test/run.py --write. Not edited by hand: run.py fails when it differs.']
    for row in rows:
        values = [v.strip() for v in row.split(',') if v.strip()]
        if len(values) != 8:
            sys.exit('run.py: a row of %s has %d values' % (name, len(values)))
        lines.append('    {%s},' % ', '.join(values))
    return '\n'.join(lines) + '\n'


def check_files(validator, thirdparty, out, write):
    """The generated files and the licences: written with `write`, else compared."""
    config_h = (thirdparty / 'nis' / 'NIS_Config.h').read_text(encoding='utf-8')
    wanted = {PRESENT / 'src' / 'present_spirv.inc': spirv_text(validator, thirdparty, out),
              PRESENT / 'src' / 'nis_coef_scale.inc': coefficient_text(config_h, 'coef_scale'),
              PRESENT / 'src' / 'nis_coef_usm.inc': coefficient_text(config_h, 'coef_usm')}
    for source, name in LICENCES:
        wanted[PRESENT / 'third_party' / name] = (thirdparty / source).read_text(encoding='utf-8')
    failed = 0
    for path, text in wanted.items():
        if write:
            path.write_text(text, encoding='utf-8', newline='\n')
            print('run.py: wrote %s' % path.relative_to(PRESENT))
            continue
        same = path.exists() and path.read_text(encoding='utf-8') == text
        print('%s: %s' % (path.relative_to(PRESENT), 'as generated' if same else 'FAIL differs (run.py --write)'))
        failed += not same
    return failed


# ---- NativeXRenderer's text ----

def raw_string(text, name, where):
    found = re.search(r'constexpr const char\* %s = R"\((.*?)\)";' % name, text, re.S)
    if not found:
        sys.exit('run.py: %s not found in %s' % (name, where))
    return found.group(1)


def function_text(text, head, where, end='\n}\n'):
    start = text.find(head)
    if start < 0:
        sys.exit('run.py: %s has no %s' % (where, head))
    stop = text.find(end, start)
    if stop < 0:
        sys.exit('run.py: %s: the end of %s is not found' % (where, head))
    return text[start:stop + len(end)]


def between(text, start, end, where):
    a = text.find(start)
    b = text.find(end, a + 1) if a >= 0 else -1
    if a < 0 or b < 0:
        sys.exit('run.py: %s: a part is not where it was (%s)' % (where, start.strip()[:50]))
    return text[a:b]


def push(text, block, where):
    """A uniform block of NativeXRenderer's GLSL read as push constants (all its members 16 bytes or scalars: the same
    offsets under both layouts)."""
    found = re.search(r'layout\(set = 0, binding = \d+\) uniform %s' % block, text)
    if not found:
        sys.exit('run.py: %s: the block %s is not where it was' % (where, block))
    return text[:found.start()] + 'layout(push_constant) uniform ' + block + text[found.end():]


def nxr_shaders(validator, nxr, thirdparty, out):
    """NativeXRenderer's shaders of the present, as its Initialize and Shader functions put them together."""
    src = nxr / 'src'
    blit = (src / 'blit.cpp').read_text(encoding='utf-8')
    scaling = (src / 'scaling.cpp').read_text(encoding='utf-8')
    overlay = (src / 'overlay.cpp').read_text(encoding='utf-8')
    sout = out / 'nxr'
    sout.mkdir(parents=True, exist_ok=True)
    constants = push(raw_string(blit, 'kConstants', 'blit.cpp'), 'BlitConstants', 'blit.cpp')
    pixel_common = push(raw_string(scaling, 'kPixelCommon', 'scaling.cpp'), 'ScalingConstants', 'scaling.cpp')
    ffx_a = (thirdparty / 'fsr1' / 'ffx_a.h').read_text(encoding='utf-8')
    fsr1 = (thirdparty / 'fsr1' / 'ffx_fsr1.h').read_text(encoding='utf-8')
    cas = (thirdparty / 'cas' / 'ffx_cas.h').read_text(encoding='utf-8')
    nis = (thirdparty / 'nis' / 'NIS_Scaler.h').read_text(encoding='utf-8')
    nis_decl = push(raw_string(scaling, 'kNisDeclarations', 'scaling.cpp'), 'const_buffer', 'scaling.cpp')

    def ffx(callbacks, header, main):
        return ('#version 450\n#define A_GPU 1\n#define A_GLSL 1\n' + ffx_a + pixel_common +
                raw_string(scaling, callbacks, 'scaling.cpp') + header + raw_string(scaling, main, 'scaling.cpp'))

    def nis_source(scaler, height, threads):
        return ('#version 450\n#define NIS_GLSL 1\n#define NIS_SCALER %d\n#define NIS_USE_HALF_PRECISION 0\n'
                '#define NIS_BLOCK_WIDTH 32\n#define NIS_BLOCK_HEIGHT %d\n#define NIS_THREAD_GROUP_SIZE %d\n'
                % (scaler, height, threads)) + nis_decl + nis + raw_string(scaling, 'kNisMain', 'scaling.cpp')

    sources = {
        'blit.vert': raw_string(blit, 'kVertexShader', 'blit.cpp'),
        'blit_color.frag': '#version 450\n' + constants + raw_string(blit, 'kColorBody', 'blit.cpp'),
        'blit_scaled.frag': '#version 450\n' + constants + raw_string(blit, 'kScaledBody', 'blit.cpp'),
        'blit_gamma.frag': '#version 450\n' + constants + raw_string(blit, 'kGammaBody', 'blit.cpp'),
        'scaling.vert': raw_string(scaling, 'kVertexShader', 'scaling.cpp'),
        'easu.frag': ffx('kEasuCallbacks', fsr1, 'kEasuMain'),
        'rcas.frag': ffx('kRcasCallbacks', fsr1, 'kRcasMain'),
        'cas.frag': ffx('kCasCallbacks', cas, 'kCasMain'),
        'nis_scaler.comp': nis_source(1, 24, 128),
        'nis_sharpen.comp': nis_source(0, 32, 128),
        'overlay.vert': push(raw_string(overlay, 'kVertexShader', 'overlay.cpp'), 'OverlayConstants', 'overlay.cpp'),
        'overlay.frag': raw_string(overlay, 'kPixelShader', 'overlay.cpp'),
    }
    for name, text in sources.items():
        glsl = sout / name
        glsl.write_text('// Taken by run.py from NativeXRenderer in local/reborn. Never committed.\n' + text,
                        encoding='utf-8')
        compile_glsl(validator, glsl, sout / (name + '.spv'))
    return sout


def nxr_code(nxr, out):
    """NativeXRenderer's C++ of the present, into the build folder for nxr_present.cc."""
    src = nxr / 'src'
    renderer = (src / 'renderer.cpp').read_text(encoding='utf-8')
    scaling = (src / 'scaling.cpp').read_text(encoding='utf-8')
    gamma = (src / 'gamma.cpp').read_text(encoding='utf-8')
    device = (src / 'device.cpp').read_text(encoding='utf-8')
    overlay = (src / 'overlay.cpp').read_text(encoding='utf-8')
    pregame = (src / 'pregame.cpp').read_text(encoding='utf-8')
    cout = out / 'nxr_code'
    cout.mkdir(parents=True, exist_ok=True)
    head = '// Taken by run.py from NativeXRenderer in local/reborn. Never committed.\n'
    scale_block = between(renderer, '  {\n    const auto& output = device->swap_chain()->GetDesc();',
                          '  g_targets.Initialize(device->device(), g_scale);', 'renderer.cpp')
    sharpness = between(scaling, '  switch (filter_) {\n    case Filter::kFsr:\n      // AMD',
                        '  if (!active_) {', 'scaling.cpp')
    files = {
        'nxr_scale.h': (src / 'scale.h').read_text(encoding='utf-8'),
        'nxr_scale_block.inc': scale_block,
        'nxr_compose.inc': function_text(renderer, 'void ComposePicture(ITextureView* srv,', 'renderer.cpp'),
        'nxr_scaling.inc': (function_text(scaling, 'std::vector<Scaling::Size> Scaling::Steps(', 'scaling.cpp') +
                            function_text(scaling, 'ITexture* Scaling::Intermediate(', 'scaling.cpp') +
                            function_text(scaling, 'void Scaling::DrawPass(', 'scaling.cpp') +
                            function_text(scaling, 'void Scaling::DispatchNis(', 'scaling.cpp') +
                            function_text(scaling, 'bool Scaling::Apply(', 'scaling.cpp')),
        'nxr_sharpness.inc': sharpness,
        'nxr_gamma.inc': (function_text(gamma, 'void DisplayGamma::Update(', 'gamma.cpp') +
                          function_text(gamma, 'ITextureView* DisplayGamma::Apply(', 'gamma.cpp')),
        'nxr_present_modes.inc': (function_text(device, 'static std::vector<VkPresentModeKHR> PresentModesFor(const '
                                                'std::string& mode, bool vsync_mailbox) {', 'device.cpp') +
                                  function_text(device, 'std::string Device::WantedPresentMode() const {',
                                                'device.cpp')),
        'nxr_overlay_reserve.inc': function_text(overlay, 'bool Reserve(IRenderDevice* device,', 'overlay.cpp'),
        'nxr_overlay.inc': (function_text(overlay, 'bool Overlay::MakeWhite() {', 'overlay.cpp') +
                            function_text(overlay, 'void Overlay::Present(', 'overlay.cpp') +
                            function_text(overlay, 'bool Overlay::Upload(ImTextureData& texture) {', 'overlay.cpp') +
                            function_text(overlay, 'void Overlay::UpdateTextures(ImDrawData& draw_data) {',
                                          'overlay.cpp') +
                            function_text(overlay, 'void Overlay::ReleaseTextures() {', 'overlay.cpp') +
                            function_text(overlay, 'void Overlay::RenderOverlays(ImDrawData& draw_data) {',
                                          'overlay.cpp')),
        'nxr_pregame.inc': (between(pregame, 'struct PreGame {', 'std::unique_ptr<PreGame> g_pre_game;',
                                    'pregame.cpp') +
                            'std::unique_ptr<PreGame> g_pre_game;\n' +
                            function_text(pregame, 'void PresentPreGameFrame() {', 'pregame.cpp') +
                            function_text(pregame, 'void StopPreGamePresenter() {', 'pregame.cpp')),
    }
    for name, text in files.items():
        (cout / name).write_text(head + text, encoding='utf-8')
    return cout


def move_aside(exe):
    """Room for the linker. Windows lets nobody delete or write the file of a process that still runs, and one that the
    graphics driver holds stays until the PC restarts. But its file may get another name. The next build deletes what it can."""
    for old in exe.parent.glob(exe.stem + '-held-*' + exe.suffix):
        try:
            old.unlink()
        except OSError:
            pass  # still held
    try:
        exe.unlink(missing_ok=True)
    except OSError:
        aside = exe.with_name(exe.stem + time.strftime('-held-%m%dT%H%M%S', time.gmtime()) + exe.suffix)
        exe.rename(aside)
        print('run.py: a process still holds the old %s, it is %s now' % (exe.name, aside.name))


def build(cxx, out, vulkan, thirdparty, code_dir, imgui):
    gout = out / 'test_present'
    gout.mkdir(parents=True, exist_ok=True)
    flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers',
             '-I' + str(vulkan), '-isystem', str(imgui)]
    sources = [ROOT / 'port' / 'renderer' / 'backend' / n for n in BACKEND]
    sources += [ROOT / 'port' / 'renderer' / 'draw' / 'src' / 'blit.cpp']
    sources += [PRESENT / 'src' / n for n in OURS] + [HERE / 'test_present.cpp']
    objects = []
    for source in sources:
        obj = gout / (source.parent.parent.name + '_' + source.name.replace('.cpp', '.o'))
        compile_one(cxx, source, obj, flags)
        objects.append(obj)
    # NativeXRenderer's code with its stand ins: its own warnings are not ours to fix.
    nflags = ['-std=c++20', '-O2', '-I' + str(vulkan), '-I' + str(code_dir), '-I' + str(thirdparty / 'nis'),
              '-I' + str(HERE), '-I' + str(imgui), '-Wno-everything']
    obj = gout / 'nxr_present.o'
    compile_one(cxx, HERE / 'nxr_present.cc', obj, nflags)
    objects.append(obj)
    exe = gout / ('test_present' + ('.exe' if os.name == 'nt' else ''))
    libs = [] if os.name == 'nt' else ['-ldl']
    move_aside(exe)
    result = subprocess.run([cxx, '-o', str(exe)] + [str(o) for o in objects] + libs, capture_output=True, text=True)
    if result.returncode:
        sys.stderr.write(result.stdout + result.stderr)
        sys.exit('run.py: link failed')
    return exe


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rounds', type=int, default=2000)
    ap.add_argument('--seed', type=int, action='append')
    ap.add_argument('--no-gpu', action='store_true')
    ap.add_argument('--only', choices=['cas', 'fsr', 'nis'], help='rounds of the chain with this filter, and nothing else')
    ap.add_argument('--lost', action='store_true', help='the images that never come, and nothing else of the card\'s')
    ap.add_argument('--times', action='store_true', help='what must be quick is a check, for a quiet PC, and not only told')
    ap.add_argument('--unseen', action='store_true', help='a window that nobody sees, and nothing else of the card\'s')
    ap.add_argument('--late', action='store_true', help='the images that come late, and nothing else of the card\'s')
    ap.add_argument('--order', action='store_true', help='nothing waits for a word of the program, and nothing else')
    ap.add_argument('--before', action='store_true', help='the way before too (in_order off). Not on Windows with an NVIDIA card: it can lock the driver for good')
    ap.add_argument('--signals', action='store_true', help='the way before (in_order off): the program\'s word to the card is lost. Not on Windows with an NVIDIA card either')
    ap.add_argument('--calls', action='store_true', help='calls into the driver that never come back, two minutes, and nothing else')
    ap.add_argument('--still', type=float, help='windows that nobody sees, for so many seconds each, and nothing else')
    ap.add_argument('--most', type=int, default=900, help='seconds for one seed: one that is not through by then has failed')
    ap.add_argument('--write', action='store_true')
    args = ap.parse_args()
    reborn = Path(bflib.main_root()) / 'local' / 'reborn'
    nxr = reborn / NXR
    thirdparty = nxr / 'thirdparty'
    vulkan = ROOT / 'port' / 'third_party' / 'Vulkan-Headers' / 'include'
    imgui = ROOT / 'port' / 'third_party' / 'imgui'  # the overlay's draw data
    for path in (nxr / 'src' / 'scaling.cpp', thirdparty / 'nis' / 'NIS_Config.h', vulkan, imgui / 'imgui.h'):
        if not path.exists():
            sys.exit('run.py: %s is missing (the main checkout\'s local/reborn)' % path)
    out = ROOT / 'build' / 'T-0210' / 'present'
    out.mkdir(parents=True, exist_ok=True)
    validator = glslang_validator()
    failed = check_files(validator, thirdparty, out, args.write)
    if args.write:
        return 0
    if failed:
        return 1
    nxr_dir = nxr_shaders(validator, nxr, thirdparty, out)
    code_dir = nxr_code(nxr, out)
    exe = build(clang(), out, vulkan, thirdparty, code_dir, imgui)
    for seed in args.seed or ([1] if args.calls else [1, 2, 3]):
        command = [str(exe), '--seed', str(seed), '--rounds', str(args.rounds), '--nxr', str(nxr_dir),
                   '--most', str(args.most)]
        if args.no_gpu:
            command.append('--no-gpu')
        if args.lost:
            command.append('--lost')
        if args.times:
            command.append('--times')
        if args.unseen:
            command.append('--unseen')
        if args.late:
            command.append('--late')
        if args.still:
            command += ['--still', str(args.still)]
        if args.calls:
            command.append('--calls')
        if args.order:
            command.append('--order')
        if args.before:
            command.append('--before')
        if args.signals:
            command.append('--signals')
        if args.only:
            command += ['--only', args.only]
        failed += quiet.run(command, most=args.most + 30).returncode != 0
    print('run.py: %s' % ('every check passed' if not failed else '%d runs failed' % failed))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
