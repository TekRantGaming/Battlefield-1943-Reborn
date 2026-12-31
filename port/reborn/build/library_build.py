"""Another maker's library as a file of its own beside the program: what ffmpeg_build.py and sdl_build.py share."""
import concurrent.futures
import os
import subprocess

import runtime_build

WINDOWS = runtime_build.WINDOWS


def run(command):
    result = subprocess.run(command, capture_output=True, text=True, errors='replace', **runtime_build.QUIETLY)
    if result.returncode:
        raise SystemExit('%s\n%s' % (' '.join(command)[:300], (result.stderr or result.stdout)[:3000]))


def flags():
    """How a library is compiled: the options that Reborn's build of the SDK gave to these libraries."""
    out = ['-march=x86-64-v2', '-O3', '-DNDEBUG', '-fno-strict-aliasing', '-msse4.1', '-w']
    if WINDOWS or runtime_build.linux_has('library'):
        # "strict" is for a program that changes how the processor rounds or asks for its flags, and costs the compiler most of
        # what it can do. These libraries do neither. The results are the same bits (docs/r2d/linux-speed.md, docs/r2d/sound.md).
        out += ['-ffp-model=precise', '-ffp-contract=off']
    else:
        out.append('-ffp-model=strict')
    if WINDOWS:
        out += ['-D_DLL', '-D_MT', '-Xclang', '--dependent-lib=msvcrt', '-D_CRT_SECURE_NO_WARNINGS']
    else:
        out += ['-fPIC']
    return out + runtime_build.split_flags()


def compile_all(sources, options, folder):
    """The objects of the sources ({source: the object's name}), compiled again when something they read changed."""
    def one(item):
        source, target = item[0], os.path.join(folder, item[1] + '.o')
        command = [runtime_build.tool('clang++' if source.endswith('.cpp') else 'clang')] + flags() + options
        result = runtime_build.compiled(command + ['-MD', '-MF', target + '.d', '-c', source, '-o', target], target)
        if result and result.returncode:
            return target, '%s: %s' % (source, (result.stderr or result.stdout)[:4000])
        return target, None
    os.makedirs(folder, exist_ok=True)
    with concurrent.futures.ThreadPoolExecutor(2) as pool:
        done = list(pool.map(one, sources.items()))
    faults = [fault for _, fault in done if fault]
    if faults:
        raise SystemExit('\n'.join(faults[:3]))
    return [target for target, _ in done]


def version_resource(folder, version, values):
    """What Windows shows of the file: whose it is, and under which licence. A compiled resource for the link."""
    numbers = ','.join(str(n) for n in (tuple(version) + (0, 0, 0))[:4])
    text = '1 VERSIONINFO\nFILEVERSION %s\nPRODUCTVERSION %s\nFILEOS 0x40004\nFILETYPE 2\nBEGIN\n' % (numbers, numbers)
    text += ' BLOCK "StringFileInfo"\n BEGIN\n  BLOCK "040904b0"\n  BEGIN\n'
    text += ''.join('   VALUE "%s", "%s"\n' % item for item in sorted(values.items()))
    text += '  END\n END\n BLOCK "VarFileInfo"\n BEGIN\n  VALUE "Translation", 0x409, 1200\n END\nEND\n'
    source, target = os.path.join(folder, 'version.rc'), os.path.join(folder, 'version.res')
    runtime_build.write_changed(source, text)
    run([runtime_build.tool('llvm-rc'), '/FO', target, source])
    return target


def link(name, parts, folder, options, reads=()):
    """The library folder/name from the objects, linked again when one of them, the options or a file of reads changed.
    Returns what a program's link takes: the import library on Windows, elsewhere the library itself."""
    target = os.path.join(folder, name)
    result = os.path.splitext(target)[0] + '.lib' if WINDOWS else target
    if WINDOWS:  # /Brepro: the same parts give the same file, without the time of the link in it
        options = options + ['-Xlinker', '/implib:' + result, '-Xlinker', '/opt:ref,noicf', '-Xlinker', '/Brepro']
    else:
        options = options + ['-Wl,-soname,' + name, '-Wl,--gc-sections', '-Wl,-z,defs']
    response = os.path.join(folder, 'link.rsp')  # scripts/r2d/inventory.py reads it too
    runtime_build.write_changed(response, '\n'.join('"%s"' % part.replace('\\', '/') for part in parts))
    runtime_build.write_changed(os.path.join(folder, 'options.txt'), '\n'.join(options) + '\n')
    newest = max(os.path.getmtime(path)
                 for path in list(parts) + list(reads) + [response, os.path.join(folder, 'options.txt')])
    if all(os.path.isfile(path) and os.path.getmtime(path) >= newest for path in (target, result)):
        return result
    run([runtime_build.tool('clang'), '-shared', '-fuse-ld=lld', '-o', target, '@' + response] + options)
    return result
