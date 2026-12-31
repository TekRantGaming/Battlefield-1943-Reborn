"""Builds and runs the test of the post antialiasing on our backend (task T-0211, test/test_aa.cpp).

It configures test/CMakeLists.txt (the backend core, aa.cpp and the test) with the compiler of Reborn's private
build, as the backend's own test does (port/renderer/backend/test/run.py): on Windows the clang of Visual Studio after
vcvars64, with Ninja. The Vulkan headers are ours (port/third_party).
Everything goes to build/T-0211/aa_test/. It first checks that aa_spirv.inc and smaa_lookup.inc are what
shaders.py makes from NativeXRenderer's text (needs local/reborn-0814).

--reference: every method of the menu against NativeXRenderer's own passes (reference/reference.cpp on DiligentCore, out of
the finished build of Reborn 0.4.8.14) on the same picture of 3200 x 1800: how many texels differ, and the card's time of
three of them, by turns: ours as in the game, where the scene's resolve writes the picture that the passes read, ours with
a copy of the picture as NativeXRenderer makes one, and NativeXRenderer's. Each time is the lower tenth of 200 frames, the
smallest of the turns. --picture FILE: a picture of the game instead (as large, or it is repeated).

Usage: python -I port/renderer/features/aa/test/run.py [--no-validation] [--device N] [--no-shader-check] [--reference]
       [--picture FILE]
Exit code 0 when the build and every check passed.
"""
import argparse
import importlib.util
import os
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[4]
sys.path.insert(0, str(HERE.parents[1] / 'api' / 'test'))
import full_power  # noqa: E402


def headers():
    path = ROOT / 'port' / 'third_party' / 'Vulkan-Headers' / 'include'
    if not (path / 'vulkan' / 'vulkan_core.h').exists():
        sys.exit('run.py: no Vulkan headers at %s' % path)
    return path


def run_logged(command, log):
    with open(log, 'w', encoding='utf-8', errors='replace') as f:
        p = full_power.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace')
        f.write(p.stdout)
    sys.stdout.write(p.stdout)
    return p.returncode


def reference(program, picture):
    """Ours and NativeXRenderer's by turns, so that whatever else runs on the PC meets both."""
    import numpy as np
    spec = importlib.util.spec_from_file_location('hud_gpu_run', HERE.parents[1] / 'hud' / 'test' / 'gpu' / 'run.py')
    hud = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(hud)
    hud.HERE, hud.OUT = HERE / 'reference', ROOT / 'build' / 'T-0211' / 'aa_reference'
    folder = hud.OUT / 'pictures'
    folder.mkdir(parents=True, exist_ok=True)
    for old in folder.glob('*.bin'):
        old.unlink()
    if picture:
        from PIL import Image
        rgb = np.asarray(Image.open(picture).convert('RGB'), np.float16) / np.float16(255)
        rgb = np.concatenate([rgb, np.ones(rgb.shape[:2] + (1,), np.float16)], axis=2)
        np.tile(rgb, (1800 // rgb.shape[0] + 1, 3200 // rgb.shape[1] + 1, 1))[:1800, :3200].tofile(folder / 'picture.bin')
    theirs, made, _ = hud.reference_program()
    env = dict(os.environ, PATH='%s;%s' % (made, os.environ['PATH']))
    best = {}
    for turn in range(3):
        ours = [program, '--no-validation', '--reference', folder]
        # The way of the game last of ours: its pictures are the ones that are compared.
        for column, command in ((1, ours + ['--copy']), (0, ours), (2, [theirs, folder])):
            p = full_power.run([str(x) for x in command], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                               errors='replace', env=env)
            if p.returncode:
                sys.exit('run.py: %s ended with %d\n%s' % (command[0], p.returncode, p.stdout[-3000:]))
            for name, shown, ms in re.findall(r'^time (\S+) (\S+) (\S+)$', p.stdout, re.M):
                both = best.setdefault((name, shown), [float('inf')] * 3)
                both[column] = min(both[column], float(ms))
    failed = 0
    print('texels that differ, and the most in levels of 255')
    for path in sorted(folder.glob('ours_*.bin')):
        name = path.stem[5:]
        a, b = (np.fromfile(folder / ('%s_%s.bin' % (who, name)), np.float16).reshape(-1, 4) for who in ('ours', 'theirs'))
        wrong = (a.view(np.uint16) != b.view(np.uint16)).any(axis=1).sum()
        most = 255 * np.abs(a.astype(np.float32) - b.astype(np.float32)).max()
        print('%-20s %8d of %d %8.3f' % (name, wrong, len(a), most))
        # CMAA 2 itself is not the same twice: its last step writes a texel in the order that the card comes to it.
        failed += wrong > (len(a) // 10000 if name.startswith('cmaa') else 0)
    print('ms of the card at 3200 x 1800:  method, picture (edges over 10% or 50% of it), ours, ours with a copy, '
          'NativeXRenderer')
    for (name, shown), both in best.items():
        print('%-10s %-5s  %7.3f %7.3f %7.3f' % (name, shown, *both))
    return 1 if failed else 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--reference', action='store_true')
    ap.add_argument('--picture', type=Path)
    ap.add_argument('--no-validation', action='store_true')
    ap.add_argument('--device', type=int)
    ap.add_argument('--no-shader-check', action='store_true')
    opts = ap.parse_args()
    if not opts.no_shader_check:
        if subprocess.run([sys.executable, '-I', str(HERE.parent / 'shaders.py')]).returncode:
            print('run.py: the committed shaders are not what shaders.py makes')
            return 1
    out = ROOT / 'build' / 'T-0211' / 'aa_test'
    out.mkdir(parents=True, exist_ok=True)
    script = out / 'build.cmd'
    script.write_text('\r\n'.join([
        '@echo off', 'setlocal',
        'for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\\Microsoft Visual Studio\\Installer\\vswhere.exe" '
        '-latest -products * -property installationPath`) do set VSPATH=%%i',
        'call "%VSPATH%\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul || exit /b 1',
        'set PATH=%VSPATH%\\VC\\Tools\\Llvm\\x64\\bin;%PATH%',
        'cmake -G Ninja -S "%s" -B "%s" -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_COMPILER=clang++ '
        '-DBF_VULKAN_HEADERS="%s" || exit /b 1' % (HERE, out / 'cmake', headers().as_posix()),
        'cmake --build "%s" -j 2 || exit /b 1' % (out / 'cmake'), '']), encoding='utf-8')
    print('== build')
    if run_logged(['cmd.exe', '/c', str(script)], out / 'build.log'):
        print('run.py: the build failed (log: %s)' % (out / 'build.log'))
        return 2
    if opts.reference:
        return reference(out / 'cmake' / 'bf_render_aa_test.exe', opts.picture)
    args = []
    if opts.no_validation:
        args.append('--no-validation')
    if opts.device is not None:
        args += ['--device', str(opts.device)]
    print('== run')
    return run_logged([str(out / 'cmake' / 'bf_render_aa_test.exe')] + args, out / 'test.log')


if __name__ == '__main__':
    sys.exit(main())
