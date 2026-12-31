"""Compile check: every C++ file of src/ must compile for 32 bit PowerPC with the layout checks on.

  python -I scripts/ci/check_cpp.py                  every file under src/
  python -I scripts/ci/check_cpp.py src/game/c0412   only these files or folders
  python -I scripts/ci/check_cpp.py include/bf/ppc.h a header on its own
  python -I scripts/ci/check_cpp.py --jobs 8 ...

A folder gives its .cpp files. A .h or .hpp file named on the command line is compiled on its own as C++ (-x c++),
with the flags and include paths a .cpp file at that place gets (task T-0089). When paths are given and none of
them is a file the tool can check, it says so and exits 2. With no paths it checks src/, as before.

The command is the project's one definition of "it compiles" (docs/style.md). clang cannot emit PowerPC machine
code here and does not need to: the check is the syntax, the types and every BF_OFFSET and BF_SIZE against the
binary's layout. Set CLANGXX to the compiler when clang++ is not on PATH.

Host files (under port/ and other folders outside src/ and include/) get a host syntax check instead. A host
file that uses the ReXGlue headers (it includes <rex/...>, or a host_includes.txt of its folder or of a folder
above has a line "rex") is checked with Visual Studio's clang, C++23 and the SDK of the private Reborn build in the
main checkout's local/reborn (task T-0059). Set CLANGXX_MSVC to choose that compiler; else vswhere finds it. Where
that compiler or the SDK is missing (GitHub's runner), the file is skipped and the reason is printed. A line
"rex-sdk <path>" adds a folder of the SDK's source tree (local/reborn/sdk/src-bf/<path>) to that check, for the
headers the SDK does not install, such as glslang's (task T-0160).

Files of the Level 1 harness (under scripts/verify/) are compiled the way run_all.py builds them: its compiler
(bfverify.default_cxx), bfverify.cxx_flags() and -fsyntax-only. Those flags carry the recompiler SDK copy of the
main checkout's local/sdk/include, which harness.cpp reads through rexmin.h. Where that copy or the compiler is
missing (GitHub's runner), the file is skipped and the reason is printed (task T-0103).
"""
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import bflib  # noqa: E402

FLAGS = ['--target=powerpc-unknown-none-eabi', '-m32', '-ffreestanding', '-std=c++20', '-fno-exceptions',
         '-fno-rtti', '-fno-threadsafe-statics', '-nostdinc++', '-fsyntax-only', '-Wall', '-Wno-unused-function',
         '-Wno-invalid-offsetof', '-Wno-unknown-warning-option', '-Werror', '-DBF_CHECK_LAYOUT']
KNOWN = [os.path.expanduser(r'~\.local\share\retcomm\toolchains\cmake-clang-v1\latest\bin\clang++.exe')]


def compiler():
    for cand in [os.environ.get('CLANGXX'), shutil.which('clang++')] + KNOWN:
        if cand and os.path.exists(cand):
            return cand
    raise SystemExit('clang++ not found: set CLANGXX to its path')


HEADERS = ('.h', '.hpp')


def is_header(path):
    return path.lower().endswith(HEADERS)


def sources(args, root):
    """The files to check. A folder gives its .cpp files; a file is kept when it is a .cpp, .h or .hpp file that
    exists. A header is kept only when it is named itself, never from a folder."""
    out = []
    for a in args or ['src']:
        path = a if os.path.isabs(a) else os.path.join(root, a)
        if os.path.isdir(path):
            for folder, _, names in os.walk(path):
                out += [os.path.join(folder, n) for n in names if n.endswith('.cpp')]
        elif (path.endswith('.cpp') or is_header(path)) and os.path.isfile(path):
            out.append(path)
    return sorted(set(out))


def rel_path(root, path):
    """The path relative to the checkout with forward slashes. A path on another drive (Windows) has no relative
    form and is given whole; it is outside src/ and include/."""
    try:
        rel = os.path.relpath(path, root)
    except ValueError:
        rel = path
    return rel.replace(os.sep, '/')


def language(path):
    """A header is read as C++ source (without this clang would read a .h file as C)."""
    return ['-x', 'c++'] if is_header(path) else []


