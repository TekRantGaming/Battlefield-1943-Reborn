"""Builds and runs the tests of task T-0214: the picture in picture scope on our backend (test/test_scope.cpp), the
texture patcher's load hook (test/test_patcher.cpp, no GPU), the HD pack (test/test_hdpack.cpp, no GPU), the weapon
skins (test/test_skin.cpp), their overlay (test/test_overlay.cpp) and their mesh pass (test/test_mesh.cpp).

It configures test/CMakeLists.txt (the backend core, scope.cpp and the test) with the compiler of Reborn's private
build, as the backend's own test does (port/renderer/backend/test/run.py): on Windows the clang of Visual Studio after
vcvars64, with Ninja. The Vulkan headers and xxHash are ours (port/third_party).
Everything goes to build/T-0214/scope_test/. It first checks that the committed shaders are what shaders.py makes from
NativeXRenderer's text (needs local/reborn-0814).

Nothing starts while somebody plays on this PC or a test measures one program by itself (backend/test/quiet.py).

Usage: python -I port/renderer/features/extras/test/run.py [--no-validation] [--device N] [--no-shader-check]
                                                           [--only NAME ...] [--time N] [--out FOLDER]
  --only: scope, skin, overlay, mesh, hdpack, patcher
  --time: what a copy of the skin takes on the card, by one program and by the table, and nothing else;
          with --only overlay: what each pass of its bloom and its smoke takes
  --out: the skin's test writes its pictures there
Exit code 0 when the build and every check passed.
"""
import argparse
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[4]
THIRDPARTY = ROOT / 'port' / 'third_party'
sys.path.insert(0, str(ROOT / 'port' / 'renderer' / 'backend' / 'test'))
import quiet  # noqa: E402


def needed(path, file):
    if not (path / file).exists():
        sys.exit('run.py: no %s at %s' % (file, path))
    return path


def headers():
    return needed(THIRDPARTY / 'Vulkan-Headers' / 'include', 'vulkan/vulkan_core.h')


def xxhash():
    return needed(THIRDPARTY / 'xxHash', 'xxhash.h')


