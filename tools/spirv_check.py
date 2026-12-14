"""Rendering plan stage 2 (5 Dec 2026): the Khronos SPIR-V validator over every translated shader of a run.

  1. A run with NXR_DUMP_SPIRV=<folder> (the renderer writes each translated shader as it goes to the driver).
  2. python -I tools/spirv_check.py <spirv-val.exe> <folder> [--env vulkan1.2] [--show 5] [--scalar]

Prints how many shaders pass, and the failures grouped by the validator's first message line (with the files of the
first few). Exit status 1 when any shader fails. spirv-val is built from the copy of SPIRV-Tools inside DiligentCore
(ThirdParty/SPIRV-Tools; runs/r0410/spirv-tools-build on this PC).
"""
import collections
import os
import re
import subprocess
import sys


def main():
    args = sys.argv[1:]
    env, show = 'vulkan1.2', 5
    # --scalar: as the game runs since D401 (scalar block layout enabled where the device has it).
    extra = []
    if '--scalar' in args:
        args.remove('--scalar')
        extra = ['--scalar-block-layout']
    if '--env' in args:
        i = args.index('--env')
        env = args[i + 1]
        del args[i:i + 2]
    if '--show' in args:
        i = args.index('--show')
        show = int(args[i + 1])
        del args[i:i + 2]
    val, folder = args
    files = sorted(f for f in os.listdir(folder) if f.endswith('.spv'))
    groups = collections.defaultdict(list)
    passed = 0
    for f in files:
        r = subprocess.run([val, '--target-env', env, *extra, os.path.join(folder, f)], capture_output=True, text=True)
        if r.returncode == 0:
            passed += 1
            continue
        text = (r.stderr or r.stdout).strip().splitlines()
        first = text[0] if text else 'no message'
        # The same fault in many shaders: ids and numbers out of the key.
        key = re.sub(r'\d+', 'N', re.sub(r"'[^']*'", "'...'", first))[:200]
        groups[key].append((f, text[:4]))
    print(f'{passed} of {len(files)} shaders pass spirv-val --target-env {env}')
    for key, items in sorted(groups.items(), key=lambda kv: -len(kv[1])):
        vs = sum(1 for f, _ in items if f.startswith('vs_'))
        print(f'\n{len(items)} shaders ({vs} vertex, {len(items) - vs} pixel): {key}')
        for f, text in items[:show]:
            print('  ' + f)
            for line in text[:3]:
                print('    ' + line[:200])
    sys.exit(1 if groups else 0)


if __name__ == '__main__':
    main()