# Host code (our additions to the Reborn build under port/, and tools) runs on the PC with the standard library:
# it gets a host syntax check, not the PowerPC check of the decompiled code. A folder may add include paths
# for its host files in a file named host_includes.txt (one path per line, relative to the repository).
HOST_FLAGS = ['-std=c++20', '-fsyntax-only', '-Wall', '-Wno-unused-function', '-Wno-unknown-warning-option',
              '-Werror']


def is_host(root, path):
    rel = rel_path(root, path)
    return not rel.startswith(('src/', 'include/'))


def host_config(root, path):
    """Read the host_includes.txt files of the file's folder and of the folders above it, up to the root.

    A line is a folder to add to the include path (relative to the repository), or one of these:
      rex                    the host files of the folder use the ReXGlue headers (the ReXGlue check below)
      rex-sdk PATH           a folder of the SDK's source tree, relative to it, for the ReXGlue check only.
                             The SDK lies in the main checkout's local/, which a worktree does not have, so a
                             repository path cannot name it. The line implies "rex".
      define NAME[=VALUE]    a macro for the host files of the folder
    A line that starts with # is a comment. Returns (include flags, define flags, rex, SDK source folders), the
    last a list of the PATH texts of the rex-sdk lines."""
    includes, defines, rex, rex_sdk = [], [], False, []
    folder = os.path.dirname(path)
    while len(folder) >= len(root):
        f = os.path.join(folder, 'host_includes.txt')
        if os.path.exists(f):
            with open(f, encoding='utf-8') as inp:
                for line in inp:
                    line = line.strip()
                    if not line or line.startswith('#'):
                        continue
                    if line == 'rex':
                        rex = True
                    elif line.split(None, 1)[0] == 'rex-sdk':
                        rex = True
                        rex_sdk.append(line[len('rex-sdk'):].strip())
                    elif line.startswith('define '):
                        defines.append('-D' + line[len('define '):].strip())
                    else:
                        includes.append('-I' + os.path.join(root, line))
        if os.path.normcase(folder) == os.path.normcase(root):
            break
        folder = os.path.dirname(folder)
    return includes, defines, rex, rex_sdk


def host_includes(root, path):
    return host_config(root, path)[0]


def rex_sdk_bad_form(rel):
    """Why a rex-sdk PATH text is not a folder inside the SDK's source tree, or None when its form is right."""
    if not rel:
        return 'a rex-sdk line names no folder'
    if os.path.isabs(rel) or os.path.splitdrive(rel)[0] or rel.startswith(('/', '\\')):
        return 'the rex-sdk line %s is an absolute path; write it relative to the SDK source tree' % rel
    if '..' in re.split(r'[\\/]+', rel):
        return 'the rex-sdk line %s leaves the SDK source tree' % rel
    return None


def rex_sdk_includes(source, lines):
    """(include flags, None) for the rex-sdk lines, or (None, the reason one is wrong). source is the SDK's
    source tree of rex_toolchain()."""
    flags = []
    for rel in lines:
        folder = os.path.join(source, *re.split(r'[\\/]+', rel))
        if not os.path.isdir(folder):
            return None, 'the rex-sdk line %s names %s, which is not a folder' % (rel, folder)
        flags.append('-I' + folder)
    return flags, None


# Host files that use the ReXGlue headers. Those headers need C++23 (std::byteswap in rex/types.h) and Microsoft's
# library (rex/chrono/chrono.h specializes clock_time_conversion the way those headers allow), so the MinGW clang
# of the host check cannot read them. They are checked with Visual Studio's clang, the defines Reborn's build
# gives its sources, and the include folder of the SDK the private build installs (task T-0059).
REX_FLAGS = ['-std=c++23', '-fsyntax-only', '-Wall', '-Wno-unused-function', '-Wno-unknown-warning-option',
             '-Werror', '-DSPDLOG_FMT_EXTERNAL', '-DNOMINMAX', '-DWIN32_LEAN_AND_MEAN', '-D_CRT_SECURE_NO_WARNINGS']
REX_SDK_SOURCE = os.path.join('reborn', 'sdk', 'src-bf')
REX_SDK_INCLUDE = os.path.join(REX_SDK_SOURCE, 'out', 'install', 'win-amd64', 'include')
REX_INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*<rex/', re.M)

