"""Build and run the host tests of the XNet and online messages group (task T-0050), without the game.

  python -I port/platform/net/xnet/tests/run.py [--cxx <compiler>]

Windows: clang++ (the llvm mingw toolchain, as scripts/ci/check_cpp.py finds it). Linux (WSL): g++, or clang++.
The program goes to build/net_xnet_tests/ under the repository (ignored by git). When a private SDK copy is in
local/reborn-0814/sdk/src-bf or local/reborn/sdk/src-bf, every case of ReXGlue's xgi_app.cpp and xlivebase_app.cpp switch is read from it with
the result it returns, written to build/net_xnet_tests/rexglue_apps.inc, and compared with our tables. From
xmp_app.cpp and xam_app.cpp every case of the switch is read, and of XMPGetPlaybackController (0x0007001B) the
two stores of 0, the sleep off the main thread and the result (rexglue_xmp.inc, task T-0174). Nothing of ReXGlue
goes into the repository. Exit code 0 when every check passes.
"""
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
XNET = os.path.dirname(HERE)
COMMON = os.path.join(os.path.dirname(XNET), 'common')
ROOT = os.path.abspath(os.path.join(XNET, '..', '..', '..', '..'))
KNOWN = [os.path.expanduser(r'~\.local\share\retcomm\toolchains\cmake-clang-v1\latest\bin\clang++.exe')]

# The result macros of xtypes.h these two apps use.
RESULTS = {'X_E_SUCCESS': 0, 'X_STATUS_SUCCESS': 0, 'X_E_FAIL': 0x80004005}


def compiler(args):
    if '--cxx' in args:
        return args[args.index('--cxx') + 1]
    names = ['clang++'] if os.name == 'nt' else ['g++', 'clang++']
    for cand in [os.environ.get('CXX')] + [shutil.which(n) for n in names] + KNOWN:
        if cand and (os.path.exists(cand) or shutil.which(cand)):
            return cand
    raise SystemExit('no C++ compiler found: pass --cxx')


def sdk_apps():
    # The main checkout's local/ when run from a worktree (wt/<unit>), else this tree's.
    for root in (ROOT, os.path.dirname(os.path.dirname(ROOT))):
        for copy in ('reborn-0814', 'reborn'):
            apps = os.path.join(root, 'local', copy, 'sdk', 'src-bf', 'src', 'kernel', 'xam', 'apps')
            if os.path.exists(os.path.join(apps, 'xgi_app.cpp')):
                return apps
    return None


def read_cases(path, app):
    """Each `case 0x...:` of the file's switch and the value of the first return after it."""
    text = open(path, encoding='utf-8').read()
    body = text[text.index('DispatchMessageSync'):]
    cases = []
    parts = re.split(r'\bcase (0x[0-9A-Fa-f]+):', body)
    # parts: [before, value1, block1, value2, block2, ...]; a block with no return shares the next one's.
    pending = []
    for value, block in zip(parts[1::2], parts[2::2]):
        pending.append(int(value, 16))
        m = re.search(r'\breturn ([A-Za-z_0-9]+);', block)
        if not m:
            continue
        token = m.group(1)
        result = int(token, 16) if token.startswith('0x') else RESULTS[token]
        for v in pending:
            cases.append((app, v, result))
        pending = []
    if pending:
        raise SystemExit('a case without a return in %s' % path)
    return cases


def case_values(path):
    """Every `case 0x...:` of the file's DispatchMessageSync switch."""
    text = open(path, encoding='utf-8').read()
    body = text[text.index('DispatchMessageSync'):]
    return [int(v, 16) for v in re.findall(r'\bcase (0x[0-9A-Fa-f]+):', body)]