def run_logged(command, log):
    with open(log, 'w', encoding='utf-8', errors='replace') as f:
        p = quiet.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace')
        f.write(p.stdout)
    sys.stdout.write(p.stdout)
    return p.returncode


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--no-validation', action='store_true')
    ap.add_argument('--device', type=int)
    ap.add_argument('--no-shader-check', action='store_true')
    ap.add_argument('--only', nargs='+', choices=('scope', 'skin', 'overlay', 'mesh', 'hdpack', 'patcher'))
    ap.add_argument('--time', type=int)
    ap.add_argument('--out', type=Path)
    opts = ap.parse_args()
    if opts.time:
        opts.only = [x for x in opts.only or ['skin'] if x in ('skin', 'overlay')]

    def wanted(name):
        if opts.only and name not in opts.only:
            return False
        print('== ' + name)
        return True
    if not opts.no_shader_check:
        if subprocess.run([sys.executable, '-I', str(HERE.parent / 'shaders.py')]).returncode:
            print('run.py: the committed shaders are not what shaders.py makes')
            return 1
    out = ROOT / 'build' / 'T-0214' / 'scope_test'
    out.mkdir(parents=True, exist_ok=True)
    sys.path.insert(0, str(HERE.parent))
    import shaders  # noqa: E402
    draw = shaders.draw_run()
    script = out / 'build.cmd'
    script.write_text('\r\n'.join([
        '@echo off', 'setlocal',
        'for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\\Microsoft Visual Studio\\Installer\\vswhere.exe" '
        '-latest -products * -property installationPath`) do set VSPATH=%%i',
        'call "%VSPATH%\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul || exit /b 1',
        'set PATH=%VSPATH%\\VC\\Tools\\Llvm\\x64\\bin;%PATH%',
        'cmake -G Ninja -S "%s" -B "%s" -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_COMPILER=clang++ '
        '-DBF_VULKAN_HEADERS="%s" -DBF_XXHASH="%s" "-DBF_HOST_DRAW_SOURCES=%s" "-DBF_HOST_DRAW_SHADERS=%s" || exit /b 1'
        % (HERE, out / 'cmake', headers().as_posix(), xxhash().as_posix(), ';'.join(draw.HOST_DRAW_SOURCES),
           ';'.join(draw.HOST_DRAW_SHADERS)),
        'cmake --build "%s" --parallel 2 || exit /b 1' % (out / 'cmake'), '']), encoding='utf-8')
    print('== build')
    if run_logged(['cmd.exe', '/c', str(script)], out / 'build.log'):
        print('run.py: the build failed (log: %s)' % (out / 'build.log'))
        return 2
    args = []
    if opts.no_validation:
        args.append('--no-validation')
    if opts.device is not None:
        args += ['--device', str(opts.device)]
    if wanted('scope') and run_logged([str(out / 'cmake' / 'bf_render_scope_test.exe')] + args, out / 'test.log'):
        return 1
    if wanted('skin'):
        more = ['--time', str(opts.time)] if opts.time else []
        if opts.out:
            opts.out.mkdir(parents=True, exist_ok=True)
            more += ['--out', str(opts.out)]
        if run_logged([str(out / 'cmake' / 'bf_render_skin_test.exe')] + args + more, out / 'skin.log'):
            return 1
    if wanted('overlay'):
        more = ['--time', str(opts.time)] if opts.time else []
        if run_logged([str(out / 'cmake' / 'bf_render_overlay_test.exe')] + args + more, out / 'overlay.log'):
            return 1
    # The mesh pass of the skin (mesh.cpp): the test's shaders compiled with our glslang (as shaders.py
    # does), then three seeds at render scales 1 and 2.
    if wanted('mesh'):
        validator = draw.glslang_validator()
        spirv = {}
        for name, folder in (('mesh_test.vert', HERE / 'shaders'), ('mesh_ref.vert', HERE / 'shaders'),
                             ('draw_test.frag', ROOT / 'port' / 'renderer' / 'draw' / 'test' / 'shaders')):
            spirv[name] = out / (name + '.spv')
            draw.compile_glsl(validator, folder / name, spirv[name])
        for seed in (1, 2, 3):
            for scale in ('1', '2'):
                command = [str(out / 'cmake' / 'bf_render_mesh_test.exe'), '--seed', str(seed), '--scale', scale,
                           '--rounds', '40', '--vs', str(spirv['mesh_test.vert']), '--ps', str(spirv['draw_test.frag']),
                           '--ref', str(spirv['mesh_ref.vert'])] + args
                if run_logged(command, out / ('mesh_%d_%s.log' % (seed, scale))):
                    return 1
    # The HD pack (hd_pack.cpp and the hook's pack steps, D149): its packs written into the build folder.
    if wanted('hdpack'):
        packs = out / 'packs'
        packs.mkdir(exist_ok=True)
        if run_logged([str(out / 'cmake' / 'bf_render_hdpack_test.exe'), str(packs)], out / 'hdpack.log'):
            return 1
    # The texture patcher's load hook (patcher.cpp, D142): three seeds, no GPU; then three more with
    # native_x_renderer_upscale_when_shown on (each run checks the worker of upscale_async case by case too).
    if wanted('patcher'):
        for seed in (1, 2, 3):
            if run_logged([str(out / 'cmake' / 'bf_render_patcher_test.exe'), str(seed), '20000'],
                          out / ('patcher_%d.log' % seed)):
                return 1
        for seed in (4, 5, 6):
            if run_logged([str(out / 'cmake' / 'bf_render_patcher_test.exe'), str(seed), '20000', 'shown'],
                          out / ('patcher_shown_%d.log' % seed)):
                return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