# Files that their own build compiles only with a guard macro. Without it the check would see an empty file, so
# such a file is checked once for each mode of its build, with that build's defines. A file not listed here is
# checked once, with no extra defines.
REX_MODES = {
    # tests/CMakeLists.txt: BF_REX_HEAP_DIFF and SPDLOG_COMPILED_LIB.
    'port/platform/core/memory/tests/rex_heap_diff.cpp': [
        ['-DBF_REX_HEAP_DIFF', '-DSPDLOG_COMPILED_LIB'],
    ],
}


def uses_rex(path, rex_line):
    if rex_line:
        return True
    try:
        with open(path, encoding='utf-8', errors='replace') as inp:
            return REX_INCLUDE.search(inp.read()) is not None
    except OSError:
        return False


def find_msvc_clang():
    """Visual Studio's clang++: CLANGXX_MSVC, else the newest install with the clang component that vswhere
    knows. Returns (path, None), or (None, the reason it is missing)."""
    cand = os.environ.get('CLANGXX_MSVC')
    if cand:
        if os.path.exists(cand):
            return cand, None
        return None, 'CLANGXX_MSVC is %s, which does not exist' % cand
    if os.name != 'nt':
        return None, 'Visual Studio clang exists only on Windows (set CLANGXX_MSVC)'
    base = os.environ.get('ProgramFiles(x86)') or r'C:\Program Files (x86)'
    vswhere = os.path.join(base, 'Microsoft Visual Studio', 'Installer', 'vswhere.exe')
    if not os.path.exists(vswhere):
        return None, 'vswhere.exe is not at %s (set CLANGXX_MSVC)' % vswhere
    try:
        r = subprocess.run([vswhere, '-latest', '-products', '*', '-requires',
                            'Microsoft.VisualStudio.Component.VC.Llvm.Clang', '-property', 'installationPath'],
                           capture_output=True, text=True, timeout=120)
    except (OSError, subprocess.SubprocessError) as e:
        return None, 'vswhere failed: %s' % e
    for line in r.stdout.splitlines():
        cand = os.path.join(line.strip(), 'VC', 'Tools', 'Llvm', 'x64', 'bin', 'clang++.exe')
        if line.strip() and os.path.exists(cand):
            return cand, None
    return None, 'vswhere found no Visual Studio with its clang component (set CLANGXX_MSVC)'


def rex_toolchain(local=None):
    """(compiler, SDK include folder, SDK source tree, None), or (None, None, None, the reason the ReXGlue check
    cannot run here). local replaces bflib.local_dir(); the tests use it."""
    cxx, why = find_msvc_clang()
    if not cxx:
        return None, None, None, why
    local = local or bflib.local_dir()
    sdk = os.path.join(local, REX_SDK_INCLUDE)
    if not os.path.isdir(os.path.join(sdk, 'rex')):
        return None, None, None, 'the ReXGlue SDK is not built at %s (scripts/coverage/setup.py makes it)' % sdk
    return cxx, sdk, os.path.join(local, REX_SDK_SOURCE), None


# Files of the Level 1 harness. run_all.py builds harness.cpp with its own compiler and flags, which carry the
# recompiler SDK copy (local/sdk/include) and the shim folder. The check uses exactly those (task T-0103).
VERIFY_DIR = 'scripts/verify/'


def is_verify(root, path):
    return rel_path(root, path).startswith(VERIFY_DIR)


def verify_toolchain(sdk=None):
    """(compiler, flags, None) as run_all.py builds harness.cpp, or (None, None, the reason it cannot run here).
    sdk replaces the SDK copy of bfverify.sdk_dir(); the tests use it."""
    verify_dir = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'verify')
    if verify_dir not in sys.path:
        sys.path.insert(0, verify_dir)
    import bfverify  # noqa: E402
    sdk = sdk or bfverify.sdk_dir()
    if not os.path.isdir(os.path.join(str(sdk), 'rex')):
        return None, None, 'the recompiler SDK copy is not at %s (docs/verify/README.md)' % sdk
    cxx = bfverify.default_cxx()
    if not (os.path.exists(cxx) or shutil.which(cxx)):
        return None, None, 'the harness compiler %s does not exist (set BF_CLANG)' % cxx
    return cxx, bfverify.cxx_flags(sdk) + ['-fsyntax-only'], None


