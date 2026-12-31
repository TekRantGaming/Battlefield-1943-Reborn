"""The thread that makes the driver's calls (../calls.h).

First ../calls.cpp is held against Vulkan's own header: every vkCmd* of ../functions.inc must be there, and each argument
that points to a list must have the length that the header's names give it. Then calls_test.cpp: the same calls with and
without the thread give the driver the same. It needs no graphics card.

Usage: python -I port/renderer/backend/test/calls_test.py [--rounds N] [--linux]
       --linux: in WSL (Ubuntu-24.04, clang++-20), with the checks for races between threads (-fsanitize=thread)
Exit code 0 when everything passed.
"""
import argparse
import os
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
sys.path.insert(0, str(ROOT / 'port' / 'renderer' / 'draw' / 'test'))
import run as tests  # noqa: E402  the draw tests' compile with dependency files; it knows where quiet.py lies
import quiet  # noqa: E402

VULKAN = ROOT / 'port' / 'third_party' / 'Vulkan-Headers' / 'include'
# Structures with lists of their own: calls.cpp names each of those lists.
WHOLE = {'vkCmdBeginRenderPass', 'vkCmdBeginRendering', 'vkCmdPipelineBarrier2', 'vkCmdBeginDebugUtilsLabelEXT'}


def of_header():
    """{function: [(place of a list, its length)]}, the places counted behind the command buffer. The length is a place too,
    or ('fixed', count)."""
    text = (VULKAN / 'vulkan' / 'vulkan_core.h').read_text(encoding='utf-8')
    out = {}
    for name, arguments in re.findall(r'typedef void \(VKAPI_PTR \*PFN_(vkCmd\w+)\)\(([^;]*)\);', text):
        parts = [' '.join(a.split()) for a in arguments.split(',')][1:]
        lists = []
        for place, part in enumerate(parts):
            fixed = re.search(r'\[(\d+)\]$', part)
            if fixed:
                lists.append((place, ('fixed', int(fixed.group(1)))))
            elif '*' in part:
                word = part.split()[-1]
                counts = [i for i in range(place) if re.search(r'(Count|dataSize|\bsize)$', parts[i]) and '*' not in parts[i]]
                single = word in ('pColor', 'pDepthStencil') or not counts
                lists.append((place, ('fixed', 1) if single else counts[-1]))
        out[name] = lists
    return out


def of_calls():
    text = (HERE.parent / 'calls.cpp').read_text(encoding='utf-8')
    out = {}
    for name, rest in re.findall(r'BF_CALL\((vkCmd\w+)((?:, (?:List|Fixed)<\d+, \d+>)*)\)', text):
        out[name] = [(int(p), int(n) if kind == 'List' else ('fixed', int(n)))
                     for kind, p, n in re.findall(r'(List|Fixed)<(\d+), (\d+)>', rest)]
    return out, set(re.findall(r'Whole<&Functions::(vkCmd\w+),', text))


def check_lists():
    asked = set(re.findall(r'BF_VK_\w+\((vkCmd\w+)', (HERE.parent / 'functions.inc').read_text(encoding='utf-8')))
    header = of_header()
    ours, whole = of_calls()
    bad = 0
    for name in sorted(asked - set(ours) - whole):
        bad += 1
        print('calls_test.py: %s is not in calls.cpp: it would come before the calls that wait' % name)
    for name in sorted((set(ours) | whole) - asked):
        bad += 1
        print('calls_test.py: calls.cpp has %s, functions.inc has not' % name)
    if whole != WHOLE:
        bad += 1
        print('calls_test.py: structures with lists of their own: %s' % sorted(whole ^ WHOLE))
    for name, lists in sorted(ours.items()):
        if lists != header.get(name):
            bad += 1
            print('calls_test.py: %s: calls.cpp has %s, Vulkan %s' % (name, lists, header.get(name)))
    print('calls_test.py: %d functions, %d of them with lists, %d wrong' %
          (len(asked), sum(1 for v in ours.values() if v) + len(whole), bad))
    return bad


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rounds', type=int, default=200000)
    ap.add_argument('--linux', action='store_true')
    opts = ap.parse_args()
    bad = check_lists()
    backend = re.findall(r'_bf_backend_dir\}/(\w+\.cpp)"', (HERE.parent / 'backend.cmake').read_text(encoding='utf-8'))
    sources = [HERE.parent / n for n in backend if n != 'calls.cpp'] + [HERE / 'calls_test.cpp']
    out = ROOT / 'build' / 'backend' / ('calls-linux' if opts.linux else 'calls')
    out.mkdir(parents=True, exist_ok=True)
    flags = ['-std=c++20', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers']
    if opts.linux:
        def there(path):
            text = str(Path(path).resolve()).replace('\\', '/')
            return '/mnt/%s%s' % (text[0].lower(), text[2:]) if text[1:2] == ':' else text
        program = there(out / 'calls_test')
        # The checker's library is there with the compiler, or with the system folder that the port is built for.
        own = '/usr/lib/llvm-20/lib/clang/20'
        find = ('for d in %s /srv/*%s; do if [ -e "$d/lib/linux/libclang_rt.tsan-x86_64.a" ]; then R="-resource-dir=$d"; fi; '
                'done; ' % (own, own))
        command = find + ' '.join(['clang++-20 $R', '-O1', '-g', '-fsanitize=thread', '-pthread'] + flags + ['-I"%s"' % there(VULKAN)] +
                           ['"%s"' % there(s) for s in sources] + ['-ldl', '-o', '"%s"' % program])
        command += ' && "%s" %d' % (program, opts.rounds)
        code = quiet.run(['wsl', '-d', 'Ubuntu-24.04', '--exec', 'bash', '-c', command]).returncode
    else:
        objects = []
        for source in sources:
            obj = out / (source.stem + '.o')
            tests.compile_one(tests.clang(), source, obj, flags + ['-O2', '-I' + str(VULKAN)])
            objects.append(str(obj))
        program = out / ('calls_test.exe' if os.name == 'nt' else 'calls_test')
        tests.link([tests.clang(), '-o', str(program)] + objects + ([] if os.name == 'nt' else ['-ldl']))
        code = quiet.run([str(program), str(opts.rounds)]).returncode
    print('calls_test.py: %s' % ('all passed' if not (bad or code) else 'FAILED'))
    return 1 if bad or code else 0


if __name__ == '__main__':
    sys.exit(main())