def xmp_get_controller(path):
    """What ReXGlue's XmpApp does for 0x0007001B: (result, sleep in ms off the main thread). Stops when the block
    is not the one our answer was written from: two stores of 0, the controller first, then the sleep off the main
    thread and the return."""
    text = open(path, encoding='utf-8').read()
    body = text[text.index('DispatchMessageSync'):]
    start = body.index('case 0x0007001B:')
    end = body.index('case ', start + 5)
    block = body[start:end]
    steps = [r'store_and_swap<uint32_t>\(memory_->TranslateVirtual\(args->controller_ptr\),\s*0\);',
             r'store_and_swap<uint32_t>\(memory_->TranslateVirtual\(args->locked_ptr\),\s*0\);',
             r'if \(!XThread::GetCurrentThread\(\)->main_thread\(\)\) \{',
             r'rex::thread::Sleep\(std::chrono::milliseconds\((\d+)\)\);',
             r'return ([A-Za-z_0-9]+);']
    at = 0
    found = []
    for step in steps:
        m = re.compile(step).search(block, at)
        if not m:
            raise SystemExit('xmp_app.cpp case 0x0007001B changed (no %s): read it again' % step)
        found.append(m)
        at = m.end()
    if block.count('store_and_swap') != 2:
        raise SystemExit('xmp_app.cpp case 0x0007001B changed (not two stores): read it again')
    return RESULTS[found[4].group(1)], int(found[3].group(1))


def run(cmd):
    print(' '.join(cmd))
    return subprocess.run(cmd).returncode


def main():
    cxx = compiler(sys.argv[1:])
    out_dir = os.path.join(ROOT, 'build', 'net_xnet_tests')
    os.makedirs(out_dir, exist_ok=True)
    flags = ['-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror']
    apps = sdk_apps()
    if apps:
        cases = read_cases(os.path.join(apps, 'xlivebase_app.cpp'), 0xFC)
        cases += read_cases(os.path.join(apps, 'xgi_app.cpp'), 0xFB)
        with open(os.path.join(out_dir, 'rexglue_apps.inc'), 'w', newline='\n') as f:
            for app, message, result in cases:
                f.write('{0x%02X, 0x%08X, 0x%08X},\n' % (app, message, result))
        print('read %d cases of ReXGlue\'s app switches from %s' % (len(cases), apps))
        xmp = case_values(os.path.join(apps, 'xmp_app.cpp'))
        xam = case_values(os.path.join(apps, 'xam_app.cpp'))
        result, pause = xmp_get_controller(os.path.join(apps, 'xmp_app.cpp'))
        with open(os.path.join(out_dir, 'rexglue_xmp.inc'), 'w', newline='\n') as f:
            f.write('constexpr uint32_t kRexXmpCases[] = {%s};\n' % ', '.join('0x%08X' % v for v in xmp))
            f.write('constexpr uint32_t kRexXamCases[] = {%s};\n' % ', '.join('0x%08X' % v for v in xam))
            f.write('constexpr uint32_t kRexXmpGetControllerResult = 0x%08X;\n' % result)
            f.write('constexpr uint32_t kRexXmpGetControllerPauseMs = %d;\n' % pause)
        print('read %d cases of the XMP app and %d of the XAM app; 0x0007001B gives %08X and sleeps %d ms'
              % (len(xmp), len(xam), result, pause))
        flags += ['-DBF_HAVE_REXGLUE_APPS', '-I' + out_dir]
    else:
        print('note: no ReXGlue SDK copy found; the app tables are not compared with it')
    sources = [os.path.join(XNET, n) for n in ('xnet_core.cpp', 'xmsg_apps.cpp', 'online_config.cpp')]
    sources += [os.path.join(COMMON, n) for n in ('secure_address.cpp', 'online_answers.cpp')]
    sources.append(os.path.join(HERE, 'xnet_tests.cpp'))
    exe = os.path.join(out_dir, 'net_xnet_tests' + ('.exe' if os.name == 'nt' else ''))
    cmd = [cxx] + flags + ['-o', exe] + sources
    if os.name != 'nt':
        cmd.append('-pthread')
    if run(cmd):
        print('build failed')
        return 1
    return subprocess.run([exe]).returncode


if __name__ == '__main__':
    sys.exit(main())
