"""The swap harness on our runtime (task T-0098, point 3).

  python -I port/swap/swap.py prepare
  python -I port/runtime/build/runtime_build.py compile
  python -I port/runtime/build/swap_link.py

Compiles the swap glue and the swap runtime against our headers only, links them with the game code on our
runtime, and checks in the map that each swapped function took the place of the generated one and that the
original stayed. Nothing is started.
"""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import runtime_build as build  # noqa: E402


def main():
    if not build.WINDOWS:
        raise SystemExit('swap.py prepare makes the objects of the Windows build here')
    swap = os.path.join(build.ROOT, 'build', 'swap')
    fragment = os.path.join(swap, 'swap.cmake')
    if not os.path.exists(fragment):
        print('run port/swap/swap.py prepare first')
        return 1
    with open(fragment, encoding='utf-8') as inp:
        lowered = re.findall(r'"([^"]+module_\d+\.obj)"', inp.read())
    with open(os.path.join(swap, 'swapped.txt'), encoding='utf-8') as inp:
        wanted = re.findall(r'0x([0-9A-Fa-f]{8})', inp.read())

    out = os.path.join(build.OUT, 'swap')
    os.makedirs(out, exist_ok=True)
    cxx = build.tool('clang++')
    includes = [build.INCLUDE, build.generated_dir(), os.path.join(build.ROOT, 'port', 'swap'),
                os.path.join(build.ROOT, 'scripts', 'verify')]
    parts = []
    for source in (os.path.join(swap, 'bf_swap_glue.cpp'),
                   os.path.join(build.ROOT, 'port', 'swap', 'bf_swap_runtime.cpp')):
        obj = os.path.join(out, os.path.splitext(os.path.basename(source))[0] + '.o')
        command = [cxx] + build.common_flags() + ['-ffp-contract=off', '-Wno-return-type-c-linkage', '-D_CRT_SECURE_NO_WARNINGS']
        command += ['-I' + i for i in includes] + ['-MD', '-MF', obj + '.d', '-c', source, '-o', obj]
        subprocess.run(command, check=True)
        found = build.foreign_files(build.read_dependencies(obj + '.d'))
        if found:
            print('%s reads a file of the SDK: %s' % (os.path.basename(source), ', '.join(sorted(set(found))[:5])))
            return 1
        parts.append(obj)

    game = build.objects('ours')
    imports = os.path.join(out, 'imports.o')
    source = build.write_imports('ours', build.import_names(game))
    subprocess.run([cxx] + build.common_flags() + ['-c', source, '-o', imports], check=True)

    target = os.path.join(out, 'bf1943_code_swap.dll')
    map_file = os.path.join(out, 'bf1943_code_swap.map')
    response = os.path.join(out, 'link.rsp')
    with open(response, 'w', encoding='utf-8') as rsp:
        rsp.write('\n'.join('"%s"' % p.replace('\\', '/') for p in game + [imports] + parts + lowered))
    link = [cxx, '-shared', '-fuse-ld=lld', '-nostdlib', '-nostartfiles', '-o', target, '@' + response, '-lmsvcrt',
            '-lucrt', '-lvcruntime', '-lmsvcprt', '-lkernel32', '-loldnames', '-Xlinker', '/MAP:' + map_file]
    r = subprocess.run(link, capture_output=True, text=True, errors='replace')
    if r.returncode:
        print((r.stderr or r.stdout)[:8000])
        return 1

    swapped_from, original_from = {}, {}
    with open(map_file, encoding='utf-8', errors='replace') as inp:
        for line in inp:
            part = line.split()
            found = re.fullmatch(r'(__imp__)?sub_([0-9A-F]{8})', part[1]) if len(part) >= 4 else None
            if found:
                (original_from if found.group(1) else swapped_from)[found.group(2)] = part[-1]
    wrong = [a for a in wanted
             if 'bf_swap_glue' not in swapped_from.get(a.upper(), '') or
             not build.GAME_OBJECT.search(original_from.get(a.upper(), ''))]
    if wrong or not wanted:
        print('%d of %d swapped functions are not over the generated one: %s'
              % (len(wrong), len(wanted), ' '.join(wrong[:20])))
        return 1
    print('swap on our runtime: %d functions each over the generated one, the original still there, %d lowered '
          'objects, no SDK file read' % (len(wanted), len(lowered)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