def compile_one(cxx, root, path, rex=None, verify=None):
    """Returns (path, exit code, text, skip reason). rex is the result of rex_toolchain() and verify the result
    of verify_toolchain(), each found once by main."""
    if is_verify(root, path):
        vcxx, flags, why = verify or verify_toolchain()
        if not vcxx:
            return path, 0, '', 'is a file of the Level 1 harness, and ' + why
        r = subprocess.run([vcxx] + flags + language(path) + [path], capture_output=True, text=True)
        return path, r.returncode, (r.stderr or r.stdout), None
    if is_host(root, path):
        includes, defines, rex_line, rex_sdk = host_config(root, path)
        local = ['-I' + os.path.dirname(path)] + language(path) + [path]
        if not uses_rex(path, rex_line):
            args = [cxx] + HOST_FLAGS + defines + includes + local
            r = subprocess.run(args, capture_output=True, text=True)
            return path, r.returncode, (r.stderr or r.stdout), None
        # A rex-sdk line of the wrong form fails everywhere, also where the SDK is missing.
        for line in rex_sdk:
            why = rex_sdk_bad_form(line)
            if why:
                return path, 1, 'host_includes.txt: ' + why, None
        rcxx, sdk, source, why = rex or rex_toolchain()
        if not rcxx:
            return path, 0, '', 'uses the ReXGlue headers, and ' + why
        sdk_folders, why = rex_sdk_includes(source, rex_sdk)
        if why:
            return path, 1, 'host_includes.txt: ' + why, None
        rel = rel_path(root, path)
        for mode in REX_MODES.get(rel, [[]]):
            args = [rcxx] + REX_FLAGS + defines + mode + includes + ['-I' + sdk] + sdk_folders + local
            r = subprocess.run(args, capture_output=True, text=True)
            if r.returncode != 0:
                text = r.stderr or r.stdout
                if mode:
                    text = 'with %s:\n%s' % (' '.join(mode), text)
                return path, r.returncode, text, None
        return path, 0, '', None
    args = [cxx] + FLAGS + ['-I' + os.path.join(root, 'include'), '-I' + os.path.join(root, 'src')]
    args += language(path) + [path]
    r = subprocess.run(args, capture_output=True, text=True)
    return path, r.returncode, (r.stderr or r.stdout), None


def main():
    args = sys.argv[1:]
    jobs = max(1, (os.cpu_count() or 4) // 2)
    if '--jobs' in args:
        i = args.index('--jobs')
        jobs = int(args[i + 1])
        del args[i:i + 2]
    root = bflib.repo_root()
    files = sources(args, root)
    if not files:
        if args:
            print('compile check: none of the paths given is a .cpp, .h or .hpp file or a folder with .cpp files: '
                  '%s' % ' '.join(args))
            return 2
        print('compile check: no C++ files')
        return 0
    cxx = compiler()
    rex = None
    if any(is_host(root, p) and not is_verify(root, p) and uses_rex(p, host_config(root, p)[2]) for p in files):
        rex = rex_toolchain()
    verify = verify_toolchain() if any(is_verify(root, p) for p in files) else None
    bad = skipped = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        for path, code, text, skip in pool.map(lambda p: compile_one(cxx, root, p, rex, verify), files):
            rel = rel_path(root, path)
            if skip:
                skipped += 1
                print('COMPILE CHECK SKIPPED: %s %s' % (rel, skip))
            elif code != 0:
                bad += 1
                print('COMPILE CHECK FAILED: %s\n%s' % (rel, text.strip()[:3000]))
    note = ', %d skipped' % skipped if skipped else ''
    if bad:
        print('%d of %d files do not compile (PowerPC with the layout checks, or the host check)%s'
              % (bad, len(files), note))
        return 1
    print('compile check: %d files ok%s' % (len(files) - skipped, note))
    return 0


if __name__ == '__main__':
    sys.exit(main())
